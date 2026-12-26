/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for FSCTL_QUERY_FILE_LAYOUT
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winioctl.h>

#ifndef FSCTL_QUERY_FILE_LAYOUT
#define FSCTL_QUERY_FILE_LAYOUT CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 157, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

/* Layouts as documented for winioctl.h; local names so the test builds against any SDK */
typedef struct { ULONG FilterEntryCount, Flags, FilterType, Reserved; ULONGLONG Range[2]; } T_LAYOUT_INPUT;
typedef struct { ULONG FileEntryCount, FirstFileOffset, Flags, Reserved; } T_LAYOUT_OUTPUT;
typedef struct { ULONG Version, NextFileOffset, Flags, FileAttributes; ULONGLONG FileReferenceNumber; ULONG FirstNameOffset, FirstStreamOffset, ExtraInfoOffset, ExtraInfoLength; } T_FILE_ENTRY;
typedef struct { ULONG NextNameOffset, Flags; ULONGLONG ParentFileReferenceNumber; ULONG FileNameLength, Reserved; WCHAR FileName[1]; } T_NAME_ENTRY;
typedef struct { ULONG Version, NextStreamOffset, Flags, ExtentInformationOffset; LONGLONG AllocationSize, EndOfFile; ULONG StreamInformationOffset, AttributeTypeCode, AttributeFlags, StreamIdentifierLength; WCHAR StreamIdentifier[1]; } T_STREAM_ENTRY;
/* Flags, then RETRIEVAL_POINTERS_BUFFER aligned to 8 */
typedef struct { ULONG Flags, Pad; ULONG ExtentCount, Pad2; LONGLONG StartingVcn; struct { LONGLONG NextVcn, Lcn; } Extents[1]; } T_EXTENT_ENTRY;

#define L_RESTART   0x01
#define L_NAMES     0x02
#define L_STREAMS   0x04
#define L_EXTENTS   0x08
#define L_EXTRA     0x10
#define L_NOCLUST   0x20

static NTSTATUS Layout(HANDLE h, T_LAYOUT_INPUT *In, ULONG InLength, PVOID Out, ULONG OutLength, size_t *Returned)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    Iosb.Information = 0xDEADBEEF;
    Status = NtFsControlFile(h, NULL, NULL, NULL, &Iosb, FSCTL_QUERY_FILE_LAYOUT, In, InLength, Out, OutLength);
    *Returned = Iosb.Information;
    return Status;
}

