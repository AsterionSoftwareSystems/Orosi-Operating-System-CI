/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process with live ALPC client threads exits while they still create handles
 */

#include "precomp.h"
#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>

#ifndef STATUS_PROCESS_IS_TERMINATING
#define STATUS_PROCESS_IS_TERMINATING ((NTSTATUS)0xC000010AL)
#endif

#define CLIENT_THREADS   8
#define EXIT_ITERATIONS  40
#define CHILD_WAIT_MS    5000

static volatile LONG StopClients;

/* Each thread holds an open ALPC connection and keeps creating handles until the process exits. */
static DWORD WINAPI ClientThread(LPVOID Parameter)
{
    static const PCWSTR Endpoints[] = { L"\\\\.\\pipe\\lrpc\\epmapper", L"\\\\.\\pipe\\lrpc\\appinfo" };
    HANDLE hPort = INVALID_HANDLE_VALUE;
    HANDLE hEvent;
    ULONG i;

    UNREFERENCED_PARAMETER(Parameter);

    for (i = 0; i < _countof(Endpoints) && hPort == INVALID_HANDLE_VALUE; i++)
        hPort = CreateFileW(Endpoints[i], GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);

    while (!StopClients)
    {
        hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (hEvent)
            CloseHandle(hEvent);
    }

    if (hPort != INVALID_HANDLE_VALUE)
        CloseHandle(hPort);
    return 0;
}

static int RunClientProcess(void)
{
    HANDLE Threads[CLIENT_THREADS];
    ULONG i;

    for (i = 0; i < CLIENT_THREADS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, ClientThread, NULL, 0, NULL);
        if (!Threads[i])
            return 3;
    }

    /* Let the clients connect and spin, then leave with all of them still running */
    Sleep(50);
    ExitProcess(0);
}

START_TEST(ProcessExitLpcClients)
{
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo;
    WCHAR Application[MAX_PATH];
    WCHAR CommandLine[MAX_PATH * 2];
    HANDLE hEvent, hDuplicate;
    DWORD WaitResult, ExitCode;
    NTSTATUS Status;
    ULONG Iteration, Completed = 0;
    int ArgumentCount;
    char **Arguments;
    BOOL Result;

    ArgumentCount = winetest_get_mainargs(&Arguments);
    if (ArgumentCount >= 3 && !strcmp(Arguments[2], "lpcclient"))
        ExitProcess(RunClientProcess());

    SetLastError(ERROR_SUCCESS);
    Result = GetModuleFileNameW(NULL, Application, _countof(Application)) != 0 && GetLastError() != ERROR_INSUFFICIENT_BUFFER;
    ok(Result, "GetModuleFileNameW failed with %lu\n", GetLastError());
    if (!Result)
        return;

    Result = SUCCEEDED(StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%s\" ProcessExitLpcClients lpcclient", Application));
    ok(Result, "Failed to format the client command line\n");
    if (!Result)
        return;

    hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(hEvent != NULL, "CreateEventW failed with %lu\n", GetLastError());

    for (Iteration = 0; Iteration < EXIT_ITERATIONS; Iteration++)
    {
        ZeroMemory(&StartupInfo, sizeof(StartupInfo));
        StartupInfo.cb = sizeof(StartupInfo);
        ZeroMemory(&ProcessInfo, sizeof(ProcessInfo));

        Result = CreateProcessW(Application, CommandLine, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, NULL, &StartupInfo, &ProcessInfo);
        ok(Result, "Iteration %lu: CreateProcessW failed with %lu\n", Iteration, GetLastError());
        if (!Result)
            break;

        WaitResult = WaitForSingleObject(ProcessInfo.hProcess, CHILD_WAIT_MS);
        ok(WaitResult == WAIT_OBJECT_0, "Iteration %lu: client wait returned %#lx\n", Iteration, WaitResult);
        if (WaitResult != WAIT_OBJECT_0)
        {
            TerminateProcess(ProcessInfo.hProcess, ERROR_TIMEOUT);
            WaitForSingleObject(ProcessInfo.hProcess, CHILD_WAIT_MS);
        }
        else
        {
            ExitCode = STILL_ACTIVE;
            GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
            ok(ExitCode == 0, "Iteration %lu: client exit code %lu\n", Iteration, ExitCode);
            Completed++;
        }

        /* The exited process has no handle table any more, so a duplicate into it is refused as terminating. */
        if (hEvent)
        {
            hDuplicate = NULL;
            Status = NtDuplicateObject(NtCurrentProcess(), hEvent, ProcessInfo.hProcess, &hDuplicate, 0, 0, DUPLICATE_SAME_ACCESS);
            ok(Status == STATUS_PROCESS_IS_TERMINATING, "Iteration %lu: duplicate into exited process returned 0x%08lx\n", Iteration, Status);
        }

        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }

    ok(Completed == EXIT_ITERATIONS, "%lu of %u client processes exited cleanly\n", Completed, EXIT_ITERATIONS);

    if (hEvent)
        CloseHandle(hEvent);
}
