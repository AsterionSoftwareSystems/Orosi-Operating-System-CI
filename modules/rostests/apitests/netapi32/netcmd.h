/*
 * PROJECT:     LiberNT netapi32.dll API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Runs net.exe with its own stdout and stderr, for the tests of what net prints and returns
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <strsafe.h>

typedef struct _NET_RUN
{
    DWORD ExitCode;
    CHAR Out[4096];
    CHAR Err[4096];
} NET_RUN;

static
VOID
ReadAll(HANDLE Pipe, PCHAR Buffer, DWORD Size)
{
    DWORD Total = 0, Read;

    while (Total + 1 < Size && ReadFile(Pipe, Buffer + Total, Size - 1 - Total, &Read, NULL) && Read != 0)
        Total += Read;
    Buffer[Total] = 0;
}

/* Runs "net.exe <Command> <Args>"; the output is small enough for the pipes */
static
BOOL
RunNetCommand(PCWSTR Command, PCWSTR Args, NET_RUN *Run)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    HANDLE OutRead, OutWrite, ErrRead, ErrWrite;
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    WCHAR System[MAX_PATH], Line[512];
    BOOL Started;

    ZeroMemory(Run, sizeof(*Run));
    Run->ExitCode = 0xdeadbeef;
    GetSystemDirectoryW(System, ARRAYSIZE(System));
    StringCchPrintfW(Line, ARRAYSIZE(Line), L"\"%s\\net.exe\" %s %s", System, Command, Args);
    if (!CreatePipe(&OutRead, &OutWrite, &Inherit, 0) || !CreatePipe(&ErrRead, &ErrWrite, &Inherit, 0))
        return FALSE;
    SetHandleInformation(OutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ErrRead, HANDLE_FLAG_INHERIT, 0);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = OutWrite;
    Startup.hStdError = ErrWrite;
    Started = CreateProcessW(NULL, Line, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process);
    CloseHandle(OutWrite);
    CloseHandle(ErrWrite);
    if (Started)
    {
        ReadAll(OutRead, Run->Out, sizeof(Run->Out));
        ReadAll(ErrRead, Run->Err, sizeof(Run->Err));
        WaitForSingleObject(Process.hProcess, 30000);
        GetExitCodeProcess(Process.hProcess, &Run->ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    CloseHandle(OutRead);
    CloseHandle(ErrRead);
    ok(Started, "net %ls %ls did not start (%lu)\n", Command, Args, GetLastError());
    return Started;
}
