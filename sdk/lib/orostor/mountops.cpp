/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Unmount and mount volumes (mountvol /p, then re-assign the recorded paths)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <utility>
#include <wchar.h>

#ifndef IOCTL_VOLUME_OFFLINE
#define IOCTL_VOLUME_OFFLINE CTL_CODE(IOCTL_VOLUME_BASE, 3, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

namespace orostor
{

bool MountKind(ChangeKind k)
{
    return k == ChangeKind::UnmountVolume || k == ChangeKind::MountVolume || k == ChangeKind::UnmountAll ||
           k == ChangeKind::MountAll;
}

static bool AllKind(ChangeKind k)
{
    return k == ChangeKind::UnmountAll || k == ChangeKind::MountAll;
}

static bool Unmounting(ChangeKind k)
{
    return k == ChangeKind::UnmountVolume || k == ChangeKind::UnmountAll;
}

/* the access paths Mount Manager reports now: letters and folders */
static std::vector<std::wstring> PathsOf(const std::wstring &guid)
{
    std::vector<std::wstring> out;
    std::vector<WCHAR> buf(MAX_PATH, 0);
    DWORD need = 0;
    if (!GetVolumePathNamesForVolumeNameW(guid.c_str(), &buf[0], (DWORD)buf.size(), &need))
    {
        if (GetLastError() != ERROR_MORE_DATA || !need)
            return out;
        buf.assign(need + 1, 0);
        if (!GetVolumePathNamesForVolumeNameW(guid.c_str(), &buf[0], (DWORD)buf.size(), &need))
            return out;
    }
    for (const WCHAR *p = &buf[0]; *p; p += wcslen(p) + 1)
        out.push_back(p);
    return out;
}

/* what Unmount recorded for the volume; nothing when there is no record or the key is not ours */
static std::vector<std::wstring> Recorded(const std::wstring &guid)
{
    std::vector<std::wstring> out;
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, UnmountedKey, 0, KEY_QUERY_VALUE | READ_CONTROL, &key) != ERROR_SUCCESS)
        return out;
    DWORD type = 0, size = 0;
    if (KeyWritableOnlyByAdmins(key) &&
        RegQueryValueExW(key, guid.c_str(), NULL, &type, NULL, &size) == ERROR_SUCCESS && type == REG_MULTI_SZ &&
        size >= sizeof(WCHAR) && size <= 32 * 1024)
    {
        std::vector<WCHAR> buf(size / sizeof(WCHAR) + 2, 0);   /* two terminators even if the value lacks them */
        if (RegQueryValueExW(key, guid.c_str(), NULL, &type, (BYTE *)&buf[0], &size) == ERROR_SUCCESS)
            for (const WCHAR *p = &buf[0]; *p; p += wcslen(p) + 1)
                out.push_back(p);
    }
    RegCloseKey(key);
    return out;
}

static bool Record(const std::wstring &guid, const std::vector<std::wstring> &paths)
{
    std::wstring multi;
    for (const std::wstring &p : paths)
    {
        multi += p;
        multi += L'\0';
    }
    multi += L'\0';
    HKEY key;
    if (!CreateAdminKey(UnmountedKey, key))
        return false;
    LONG err = RegSetValueExW(key, guid.c_str(), 0, REG_MULTI_SZ, (const BYTE *)multi.c_str(),
                              (DWORD)(multi.size() * sizeof(WCHAR)));
    RegCloseKey(key);
    return err == ERROR_SUCCESS;
}

static void Forget(const std::wstring &guid)
{
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, UnmountedKey, guid.c_str());
}

static bool IsLetter(const std::wstring &m)
{
    return m.size() == 3 && m[1] == L':' && m[2] == L'\\' && towupper(m[0]) >= L'A' && towupper(m[0]) <= L'Z';
}

static bool LetterFree(wchar_t c)
{
    WCHAR dos[3] = { c, L':', 0 }, target[MAX_PATH];
    return !(GetLogicalDrives() & (1u << (c - L'A'))) && !QueryDosDeviceW(dos, target, ARRAYSIZE(target));
}

