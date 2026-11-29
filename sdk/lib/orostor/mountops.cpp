/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Unmount and mount volumes (mountvol /p, then re-assign the recorded paths)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <winreg.h>
#include <cfgmgr32.h>
#include <utility>
#include <wchar.h>
#include <strsafe.h>

#ifndef IOCTL_VOLUME_OFFLINE
#define IOCTL_VOLUME_OFFLINE CTL_CODE(IOCTL_VOLUME_BASE, 3, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

namespace orostor
{

bool MountKind(ChangeKind k)
{
    return k == ChangeKind::UnmountVolume || k == ChangeKind::MountVolume || k == ChangeKind::UnmountAll ||
           k == ChangeKind::MountAll || k == ChangeKind::AddPath || k == ChangeKind::RemovePath ||
           k == ChangeKind::ChangePath || k == ChangeKind::EjectDisk;
}

static bool PathKind(ChangeKind k)
{
    return k == ChangeKind::AddPath || k == ChangeKind::RemovePath || k == ChangeKind::ChangePath;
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
    if (!CreateAdminKey(UnmountedKey, key, true))
        return false;
    LONG err = RegSetValueExW(key, guid.c_str(), 0, REG_MULTI_SZ, (const BYTE *)multi.c_str(),
                              (DWORD)(multi.size() * sizeof(WCHAR)));
    RegCloseKey(key);
    return err == ERROR_SUCCESS;
}

bool HasUnmountRecord(const std::wstring &guid)
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, UnmountedKey, 0, KEY_QUERY_VALUE | READ_CONTROL, &key) != ERROR_SUCCESS)
        return false;
    DWORD type = 0;
    bool has = KeyWritableOnlyByAdmins(key) &&
               RegQueryValueExW(key, guid.c_str(), NULL, &type, NULL, NULL) == ERROR_SUCCESS && type == REG_MULTI_SZ;
    RegCloseKey(key);
    return has;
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

/* ---- Change Drive Letter and Paths (the diskmgmt dialog): one access path per request ---- */

static std::wstring NormalPath(const std::wstring &p)
{
    std::wstring s = p;
    if (!s.empty() && s[s.size() - 1] != L'\\')
        s += L'\\';
    if (s.size() >= 2 && s[1] == L':')
        s[0] = (wchar_t)towupper(s[0]);
    return s;
}

static bool HasPath(const std::vector<std::wstring> &paths, const std::wstring &p)
{
    for (const std::wstring &m : paths)
        if (_wcsicmp(NormalPath(m).c_str(), p.c_str()) == 0)
            return true;
    return false;
}

/* An elevated folder mount must land where the window says (Dwight MUST K). The folder is opened
   without following a reparse point; its final path must equal the request, so no component is
   a junction; emptiness, file system and host volume come from that handle. The caller keeps the
   handle open across SetVolumeMountPoint. */
static HRESULT FolderEmpty(HANDLE dir, const std::wstring &dos)
{
    std::vector<BYTE> buf(16 * 1024);
    FILE_INFO_BY_HANDLE_CLASS cls = FileIdBothDirectoryRestartInfo;
    for (;;)
    {
        if (!GetFileInformationByHandleEx(dir, cls, &buf[0], (DWORD)buf.size()))
        {
            DWORD err = GetLastError();
            if (err == ERROR_NO_MORE_FILES)
                return S_OK;
            if (err != ERROR_INVALID_PARAMETER && err != ERROR_NOT_SUPPORTED && err != ERROR_INVALID_FUNCTION)
                return HRESULT_FROM_WIN32(err);     /* fail closed: access denied is not "empty" */
            break;  /* the class is not implemented here: enumerate by name below */
        }
        for (size_t off = 0;;)
        {
            const FILE_ID_BOTH_DIR_INFO *e = (const FILE_ID_BOTH_DIR_INFO *)&buf[off];
            std::wstring name(e->FileName, e->FileNameLength / sizeof(WCHAR));
            if (name != L"." && name != L"..")
                return ORO_E_FOLDER;
            if (!e->NextEntryOffset)
                break;
            off += e->NextEntryOffset;
        }
        cls = FileIdBothDirectoryInfo;
    }
    /* by name, on the path just proven junction-free while the handle pins it */
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dos + L"*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    HRESULT hr = S_OK;
    do
    {
        if (wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0)
            hr = ORO_E_FOLDER;
    } while (hr == S_OK && FindNextFileW(f, &fd));
    FindClose(f);
    return hr;
}

