/*
 * PROJECT:     Orosi FS utility tool
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     "fsutil reparsepoint": query and delete reparse points
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "fsutil.h"
#include <winioctl.h>

/* Output format follows Windows 11 "fsutil reparsepoint query" byte for byte:
 * the tag lines, the name block for mount points only, a blank line, the
 * data length and a 16-byte-per-line hex dump of the data after the header.
 *
 * Nothing inside the buffer is trusted: the lengths and offsets it carries
 * are checked against the bytes the file system actually returned, so a
 * malformed or crafted reparse point can never make us read past the buffer. */

/* The reparse buffer layout is a kernel-mode (ntifs) type; user mode carries its own copy
 * (every member is naturally aligned, so no packing is needed) */
typedef struct _RP_HEADER
{
    ULONG ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
} RP_HEADER;

typedef struct _RP_MOUNT_POINT
{
    RP_HEADER Header;
    USHORT SubstituteNameOffset;
    USHORT SubstituteNameLength;
    USHORT PrintNameOffset;
    USHORT PrintNameLength;
    WCHAR PathBuffer[1];
} RP_MOUNT_POINT;

#define RP_HEADER_SIZE          8   /* REPARSE_DATA_BUFFER_HEADER_SIZE */
#define RP_GUID_HEADER_SIZE     24  /* REPARSE_GUID_DATA_BUFFER_HEADER_SIZE: header + GUID */
#define RP_MOUNT_POINT_FIXED    8   /* the four USHORT name fields before PathBuffer */
#define RP_IS_MICROSOFT(Tag)    (((Tag) & 0x80000000) != 0)
#define RP_IS_SURROGATE(Tag)    (((Tag) & 0x20000000) != 0)
#ifndef MAXIMUM_REPARSE_DATA_BUFFER_SIZE
#define MAXIMUM_REPARSE_DATA_BUFFER_SIZE (16 * 1024)
#endif
#ifndef IO_REPARSE_TAG_MOUNT_POINT
#define IO_REPARSE_TAG_MOUNT_POINT 0xA0000003
#endif

static HandlerProc DeleteMain;
static HandlerProc QueryMain;
static HandlerItem HandlersList[] =
{
    { DeleteMain, _T("delete"), _T("Delete a reparse point") },
    { QueryMain, _T("query"), _T("Query a reparse point") },
};

static const struct { ULONG Tag; const TCHAR *Name; } TagNames[] =
{
    { 0xA0000003, _T("Mount Point") },
    { 0xC0000004, _T("HSM") },
    { 0x80000006, _T("HSM2") },
    { 0x80000005, _T("Drive Extender") },
    { 0x80000007, _T("SIS") },
    { 0x80000008, _T("WIM") },
    { 0x80000009, _T("CSV") },
    { 0x8000000A, _T("DFS") },
    { 0x8000000B, _T("Filter Manager") },
    { 0xA000000C, _T("Symbolic Link") },
    { 0xA0000010, _T("IIS Cache") },
    { 0x80000012, _T("DFSR") },
    { 0x80000013, _T("Dedup") },
    { 0x80000014, _T("NFS") },
    { 0x80000015, _T("File Placeholder") },
    { 0x80000017, _T("WOF") },
    { 0x80000018, _T("WCI") },
    { 0x90001018, _T("WCI1") },
    { 0x80000019, _T("Global Reparse") },
    { 0x9000001A, _T("Cloud") },
    { 0x8000001B, _T("AppExecLink") },
    { 0x9000001C, _T("ProjFS") },
    { 0xA000001D, _T("LX_SYMLINK") },
    { 0x8000001E, _T("Storage Sync") },
    { 0xA000001F, _T("WCI Tombstone") },
    { 0x80000020, _T("Unhandled") },
    { 0x80000021, _T("Onedrive") },
    { 0xA0000022, _T("ProjFS Tombstone") },
    { 0x80000023, _T("AF Unix") },
    { 0x80000024, _T("LX_FIFO") },
    { 0x80000025, _T("LX_CHR") },
    { 0x80000026, _T("LX_BLK") },
};

