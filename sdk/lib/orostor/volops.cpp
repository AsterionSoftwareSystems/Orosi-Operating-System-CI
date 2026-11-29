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
    /* FAT and exFAT labels hold 11 characters, NTFS 32 */
    if (label.size() > 11 && (_wcsnicmp(v->FileSystem.c_str(), L"FAT", 3) == 0 || _wcsicmp(v->FileSystem.c_str(), L"exFAT") == 0))
        return HRESULT_FROM_WIN32(ERROR_LABEL_TOO_LONG);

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

/* Everything is validated before the old letter goes (Dwight S1). If the new letter then
   fails, the old one is put back; after ORO_E_NOT_CONFIRMED nothing is undone (S2): the
   caller re-reads and shows what is mounted. */
HRESULT ChangeLetter(const VolumeTarget &t, wchar_t oldLetter, wchar_t newLetter)
{
    oldLetter = (wchar_t)towupper(oldLetter);
    newLetter = (wchar_t)towupper(newLetter);
    if (oldLetter < L'A' || oldLetter > L'Z' || newLetter < L'A' || newLetter > L'Z' || oldLetter == newLetter)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);

    Snapshot snap;
    const Volume *v;
    HRESULT hr = Locate(t, snap, v);
    if (FAILED(hr))
        return hr;
    if (v->Roles & ProtectedRoles)
        return ORO_E_PROTECTED;
    if (!HasLetter(*v, oldLetter))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);
    WCHAR dos[3] = { newLetter, L':', 0 }, target[MAX_PATH];
    if ((GetLogicalDrives() & (1u << (newLetter - L'A'))) || QueryDosDeviceW(dos, target, ARRAYSIZE(target)))
        return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);

    std::wstring oldRoot = Root(oldLetter), newRoot = Root(newLetter);
    if (!DeleteVolumeMountPointW(oldRoot.c_str()))
        return HRESULT_FROM_WIN32(GetLastError());
    if (!SetVolumeMountPointW(newRoot.c_str(), v->GuidPath.c_str()))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        return SetVolumeMountPointW(oldRoot.c_str(), v->GuidPath.c_str()) ? hr : ORO_E_LETTER_LOST;
    }

    WCHAR now[64];
    if (!GetVolumeNameForVolumeMountPointW(newRoot.c_str(), now, ARRAYSIZE(now)) || _wcsicmp(now, v->GuidPath.c_str()) != 0)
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
