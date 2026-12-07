/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for "fsutil file"
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _RUN
{
    char Out[16384];
    char Err[16384];
    DWORD ExitCode;
} RUN;

static RUN s_Run;
static char s_Dir[MAX_PATH];

static void ReadAll(HANDLE h, char *Buffer, DWORD Size)
{
    DWORD Total = 0, Read;
    while (Total < Size - 1 && ReadFile(h, Buffer + Total, Size - 1 - Total, &Read, NULL) && Read)
        Total += Read;
    Buffer[Total] = 0;
}

static BOOL RunFsutil(const char *Args)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE OutR, OutW, ErrR, ErrW;
    char CommandLine[1024];

    memset(&s_Run, 0, sizeof(s_Run));
    CreatePipe(&OutR, &OutW, &sa, 0);
    CreatePipe(&ErrR, &ErrW, &sa, 0);
    SetHandleInformation(OutR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ErrR, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = OutW;
    si.hStdError = ErrW;

    sprintf(CommandLine, "fsutil.exe %s", Args);
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(OutR); CloseHandle(OutW); CloseHandle(ErrR); CloseHandle(ErrW);
        return FALSE;
    }
    CloseHandle(OutW);
    CloseHandle(ErrW);
    /* small outputs: stdout first, then stderr, cannot deadlock */
    ReadAll(OutR, s_Run.Out, sizeof(s_Run.Out));
    ReadAll(ErrR, s_Run.Err, sizeof(s_Run.Err));
    CloseHandle(OutR);
    CloseHandle(ErrR);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &s_Run.ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

/* Runs and checks the exit code; returns FALSE when the file system rejected the request */
#define run_ok(args, code) _run_ok(__LINE__, args, code)
static BOOL _run_ok(int Line, const char *Args, DWORD Expected)
{
    if (!RunFsutil(Args))
        return FALSE;
    ok_(__FILE__, Line)(s_Run.ExitCode == Expected, "'%s': exit %lu, expected %lu, out '%s' err '%s'\n",
                        Args, s_Run.ExitCode, Expected, s_Run.Out, s_Run.Err);
    return s_Run.ExitCode == Expected;
}

static BOOL Unsupported(void)
{
    /* invalid function, not supported, invalid parameter */
    return s_Run.ExitCode == 1 && (strstr(s_Run.Err, "Error 1:") || strstr(s_Run.Err, "Error 50:") ||
                                   strstr(s_Run.Err, "Error 87:"));
}

static LONGLONG FileSize(const char *Path)
{
    WIN32_FILE_ATTRIBUTE_DATA Data;
    if (!GetFileAttributesExA(Path, GetFileExInfoStandard, &Data))
        return -1;
    return ((LONGLONG)Data.nFileSizeHigh << 32) | Data.nFileSizeLow;
}

static void TestHelpAndSyntax(void)
{
    run_ok("", 0);
    ok(strstr(s_Run.Err, "file") != NULL, "top-level list lacks file: '%s'\n", s_Run.Err);
    run_ok("file", 0);
    ok(strstr(s_Run.Err, "---- FILE Commands Supported ----") != NULL, "header: '%s'\n", s_Run.Err);
    ok(strstr(s_Run.Err, "queryFileID") != NULL && strstr(s_Run.Err, "setZeroData") != NULL, "list: '%s'\n", s_Run.Err);
    run_ok("file bogus", 1);
    ok(strstr(s_Run.Err, "bogus is an invalid parameter.") != NULL, "unknown: '%s'\n", s_Run.Err);
    run_ok("file queryFileID", 0);
    ok(!strncmp(s_Run.Out, "Usage: fsutil file queryFileID", 30), "usage: '%s'\n", s_Run.Out);
    run_ok("file createnew x.bin notanumber", 1);
    run_ok("file queryAllocRanges offset=x length=1 x.bin", 1);
}