static HRESULT OpenFolder(const std::wstring &folder, const std::wstring &guid, Handle &out)
{
    if (folder.size() < 4 || folder[1] != L':' || folder[2] != L'\\')
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    out.Reset(CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,   /* no delete sharing: pins the path */
                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL));
    if (!out.Valid())
        return HRESULT_FROM_WIN32(GetLastError());
    BY_HANDLE_FILE_INFORMATION bi;
    if (!GetFileInformationByHandle(out.Get(), &bi))
        return HRESULT_FROM_WIN32(GetLastError());
    if (!(bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (bi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return ORO_E_FOLDER;

    WCHAR final[MAX_PATH + 16];
    DWORD n = GetFinalPathNameByHandleW(out.Get(), final, ARRAYSIZE(final), VOLUME_NAME_DOS | FILE_NAME_NORMALIZED);
    if (!n || n >= ARRAYSIZE(final))
        return ORO_E_FOLDER;
    std::wstring dos = final;
    if (dos.compare(0, 4, L"\\\\?\\") == 0)
        dos.erase(0, 4);
    dos = NormalPath(dos);
    if (_wcsicmp(dos.c_str(), folder.c_str()) != 0)
        return ORO_E_FOLDER;    /* a junction or link somewhere in the path */

    n = GetFinalPathNameByHandleW(out.Get(), final, ARRAYSIZE(final), VOLUME_NAME_GUID | FILE_NAME_NORMALIZED);
    if (!n || n >= ARRAYSIZE(final))
        return ORO_E_FOLDER;
    std::wstring host = final;
    size_t brace = host.find(L"}\\");
    if (brace == std::wstring::npos)
        return ORO_E_FOLDER;
    host.erase(brace + 2);
    if (_wcsicmp(host.c_str(), guid.c_str()) == 0)
        return ORO_E_FOLDER;    /* inside the volume being mounted */
    WCHAR fs[16];
    if (!GetVolumeInformationW(host.c_str(), NULL, 0, NULL, NULL, NULL, fs, ARRAYSIZE(fs)) || _wcsicmp(fs, L"NTFS") != 0)
        return ORO_E_FOLDER;
    return FolderEmpty(out.Get(), dos);
}

static HRESULT CheckPath(const ChangeRequest &r, Snapshot &snap, size_t &vol)
{
    HRESULT hr = EnumerateTarget(r.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (d.IsOptical || !d.LayoutRead.Ok())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != r.Revision)
        return ORO_E_CHANGED;
    size_t part;
    for (part = 0; part < d.Parts.size(); part++)
        if (d.Parts[part].Offset == r.Offset && d.Parts[part].Kind != PartKind::Free)
            break;
    if (part == d.Parts.size())
        return ORO_E_CHANGED;
    const Partition &p = d.Parts[part];
    if (p.Volume < 0)
        return HRESULT_FROM_WIN32(ERROR_UNRECOGNIZED_VOLUME);
    /* the system, boot and page-file letters never change (diskmgmt refuses them too) */
    if (PartIsProtected(snap, p))
        return ORO_E_PROTECTED;
    const Volume &v = snap.Volumes[p.Volume];
    std::wstring path = NormalPath(r.Path);
    switch (r.Kind)
    {
        case ChangeKind::AddPath:
            if (HasPath(v.MountPoints, path))
                return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);
            if (IsLetter(path))
            {
                /* a volume takes one letter: a second one is a Change, as diskmgmt greys Add (S1) */
                for (const std::wstring &m : v.MountPoints)
                    if (IsLetter(NormalPath(m)))
                        return ORO_E_HAS_LETTER;
                if (!LetterFree(path[0]))
                    return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);
            }
            else
            {
                Handle dir;
                if (FAILED(hr = OpenFolder(path, v.GuidPath, dir)))
                    return hr;
            }
            break;
        case ChangeKind::RemovePath:
            if (!HasPath(v.MountPoints, path))
                return ORO_E_CHANGED;
            break;
        case ChangeKind::ChangePath:
        {
            wchar_t to = (wchar_t)towupper(r.Letter);
            if (!IsLetter(path) || !HasPath(v.MountPoints, path))
                return ORO_E_CHANGED;
            if (to < L'A' || to > L'Z' || to == path[0])
                return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);
            if (!LetterFree(to))
                return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);
            break;
        }
        default:
            return E_INVALIDARG;
    }
    vol = (size_t)p.Volume;
    return S_OK;
}