/* the lowest free letter from D, as Mount Manager assigns one */
static wchar_t NextLetter()
{
    for (wchar_t c = L'D'; c <= L'Z'; c++)
        if (LetterFree(c))
            return c;
    return 0;
}

/* Re-identify the disk and pick the volumes the request acts on (indexes into snap.Volumes) */
static HRESULT CheckMount(const ChangeRequest &r, Snapshot &snap, std::vector<size_t> &vols)
{
    HRESULT hr = EnumerateTarget(r.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (d.IsOptical || !d.LayoutRead.Ok())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != r.Revision)
        return ORO_E_CHANGED;
    bool unmount = Unmounting(r.Kind);
    vols.clear();

    if (AllKind(r.Kind))
    {
        /* all or nothing on a disk that holds a system, boot, page-file, recovery or unknown volume */
        if (DiskHasProtected(snap, 0))
            return ORO_E_PROTECTED;
        for (const Partition &p : d.Parts)
        {
            if (p.Volume < 0 || snap.Volumes[p.Volume].MountPoints.empty() != !unmount)
                continue;
            bool seen = false;
            for (size_t v : vols)
                if (v == (size_t)p.Volume)
                    seen = true;
            if (!seen)
                vols.push_back((size_t)p.Volume);
        }
        if (vols.empty())
            return unmount ? ORO_E_NOT_MOUNTED : ORO_E_MOUNTED;
        return S_OK;
    }

    size_t part;
    for (part = 0; part < d.Parts.size(); part++)
        if (d.Parts[part].Offset == r.Offset && d.Parts[part].Kind != PartKind::Free)
            break;
    if (part == d.Parts.size())
        return ORO_E_CHANGED;
    const Partition &p = d.Parts[part];
    if (p.Volume < 0)
        return HRESULT_FROM_WIN32(ERROR_UNRECOGNIZED_VOLUME);
    if (PartIsProtected(snap, p))
        return ORO_E_PROTECTED;
    bool has = !snap.Volumes[p.Volume].MountPoints.empty();
    if (unmount && !has)
        return ORO_E_NOT_MOUNTED;
    if (!unmount && has)
        return ORO_E_MOUNTED;
    vols.push_back((size_t)p.Volume);
    return S_OK;
}

HRESULT ProposeMount(const ChangeRequest &r, Proposal &out)
{
    Snapshot snap;
    std::vector<size_t> vols;
    HRESULT hr = CheckMount(r, snap, vols);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    out = Proposal();
    FillDevice(d, out);
    for (size_t i = 0; i < d.Parts.size(); i++)
    {
        const Partition &q = d.Parts[i];
        if (q.Kind == PartKind::Extended)
            continue;
        bool hit = false;
        for (size_t v : vols)
            if (q.Volume == (int)v)
                hit = true;
        out.Regions.push_back({ q.Length, PartSlot(d, i), hit });
        if (hit)
            out.AffectedBytes += q.Length;
    }
    for (size_t v : vols)
    {
        const Volume &vol = snap.Volumes[v];
        std::wstring line = vol.Label.empty() ? std::wstring(L"(no label)") : vol.Label;
        std::vector<std::wstring> paths = Unmounting(r.Kind) ? vol.MountPoints : Recorded(vol.GuidPath);
        for (const std::wstring &m : paths)
            line += L" " + m;
        if (paths.empty())
            line += L" \x2192 next free letter";
        out.Paths.push_back(line);
    }
    return S_OK;
}

