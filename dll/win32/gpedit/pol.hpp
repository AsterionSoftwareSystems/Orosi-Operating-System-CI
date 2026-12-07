/*
 * Registry.pol (PReg) reader/writer for the local Group Policy Object.
 * Clean-room from [MS-GPREG] section 2.2.1 (Registry Policy File Format); no
 * Microsoft, ReactOS or Wine code consulted. See NODERIV-gpedit.md.
 *
 * Format: DWORD signature 'PReg' (0x67655250, little-endian), DWORD version 1,
 * then a sequence of instructions, each literally
 *     '[' KeyPath '\0' ';' Value '\0' ';' DWORD Type ';' DWORD Size ';' Data ']'
 * with the brackets/semicolons and the strings as UTF-16LE, Type and Size as
 * 32-bit little-endian, and Data exactly Size bytes. Instruction order matters.
 */
#pragma once

#include <windef.h>
#include <winbase.h>

#define POL_SIGNATURE 0x67655250u /* 'PReg' little-endian */
#define POL_VERSION   1u

/* One registry-policy instruction decoded from (or to be encoded into) a .pol
 * buffer. Pointers borrow the caller's buffer/strings; nothing is owned here. */
typedef struct _POL_ENTRY
{
    LPCWSTR     KeyPath;  /* subkey path under HKLM/HKCU, NUL-terminated */
    LPCWSTR     ValueName; /* value name, NUL-terminated (may be a **directive) */
    DWORD       Type;     /* REG_SZ, REG_DWORD, ... (a **directive carries its own) */
    DWORD       Size;     /* bytes of Data */
    const BYTE *Data;     /* Size bytes, or NULL when Size == 0 */
} POL_ENTRY, *PPOL_ENTRY;

/* Visitor for PolParse: return S_OK to continue, any failure to stop. */
typedef HRESULT (CALLBACK *PFN_POL_ENTRY)(const POL_ENTRY *Entry, PVOID Context);

/* Parse a .pol image. Verifies the signature and version, then walks the
 * instructions, calling Visit for each. E_INVALIDARG on a bad signature/version
 * or a malformed instruction; a short/empty body after the header is S_OK with
 * no entries. Nothing is allocated; entries borrow Buffer for the call only. */
HRESULT PolParse(const BYTE *Buffer, SIZE_T Length, PFN_POL_ENTRY Visit, PVOID Context);

/* Append-only writer over a caller-grown heap buffer. Init writes the 8-byte
 * header; Add appends one instruction; the buffer and its length are read back
 * from the writer. The writer owns its buffer until PolWriterDetach/Free. */
typedef struct _POL_WRITER
{
    BYTE  *Buffer;
    SIZE_T Length;   /* bytes used */
    SIZE_T Capacity; /* bytes allocated */
    HRESULT Status;  /* sticky: first failure (e.g. E_OUTOFMEMORY) */
} POL_WRITER, *PPOL_WRITER;

/* Begin a new .pol image (writes signature + version). */
HRESULT PolWriterInit(PPOL_WRITER Writer);

/* Append one instruction. KeyPath and ValueName are NUL-terminated UTF-16; the
 * written strings include their terminators, per [MS-GPREG]. Size <= 0xFFFF. */
HRESULT PolWriterAdd(PPOL_WRITER Writer, LPCWSTR KeyPath, LPCWSTR ValueName,
                     DWORD Type, DWORD Size, const BYTE *Data);

/* Release the writer's buffer. */
void PolWriterFree(PPOL_WRITER Writer);
