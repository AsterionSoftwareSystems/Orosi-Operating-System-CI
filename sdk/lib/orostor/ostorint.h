/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal helpers shared by the enumeration and health modules
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include "orostor.h"

namespace orostor
{

/* Local copies so the library needs no initguid unit of its own */
static const GUID IfDisk   = { 0x53f56307, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID IfCdrom  = { 0x53f56308, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID IfVolume = { 0x53f5630d, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };

class Handle
{
public:
    Handle() = default;
    explicit Handle(HANDLE h) : H(h) {}
    ~Handle() { Close(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    void Close() { if (Valid()) CloseHandle(H); H = INVALID_HANDLE_VALUE; }
    void Reset(HANDLE h) { Close(); H = h; }
    bool Valid() const { return H != INVALID_HANDLE_VALUE && H != NULL; }
    HANDLE Get() const { return H; }
private:
    HANDLE H = INVALID_HANDLE_VALUE;
};

/* Zero access is what Win11 grants an unelevated caller on a disk; FILE_ANY_ACCESS IOCTLs work on it */
inline HANDLE OpenDevice(const std::wstring &path, DWORD access)
{
    return CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* Returns ERROR_SUCCESS and the returned bytes in out; grows on short buffers */
DWORD Ioctl(HANDLE h, DWORD code, const void *in, DWORD inLen, std::vector<BYTE> &out, DWORD initial);

/* IOCTL_STORAGE_QUERY_PROPERTY standard query for one property id */
DWORD QueryProperty(HANDLE h, STORAGE_PROPERTY_ID id, std::vector<BYTE> &out);

/* fmifs callbacks carry no context: one fmifs operation at a time in this process */
void FmifsLock(bool enter);
/* fmifs works on drive roots: the volume's letter, or a temporary one that ReleaseRoot removes */
HRESULT AcquireRoot(const std::wstring &guidPath, wchar_t &letter, bool &temp);
void ReleaseRoot(wchar_t letter, bool temp);
/* where temporary letters are recorded until released (administrators only: HKLM) */
static const wchar_t TempLetterKey[] = L"SOFTWARE\\Leeway\\DiskUtility\\TemporaryLetters";

/* A property query answers INVALID_PARAMETER for a property id or protocol data type the
   stack does not know: that, and only that, means "not supported" */
inline DWORD PropertyError(DWORD err)
{
    return err == ERROR_INVALID_PARAMETER ? ERROR_NOT_SUPPORTED : (err ? err : ERROR_NOT_SUPPORTED);
}

} /* namespace orostor */
