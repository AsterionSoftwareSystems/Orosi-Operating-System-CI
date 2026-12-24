/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     First Aid verify: read-only file system check through fmifs Chkdsk
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <wchar.h>
#include <winnls.h>
#include <subauth.h>     /* UNICODE_STRING for the fmifs prototypes */
#include <fmifs/fmifs.h>

namespace orostor
{

static VerifyResult *s_verify;     /* under FmifsLock */

static void AddLines(VerifyResult &r, const char *text)
{
    /* the ulibs print OEM text, possibly several lines at once */
    int n = MultiByteToWideChar(CP_OEMCP, 0, text, -1, NULL, 0);
    if (n <= 0)
        return;
    std::vector<WCHAR> w(n);
    MultiByteToWideChar(CP_OEMCP, 0, text, -1, w.data(), n);
    std::wstring line;
    for (const WCHAR *p = w.data(); *p; p++)
    {
        if (*p == L'\r')
            continue;
        if (*p == L'\n')
        {
            if (!line.empty())
                r.Lines.push_back(line);
            line.clear();
            continue;
        }
        line += *p;
    }
    if (!line.empty())
        r.Lines.push_back(line);
}

static BOOLEAN NTAPI VerifyCallback(CALLBACKCOMMAND command, ULONG sub, PVOID info)
{
    VerifyResult *r = s_verify;
    if (!r)
        return TRUE;
    switch (command)
    {
        case OUTPUT:
        {
            PTEXTOUTPUT out = (PTEXTOUTPUT)info;
            if (out && out->Output)
                AddLines(*r, out->Output);
            break;
        }
        case DONE:
            r->Completed = true;
            /* TRUE only says that the check ran; the status says whether problems were found */
            r->Clean = *(PBOOLEAN)info != FALSE && sub != 0xC0000032 /* STATUS_DISK_CORRUPT_ERROR */;
            r->Status = sub;
            break;
        default:
            break;
    }
    return TRUE;    /* never cancel half-way: a read-only check has nothing to undo */
}

HRESULT VerifyVolume(const VolumeTarget &t, VerifyResult &out)
{
    out = VerifyResult();

    Snapshot snap;
    HRESULT hr = EnumerateTarget(t.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Volume *v = nullptr;
    for (const Partition &p : snap.Disks[0].Parts)
        if (p.Volume >= 0 && p.Offset == t.Offset && _wcsicmp(snap.Volumes[p.Volume].GuidPath.c_str(), t.GuidPath.c_str()) == 0)
            v = &snap.Volumes[p.Volume];
    if (!v)
        return HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST);
    if (!v->Mounted.Ok() || !v->Mounted.Value)
        return HRESULT_FROM_WIN32(ERROR_UNRECOGNIZED_VOLUME);
    out.FileSystem = v->FileSystem;
    out.SystemVolume = (v->Roles & (RoleBoot | RoleSystem)) != 0;
    if (_wcsicmp(v->FileSystem.c_str(), L"NTFS") != 0 && _wcsicmp(v->FileSystem.c_str(), L"FAT32") != 0 &&
        _wcsicmp(v->FileSystem.c_str(), L"FAT") != 0)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

    /* the dirty bit, as the volume reports it before the check */
    std::wstring dev = v->GuidPath;
    if (!dev.empty() && dev[dev.size() - 1] == L'\\')
        dev.erase(dev.size() - 1);
    Handle h(OpenDevice(dev, 0));
    ULONG dirty = 0;
    DWORD returned;
    if (h.Valid() && DeviceIoControl(h.Get(), FSCTL_IS_VOLUME_DIRTY, NULL, 0, &dirty, sizeof(dirty), &returned, NULL))
        out.Dirty.Set((dirty & VOLUME_IS_DIRTY) != 0);
    else
        out.Dirty.Fail(h.Valid() ? GetLastError() : ERROR_ACCESS_DENIED, L"FSCTL_IS_VOLUME_DIRTY");
    h.Close();

    /* the checker reads the volume device: without read access (a standard user) there is no
       verdict to give, only "requires administrator" (a standard user gets 0xC0000032) */
    {
        Handle rd(CreateFileW(dev.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL));
        if (!rd.Valid() && (GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_PRIVILEGE_NOT_HELD))
            return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }

    /* in use? a lock only succeeds when nobody has the volume open, and is released at once */
    Handle rw(CreateFileW(dev.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, 0, NULL));
    out.InUse = true;
    if (rw.Valid() && DeviceIoControl(rw.Get(), FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL))
    {
        DeviceIoControl(rw.Get(), FSCTL_UNLOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL);
        out.InUse = false;
    }
    rw.Close();

    wchar_t letter;
    bool temp;
    hr = AcquireRoot(v->GuidPath, letter, temp);
    if (FAILED(hr))
        return hr;
    out.TempLetter = temp;
    WCHAR root[4] = { letter, L':', L'\\', 0 };
    std::wstring fs = v->FileSystem;

    FmifsLock(true);
    s_verify = &out;
    Chkdsk(root, (PWCHAR)fs.c_str(), FALSE /* CorrectErrors */, TRUE /* Verbose */, FALSE, FALSE, NULL, NULL,
           VerifyCallback);
    s_verify = NULL;
    FmifsLock(false);
    ReleaseRoot(letter, temp);

    /* STATUS_ACCESS_DENIED / STATUS_PRIVILEGE_NOT_HELD from the checker: no verdict either */
    if (out.Status == 0xC0000022 || out.Status == 0xC0000061)
    {
        out.Completed = false;
        out.Clean = false;
        return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    }
    return out.Completed ? S_OK : HRESULT_FROM_WIN32(ERROR_GEN_FAILURE);
}

} /* namespace orostor */
