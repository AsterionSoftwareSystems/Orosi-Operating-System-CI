/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A process that assigns itself a window station exits with threads still live
 */

#include "precomp.h"
#include <winuser.h>

#define CLIENT_THREADS   4
#define EXIT_ITERATIONS  40
#define CHILD_WAIT_MS    10000

static volatile LONG StopWorkers;

/* Keep the process multi-threaded through its exit, so the teardown sweep can run while
   win32k still holds the process window station, as it does for a busy service host. */
static DWORD WINAPI WorkerThread(LPVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    while (!StopWorkers)
    {
        (void)GetProcessWindowStation();
        (void)GetThreadDesktop(GetCurrentThreadId());
    }
    return 0;
}

static int RunWindowStationChild(void)
{
    HWINSTA hWinSta;
    HANDLE Threads[CLIENT_THREADS];
    ULONG i;

    /* Open the interactive window station for a DACL edit (as the elevation broker does) and
       make it this process's own station, so its handle is the one the teardown sweep meets. */
    hWinSta = OpenWindowStationW(L"WinSta0", FALSE, READ_CONTROL | WRITE_DAC | MAXIMUM_ALLOWED);
    if (!hWinSta)
        return 2;
    if (!SetProcessWindowStation(hWinSta))
        return 3;

    for (i = 0; i < CLIENT_THREADS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, WorkerThread, NULL, 0, NULL);
        if (!Threads[i])
            return 4;
    }

    /* The exit must not be starved by the workers on a small machine */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    /* Leave with the workers still running and the window station still assigned */
    Sleep(30);
    ExitProcess(0);
}

START_TEST(ProcessExitWindowStation)
{
    PROCESS_INFORMATION ProcessInfo;
    STARTUPINFOW StartupInfo;
    WCHAR Application[MAX_PATH];
    WCHAR CommandLine[MAX_PATH * 2];
    DWORD WaitResult, ExitCode;
    ULONG Iteration, Completed = 0;
    int ArgumentCount;
    char **Arguments;
    BOOL Result;

    ArgumentCount = winetest_get_mainargs(&Arguments);
    if (ArgumentCount >= 3 && !strcmp(Arguments[2], "winstachild"))
        ExitProcess(RunWindowStationChild());

    SetLastError(ERROR_SUCCESS);
    Result = GetModuleFileNameW(NULL, Application, _countof(Application)) != 0 && GetLastError() != ERROR_INSUFFICIENT_BUFFER;
    ok(Result, "GetModuleFileNameW failed with %lu\n", GetLastError());
    if (!Result)
        return;

    Result = SUCCEEDED(StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%s\" ProcessExitWindowStation winstachild", Application));
    ok(Result, "Failed to format the child command line\n");
    if (!Result)
        return;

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
        ok(WaitResult == WAIT_OBJECT_0, "Iteration %lu: child wait returned %#lx\n", Iteration, WaitResult);
        if (WaitResult != WAIT_OBJECT_0)
        {
            TerminateProcess(ProcessInfo.hProcess, ERROR_TIMEOUT);
            WaitForSingleObject(ProcessInfo.hProcess, CHILD_WAIT_MS);
        }
        else
        {
            ExitCode = STILL_ACTIVE;
            GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
            ok(ExitCode == 0, "Iteration %lu: child exit code %lu\n", Iteration, ExitCode);
            if (ExitCode == 0)
                Completed++;
        }

        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }

    /* On an unpatched kernel the window-station handle the child assigned to itself is never freed
       during the exit sweep, so one of these iterations bugchecks the machine in ObKillProcess. */
    ok(Completed == EXIT_ITERATIONS, "%lu of %u children exited cleanly\n", Completed, EXIT_ITERATIONS);
}
