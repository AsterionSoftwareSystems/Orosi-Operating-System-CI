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

    if (!pQueryImageName)
    {
        ok(FALSE, "QueryFullProcessImageNameW is unavailable; cannot verify the child image\n");
        return;
    }
    if (!pQueryImageName(Process, 0, ChildImage, &Length))
    {
        ok(FALSE, "QueryFullProcessImageNameW failed with %lu\n", GetLastError());
        return;
    }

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
    BOOL Ret;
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
        Ret = pCreateFromHandle(Handle, NULL, Image, CommandLine, NULL, NULL, FALSE,
                                 0, NULL, NULL, &StartupInfo, &ProcessInfo);
        ok(Ret, "creating from the matching handle failed with %lu\n", GetLastError());
        if (Ret)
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
            Ret = pCreateFromHandle(Handle, NULL, Script, CommandLine, NULL, NULL, FALSE,
                                     0, NULL, NULL, &StartupInfo, &ProcessInfo);
            ok(Ret, "the script redirect failed with %lu\n", GetLastError());
            if (Ret)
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

    /* (f) a primary token routes through the token path; the mapped image is still X */
    {
        HANDLE SelfToken, DupToken = NULL;
        if (OpenProcessToken(GetCurrentProcess(),
                             TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &SelfToken))
        {
            if (DuplicateTokenEx(SelfToken, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation,
                                 TokenPrimary, &DupToken))
            {
                Handle = OpenImage(Image, GENERIC_READ | GENERIC_EXECUTE);
                if (Handle != INVALID_HANDLE_VALUE)
                {
                    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                                     L"\"%s\" CreateProcessFromImageHandle exit", Image);
                    Ret = pCreateFromHandle(Handle, DupToken, Image, CommandLine, NULL, NULL, FALSE,
                                             0, NULL, NULL, &StartupInfo, &ProcessInfo);
                    ok(Ret, "creating from a handle with a primary token failed with %lu\n", GetLastError());
                    if (Ret)
                    {
                        CheckChildImage(ProcessInfo.hProcess, Image, FALSE);
                        ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0,
                           "the token-path child did not exit\n");
                        CloseHandle(ProcessInfo.hThread);
                        CloseHandle(ProcessInfo.hProcess);
                    }
                    CloseHandle(Handle);
                }
                CloseHandle(DupToken);
            }
            CloseHandle(SelfToken);
        }
    }

    /* (g) an IFEO debugger redirect drops the handle and launches the debugger by name */
    {
        WCHAR KeyPath[MAX_PATH], Debugger[MAX_PATH + 16], System[MAX_PATH];
        LPCWSTR Base = wcsrchr(Image, L'\\');
        HKEY Key;

        Base = Base ? Base + 1 : Image;
        if (GetSystemDirectoryW(System, ARRAYSIZE(System)) &&
            SUCCEEDED(StringCchPrintfW(KeyPath, ARRAYSIZE(KeyPath),
                L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options\\%s", Base)) &&
            RegCreateKeyExW(HKEY_LOCAL_MACHINE, KeyPath, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) == ERROR_SUCCESS)
        {
            StringCchPrintfW(Debugger, ARRAYSIZE(Debugger), L"%s\\cmd.exe /c exit", System);
            RegSetValueExW(Key, L"Debugger", 0, REG_SZ, (const BYTE *)Debugger,
                           (DWORD)((wcslen(Debugger) + 1) * sizeof(WCHAR)));

            Handle = OpenImage(Image, GENERIC_READ | GENERIC_EXECUTE);
            if (Handle != INVALID_HANDLE_VALUE)
            {
                StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                                 L"\"%s\" CreateProcessFromImageHandle exit", Image);
                Ret = pCreateFromHandle(Handle, NULL, Image, CommandLine, NULL, NULL, FALSE,
                                         0, NULL, NULL, &StartupInfo, &ProcessInfo);
                ok(Ret, "the IFEO redirect failed with %lu\n", GetLastError());
                if (Ret)
                {
                    CheckChildImage(ProcessInfo.hProcess, L"cmd.exe", TRUE);
                    WaitForSingleObject(ProcessInfo.hProcess, 30000);
                    CloseHandle(ProcessInfo.hThread);
                    CloseHandle(ProcessInfo.hProcess);
                }
                CloseHandle(Handle);
            }
            RegDeleteValueW(Key, L"Debugger");
            RegCloseKey(Key);
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, KeyPath);
        }
        else
        {
            skip("IFEO is not writable (needs admin): the debugger-redirect row is skipped\n");
        }
    }

    /* (h) a NULL application name still checks the resolved command-line image against the handle */
    Handle = OpenImage(Image, GENERIC_READ | GENERIC_EXECUTE);
    ok(Handle != INVALID_HANDLE_VALUE, "reopening for the NULL-name row failed with %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine),
                         L"\"%s\" CreateProcessFromImageHandle exit", Other);
        SetLastError(0xdeadbeef);
        ok(!pCreateFromHandle(Handle, NULL, NULL, CommandLine, NULL, NULL, FALSE,
                              0, NULL, NULL, &StartupInfo, &ProcessInfo),
           "a NULL name over a mismatched command line unexpectedly succeeded\n");
        ok(GetLastError() == ERROR_INVALID_PARAMETER,
           "NULL-name mismatch set error %lu, expected ERROR_INVALID_PARAMETER\n", GetLastError());
        CloseHandle(Handle);
    }

    /* (i) a non-PE handle with a primary token also redirects through cmd by name */
    {
        HANDLE SelfToken, DupToken = NULL;
        if (WriteTextFile(Script, "@exit /b 0\r\n") &&
            OpenProcessToken(GetCurrentProcess(),
                             TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &SelfToken))
        {
            if (DuplicateTokenEx(SelfToken, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation,
                                 TokenPrimary, &DupToken))
            {
                Handle = OpenImage(Script, GENERIC_READ | GENERIC_EXECUTE);
                if (Handle != INVALID_HANDLE_VALUE)
                {
                    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\"", Script);
                    Ret = pCreateFromHandle(Handle, DupToken, Script, CommandLine, NULL, NULL, FALSE,
                                             0, NULL, NULL, &StartupInfo, &ProcessInfo);
                    ok(Ret, "the token-path script redirect failed with %lu\n", GetLastError());
                    if (Ret)
                    {
                        CheckChildImage(ProcessInfo.hProcess, L"cmd.exe", TRUE);
                        WaitForSingleObject(ProcessInfo.hProcess, 30000);
                        CloseHandle(ProcessInfo.hThread);
                        CloseHandle(ProcessInfo.hProcess);
                    }
                    CloseHandle(Handle);
                }
                CloseHandle(DupToken);
            }
            CloseHandle(SelfToken);
            DeleteFileW(Script);
        }
    }

Cleanup:
    DeleteFileW(Image);
    DeleteFileW(Other);
}