static HRESULT UnmountVolumes(const Snapshot &snap, const std::vector<size_t> &vols)
{
    /* every volume locked and dismounted first: one in use stops everything before a path goes */
    std::vector<Handle *> locks;
    HRESULT hr = S_OK;
    for (size_t i : vols)
    {
        Handle *h = new Handle;
        hr = LockVolume(snap.Volumes[i], *h);
        if (FAILED(hr))
        {
            delete h;
            break;
        }
        locks.push_back(h);
    }

    std::vector<std::pair<std::wstring, std::wstring> > removed;   /* path, volume */
    std::vector<std::wstring> recorded;
    if (SUCCEEDED(hr))
    {
        for (size_t i : vols)
        {
            const Volume &v = snap.Volumes[i];
            /* recorded before anything goes, so Mount restores the paths after a crash as well */
            if (!Record(v.GuidPath, v.MountPoints))
            {
                hr = HRESULT_FROM_WIN32(ERROR_REGISTRY_IO_FAILED);
                break;
            }
            recorded.push_back(v.GuidPath);
            for (const std::wstring &m : v.MountPoints)
            {
                if (!DeleteVolumeMountPointW(m.c_str()))
                {
                    hr = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
                removed.push_back(std::make_pair(m, v.GuidPath));
            }
            if (FAILED(hr))
                break;
        }
    }
    if (SUCCEEDED(hr))
    {
        /* mountvol /p takes the volume offline while it is still locked; where the volume stack
           has no IOCTL_VOLUME_OFFLINE (Orosi partmgr today) it stays dismounted without paths */
        DWORD returned;
        for (Handle *h : locks)
            DeviceIoControl(h->Get(), IOCTL_VOLUME_OFFLINE, NULL, 0, NULL, 0, &returned, NULL);
    }
    for (Handle *h : locks)
        delete h;

    if (FAILED(hr))
    {
        /* not unmounted: what was removed goes back; the records stay if it cannot */
        bool back = true;
        for (const std::pair<std::wstring, std::wstring> &m : removed)
            if (!SetVolumeMountPointW(m.first.c_str(), m.second.c_str()))
                back = false;
        if (back)
            for (const std::wstring &g : recorded)
                Forget(g);
        return back ? hr : ORO_E_PARTIAL_MOUNTS;
    }

    for (size_t i : vols)
        if (!PathsOf(snap.Volumes[i].GuidPath).empty())
            return ORO_E_NOT_CONFIRMED;
    return S_OK;
}

static HRESULT MountVolumes(const Snapshot &snap, const std::vector<size_t> &vols)
{
    HRESULT result = S_OK;
    for (size_t i : vols)
    {
        const std::wstring &guid = snap.Volumes[i].GuidPath;
        std::vector<std::wstring> want = Recorded(guid);
        bool any = false, hadLetter = false, gotLetter = false;
        DWORD err = ERROR_NO_MORE_ITEMS;
        for (const std::wstring &m : want)
        {
            bool letter = IsLetter(m);
            if (letter)
            {
                hadLetter = true;
                if (!LetterFree((wchar_t)towupper(m[0])))
                    continue;   /* taken since: the next free letter below */
            }
            if (SetVolumeMountPointW(m.c_str(), guid.c_str()))
            {
                any = true;
                gotLetter = gotLetter || letter;
            }
            else
                err = GetLastError();
        }
        /* no record, or the recorded letter is gone: the next free letter */
        if (!any || (hadLetter && !gotLetter))
        {
            wchar_t c = NextLetter();
            WCHAR root[4] = { c, L':', L'\\', 0 };
            if (c && SetVolumeMountPointW(root, guid.c_str()))
                any = true;
            else if (c)
                err = GetLastError();
        }
        if (PathsOf(guid).empty())
        {
            if (SUCCEEDED(result))
                result = any ? ORO_E_NOT_CONFIRMED : HRESULT_FROM_WIN32(err);
            continue;
        }
        Forget(guid);
    }
    return result;
}

HRESULT ExecuteMount(const ChangeRequest &r)
{
    Snapshot snap;
    std::vector<size_t> vols;
    HRESULT hr = CheckMount(r, snap, vols);
    if (FAILED(hr))
        return hr;
    return Unmounting(r.Kind) ? UnmountVolumes(snap, vols) : MountVolumes(snap, vols);
}

} /* namespace orostor */
