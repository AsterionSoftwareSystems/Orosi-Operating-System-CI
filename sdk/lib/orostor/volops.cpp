/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Non-destructive volume changes: label and drive letters, with read-back
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <wchar.h>

namespace orostor
{

/* Re-identify just the target disk and its volumes (Dwight S4), then find the volume the
   client saw: same disk identity, same partition offset, same volume GUID path */
static HRESULT Locate(const VolumeTarget &t, Snapshot &snap, const Volume *&vol)
{
    vol = nullptr;
    HRESULT hr = EnumerateTarget(t.Disk, snap);
    if (FAILED(hr))
        return hr;
    for (const Partition &p : snap.Disks[0].Parts)
    {
        if (p.Kind == PartKind::Free || p.Offset != t.Offset || p.Volume < 0)
            continue;
        const Volume &v = snap.Volumes[p.Volume];
        if (_wcsicmp(v.GuidPath.c_str(), t.GuidPath.c_str()) == 0)
        {
            vol = &v;
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST);
}

static bool HasLetter(const Volume &v, wchar_t letter)
{
    for (const std::wstring &m : v.MountPoints)
        if (m.size() == 3 && m[1] == L':' && towupper(m[0]) == letter)
            return true;
    return false;
}

static bool AnyLetter(const Volume &v)
{
    for (const std::wstring &m : v.MountPoints)
        if (m.size() == 3 && m[1] == L':')
            return true;
    return false;
}

static std::wstring Root(wchar_t letter)
{
    std::wstring r;
    r += letter;
    r += L":\\";
    return r;
}

HRESULT SetLabel(const VolumeTarget &t, const std::wstring &label)
{
    if (label.size() > 32)
        return HRESULT_FROM_WIN32(ERROR_LABEL_TOO_LONG);
    for (wchar_t c : label)
        if (c < 0x20)
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);

    Snapshot snap;
    const Volume *v;
    HRESULT hr = Locate(t, snap, v);
    if (FAILED(hr))
        return hr;
    if (!v->Mounted.Ok() || !v->Mounted.Value)
        return HRESULT_FROM_WIN32(ERROR_UNRECOGNIZED_VOLUME);
    if (v->FsFlags & FILE_READ_ONLY_VOLUME)
        return HRESULT_FROM_WIN32(ERROR_WRITE_PROTECT);

    if (!SetVolumeLabelW(v->GuidPath.c_str(), label.empty() ? NULL : label.c_str()))
        return HRESULT_FROM_WIN32(GetLastError());

    /* read back; FAT stores labels upper-case, so compare without case */
    WCHAR now[MAX_PATH + 1] = L"";
    if (!GetVolumeInformationW(v->GuidPath.c_str(), now, ARRAYSIZE(now), NULL, NULL, NULL, NULL, 0) ||
        _wcsicmp(now, label.c_str()) != 0)
        return ORO_E_NOT_CONFIRMED;
    return S_OK;
}

HRESULT AssignLetter(const VolumeTarget &t, wchar_t letter)
{
    letter = (wchar_t)towupper(letter);
    if (letter < L'A' || letter > L'Z')
        return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);

    Snapshot snap;
    const Volume *v;
    HRESULT hr = Locate(t, snap, v);
    if (FAILED(hr))
        return hr;
    if (v->Roles & ProtectedRoles)
        return ORO_E_PROTECTED;
    if (AnyLetter(*v))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);

    WCHAR dos[3] = { letter, L':', 0 }, target[MAX_PATH];
    if ((GetLogicalDrives() & (1u << (letter - L'A'))) || QueryDosDeviceW(dos, target, ARRAYSIZE(target)))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);

    std::wstring root = Root(letter);
    if (!SetVolumeMountPointW(root.c_str(), v->GuidPath.c_str()))
        return HRESULT_FROM_WIN32(GetLastError());

    WCHAR now[64];
    if (!GetVolumeNameForVolumeMountPointW(root.c_str(), now, ARRAYSIZE(now)) || _wcsicmp(now, v->GuidPath.c_str()) != 0)
        return ORO_E_NOT_CONFIRMED;
    return S_OK;
}

HRESULT RemoveLetter(const VolumeTarget &t, wchar_t letter)
{
    letter = (wchar_t)towupper(letter);
    if (letter < L'A' || letter > L'Z')
        return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);

    Snapshot snap;
    const Volume *v;
    HRESULT hr = Locate(t, snap, v);
    if (FAILED(hr))
        return hr;
    if (v->Roles & ProtectedRoles)
        return ORO_E_PROTECTED;
    if (!HasLetter(*v, letter))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);

    std::wstring root = Root(letter);
    if (!DeleteVolumeMountPointW(root.c_str()))
        return HRESULT_FROM_WIN32(GetLastError());

    WCHAR now[64];
    if (GetVolumeNameForVolumeMountPointW(root.c_str(), now, ARRAYSIZE(now)) && _wcsicmp(now, v->GuidPath.c_str()) == 0)
        return ORO_E_NOT_CONFIRMED;
    return S_OK;
}

} /* namespace orostor */