static HANDLE OpenPath(PCWSTR Path, DWORD Access)
{
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

static void DumpFile(T_FILE_ENTRY *File, PUCHAR End)
{
    T_NAME_ENTRY *Name;
    T_STREAM_ENTRY *Stream;
    trace("file ref %I64x ver %lu flags %lx attr %lx name@%lu stream@%lu extra@%lu/%lu next %lu\n",
          File->FileReferenceNumber, File->Version, File->Flags, File->FileAttributes,
          File->FirstNameOffset, File->FirstStreamOffset, File->ExtraInfoOffset, File->ExtraInfoLength, File->NextFileOffset);
    for (Name = File->FirstNameOffset ? (T_NAME_ENTRY *)((PUCHAR)File + File->FirstNameOffset) : NULL;
         Name && (PUCHAR)Name < End;
         Name = Name->NextNameOffset ? (T_NAME_ENTRY *)((PUCHAR)Name + Name->NextNameOffset) : NULL)
    {
        trace("  name flags %lx parent %I64x len %lu res %lx next %lu '%.*ls'\n", Name->Flags, Name->ParentFileReferenceNumber,
              Name->FileNameLength, Name->Reserved, Name->NextNameOffset, (int)(Name->FileNameLength / 2), Name->FileName);
    }
    for (Stream = File->FirstStreamOffset ? (T_STREAM_ENTRY *)((PUCHAR)File + File->FirstStreamOffset) : NULL;
         Stream && (PUCHAR)Stream < End;
         Stream = Stream->NextStreamOffset ? (T_STREAM_ENTRY *)((PUCHAR)Stream + Stream->NextStreamOffset) : NULL)
    {
        trace("  stream ver %lu flags %lx ext@%lu alloc %I64d eof %I64d info@%lu type %lx aflags %lx idlen %lu next %lu '%.*ls'\n",
              Stream->Version, Stream->Flags, Stream->ExtentInformationOffset, Stream->AllocationSize, Stream->EndOfFile,
              Stream->StreamInformationOffset, Stream->AttributeTypeCode, Stream->AttributeFlags, Stream->StreamIdentifierLength,
              Stream->NextStreamOffset, (int)(Stream->StreamIdentifierLength / 2), Stream->StreamIdentifier);
        if (Stream->StreamInformationOffset)
        {
            PUCHAR Info = (PUCHAR)Stream + Stream->StreamInformationOffset;
            ULONG i;
            char Hex[3 * 32 + 1];

            for (i = 0; i < 32 && Info + i < End; i++)
                sprintf(Hex + 3 * i, "%02x ", Info[i]);
            Hex[3 * i] = 0;
            trace("    info %s\n", Hex);
        }
        if (Stream->ExtentInformationOffset)
        {
            T_EXTENT_ENTRY *Extent = (T_EXTENT_ENTRY *)((PUCHAR)Stream + Stream->ExtentInformationOffset);
            trace("    extents flags %lx count %lu startvcn %I64d first next %I64d lcn %I64d\n", Extent->Flags, Extent->ExtentCount,
                  Extent->StartingVcn, Extent->ExtentCount ? Extent->Extents[0].NextVcn : -1, Extent->ExtentCount ? Extent->Extents[0].Lcn : -1);
        }
    }
}

START_TEST(FileLayout)
{
    static UCHAR Buffer[65536];
    T_LAYOUT_INPUT In;
    T_LAYOUT_OUTPUT *Out = (T_LAYOUT_OUTPUT *)Buffer;
    WCHAR Root[MAX_PATH], Dir[MAX_PATH];
    size_t Returned;
    NTSTATUS Status;
    HANDLE hRoot, hDir, hVolume;
    ULONG Calls, Files, Dumped = 0;
    T_FILE_ENTRY *File;

    GetWindowsDirectoryW(Root, MAX_PATH);
    Root[3] = 0;
    StringCchCopyW(Dir, MAX_PATH, Root);
    StringCchCatW(Dir, MAX_PATH, L"Windows");
    trace("sizes input %u output %u file %u name %u stream %u\n", (unsigned)sizeof(T_LAYOUT_INPUT) - 16,
          (unsigned)sizeof(T_LAYOUT_OUTPUT), (unsigned)sizeof(T_FILE_ENTRY), (unsigned)FIELD_OFFSET(T_NAME_ENTRY, FileName),
          (unsigned)FIELD_OFFSET(T_STREAM_ENTRY, StreamIdentifier));

    /* Windows 11 answers the layout on a volume handle only; hRoot is that handle */
    {
        WCHAR Volume[] = L"\\\\.\\C:";
        Volume[4] = Root[0];
        hRoot = CreateFileW(Volume, FILE_READ_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    }
    if (hRoot == INVALID_HANDLE_VALUE)
    {
        skip("volume open failed: %lu (needs an administrator)\n", GetLastError());
        return;
    }

    /* Short input and output buffers */
    RtlZeroMemory(&In, sizeof(In));
    In.Flags = L_RESTART | L_NAMES;
    Status = Layout(hRoot, &In, 8, Buffer, sizeof(Buffer), &Returned);
    trace("input 8 bytes: 0x%lx info %Iu\n", Status, Returned);
    Status = Layout(hRoot, &In, 16, Buffer, sizeof(T_LAYOUT_OUTPUT), &Returned);
    trace("output 16 bytes: 0x%lx info %Iu\n", Status, Returned);
    Status = Layout(hRoot, &In, 16, Buffer, 100, &Returned);
    trace("output 100 bytes: 0x%lx info %Iu count %lu\n", Status, Returned, NT_SUCCESS(Status) ? Out->FileEntryCount : 0);
    Status = Layout(hRoot, &In, 16, NULL, 0, &Returned);
    trace("no output: 0x%lx info %Iu\n", Status, Returned);

    /* Directory handles, the root directory too, are refused */
    hDir = OpenPath(Dir, FILE_READ_DATA | FILE_READ_ATTRIBUTES);
    if (hDir != INVALID_HANDLE_VALUE)
    {
        Status = Layout(hDir, &In, 16, Buffer, sizeof(Buffer), &Returned);
        trace("Windows directory: 0x%lx info %Iu\n", Status, Returned);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        CloseHandle(hDir);
    }
    hVolume = OpenPath(Root, FILE_READ_DATA | FILE_READ_ATTRIBUTES);
    if (hVolume != INVALID_HANDLE_VALUE)
    {
        Status = Layout(hVolume, &In, 16, Buffer, sizeof(Buffer), &Returned);
        trace("root directory: 0x%lx info %Iu\n", Status, Returned);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        CloseHandle(hVolume);
    }
    Status = Layout(hRoot, &In, 16, Buffer, sizeof(Buffer), &Returned);
    trace("volume handle: 0x%lx info %Iu count %lu\n", Status, Returned, NT_SUCCESS(Status) ? Out->FileEntryCount : 0);
    ok_hex(Status, STATUS_SUCCESS);

    /* Bad flags and filter type */
    In.Flags = L_RESTART | 0x80000000;
    Status = Layout(hRoot, &In, 16, Buffer, sizeof(Buffer), &Returned);
    trace("unknown flag: 0x%lx\n", Status);
    In.Flags = L_RESTART | L_NAMES;
    In.FilterType = 7;
    Status = Layout(hRoot, &In, 16, Buffer, sizeof(Buffer), &Returned);
    trace("filter type 7: 0x%lx\n", Status);
    In.FilterType = 0;
    In.Flags = 0;
    Status = Layout(hRoot, &In, 16, Buffer, sizeof(Buffer), &Returned);
    trace("no flags at all: 0x%lx info %Iu count %lu\n", Status, Returned, NT_SUCCESS(Status) ? Out->FileEntryCount : 0);

    /* File id filter: records 0 to 5 */
    In.Flags = L_RESTART | L_NAMES | L_STREAMS | L_EXTENTS | L_EXTRA | L_NOCLUST;
    In.FilterType = 2;
    In.FilterEntryCount = 1;
    In.Range[0] = 0;
    In.Range[1] = 5;
    Status = Layout(hRoot, &In, sizeof(In), Buffer, sizeof(Buffer), &Returned);
    trace("fileid 0-5: 0x%lx info %Iu count %lu first %lu flags %lx\n", Status, Returned,
          NT_SUCCESS(Status) ? Out->FileEntryCount : 0, NT_SUCCESS(Status) ? Out->FirstFileOffset : 0, NT_SUCCESS(Status) ? Out->Flags : 0);
    if (NT_SUCCESS(Status))
        for (File = (T_FILE_ENTRY *)(Buffer + Out->FirstFileOffset); File; File = File->NextFileOffset ? (T_FILE_ENTRY *)((PUCHAR)File + File->NextFileOffset) : NULL)
            DumpFile(File, Buffer + Returned);
    In.Flags &= ~L_RESTART;
    Status = Layout(hRoot, &In, sizeof(In), Buffer, sizeof(Buffer), &Returned);
    trace("fileid 0-5 again: 0x%lx info %Iu\n", Status, Returned);

    /* Parsed stream information and full paths, as fsutil file layout asks: records 5 and up to 40 */
    In.Flags = L_RESTART | L_NAMES | L_STREAMS | L_EXTENTS | L_EXTRA | L_NOCLUST | 0x40 | 0x80;
    In.Range[0] = 5;
    In.Range[1] = 40;
    Status = Layout(hRoot, &In, sizeof(In), Buffer, sizeof(Buffer), &Returned);
    trace("with stream information: 0x%lx info %Iu count %lu\n", Status, Returned, NT_SUCCESS(Status) ? Out->FileEntryCount : 0);
    if (NT_SUCCESS(Status))
        for (File = (T_FILE_ENTRY *)(Buffer + Out->FirstFileOffset); File; File = File->NextFileOffset ? (T_FILE_ENTRY *)((PUCHAR)File + File->NextFileOffset) : NULL)
            DumpFile(File, Buffer + Returned);

    /* Full path of one known file, asked by its file id */
    {
        WCHAR Temp[MAX_PATH], Path[MAX_PATH];
        BY_HANDLE_FILE_INFORMATION Info;
        HANDLE hFile;

        GetTempPathW(MAX_PATH, Temp);
        StringCchPrintfW(Path, MAX_PATH, L"%lsflayout_%lu.txt", Temp, GetCurrentProcessId());
        hFile = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, NULL);
        /* The temp path may hold 8.3 components; the layout reports long names */
        if (hFile != INVALID_HANDLE_VALUE)
            GetLongPathNameW(Path, Path, MAX_PATH);
        if (hFile != INVALID_HANDLE_VALUE && GetFileInformationByHandle(hFile, &Info) &&
            towupper(Path[0]) == towupper(Root[0]))
        {
            T_NAME_ENTRY *Name;

            In.Flags = L_RESTART | L_NAMES | 0x40;
            In.FilterType = 2;
            In.FilterEntryCount = 1;
            In.Range[0] = In.Range[1] = ((ULONGLONG)Info.nFileIndexHigh << 32) | Info.nFileIndexLow;
            Status = Layout(hRoot, &In, sizeof(In), Buffer, sizeof(Buffer), &Returned);
            ok_hex(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok_long(Out->FileEntryCount, 1);
                File = (T_FILE_ENTRY *)(Buffer + Out->FirstFileOffset);
                ok(File->FirstNameOffset != 0, "no name\n");
                if (File->FirstNameOffset)
                {
                    /* Skip a separate short name; the long name carries the path to compare */
                    Name = (T_NAME_ENTRY *)((PUCHAR)File + File->FirstNameOffset);
                    while (Name->Flags == 2 && Name->NextNameOffset)
                        Name = (T_NAME_ENTRY *)((PUCHAR)Name + Name->NextNameOffset);
                    trace("full path flags %lx '%.*ls'\n", Name->Flags, (int)(Name->FileNameLength / 2), Name->FileName);
                    ok(Name->FileNameLength == (wcslen(Path) - 2) * sizeof(WCHAR) &&
                       !_wcsnicmp(Name->FileName, Path + 2, Name->FileNameLength / 2),
                       "full path '%.*ls', expected '%ls'\n", (int)(Name->FileNameLength / 2), Name->FileName, Path + 2);
                }
            }

            /* The 7-byte data stream with its parsed information: valid data length 7 */
            {
                DWORD Done;
                T_STREAM_ENTRY *Stream;
                BOOL Seen = FALSE;

                WriteFile(hFile, "1234567", 7, &Done, NULL);
                FlushFileBuffers(hFile);
                In.Flags = L_RESTART | L_STREAMS | L_NOCLUST | 0x80;
                Status = Layout(hRoot, &In, sizeof(In), Buffer, sizeof(Buffer), &Returned);
                ok_hex(Status, STATUS_SUCCESS);
                File = (T_FILE_ENTRY *)(Buffer + Out->FirstFileOffset);
                for (Stream = NT_SUCCESS(Status) && File->FirstStreamOffset ? (T_STREAM_ENTRY *)((PUCHAR)File + File->FirstStreamOffset) : NULL;
                     Stream;
                     Stream = Stream->NextStreamOffset ? (T_STREAM_ENTRY *)((PUCHAR)Stream + Stream->NextStreamOffset) : NULL)
                {
                    PULONG Info;

                    if (Stream->AttributeTypeCode != 0x80)
                        continue;
                    Seen = TRUE;
                    ok(Stream->Flags & 0x10, "data stream flags %lx, no parsed information\n", Stream->Flags);
                    ok(Stream->StreamInformationOffset != 0, "no stream information offset\n");
                    if (!Stream->StreamInformationOffset)
                        break;
                    Info = (PULONG)((PUCHAR)Stream + Stream->StreamInformationOffset);
                    trace("data stream information %08lx %08lx %08lx %08lx %08lx %08lx\n", Info[0], Info[1], Info[2], Info[3], Info[4], Info[5]);
                    ok(*(PULONGLONG)&Info[4] == 7, "Vdl %I64u, expected 7\n", *(PULONGLONG)&Info[4]);
                }
                ok(Seen, "no data stream\n");
            }
        }
        else
            skip("no temp file on the system volume\n");
        if (hFile != INVALID_HANDLE_VALUE)
            CloseHandle(hFile);
    }

    /* Whole volume, names and streams, then count */
    In.FilterType = 0;
    In.FilterEntryCount = 0;
    In.Flags = L_RESTART | L_NAMES | L_STREAMS;
    for (Calls = 0, Files = 0; Calls < 100000; Calls++)
    {
        Status = Layout(hRoot, &In, 16, Buffer, sizeof(Buffer), &Returned);
        if (!NT_SUCCESS(Status)) break;
        Files += Out->FileEntryCount;
        if (Dumped < 2)
        {
            File = (T_FILE_ENTRY *)(Buffer + Out->FirstFileOffset);
            for (; File && Dumped < 2; File = File->NextFileOffset ? (T_FILE_ENTRY *)((PUCHAR)File + File->NextFileOffset) : NULL)
                if ((File->FileReferenceNumber & 0xFFFFFFFFFFFFULL) >= 30) { DumpFile(File, Buffer + Returned); Dumped++; }
        }
        In.Flags &= ~L_RESTART;
    }
    trace("whole volume: %lu calls, %lu files, end status 0x%lx\n", Calls, Files, Status);
    ok_hex(Status, STATUS_END_OF_FILE);
    ok(Files > 16, "only %lu files\n", Files);

    CloseHandle(hRoot);
}
