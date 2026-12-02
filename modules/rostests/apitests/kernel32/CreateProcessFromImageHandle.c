/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests creating a process from an already-opened image handle
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"

typedef BOOL (WINAPI *PFN_CREATE_FROM_HANDLE)(HANDLE, HANDLE, LPCWSTR, LPWSTR,
    LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR,
    LPSTARTUPINFOW, LPPROCESS_INFORMATION);
typedef BOOL (WINAPI *PFN_QUERY_IMAGE_NAME)(HANDLE, DWORD, LPWSTR, PDWORD);

static PFN_QUERY_IMAGE_NAME pQueryImageName;

/* Open the given file the way the broker does: for read + execute, shared. */
static HANDLE
OpenImage(LPCWSTR Path, DWORD Access)
{
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

/* Write a small text file (used to stage a non-PE "image") */
static BOOL
WriteTextFile(LPCWSTR Path, const char *Text)
{
    HANDLE File;
    DWORD Written;
    BOOL Ok;

    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Ok = WriteFile(File, Text, (DWORD)strlen(Text), &Written, NULL);
    CloseHandle(File);
    return Ok;
}

/* Compare the child's image file name against an expected base name */
static VOID
CheckChildImage(HANDLE Process, LPCWSTR Expected, BOOL BaseNameOnly)
{
    WCHAR ChildImage[MAX_PATH];
    DWORD Length = ARRAYSIZE(ChildImage);
    LPCWSTR Have, Slash;

    if (!pQueryImageName || !pQueryImageName(Process, 0, ChildImage, &Length))
        return;

    Have = ChildImage;
    if (BaseNameOnly)
    {
        Slash = wcsrchr(ChildImage, L'\\');
        Have = Slash ? Slash + 1 : ChildImage;
    }
    ok(_wcsicmp(Have, Expected) == 0,
       "the child image is %ls, expected %ls\n", ChildImage, Expected);
}

START_TEST(CreateProcessFromImageHandle)
{
    WCHAR Source[MAX_PATH], Directory[MAX_PATH];
    WCHAR Image[MAX_PATH], Other[MAX_PATH], Script[MAX_PATH];
    WCHAR CommandLine[MAX_PATH * 2];
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    PFN_CREATE_FROM_HANDLE pCreateFromHandle;
    HANDLE Handle;
    char **Arguments;
    int Count;

    /* Re-exec sentinel: the child just exits so the parent can observe it */
    Count = winetest_get_mainargs(&Arguments);
    if (Count >= 3 && !strcmp(Arguments[2], "exit"))
        ExitProcess(0);

    pCreateFromHandle = (PFN_CREATE_FROM_HANDLE)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "BaseCreateProcessFromImageHandleW");
    if (!pCreateFromHandle)
    {
        skip("BaseCreateProcessFromImageHandleW is not present\n");
        return;
    }
    pQueryImageName = (PFN_QUERY_IMAGE_NAME)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "QueryFullProcessImageNameW");

    if (!GetModuleFileNameW(NULL, Source, ARRAYSIZE(Source)) ||
        !GetTempPathW(ARRAYSIZE(Directory), Directory) ||
        FAILED(StringCchPrintfW(Image, ARRAYSIZE(Image), L"%scpfih_%lu.exe",
                                Directory, GetCurrentProcessId())) ||
        FAILED(StringCchPrintfW(Other, ARRAYSIZE(Other), L"%scpfih_other_%lu.exe",
                                Directory, GetCurrentProcessId())) ||
        FAILED(StringCchPrintfW(Script, ARRAYSIZE(Script), L"%scpfih_%lu.bat",
                                Directory, GetCurrentProcessId())))
    {
        skip("no room for the temporary paths: %lu\n", GetLastError());
        return;
    }

    if (!CopyFileW(Source, Image, FALSE) || !CopyFileW(Source, Other, FALSE))
    {
        skip("could not stage the test images: %lu\n", GetLastError());
        goto Cleanup;
    }

    /* (a) A handle plus the matching name launches the held image */
    Handle = OpenImage(Image, GENERIC_READ | GENERIC_EXECUTE);
    ok(Handle != INVALID_HANDLE_VALUE, "opening the image failed with %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                         L"\"%s\" CreateProcessFromImageHandle exit", Image);
        if (ok(pCreateFromHandle(Handle, NULL, Image, CommandLine, NULL, NULL, FALSE,
                                 0, NULL, NULL, &StartupInfo, &ProcessInfo),
               "creating from the matching handle failed with %lu\n", GetLastError()))
        {
            CheckChildImage(ProcessInfo.hProcess, Image, FALSE);
            ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0,
               "the child did not exit\n");
            CloseHandle(ProcessInfo.hThread);
            CloseHandle(ProcessInfo.hProcess);
        }
        CloseHandle(Handle);
    }

    /* (b) A handle whose file differs from lpApplicationName is rejected */
    Handle = OpenImage(Image, GENERIC_READ | GENERIC_EXECUTE);
    ok(Handle != INVALID_HANDLE_VALUE, "reopening the image failed with %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                         L"\"%s\" CreateProcessFromImageHandle exit", Other);
        SetLastError(0xdeadbeef);
        ok(!pCreateFromHandle(Handle, NULL, Other, CommandLine, NULL, NULL, FALSE,
                              0, NULL, NULL, &StartupInfo, &ProcessInfo),
           "a mismatched name unexpectedly succeeded\n");
        ok(GetLastError() == ERROR_INVALID_PARAMETER,
           "mismatched name set error %lu, expected ERROR_INVALID_PARAMETER\n", GetLastError());
        CloseHandle(Handle);
    }

    /* (c) A handle that lacks execute access is rejected */
    Handle = OpenImage(Image, GENERIC_READ);
    ok(Handle != INVALID_HANDLE_VALUE, "opening read-only failed with %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                         L"\"%s\" CreateProcessFromImageHandle exit", Image);
        SetLastError(0xdeadbeef);
        ok(!pCreateFromHandle(Handle, NULL, Image, CommandLine, NULL, NULL, FALSE,
                              0, NULL, NULL, &StartupInfo, &ProcessInfo),
           "a non-executable handle unexpectedly succeeded\n");
        ok(GetLastError() == ERROR_INVALID_HANDLE,
           "non-executable handle set error %lu, expected ERROR_INVALID_HANDLE\n", GetLastError());
        CloseHandle(Handle);
    }

    /* (d) A handle that is not a file on disk is rejected */
    {
        HANDLE ReadEnd, WriteEnd;
        if (CreatePipe(&ReadEnd, &WriteEnd, NULL, 0))
        {
            StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                             L"\"%s\" CreateProcessFromImageHandle exit", Image);
            SetLastError(0xdeadbeef);
            ok(!pCreateFromHandle(ReadEnd, NULL, Image, CommandLine, NULL, NULL, FALSE,
                                  0, NULL, NULL, &StartupInfo, &ProcessInfo),
               "a pipe handle unexpectedly succeeded\n");
            ok(GetLastError() == ERROR_INVALID_HANDLE,
               "pipe handle set error %lu, expected ERROR_INVALID_HANDLE\n", GetLastError());
            CloseHandle(ReadEnd);
            CloseHandle(WriteEnd);
        }
    }

    /* (e) A non-PE handle redirects through cmd by name, dropping the handle */
    if (WriteTextFile(Script, "@exit /b 0\r\n"))
    {
        Handle = OpenImage(Script, GENERIC_READ | GENERIC_EXECUTE);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\"", Script);
            if (ok(pCreateFromHandle(Handle, NULL, Script, CommandLine, NULL, NULL, FALSE,
                                     0, NULL, NULL, &StartupInfo, &ProcessInfo),
                   "the script redirect failed with %lu\n", GetLastError()))
            {
                CheckChildImage(ProcessInfo.hProcess, L"cmd.exe", TRUE);
                WaitForSingleObject(ProcessInfo.hProcess, 30000);
                CloseHandle(ProcessInfo.hThread);
                CloseHandle(ProcessInfo.hProcess);
            }
            CloseHandle(Handle);
        }
        DeleteFileW(Script);
    }

Cleanup:
    DeleteFileW(Image);
    DeleteFileW(Other);
}
