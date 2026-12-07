/*
 * Registry.pol (PReg) reader/writer. Clean-room from [MS-GPREG] section 2.2.1
 * only; no Microsoft, ReactOS or Wine source consulted. See NODERIV-gpedit.md.
 */

#include "pol.hpp"
#include <wchar.h>

/* Read a 32-bit little-endian value from Buffer[At..At+4). */
static DWORD PolReadDword(const BYTE *Buffer, SIZE_T At)
{
    return (DWORD)Buffer[At] | ((DWORD)Buffer[At + 1] << 8) |
           ((DWORD)Buffer[At + 2] << 16) | ((DWORD)Buffer[At + 3] << 24);
}

/* A UTF-16 literal character (bracket/semicolon) is two bytes little-endian. */
static WCHAR PolReadWch(const BYTE *Buffer, SIZE_T At)
{
    return (WCHAR)((WORD)Buffer[At] | ((WORD)Buffer[At + 1] << 8));
}

/* Advance over a NUL-terminated UTF-16 string starting at *At; on success set
 * *Str to it and *At past the terminator. FALSE when it runs off the end. */
static BOOL PolTakeString(const BYTE *Buffer, SIZE_T Length, SIZE_T *At, LPCWSTR *Str)
{
    SIZE_T p = *At;
    *Str = (LPCWSTR)(Buffer + p);
    while (p + 1 < Length)
    {
        if (PolReadWch(Buffer, p) == L'\0')
        {
            *At = p + 2;
            return TRUE;
        }
        p += 2;
    }
    return FALSE;
}

/* Expect a specific UTF-16 literal at *At and step over it. */
static BOOL PolTakeLiteral(const BYTE *Buffer, SIZE_T Length, SIZE_T *At, WCHAR Expect)
{
    if (*At + 2 > Length || PolReadWch(Buffer, *At) != Expect)
        return FALSE;
    *At += 2;
    return TRUE;
}

HRESULT PolParse(const BYTE *Buffer, SIZE_T Length, PFN_POL_ENTRY Visit, PVOID Context)
{
    if (!Buffer || !Visit)
        return E_INVALIDARG;
    if (Length < 8 || PolReadDword(Buffer, 0) != POL_SIGNATURE ||
        PolReadDword(Buffer, 4) != POL_VERSION)
        return E_INVALIDARG;

    SIZE_T at = 8;
    while (at < Length)
    {
        POL_ENTRY entry;
        if (!PolTakeLiteral(Buffer, Length, &at, L'[') ||
            !PolTakeString(Buffer, Length, &at, &entry.KeyPath) ||
            !PolTakeLiteral(Buffer, Length, &at, L';') ||
            !PolTakeString(Buffer, Length, &at, &entry.ValueName) ||
            !PolTakeLiteral(Buffer, Length, &at, L';'))
            return E_INVALIDARG;

        if (at + 4 > Length)
            return E_INVALIDARG;
        entry.Type = PolReadDword(Buffer, at);
        at += 4;
        if (!PolTakeLiteral(Buffer, Length, &at, L';') || at + 4 > Length)
            return E_INVALIDARG;
        entry.Size = PolReadDword(Buffer, at);
        at += 4;
        if (!PolTakeLiteral(Buffer, Length, &at, L';'))
            return E_INVALIDARG;

        if (entry.Size > 0xFFFF || at + entry.Size > Length)
            return E_INVALIDARG;
        entry.Data = entry.Size ? Buffer + at : NULL;
        at += entry.Size;

        if (!PolTakeLiteral(Buffer, Length, &at, L']'))
            return E_INVALIDARG;

        HRESULT hr = Visit(&entry, Context);
        if (FAILED(hr))
            return hr;
    }
    return S_OK;
}

/* Grow the writer so at least Extra more bytes fit; sets Status on failure. */
static BOOL PolWriterReserve(PPOL_WRITER Writer, SIZE_T Extra)
{
    if (FAILED(Writer->Status))
        return FALSE;
    if (Writer->Length + Extra <= Writer->Capacity)
        return TRUE;
    SIZE_T want = Writer->Capacity ? Writer->Capacity * 2 : 256;
    while (want < Writer->Length + Extra)
        want *= 2;
    BYTE *grown = (BYTE *)HeapReAlloc(GetProcessHeap(), 0, Writer->Buffer, want);
    if (!grown && Writer->Buffer == NULL)
        grown = (BYTE *)HeapAlloc(GetProcessHeap(), 0, want);
    if (!grown)
    {
        Writer->Status = E_OUTOFMEMORY;
        return FALSE;
    }
    Writer->Buffer = grown;
    Writer->Capacity = want;
    return TRUE;
}

