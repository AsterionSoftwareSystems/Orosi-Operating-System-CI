/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process with live ALPC client threads exits while they still create handles
 */

#include "precomp.h"
#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/extypes.h>
#include <ndk/exfuncs.h>

#ifndef STATUS_PROCESS_IS_TERMINATING
#define STATUS_PROCESS_IS_TERMINATING ((NTSTATUS)0xC000010AL)
#endif
#ifndef STATUS_INFO_LENGTH_MISMATCH
#define STATUS_INFO_LENGTH_MISMATCH ((NTSTATUS)0xC0000004L)
#endif

#define CLIENT_THREADS   8
#define EXIT_ITERATIONS  40
#define CHILD_WAIT_MS    10000
#define ENUM_BUFFER_MAX  (64 * 1024 * 1024)

static volatile LONG StopClients;
static volatile LONG StopEnumeration;

/* Each thread holds an open ALPC connection and keeps creating handles until the process exits;
   every other one runs at high priority so it preempts the exiting threads. */
static DWORD WINAPI ClientThread(LPVOID Parameter)
{
    static const PCWSTR Endpoints[] = { L"\\\\.\\pipe\\lrpc\\epmapper", L"\\\\.\\pipe\\lrpc\\appinfo" };
    HANDLE hPort = INVALID_HANDLE_VALUE;
    HANDLE hEvent;
    ULONG i;

    if (Parameter)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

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

    /* The exit itself must not be starved by the high-priority clients on a small machine */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    for (i = 0; i < CLIENT_THREADS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, ClientThread, (LPVOID)(ULONG_PTR)(i & 1), 0, NULL);
        if (!Threads[i])
            return 3;
    }

    /* Let the clients connect and spin, then leave with all of them still running */
    Sleep(50);
    ExitProcess(0);
}

/* Walk every handle table on the system while the clients exit, so the walker meets entries in flight. */
static DWORD WINAPI EnumerateHandlesThread(LPVOID Parameter)
{
    PULONG Completed = Parameter;
    PVOID Buffer = NULL;
    ULONG Size = 256 * 1024, Returned;
    NTSTATUS Status;

    while (!StopEnumeration)
    {
        if (!Buffer)
            Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (!Buffer)
            break;

        Returned = 0;
        Status = NtQuerySystemInformation(SystemHandleInformation, Buffer, Size, &Returned);
        if (Status == STATUS_INFO_LENGTH_MISMATCH)
        {
            HeapFree(GetProcessHeap(), 0, Buffer);
            Buffer = NULL;
            Size = max(Size * 2, Returned + 64 * 1024);
            if (Size > ENUM_BUFFER_MAX)
                break;
            continue;
        }
        if (Status >= 0)
            (*Completed)++;
    }

    if (Buffer)
        HeapFree(GetProcessHeap(), 0, Buffer);
    return 0;
}

START_TEST(ProcessExitLpcClients)
{
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo;
    WCHAR Application[MAX_PATH];
    WCHAR CommandLine[MAX_PATH * 2];
    HANDLE hEvent, hDuplicate, hEnumerator;
    DWORD WaitResult, ExitCode;
    NTSTATUS Status;
    ULONG Iteration, Completed = 0, Enumerations = 0;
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

    hEnumerator = CreateThread(NULL, 0, EnumerateHandlesThread, &Enumerations, 0, NULL);
    ok(hEnumerator != NULL, "CreateThread for the handle walker failed with %lu\n", GetLastError());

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

    InterlockedExchange(&StopEnumeration, 1);
    if (hEnumerator)
    {
        WaitResult = WaitForSingleObject(hEnumerator, 2 * CHILD_WAIT_MS);
        ok(WaitResult == WAIT_OBJECT_0, "Handle walker did not finish: %#lx\n", WaitResult);
        CloseHandle(hEnumerator);
    }

    ok(Completed == EXIT_ITERATIONS, "%lu of %u client processes exited cleanly\n", Completed, EXIT_ITERATIONS);
    ok(Enumerations > 0, "The handle walker never completed an enumeration\n");

    if (hEvent)
        CloseHandle(hEvent);
}
