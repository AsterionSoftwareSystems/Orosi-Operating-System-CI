/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Check that thread-pool work and RtlCreateUserThread threads really run (WoW64 too)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *RTL_CREATE_USER_THREAD)(HANDLE, PSECURITY_DESCRIPTOR, BOOLEAN, ULONG, SIZE_T, SIZE_T,
                                                 PTHREAD_START_ROUTINE, PVOID, PHANDLE, PCLIENT_ID);

static HANDLE Event;
static LONG Ran;

static VOID CALLBACK
WorkCallback(PTP_CALLBACK_INSTANCE Instance, PVOID Context, PTP_WORK Work)
{
    InterlockedIncrement(&Ran);
    SetEvent(Event);
}

static VOID CALLBACK
SimpleCallback(PTP_CALLBACK_INSTANCE Instance, PVOID Context)
{
    InterlockedIncrement(&Ran);
    SetEvent(Event);
}

static VOID CALLBACK
TimerCallback(PVOID Context, BOOLEAN Fired)
{
    InterlockedIncrement(&Ran);
    SetEvent(Event);
}

static DWORD WINAPI
ThreadProc(PVOID Parameter)
{
    InterlockedIncrement(&Ran);
    return (DWORD)(ULONG_PTR)Parameter;
}

static void
TestRtlCreateUserThread(SIZE_T Reserve, SIZE_T Commit)
{
    RTL_CREATE_USER_THREAD pRtlCreateUserThread;
    HANDLE Thread = NULL;
    CLIENT_ID Cid = { 0 };
    NTSTATUS Status;
    DWORD Wait, ExitCode = 0;
    LONG Before = Ran;

    pRtlCreateUserThread = (RTL_CREATE_USER_THREAD)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlCreateUserThread");
    if (!pRtlCreateUserThread)
    {
        skip("RtlCreateUserThread is not exported\n");
        return;
    }

    Status = pRtlCreateUserThread(GetCurrentProcess(), NULL, FALSE, 0, Reserve, Commit,
                                  ThreadProc, (PVOID)0x1234, &Thread, &Cid);
    ok(Status == STATUS_SUCCESS, "RtlCreateUserThread(%lx, %lx) returned 0x%lx\n", (ULONG)Reserve, (ULONG)Commit, Status);
    if (!NT_SUCCESS(Status))
        return;

    ok(Cid.UniqueThread != NULL, "No thread id\n");
    Wait = WaitForSingleObject(Thread, 5000);
    ok(Wait == WAIT_OBJECT_0, "Thread (%lx, %lx) did not finish: wait %lu\n", (ULONG)Reserve, (ULONG)Commit, Wait);
    ok(Ran == Before + 1, "Thread (%lx, %lx) did not run its start routine\n", (ULONG)Reserve, (ULONG)Commit);
    if (Wait == WAIT_OBJECT_0)
    {
        GetExitCodeThread(Thread, &ExitCode);
        ok(ExitCode == 0x1234, "Exit code 0x%lx, expected 0x1234 (parameter)\n", ExitCode);
    }
    else
    {
        TerminateThread(Thread, 1);
    }
    CloseHandle(Thread);
}

static void
TestWork(void)
{
    PTP_WORK Work;
    LONG Before = Ran;
    DWORD Wait;

    Work = CreateThreadpoolWork(WorkCallback, NULL, NULL);
    ok(Work != NULL, "CreateThreadpoolWork failed: %lu\n", GetLastError());
    if (!Work)
        return;

    SubmitThreadpoolWork(Work);
    Wait = WaitForSingleObject(Event, 5000);
    ok(Wait == WAIT_OBJECT_0, "Work callback did not run: wait %lu\n", Wait);
    ok(Ran == Before + 1, "Work ran %ld times, expected 1\n", Ran - Before);
    /* Only wait for the callbacks once they are known to run, or this would hang the test. */
    if (Wait == WAIT_OBJECT_0)
        WaitForThreadpoolWorkCallbacks(Work, FALSE);
    CloseThreadpoolWork(Work);
}

static void
TestSimpleCallback(void)
{
    LONG Before = Ran;
    DWORD Wait;

    ok(TrySubmitThreadpoolCallback(SimpleCallback, NULL, NULL), "TrySubmitThreadpoolCallback failed: %lu\n", GetLastError());
    Wait = WaitForSingleObject(Event, 5000);
    ok(Wait == WAIT_OBJECT_0, "Simple callback did not run: wait %lu\n", Wait);
    ok(Ran == Before + 1, "Simple callback ran %ld times, expected 1\n", Ran - Before);
}

static void
TestTimerQueue(void)
{
    HANDLE Timer = NULL;
    LONG Before = Ran;
    DWORD Wait;

    ok(CreateTimerQueueTimer(&Timer, NULL, TimerCallback, NULL, 10, 0, WT_EXECUTEDEFAULT),
       "CreateTimerQueueTimer failed: %lu\n", GetLastError());
    if (!Timer)
        return;

    Wait = WaitForSingleObject(Event, 5000);
    ok(Wait == WAIT_OBJECT_0, "Timer callback did not run: wait %lu\n", Wait);
    ok(Ran == Before + 1, "Timer ran %ld times, expected 1\n", Ran - Before);
    if (Wait == WAIT_OBJECT_0)
        DeleteTimerQueueTimer(NULL, Timer, INVALID_HANDLE_VALUE);
}

START_TEST(ThreadpoolWorkRuns)
{
    BOOL Wow64 = FALSE;

    IsWow64Process(GetCurrentProcess(), &Wow64);
    trace("%d-bit process, WoW64 %d\n", (int)sizeof(void *) * 8, Wow64);

    Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(Event != NULL, "CreateEventW failed: %lu\n", GetLastError());
    if (!Event)
        return;

    TestRtlCreateUserThread(0, 0);
    TestRtlCreateUserThread(0x100000, 0x1000);
    TestRtlCreateUserThread(0x200000, 0);
    TestWork();
    TestSimpleCallback();
    TestTimerQueue();

    CloseHandle(Event);
}