static void PolWriterPutDword(PPOL_WRITER Writer, DWORD Value)
{
    Writer->Buffer[Writer->Length++] = (BYTE)(Value & 0xFF);
    Writer->Buffer[Writer->Length++] = (BYTE)((Value >> 8) & 0xFF);
    Writer->Buffer[Writer->Length++] = (BYTE)((Value >> 16) & 0xFF);
    Writer->Buffer[Writer->Length++] = (BYTE)((Value >> 24) & 0xFF);
}

static void PolWriterPutWch(PPOL_WRITER Writer, WCHAR Ch)
{
    Writer->Buffer[Writer->Length++] = (BYTE)((WORD)Ch & 0xFF);
    Writer->Buffer[Writer->Length++] = (BYTE)(((WORD)Ch >> 8) & 0xFF);
}

/* Append a NUL-terminated UTF-16 string including its terminator. */
static void PolWriterPutString(PPOL_WRITER Writer, LPCWSTR Str)
{
    for (SIZE_T i = 0;; ++i)
    {
        PolWriterPutWch(Writer, Str[i]);
        if (Str[i] == L'\0')
            break;
    }
}

HRESULT PolWriterInit(PPOL_WRITER Writer)
{
    if (!Writer)
        return E_INVALIDARG;
    Writer->Buffer = NULL;
    Writer->Length = 0;
    Writer->Capacity = 0;
    Writer->Status = S_OK;
    if (!PolWriterReserve(Writer, 8))
        return Writer->Status;
    PolWriterPutDword(Writer, POL_SIGNATURE);
    PolWriterPutDword(Writer, POL_VERSION);
    return S_OK;
}

HRESULT PolWriterAdd(PPOL_WRITER Writer, LPCWSTR KeyPath, LPCWSTR ValueName,
                     DWORD Type, DWORD Size, const BYTE *Data)
{
    if (!Writer || !KeyPath || !ValueName)
        return E_INVALIDARG;
    if (Size > 0xFFFF || (Size && !Data))
        return E_INVALIDARG;

    /* '[' key\0 ';' value\0 ';' type(4) ';' size(4) ';' data ']' */
    SIZE_T keyBytes = (wcslen(KeyPath) + 1) * sizeof(WCHAR);
    SIZE_T valBytes = (wcslen(ValueName) + 1) * sizeof(WCHAR);
    SIZE_T need = sizeof(WCHAR) /*[*/ + keyBytes + sizeof(WCHAR) /*;*/ + valBytes +
                  sizeof(WCHAR) /*;*/ + 4 + sizeof(WCHAR) /*;*/ + 4 + sizeof(WCHAR) /*;*/ +
                  Size + sizeof(WCHAR) /*]*/;
    if (!PolWriterReserve(Writer, need))
        return Writer->Status;

    PolWriterPutWch(Writer, L'[');
    PolWriterPutString(Writer, KeyPath);
    PolWriterPutWch(Writer, L';');
    PolWriterPutString(Writer, ValueName);
    PolWriterPutWch(Writer, L';');
    PolWriterPutDword(Writer, Type);
    PolWriterPutWch(Writer, L';');
    PolWriterPutDword(Writer, Size);
    PolWriterPutWch(Writer, L';');
    for (DWORD i = 0; i < Size; ++i)
        Writer->Buffer[Writer->Length++] = Data[i];
    PolWriterPutWch(Writer, L']');
    return S_OK;
}

void PolWriterFree(PPOL_WRITER Writer)
{
    if (Writer && Writer->Buffer)
        HeapFree(GetProcessHeap(), 0, Writer->Buffer);
    if (Writer)
    {
        Writer->Buffer = NULL;
        Writer->Length = 0;
        Writer->Capacity = 0;
    }
}