static HRESULT ProposePath(const ChangeRequest &r, Proposal &out)
{
    Snapshot snap;
    size_t vi;
    HRESULT hr = CheckPath(r, snap, vi);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    out = Proposal();
    FillDevice(d, out);
    for (size_t i = 0; i < d.Parts.size(); i++)
        if (d.Parts[i].Kind != PartKind::Extended)
            out.Regions.push_back({ d.Parts[i].Length, PartSlot(d, i), d.Parts[i].Volume == (int)vi });
    const Volume &v = snap.Volumes[vi];
    std::wstring path = NormalPath(r.Path), line = v.Label.empty() ? std::wstring(L"(no label)") : v.Label;
    if (r.Kind == ChangeKind::ChangePath)
    {
        WCHAR to[4] = { (wchar_t)towupper(r.Letter), L':', L'\\', 0 };
        line += L": " + path + L" \x2192 " + to;
    }
    else
        line += (r.Kind == ChangeKind::AddPath ? L": + " : L": \x2212 ") + path;
    out.Paths.push_back(line);
    return S_OK;
}

static HRESULT ExecutePath(const ChangeRequest &r)
{
    Snapshot snap;
    size_t vi;
    HRESULT hr = CheckPath(r, snap, vi);
    if (FAILED(hr))
        return hr;
    const Volume &v = snap.Volumes[vi];
    std::wstring path = NormalPath(r.Path);
    if (r.Kind == ChangeKind::ChangePath)
    {
        /* validated before the old letter goes, put back if the new one fails (step 4a) */
        VolumeTarget t;
        t.Disk = snap.Disks[0].Id;
        t.GuidPath = v.GuidPath;
        t.Offset = r.Offset;
        return ChangeLetter(t, path[0], r.Letter);
    }
    /* a folder is checked again right before the mount and held open across it (MUST K) */
    Handle dir;
    if (r.Kind == ChangeKind::AddPath && !IsLetter(path) && FAILED(hr = OpenFolder(path, v.GuidPath, dir)))
        return hr;
    BOOL ok = r.Kind == ChangeKind::AddPath ? SetVolumeMountPointW(path.c_str(), v.GuidPath.c_str())
                                            : DeleteVolumeMountPointW(path.c_str());
    if (!ok)
        return HRESULT_FROM_WIN32(GetLastError());
    return HasPath(PathsOf(v.GuidPath), path) == (r.Kind == ChangeKind::AddPath) ? S_OK : ORO_E_NOT_CONFIRMED;
}

/* ---- Eject: safe removal of a removable disk ---- */

static bool Removable(const Disk &d)
{
    return d.RemovableMedia || (d.Hotplug.Ok() && d.Hotplug.Value) || d.Class == DeviceClass::External;
}