static int
Usage(const TCHAR *Syntax, const TCHAR *Example, int Result)
{
    _ftprintf(stdout, _T("Usage: fsutil reparsepoint %s\n   Eg: fsutil reparsepoint %s\n"), Syntax, Example);
    return Result;
}

static HANDLE
OpenReparsePoint(const TCHAR *Path, DWORD Access)
{
    HANDLE Handle = CreateFile(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        PrintErrorMessage(GetLastError());
    return Handle;
}

static const TCHAR *
TagName(ULONG Tag)
{
    for (size_t i = 0; i < sizeof(TagNames) / sizeof(TagNames[0]); i++)
        if (TagNames[i].Tag == Tag)
            return TagNames[i].Name;
    return NULL;
}

/* A name inside the path buffer: both values even and the name inside the data that was returned */
static BOOL
NameFits(USHORT Offset, USHORT Length, ULONG Available)
{
    return (Offset % sizeof(WCHAR)) == 0 && (Length % sizeof(WCHAR)) == 0 &&
           (ULONG)Offset + Length <= Available;
}

static void
PrintHexDump(const BYTE *Data, ULONG Length)
{
    for (ULONG Offset = 0; Offset < Length; Offset += 16)
    {
        ULONG Count = min(16, Length - Offset), i;

        _ftprintf(stdout, _T("%04lx:  "), Offset);
        for (i = 0; i < 16; i++)
        {
            if (i < Count)
                _ftprintf(stdout, _T("%02x "), Data[Offset + i]);
            else
                _ftprintf(stdout, _T("   "));
            if (i == 7)
                _ftprintf(stdout, _T(" "));
        }
        _ftprintf(stdout, _T(" "));
        for (i = 0; i < Count; i++)
        {
            BYTE Byte = Data[Offset + i];
            _ftprintf(stdout, _T("%c"), (Byte >= 0x20 && Byte < 0x7f) ? (TCHAR)Byte : _T('.'));
        }
        _ftprintf(stdout, _T("\n"));
    }
}

static int
QueryMain(int argc, const TCHAR *argv[])
{
    BYTE Buffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    RP_HEADER *Header = (RP_HEADER *)Buffer;
    const TCHAR *Name;
    DWORD Returned, HeaderSize, DataLength;
    HANDLE Handle;
    BOOL Ok;

    if (argc < 2)
        return Usage(_T("query <filename>"), _T("query C:\\Server"), 0);

    Handle = OpenReparsePoint(argv[1], FILE_READ_ATTRIBUTES);
    if (Handle == INVALID_HANDLE_VALUE)
        return 1;

    Ok = DeviceIoControl(Handle, FSCTL_GET_REPARSE_POINT, NULL, 0, Buffer, sizeof(Buffer), &Returned, NULL);
    if (!Ok)
    {
        PrintErrorMessage(GetLastError());
        CloseHandle(Handle);
        return 1;
    }
    CloseHandle(Handle);

    /* The header must be there; the data is whatever lies inside the returned bytes */
    HeaderSize = (Returned >= RP_HEADER_SIZE && RP_IS_MICROSOFT(Header->ReparseTag)) ? RP_HEADER_SIZE
                                                                                      : RP_GUID_HEADER_SIZE;
    if (Returned < HeaderSize)
    {
        PrintErrorMessage(ERROR_INVALID_DATA);
        return 1;
    }
    DataLength = min(Header->ReparseDataLength, Returned - HeaderSize);

    _ftprintf(stdout, _T("Reparse Tag Value : 0x%08lx\n"), Header->ReparseTag);
    if (RP_IS_MICROSOFT(Header->ReparseTag))
        _ftprintf(stdout, _T("Tag value: Microsoft\n"));
    if (RP_IS_SURROGATE(Header->ReparseTag))
        _ftprintf(stdout, _T("Tag value: Name Surrogate\n"));
    Name = TagName(Header->ReparseTag);
    if (Name)
        _ftprintf(stdout, _T("Tag value: %s\n"), Name);

    if (Header->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT && DataLength >= RP_MOUNT_POINT_FIXED)
    {
        RP_MOUNT_POINT *Mount = (RP_MOUNT_POINT *)Buffer;
        ULONG Available = DataLength - RP_MOUNT_POINT_FIXED;

        /* The name lines only when both names lie inside the returned data */
        if (NameFits(Mount->SubstituteNameOffset, Mount->SubstituteNameLength, Available) &&
            NameFits(Mount->PrintNameOffset, Mount->PrintNameLength, Available))
        {
            _ftprintf(stdout, _T("Substitute Name offset: %u\n"), Mount->SubstituteNameOffset);
            _ftprintf(stdout, _T("Substitute Name length: %u\n"), Mount->SubstituteNameLength);
            _ftprintf(stdout, _T("Print Name offset:      %u\n"), Mount->PrintNameOffset);
            _ftprintf(stdout, _T("Print Name Length:      %u\n"), Mount->PrintNameLength);
            _ftprintf(stdout, _T("Substitute Name:        %.*ls\n"), (int)(Mount->SubstituteNameLength / sizeof(WCHAR)),
                      Mount->PathBuffer + Mount->SubstituteNameOffset / sizeof(WCHAR));
            _ftprintf(stdout, _T("Print Name:             %.*ls\n"), (int)(Mount->PrintNameLength / sizeof(WCHAR)),
                      Mount->PathBuffer + Mount->PrintNameOffset / sizeof(WCHAR));
        }
    }

    _ftprintf(stdout, _T("\nReparse Data Length: 0x%-8x\nReparse Data:\n"), Header->ReparseDataLength);
    PrintHexDump(Buffer + HeaderSize, DataLength);
    return 0;
}

static int
DeleteMain(int argc, const TCHAR *argv[])
{
    BYTE Buffer[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    RP_HEADER *Header = (RP_HEADER *)Buffer;
    DWORD Returned, Size;
    HANDLE Handle;
    BOOL Ok;

    if (argc < 2)
        return Usage(_T("delete <filename>"), _T("delete C:\\Server"), 0);

    /* The tag (and the GUID of a third-party tag) must be the one on the file:
     * read access for the query, write attributes for the delete */
    Handle = OpenReparsePoint(argv[1], FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES);
    if (Handle == INVALID_HANDLE_VALUE)
        return 1;

    Ok = DeviceIoControl(Handle, FSCTL_GET_REPARSE_POINT, NULL, 0, Buffer, sizeof(Buffer), &Returned, NULL);
    if (Ok)
    {
        Size = (Returned >= RP_HEADER_SIZE && RP_IS_MICROSOFT(Header->ReparseTag)) ? RP_HEADER_SIZE
                                                                                   : RP_GUID_HEADER_SIZE;
        if (Returned < Size)
        {
            Ok = FALSE;
            SetLastError(ERROR_INVALID_DATA);
        }
        else
        {
            Header->ReparseDataLength = 0;
            Header->Reserved = 0;
            Ok = DeviceIoControl(Handle, FSCTL_DELETE_REPARSE_POINT, Buffer, Size, NULL, 0, &Returned, NULL);
        }
    }
    if (!Ok)
    {
        PrintErrorMessage(GetLastError());
        CloseHandle(Handle);
        return 1;
    }
    CloseHandle(Handle);
    return 0;
}

static void
PrintUsage(const TCHAR *Command)
{
    PrintDefaultUsage(_T(" REPARSEPOINT "), Command, (HandlerItem *)&HandlersList,
                      (sizeof(HandlersList) / sizeof(HandlersList[0])));
}

int
ReparsePointMain(int argc, const TCHAR *argv[])
{
    return FindHandler(argc, argv, (HandlerItem *)&HandlersList,
                       (sizeof(HandlersList) / sizeof(HandlersList[0])),
                       PrintUsage);
}
