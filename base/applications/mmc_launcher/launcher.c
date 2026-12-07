/*
 * PROJECT:     Orosi Management Console launchers
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     eventvwr/perfmon/msinfo32/msconfig entry points that start mmc.exe on their module
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <strsafe.h>

#ifndef LAUNCHER_MODULE
#error LAUNCHER_MODULE must name the mmc.exe module
#endif

/* Skips argv[0] as CommandLineToArgvW does: a quoted run, or up to the first blank. */
static LPCWSTR
SkipProgramName(LPCWSTR p)
{
    if (*p == L'"')
    {
        for (++p; *p && *p != L'"'; ++p);
        if (*p)
            ++p;
    }
    else
    {
        while (*p && *p != L' ' && *p != L'\t')
            ++p;
    }
    while (*p == L' ' || *p == L'\t')
        ++p;
    return p;
}

#ifdef LAUNCHER_RUN_AS_INVOKER
/* An environment block equal to ours with RunAsInvoker added to __COMPAT_LAYER (other layers kept):
 * this asInvoker launcher starts the highestAvailable mmc.exe without a prompt, as Windows runs its
 * own asInvoker executable. Caller frees with HeapFree; NULL means "inherit". */
static BOOL
HasRunAsInvokerToken(LPCWSTR Layers)
{
    /* Space-separated, case-insensitive tokens, as kernel32 reads __COMPAT_LAYER. */
    while (*Layers)
    {
        LPCWSTR End;
        while (*Layers == L' ')
            ++Layers;
        for (End = Layers; *End && *End != L' '; ++End) { }
        if (End - Layers == 12 && !_wcsnicmp(Layers, L"RunAsInvoker", 12))
            return TRUE;
        Layers = End;
    }
    return FALSE;
}

static LPWSTR
RunAsInvokerEnvironment(void)
{
    static const WCHAR Name[] = L"__COMPAT_LAYER=";
    const size_t NameLength = ARRAYSIZE(Name) - 1;
    LPWCH Current = GetEnvironmentStringsW();
    LPCWSTR p;
    LPWSTR Block, Out;
    size_t Total = 0;
    BOOL Found = FALSE;

    if (!Current)
        return NULL;
    for (p = Current; *p; p += wcslen(p) + 1)
        Total += wcslen(p) + 1;
    Total += NameLength + 16;
    Block = HeapAlloc(GetProcessHeap(), 0, (Total + 1) * sizeof(WCHAR));
    if (!Block)
    {
        FreeEnvironmentStringsW(Current);
        return NULL;
    }
    for (p = Current, Out = Block; *p; p += wcslen(p) + 1)
    {
        size_t n = wcslen(p);
        wcscpy(Out, p);
        Out += n;
        if (!Found && n >= NameLength && !_wcsnicmp(p, Name, NameLength))
        {
            Found = TRUE;
            if (!HasRunAsInvokerToken(p + NameLength))
            {
                if (n > NameLength)
                    *Out++ = L' ';
                wcscpy(Out, L"RunAsInvoker");
                Out += 12;
            }
        }
        *Out++ = UNICODE_NULL;
    }
    if (!Found)
    {
        wcscpy(Out, Name);
        Out += NameLength;
        wcscpy(Out, L"RunAsInvoker");
        Out += 13;
    }
    *Out = UNICODE_NULL;
    FreeEnvironmentStringsW(Current);
    return Block;
}
#endif

/* A start failure gets a box only on a visible window station; a headless run just gets the code. */
static void
ReportFailure(DWORD Error, LPCWSTR Console)
{
    USEROBJECTFLAGS Flags;
    WCHAR Text[MAX_PATH + 64];
    HWINSTA Station = GetProcessWindowStation();

    if (!Station || !GetUserObjectInformationW(Station, UOI_FLAGS, &Flags, sizeof(Flags), NULL) ||
        !(Flags.dwFlags & WSF_VISIBLE))
        return;
    if (FAILED(StringCchPrintfW(Text, ARRAYSIZE(Text), L"%s could not be started (error %lu).", Console, Error)))
        return;
    MessageBoxW(NULL, Text, LAUNCHER_MODULE, MB_ICONERROR | MB_OK);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nShowCmd)
{
    WCHAR Console[MAX_PATH];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    LPCWSTR Arguments = SkipProgramName(GetCommandLineW());
    LPWSTR CommandLine;
    size_t Length;
    DWORD ExitCode = ERROR_SUCCESS;
    LPWSTR Environment = NULL;
    BOOL Started;
    UINT n;

    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);

    n = GetSystemDirectoryW(Console, ARRAYSIZE(Console));
    if (!n || n >= ARRAYSIZE(Console) || FAILED(StringCchCatW(Console, ARRAYSIZE(Console), L"\\mmc.exe")))
        return ERROR_PATH_NOT_FOUND;

    /* "<console>" /module <name> <original arguments> */
    Length = wcslen(Console) + wcslen(LAUNCHER_MODULE) + wcslen(Arguments) + 16;
    CommandLine = HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
    if (!CommandLine)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (FAILED(StringCchPrintfW(CommandLine, Length, L"\"%s\" /module %s%s%s",
                                Console, LAUNCHER_MODULE, *Arguments ? L" " : L"", Arguments)))
    {
        HeapFree(GetProcessHeap(), 0, CommandLine);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = (WORD)nShowCmd;
#ifdef LAUNCHER_RUN_AS_INVOKER
    Environment = RunAsInvokerEnvironment();
#endif
    Started = CreateProcessW(Console, CommandLine, NULL, NULL, FALSE,
                             Environment ? CREATE_UNICODE_ENVIRONMENT : 0, Environment, NULL, &si, &pi);
    if (Environment)
        HeapFree(GetProcessHeap(), 0, Environment);
    if (!Started)
    {
        ExitCode = GetLastError();
        HeapFree(GetProcessHeap(), 0, CommandLine);
        ReportFailure(ExitCode, Console);
        return (int)ExitCode;
    }
    HeapFree(GetProcessHeap(), 0, CommandLine);

    /* Waiting keeps the exit code for scripts (msinfo32 /report <file>). */
    WaitForSingleObject(pi.hProcess, INFINITE);
    if (!GetExitCodeProcess(pi.hProcess, &ExitCode))
        ExitCode = GetLastError();
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)ExitCode;
}