/* the nearest device up the tree that the PnP manager can eject (the USB device, not the disk) */
static DEVINST EjectableNode(const std::wstring &instance)
{
    DEVINST dn = 0;
    if (CM_Locate_DevNodeW(&dn, (DEVINSTID_W)instance.c_str(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return 0;
    for (int depth = 0; depth < 8; depth++)
    {
        ULONG caps = 0, size = sizeof(caps);
        if (CM_Get_DevNode_Registry_PropertyW(dn, CM_DRP_CAPABILITIES, NULL, &caps, &size, 0) == CR_SUCCESS &&
            (caps & (CM_DEVCAP_REMOVABLE | CM_DEVCAP_EJECTSUPPORTED)))
            return dn;
        DEVINST parent;
        if (CM_Get_Parent(&parent, dn, 0) != CR_SUCCESS)
            break;
        dn = parent;
    }
    return 0;
}

static bool Below(const std::wstring &instance, DEVINST node)
{
    DEVINST dn;
    if (CM_Locate_DevNodeW(&dn, (DEVINSTID_W)instance.c_str(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return false;
    for (int depth = 0; depth < 12; depth++)
    {
        if (dn == node)
            return true;
        DEVINST parent;
        if (CM_Get_Parent(&parent, dn, 0) != CR_SUCCESS)
            return false;
        dn = parent;
    }
    return false;
}

struct EjectPlan
{
    Snapshot All;
    size_t Target = 0;              /* index into All.Disks */
    std::vector<size_t> Disks;      /* every disk the removal takes: a reader's other LUNs too (S2) */
    std::vector<size_t> Volumes;    /* every volume on them */
    DEVINST Node = 0;
};

static bool OnDisks(const EjectPlan &p, const Volume &v)
{
    for (size_t di : p.Disks)
    {
        const Disk &d = p.All.Disks[di];
        if (v.OpticalDisk == (int)di)
            return true;
        if (!d.IsOptical)
            for (const Extent &x : v.Extents)
                if (x.Disk == d.Id.Number)
                    return true;
    }
    return false;
}

static HRESULT CheckEject(const ChangeRequest &r, EjectPlan &p)
{
    Snapshot one;
    HRESULT hr = EnumerateTarget(r.Disk, one);
    if (FAILED(hr))
        return hr;
    const Disk &d = one.Disks[0];
    if (d.IsOptical || !Removable(d))
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != r.Revision)
        return ORO_E_CHANGED;
    Enumerate(p.All);
    p.Target = p.All.Disks.size();
    for (size_t i = 0; i < p.All.Disks.size(); i++)
        if (!p.All.Disks[i].IsOptical && SameDevice(p.All.Disks[i].Id, d.Id))
            p.Target = i;
    if (p.Target == p.All.Disks.size())
        return HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST);
    p.Node = EjectableNode(d.Id.InstanceId);
    p.Disks.clear();
    if (p.Node)
        for (size_t i = 0; i < p.All.Disks.size(); i++)
            if (Below(p.All.Disks[i].Id.InstanceId, p.Node))
                p.Disks.push_back(i);
    bool target = false;
    for (size_t i : p.Disks)
        if (i == p.Target)
            target = true;
    if (!target)
        p.Disks.push_back(p.Target);
    for (size_t i : p.Disks)
        if (DiskHasProtected(p.All, i))
            return ORO_E_PROTECTED;
    p.Volumes.clear();
    for (size_t vi = 0; vi < p.All.Volumes.size(); vi++)
        if (OnDisks(p, p.All.Volumes[vi]))
            p.Volumes.push_back(vi);
    return S_OK;
}

static HRESULT ProposeEject(const ChangeRequest &r, Proposal &out)
{
    EjectPlan p;
    HRESULT hr = CheckEject(r, p);
    if (FAILED(hr))
        return hr;
    const Disk &d = p.All.Disks[p.Target];
    out = Proposal();
    FillDevice(d, out);
    for (size_t i = 0; i < d.Parts.size(); i++)
        if (d.Parts[i].Kind != PartKind::Extended)
            out.Regions.push_back({ d.Parts[i].Length, PartSlot(d, i), d.Parts[i].Kind != PartKind::Free });
    if (out.Regions.empty())
        out.Regions.push_back({ d.Id.Size, -1, true });
    for (size_t di : p.Disks)
        if (di != p.Target)
        {
            /* the other disks of the same device go too: say so (Dwight S2) */
            const Disk &o = p.All.Disks[di];
            WCHAR line[96];
            StringCchPrintfW(line, ARRAYSIZE(line), L"also removed: %s %lu", o.IsOptical ? L"optical drive" : L"disk", o.Id.Number);
            out.Paths.push_back(line);
        }
    for (size_t vi : p.Volumes)
    {
        const Volume &v = p.All.Volumes[vi];
        std::wstring line = v.Label.empty() ? std::wstring(L"(no label)") : v.Label;
        for (const std::wstring &m : v.MountPoints)
            line += L" " + m;
        out.Paths.push_back(line);
    }
    return S_OK;
}

static HRESULT ExecuteEject(const ChangeRequest &r)
{
    EjectPlan p;
    HRESULT hr = CheckEject(r, p);
    if (FAILED(hr))
        return hr;
    const Disk &d = p.All.Disks[p.Target];

    /* every volume on every disk the removal takes, locked and dismounted first: one in use
       stops the eject with nothing changed */
    std::vector<Handle *> locks;
    for (size_t vi : p.Volumes)
    {
        Handle *h = new Handle;
        hr = LockVolume(p.All.Volumes[vi], *h);
        if (FAILED(hr))
        {
            delete h;
            break;
        }
        locks.push_back(h);
    }
    if (FAILED(hr))
    {
        for (Handle *h : locks)
            delete h;
        return hr;
    }

    /* removable media (card readers, sticks that report it): eject the medium while locked */
    bool mediaEjected = false;
    if (d.RemovableMedia)
    {
        Handle disk(CreateFileW(d.Id.InterfacePath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL, OPEN_EXISTING, 0, NULL));
        DWORD returned;
        PREVENT_MEDIA_REMOVAL allow = { FALSE };
        if (disk.Valid())
        {
            DeviceIoControl(disk.Get(), IOCTL_STORAGE_MEDIA_REMOVAL, &allow, sizeof(allow), NULL, 0, &returned, NULL);
            mediaEjected = DeviceIoControl(disk.Get(), IOCTL_STORAGE_EJECT_MEDIA, NULL, 0, NULL, 0, &returned, NULL) != FALSE;
        }
    }
    /* our open volume handles would veto the PnP removal: close them, then ask for it. A remount
       in that gap can only make the removal veto (query-remove flushes or refuses), never lose data */
    for (Handle *h : locks)
        delete h;
    locks.clear();

    bool requested = false;
    if (p.Node)
    {
        PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
        WCHAR name[MAX_PATH] = L"";
        CONFIGRET cr = CM_Request_Device_EjectW(p.Node, &veto, name, ARRAYSIZE(name), 0);
        requested = cr == CR_SUCCESS && veto == PNP_VetoTypeUnknown;
        if (!requested && !mediaEjected)
            return ORO_E_VETOED;
    }
    if (!requested && !mediaEjected)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    /* read back (Dwight S4): the disk is gone, or it reports no medium */
    for (int attempt = 0; attempt < 20; attempt++)
    {
        Snapshot now;
        HRESULT ehr = EnumerateTarget(r.Disk, now);
        if (ehr == HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST))
            return S_OK;
        if (SUCCEEDED(ehr) && now.Disks[0].MediaPresent.Ok() && !now.Disks[0].MediaPresent.Value)
            return S_OK;
        Sleep(250);
    }
    return ORO_E_NOT_CONFIRMED;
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
            /* mount all: what Disk Utility unmounted, not volumes kept without a letter on purpose */
            if (!unmount && !snap.Volumes[p.Volume].Unmounted)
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
    if (PathKind(r.Kind))
        return ProposePath(r, out);
    if (r.Kind == ChangeKind::EjectDisk)
        return ProposeEject(r, out);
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
        std::vector<std::wstring> want = Recorded(guid), missed;
        bool any = false, hadLetter = false, gotLetter = false;
        DWORD err = ERROR_NO_MORE_ITEMS;

        /* an Unmount that took the volume offline (Win11, mountvol /p): back online before it gets
           paths, so a letter never points at an offline volume (Dwight step-7 S1) */
        std::wstring dev = guid;
        if (!dev.empty() && dev[dev.size() - 1] == L'\\')
            dev.erase(dev.size() - 1);
        Handle vol(CreateFileW(dev.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL));
        if (vol.Valid())
        {
            DWORD returned;
            DeviceIoControl(vol.Get(), IOCTL_VOLUME_ONLINE, NULL, 0, NULL, 0, &returned, NULL);
        }
        vol.Close();

        for (const std::wstring &m : want)
        {
            bool letter = IsLetter(m);
            Handle dir;
            if (letter)
            {
                hadLetter = true;
                if (!LetterFree((wchar_t)towupper(m[0])))
                    continue;   /* taken since: the next free letter below */
            }
            /* a recorded folder may have become a junction since the Unmount: the same check as
               Add, held across the mount (Dwight step-7 MUST K); a failing one is kept, not followed */
            else if (FAILED(OpenFolder(NormalPath(m), guid, dir)))
            {
                missed.push_back(m);
                continue;
            }
            if (SetVolumeMountPointW(m.c_str(), guid.c_str()))
            {
                any = true;
                gotLetter = gotLetter || letter;
            }
            else
            {
                err = GetLastError();
                if (!letter)
                    missed.push_back(m);
            }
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
        /* folders that did not come back stay recorded and are reported (Dwight step-7 S2) */
        if (missed.empty())
            Forget(guid);
        else
        {
            Record(guid, missed);
            if (SUCCEEDED(result))
                result = ORO_E_PARTIAL_RESTORE;
        }
    }
    return result;
}

HRESULT ExecuteMount(const ChangeRequest &r)
{
    if (PathKind(r.Kind))
        return ExecutePath(r);
    if (r.Kind == ChangeKind::EjectDisk)
        return ExecuteEject(r);
    Snapshot snap;
    std::vector<size_t> vols;
    HRESULT hr = CheckMount(r, snap, vols);
    if (FAILED(hr))
        return hr;
    return Unmounting(r.Kind) ? UnmountVolumes(snap, vols) : MountVolumes(snap, vols);
}

} /* namespace orostor */