static void TestCreateAndEof(const char *Path)
{
    char Args[MAX_PATH + 64], Expected[MAX_PATH + 32];

    sprintf(Args, "file createnew %s 4096", Path);
    if (run_ok(Args, 0))
    {
        sprintf(Expected, "File %s is created\r\n", Path);
        ok(!strcmp(s_Run.Out, Expected), "createnew: '%s'\n", s_Run.Out);
    }
    ok(FileSize(Path) == 4096, "size %I64d\n", FileSize(Path));

    /* the file exists now */
    run_ok(Args, 1);
    ok(!strncmp(s_Run.Err, "Error 80: ", 10), "exists: '%s'\n", s_Run.Err);

    sprintf(Args, "file seteof %s 65536", Path);
    if (run_ok(Args, 0))
    {
        sprintf(Expected, "File %s eof set\r\n", Path);
        ok(!strcmp(s_Run.Out, Expected), "seteof: '%s'\n", s_Run.Out);
    }
    ok(FileSize(Path) == 65536, "size %I64d\n", FileSize(Path));
}

static void TestFileId(const char *Path)
{
    BY_HANDLE_FILE_INFORMATION Info;
    char Args[MAX_PATH + 64], Low[17], *Name;
    HANDLE File;

    File = CreateFileA(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open failed %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    ok(GetFileInformationByHandle(File, &Info), "GetFileInformationByHandle failed %lu\n", GetLastError());
    CloseHandle(File);
    sprintf(Low, "%016I64x", ((ULONGLONG)Info.nFileIndexHigh << 32) | Info.nFileIndexLow);

    sprintf(Args, "file queryfileid %s", Path);
    if (!run_ok(Args, 0))
        return;
    /* "File ID is 0x" + 32 hex digits; the low half is the 64-bit file index */
    ok(!strncmp(s_Run.Out, "File ID is 0x", 13) && strlen(s_Run.Out) == 13 + 32 + 2, "queryfileid: '%s'\n", s_Run.Out);
    ok(!_strnicmp(s_Run.Out + 13 + 16, Low, 16), "id '%s', index %s\n", s_Run.Out, Low);

    /* and back from the id to a name */
    s_Run.Out[13 + 32] = 0;
    sprintf(Args, "file queryfilenamebyid %.3s %s", Path, s_Run.Out + 11);
    RunFsutil(Args);
    if (Unsupported())
    {
        skip("open by file id is not supported here: %s\n", s_Run.Err);
        return;
    }
    ok(s_Run.ExitCode == 0, "'%s': exit %lu err '%s'\n", Args, s_Run.ExitCode, s_Run.Err);
    Name = strrchr(Path, '\\');
    ok(!strncmp(s_Run.Out, "A random link name to this file is \\\\?\\", 39), "byid: '%s'\n", s_Run.Out);
    ok(Name && strstr(s_Run.Out, Name) != NULL, "byid name: '%s', expected %s\n", s_Run.Out, Name);
}

static void TestExtentsAndRanges(const char *Path)
{
    static char Data[65536];
    char Args[MAX_PATH + 64];
    HANDLE File;
    DWORD Done;

    /* real data, so the file is not resident */
    memset(Data, 'A', sizeof(Data));
    File = CreateFileA(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "open failed %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    ok(WriteFile(File, Data, sizeof(Data), &Done, NULL) && Done == sizeof(Data), "write failed %lu\n", GetLastError());
    /* on disk before fsutil runs, so no later lazy write can land over its changes */
    ok(FlushFileBuffers(File), "flush failed %lu\n", GetLastError());
    CloseHandle(File);

    sprintf(Args, "file queryextents %s", Path);
    RunFsutil(Args);
    if (Unsupported())
        skip("retrieval pointers are not supported here: %s\n", s_Run.Err);
    else
    {
        ok(s_Run.ExitCode == 0, "'%s': exit %lu err '%s'\n", Args, s_Run.ExitCode, s_Run.Err);
        ok(!strncmp(s_Run.Out, "VCN: 0x0        Clusters: 0x", 28), "extents: '%s'\n", s_Run.Out);
        ok(strstr(s_Run.Out, " LCN: 0x") != NULL, "extents: '%s'\n", s_Run.Out);
    }

    sprintf(Args, "file queryallocranges offset=0 length=65536 %s", Path);
    RunFsutil(Args);
    if (Unsupported())
        skip("allocated ranges are not supported here: %s\n", s_Run.Err);
    else
    {
        ok(s_Run.ExitCode == 0, "'%s': exit %lu err '%s'\n", Args, s_Run.ExitCode, s_Run.Err);
        ok(!strcmp(s_Run.Out, "Allocated range[0]: Offset: 0x0         Length: 0x10000\r\n"), "ranges: '%s'\n", s_Run.Out);
    }

    /* An out-of-range value prints usage; an overflowing range is error 87 (Win11 26100) */
    sprintf(Args, "file setzerodata offset=0xFFFFFFFFFFFFFFF0 length=0x100 %s", Path);
    run_ok(Args, 1);
    sprintf(Args, "file setzerodata offset=0x7FFFFFFFFFFFFFF0 length=0x100 %s", Path);
    if (run_ok(Args, 1))
        ok(strstr(s_Run.Err, "Error 87:") != NULL, "overflow: '%s'\n", s_Run.Err);

    sprintf(Args, "file setzerodata offset=0 length=100 %s", Path);
    RunFsutil(Args);
    if (Unsupported())
        skip("zero data is not supported here: %s\n", s_Run.Err);
    else
    {
        char Head[101], *Sector;

        ok(s_Run.ExitCode == 0, "'%s': exit %lu err '%s'\n", Args, s_Run.ExitCode, s_Run.Err);
        ok(!strcmp(s_Run.Out, "Zero data is changed\r\n"), "zero: '%s'\n", s_Run.Out);

        /* What reached the disk: an unbuffered, sector-aligned read */
        Sector = VirtualAlloc(NULL, 4096, MEM_COMMIT, PAGE_READWRITE);
        File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_NO_BUFFERING, NULL);
        if (Sector && File != INVALID_HANDLE_VALUE)
        {
            ok(ReadFile(File, Sector, 4096, &Done, NULL) && Done == 4096, "unbuffered read failed %lu\n", GetLastError());
            ok(Sector[0] == 0 && Sector[99] == 0 && Sector[100] == 'A', "disk bytes %d %d %d\n", Sector[0], Sector[99], Sector[100]);
        }
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
        if (Sector)
            VirtualFree(Sector, 0, MEM_RELEASE);

        /* and a cached read agrees */
        File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            ok(ReadFile(File, Head, sizeof(Head), &Done, NULL) && Done == sizeof(Head), "read failed\n");
            CloseHandle(File);
            ok(Head[0] == 0 && Head[99] == 0 && Head[100] == 'A', "cached bytes %d %d %d\n", Head[0], Head[99], Head[100]);
        }
    }
}

