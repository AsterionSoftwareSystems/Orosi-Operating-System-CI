/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Test for GetModuleFileName
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

#include "precomp.h"

#include <shlwapi.h>

static
VOID
StartChild(char **argv)
{
    BOOL Success;
    WCHAR Path[MAX_PATH];
    PWSTR FileName;
    PWSTR Slash;
    WCHAR CommandLine[MAX_PATH];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    DWORD Ret;
    int Length;

    Length = MultiByteToWideChar(CP_ACP,
                                 0,
                                 argv[0],
                                 -1,
                                 Path,
                                 sizeof(Path) / sizeof(WCHAR));
    ok(Length > 0, "Length = %d\n", Length);

    FileName = wcsrchr(Path, '\\');
    Slash = wcsrchr(Path, L'/');
    if (Slash && (!FileName || Slash > FileName))
        FileName = Slash;

    if (FileName)
    {
        /* It's an absolute path. Set it as current dir and get the file name */
        FileName++;
        FileName[-1] = L'\0';

        Success = SetCurrentDirectoryW(Path);
        ok(Success == TRUE, "SetCurrentDirectory failed for path '%ls'\n", Path);

        trace("Starting '%ls' in path '%ls'\n", FileName, Path);
    }
    else
    {
        FileName = Path;
        trace("Starting '%ls', which is already relative\n", FileName);
    }

    _swprintf(CommandLine, L"\"%ls\" GetModuleFileName relative", FileName);

    RtlZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);

    Success = CreateProcessW(FileName,
                             CommandLine,
                             NULL,
                             NULL,
                             FALSE,
                             0,
                             NULL,
                             NULL,
                             &StartupInfo,
                             &ProcessInfo);
    if (!Success)
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    CloseHandle(ProcessInfo.hThread);
    Ret = WaitForSingleObject(ProcessInfo.hProcess, 30 * 1000);
    ok(Ret == WAIT_OBJECT_0, "WaitForSingleObject returns %lu\n", Ret);
    CloseHandle(ProcessInfo.hProcess);
}

static
VOID
TestGetModuleFileNameA(VOID)
{
    CHAR Buffer[MAX_PATH];
    DWORD Length;
    BOOL Relative;

    Length = GetModuleFileNameA(NULL, Buffer, sizeof(Buffer));
    ok(Length != 0, "Length = %lu\n", Length);
    ok(Length < sizeof(Buffer), "Length = %lu\n", Length);
    ok(Buffer[Length] == 0, "Buffer not null terminated\n");
    Relative = PathIsRelativeA(Buffer);
    ok(Relative == FALSE, "GetModuleFileNameA returned relative path: %s\n", Buffer);
}

static
VOID
TestGetModuleFileNameW(VOID)
{
    WCHAR Buffer[MAX_PATH];
    DWORD Length;
    BOOL Relative;

    Length = GetModuleFileNameW(NULL, Buffer, sizeof(Buffer) / sizeof(WCHAR));
    ok(Length != 0, "Length = %lu\n", Length);
    ok(Length < sizeof(Buffer) / sizeof(WCHAR), "Length = %lu\n", Length);
    ok(Buffer[Length] == 0, "Buffer not null terminated\n");
    Relative = PathIsRelativeW(Buffer);
    ok(Relative == FALSE, "GetModuleFileNameW returned relative path: %ls\n", Buffer);
}

static
VOID
TestSmallBufferA(VOID)
{
    CHAR Full[MAX_PATH], Buffer[MAX_PATH + 1];
    DWORD FullLength, Length, Size, Error;

    FullLength = GetModuleFileNameA(NULL, Full, MAX_PATH);
    ok(FullLength > 3 && FullLength < MAX_PATH, "Length = %lu\n", FullLength);

    for (Size = 0; Size <= FullLength + 1; Size++)
    {
        memset(Buffer, 0xCC, sizeof(Buffer));
        SetLastError(0xdeadbeef);
        Length = GetModuleFileNameA(NULL, Buffer, Size);
        Error = GetLastError();
        ok(Length == min(Size, FullLength), "Size %lu: Length = %lu\n", Size, Length);
        ok(Buffer[Size] == (CHAR)0xCC, "Size %lu: wrote behind the buffer\n", Size);
        if (Size <= FullLength)
            ok(Error == ERROR_INSUFFICIENT_BUFFER, "Size %lu: error %lu\n", Size, Error);
        if (Size == 0)
            continue;
        ok(Buffer[min(Size - 1, FullLength)] == 0, "Size %lu: not null terminated\n", Size);
        ok(!strncmp(Buffer, Full, min(Size - 1, FullLength)), "Size %lu: wrong name\n", Size);
    }
}

static
VOID
TestSmallBufferW(VOID)
{
    WCHAR Full[MAX_PATH], Buffer[MAX_PATH + 1];
    DWORD FullLength, Length, Size, Error;

    FullLength = GetModuleFileNameW(NULL, Full, MAX_PATH);
    ok(FullLength > 3 && FullLength < MAX_PATH, "Length = %lu\n", FullLength);

    for (Size = 0; Size <= FullLength + 1; Size++)
    {
        memset(Buffer, 0xCC, sizeof(Buffer));
        SetLastError(0xdeadbeef);
        Length = GetModuleFileNameW(NULL, Buffer, Size);
        Error = GetLastError();
        ok(Length == min(Size, FullLength), "Size %lu: Length = %lu\n", Size, Length);
        ok(Buffer[Size] == 0xCCCC, "Size %lu: wrote behind the buffer\n", Size);
        if (Size <= FullLength)
            ok(Error == ERROR_INSUFFICIENT_BUFFER, "Size %lu: error %lu\n", Size, Error);
        if (Size == 0)
            continue;
        ok(Buffer[min(Size - 1, FullLength)] == 0, "Size %lu: not null terminated\n", Size);
        ok(!wcsncmp(Buffer, Full, min(Size - 1, FullLength)), "Size %lu: wrong name\n", Size);
    }
}

START_TEST(GetModuleFileName)
{
    int argc;
    char **argv;

    argc = winetest_get_mainargs(&argv);
    if (argc < 3)
        StartChild(argv);
    else
    {
        TestGetModuleFileNameA();
        TestGetModuleFileNameW();
        TestSmallBufferA();
        TestSmallBufferW();
    }
}
