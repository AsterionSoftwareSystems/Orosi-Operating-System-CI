/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests which of two attached threads gets the keys
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define KEYS 60

static HWND MainWindow, ChildWindow;
static HANDLE ReadyEvent;
static LONG MainDown, MainUp, OtherKeys;
static BOOL OtherWaits;

static void PumpUntil(DWORD Milliseconds)
{
    DWORD End = GetTickCount() + Milliseconds;
    MSG Msg;

    do
    {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 5, QS_ALLINPUT);
        while ((LONG)(End - GetTickCount()) > 0 && PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.hwnd == MainWindow && Msg.message == WM_KEYDOWN)
                MainDown++;
            if (Msg.hwnd == MainWindow && Msg.message == WM_KEYUP)
                MainUp++;
            DispatchMessageW(&Msg);
        }
    } while ((LONG)(End - GetTickCount()) > 0);
}

/* Looks for messages of any window: all the time, or only when it is woken */
static DWORD WINAPI ChildThread(PVOID Parameter)
{
    MSG Msg;

    ChildWindow = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"static", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED,
                                  0, 0, 100, 100, MainWindow, NULL, NULL, NULL);
    SetEvent(ReadyEvent);
    if (!ChildWindow)
        return 1;

    for (;;)
    {
        if (OtherWaits)
        {
            if (GetMessageW(&Msg, NULL, 0, 0) <= 0)
                return 0;
            if (Msg.message == WM_KEYDOWN)
                InterlockedIncrement(&OtherKeys);
            DispatchMessageW(&Msg);
            continue;
        }

        MsgWaitForMultipleObjects(0, NULL, FALSE, 1, QS_ALLINPUT);
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_QUIT)
                return 0;
            if (Msg.message >= WM_KEYFIRST && Msg.message <= WM_KEYLAST)
                InterlockedIncrement(&OtherKeys);
            DispatchMessageW(&Msg);
        }
    }
}

/* A key for this thread, then one for the other thread, and nothing after them */
static void Test_KeyBehindKey(void)
{
    DWORD End;

    OtherWaits = TRUE;
    EnableWindow(ChildWindow, TRUE);
    PumpUntil(100);
    MainDown = OtherKeys = 0;

    keybd_event('A', 0, 0, 0);
    Sleep(50);
    SetFocus(ChildWindow);
    keybd_event('B', 0, 0, 0);
    Sleep(500);

    End = GetTickCount() + 2000;
    while (MainDown + OtherKeys < 2 && (LONG)(End - GetTickCount()) > 0)
        PumpUntil(10);
    ok(MainDown + OtherKeys == 2, "This thread got %ld keys, the other one %ld\n", MainDown, OtherKeys);
    ok(OtherKeys >= 1, "The other thread got no key\n");

    keybd_event('A', 0, KEYEVENTF_KEYUP, 0);
    keybd_event('B', 0, KEYEVENTF_KEYUP, 0);
    PumpUntil(100);
}

START_TEST(AttachedThreadKeys)
{
    DWORD ThreadId, End;
    HANDLE Thread;
    ULONG i;

    MainWindow = CreateWindowExW(WS_EX_TOPMOST, L"static", L"AttachedThreadKeys", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                 50, 50, 300, 200, NULL, NULL, NULL, NULL);
    ok(MainWindow != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    ReadyEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, ChildThread, NULL, 0, &ThreadId);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());

    /* The other thread sends messages to this one while it creates its window */
    End = GetTickCount() + 5000;
    while (WaitForSingleObject(ReadyEvent, 0) == WAIT_TIMEOUT && (LONG)(End - GetTickCount()) > 0)
        PumpUntil(10);
    ok(ChildWindow != NULL, "There is no child window\n");

    SetForegroundWindow(MainWindow);
    SetFocus(MainWindow);
    PumpUntil(300);
    if (GetForegroundWindow() != MainWindow || GetFocus() != MainWindow)
    {
        skip("The window has no focus\n");
    }
    else
    {
        MainDown = MainUp = OtherKeys = 0;
        for (i = 0; i < KEYS; i++)
        {
            keybd_event('A' + i % 26, 0, 0, 0);
            PumpUntil(10);
            keybd_event('A' + i % 26, 0, KEYEVENTF_KEYUP, 0);
            PumpUntil(10);
        }
        PumpUntil(300);
        ok(MainDown == KEYS, "WM_KEYDOWN %ld, expected %d\n", MainDown, KEYS);
        ok(MainUp == KEYS, "WM_KEYUP %ld, expected %d\n", MainUp, KEYS);
        ok(OtherKeys == 0, "The other thread got %ld key messages\n", OtherKeys);

        Test_KeyBehindKey();
    }

    PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
    End = GetTickCount() + 5000;
    while (WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT && (LONG)(End - GetTickCount()) > 0)
        PumpUntil(10);
    CloseHandle(Thread);
    CloseHandle(ReadyEvent);
    DestroyWindow(MainWindow);
}