static void TestOptionalQueries(const char *Path)
{
    char Args[MAX_PATH + 64];

    sprintf(Args, "file queryvaliddata %s", Path);
    RunFsutil(Args);
    if (Unsupported())
        skip("file regions are not supported here: %s\n", s_Run.Err);
    else
        ok(s_Run.ExitCode == 0 && !strncmp(s_Run.Out, "Valid Data Length is 0x", 23), "validdata: %lu '%s' '%s'\n",
           s_Run.ExitCode, s_Run.Out, s_Run.Err);

    sprintf(Args, "file queryea %s", Path);
    RunFsutil(Args);
    if (Unsupported())
        skip("EAs are not supported here: %s\n", s_Run.Err);
    else
        ok(s_Run.ExitCode == 0 && strstr(s_Run.Out, "does not have Extended Attributes (EAs).") != NULL,
           "queryea: %lu '%s' '%s'\n", s_Run.ExitCode, s_Run.Out, s_Run.Err);

    sprintf(Args, "file querycasesensitiveinfo %s", s_Dir);
    RunFsutil(Args);
    if (Unsupported())
        skip("case sensitivity information is not supported here: %s\n", s_Run.Err);
    else
        ok(s_Run.ExitCode == 0 && strstr(s_Run.Out, "is disabled.") != NULL, "casesensitive: %lu '%s' '%s'\n",
           s_Run.ExitCode, s_Run.Out, s_Run.Err);
}

START_TEST(fsutil)
{
    char Path[MAX_PATH];

    GetTempPathA(sizeof(s_Dir), s_Dir);
    strcat(s_Dir, "fsutil_apitest");
    CreateDirectoryA(s_Dir, NULL);
    sprintf(Path, "%s\\new.bin", s_Dir);
    DeleteFileA(Path);

    TestHelpAndSyntax();
    TestCreateAndEof(Path);
    TestFileId(Path);
    TestExtentsAndRanges(Path);
    TestOptionalQueries(Path);

    DeleteFileA(Path);
    RemoveDirectoryA(s_Dir);
}
