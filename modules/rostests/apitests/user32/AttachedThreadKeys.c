/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests which of two attached threads gets the keys
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define KEYS 60

static HWND MainWindow, ChildWindow;
static BOOL Transparent;
static HANDLE ReadyEvent;
static LONG MainDown, MainUp, MainClicks, OtherKeys;
static BOOL OtherWaits;

static LRESULT CALLBACK WindowProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if (Message == WM_NCHITTEST && Transparent && hWnd != MainWindow)
        return HTTRANSPARENT;
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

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
            if (Msg.hwnd == MainWindow && Msg.message == WM_LBUTTONDOWN)
                MainClicks++;
            DispatchMessageW(&Msg);
        }
    } while ((LONG)(End - GetTickCount()) > 0);
}

/* Looks for messages of any window: all the time, or only when it is woken */
static DWORD WINAPI ChildThread(PVOID Parameter)
{
    MSG Msg;

    ChildWindow = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"AttachedThreadKeys", L"", WS_CHILD | WS_VISIBLE | WS_DISABLED,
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
    MSG Msg;

    OtherWaits = TRUE;
    EnableWindow(ChildWindow, TRUE);
    PumpUntil(100);
    MainDown = OtherKeys = 0;

    keybd_event('A', 0, 0, 0);
    Sleep(50);
    SetFocus(ChildWindow);
    keybd_event('B', 0, 0, 0);
    Sleep(500);

    /* This thread does not look again after its key, because every look can wake the other thread */
    End = GetTickCount() + 500;
    while (MainDown + OtherKeys == 0 && (LONG)(End - GetTickCount()) > 0)
    {
        if (!PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
            Sleep(5);
        else if (Msg.message == WM_KEYDOWN)
            MainDown++;
        else
            DispatchMessageW(&Msg);
    }
    Sleep(300);
    ok(OtherKeys >= 1, "The other thread got no key\n");
    PumpUntil(200);
    ok(MainDown + OtherKeys == 2, "This thread got %ld keys, the other one %ld\n", MainDown, OtherKeys);

    keybd_event('A', 0, KEYEVENTF_KEYUP, 0);
    keybd_event('B', 0, KEYEVENTF_KEYUP, 0);
    PumpUntil(100);
}

/* A window of its own thread, which reads its messages only after Go */
typedef struct _GUEST
{
    HANDLE Thread, Ready, Go;
    DWORD ThreadId;
    HWND hWnd;
    LONG Keys, Clicks;
    BOOL Reads;
} GUEST, *PGUEST;

static DWORD WINAPI GuestThread(PVOID Parameter)
{
    PGUEST Guest = Parameter;
    MSG Msg;

    Guest->hWnd = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"AttachedThreadKeys", L"", WS_CHILD | WS_VISIBLE,
                                  0, Guest->Reads ? 0 : 60, 200, 50, MainWindow, NULL, NULL, NULL);
    SetEvent(Guest->Ready);
    if (!Guest->Reads)
    {
        /* Answers sent messages, but takes no input */
        while (MsgWaitForMultipleObjects(1, &Guest->Go, FALSE, 10000, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
            PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        return 0;
    }

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Msg.message == WM_KEYDOWN && Msg.hwnd == Guest->hWnd)
            InterlockedIncrement(&Guest->Keys);
        else if (Msg.message == WM_LBUTTONDOWN)
            InterlockedIncrement(&Guest->Clicks);
        else
            DispatchMessageW(&Msg);
    }
    return 0;
}

static void PumpUntilSignaled(HANDLE Object)
{
    DWORD End = GetTickCount() + 5000;

    while (WaitForSingleObject(Object, 0) == WAIT_TIMEOUT && (LONG)(End - GetTickCount()) > 0)
        PumpUntil(10);
}

static void StartGuest(PGUEST Guest, BOOL Reads)
{
    ZeroMemory(Guest, sizeof(*Guest));
    Guest->Reads = Reads;
    Guest->Ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    Guest->Go = CreateEventW(NULL, TRUE, FALSE, NULL);
    Guest->Thread = CreateThread(NULL, 0, GuestThread, Guest, 0, &Guest->ThreadId);
    PumpUntilSignaled(Guest->Ready);
    ok(Guest->hWnd != NULL, "There is no child window\n");
}

static void EndGuest(PGUEST Guest)
{
    SetEvent(Guest->Go);
    PostThreadMessageW(Guest->ThreadId, WM_QUIT, 0, 0);
    PumpUntilSignaled(Guest->Thread);
    CloseHandle(Guest->Thread);
    CloseHandle(Guest->Ready);
    CloseHandle(Guest->Go);
}

/* The thread that has the first message of the shared queue ends and never reads it */
static void Test_OwnerEnds(BOOL Mouse)
{
    GUEST Silent, Reader;
    POINT Point = { 20, 80 };
    DWORD End;
    MSG Msg;

    /* The window of this thread is under the mouse when the other thread is gone */
    ShowWindow(ChildWindow, SW_HIDE);
    StartGuest(&Silent, FALSE);
    StartGuest(&Reader, TRUE);

    ClientToScreen(MainWindow, &Point);
    SetCursorPos(Point.x, Point.y);
    SetFocus(Silent.hWnd);
    PumpUntil(100);

    if (Mouse)
    {
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    }
    else
    {
        keybd_event('A', 0, 0, 0);
        keybd_event('A', 0, KEYEVENTF_KEYUP, 0);
    }
    Sleep(50);
    SetFocus(Reader.hWnd);
    keybd_event('B', 0, 0, 0);
    keybd_event('B', 0, KEYEVENTF_KEYUP, 0);
    Sleep(100);

    SetEvent(Silent.Go);
    /* Only sent messages, so that this thread takes no input */
    End = GetTickCount() + 5000;
    while (WaitForSingleObject(Silent.Thread, 10) == WAIT_TIMEOUT && (LONG)(End - GetTickCount()) > 0)
        PeekMessageW(&Msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    if (Mouse)
        PeekMessageW(&Msg, NULL, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE);
    Sleep(300);
    PumpUntil(500);
    ok(Reader.Keys >= 1, "Mouse %d: the other thread got no key, focus %p, its window %p\n",
       Mouse, GetFocus(), Reader.hWnd);

    EndGuest(&Reader);
    EndGuest(&Silent);
    SetFocus(MainWindow);
    PumpUntil(100);
}

/* A window of another thread lets the mouse through to the window of this thread */
static void Test_Transparent(void)
{
    POINT Point = { 20, 20 };
    GUEST Reader;

    ShowWindow(ChildWindow, SW_HIDE);
    StartGuest(&Reader, TRUE);
    Transparent = TRUE;
    ClientToScreen(MainWindow, &Point);
    SetCursorPos(Point.x, Point.y);
    SetFocus(MainWindow);
    PumpUntil(200);
    MainDown = MainClicks = 0;

    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    keybd_event('A', 0, 0, 0);
    keybd_event('A', 0, KEYEVENTF_KEYUP, 0);
    PumpUntil(500);
    ok(MainDown == 1, "This thread got %ld keys\n", MainDown);
    ok(MainClicks == 0, "This thread got %ld clicks\n", MainClicks);
    ok(Reader.Clicks == 0, "The other thread got %ld clicks\n", Reader.Clicks);

    Transparent = FALSE;
    EndGuest(&Reader);
    PumpUntil(100);
}

START_TEST(AttachedThreadKeys)
{
    WNDCLASSW Class = { 0 };
    DWORD ThreadId, End;
    HANDLE Thread;
    ULONG i;

    Class.lpfnWndProc = WindowProc;
    Class.lpszClassName = L"AttachedThreadKeys";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed: %lu\n", GetLastError());

    MainWindow = CreateWindowExW(WS_EX_TOPMOST, L"AttachedThreadKeys", L"AttachedThreadKeys", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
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
        Test_OwnerEnds(FALSE);
        Test_OwnerEnds(TRUE);
        Test_Transparent();
    }

    PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
    End = GetTickCount() + 5000;
    while (WaitForSingleObject(Thread, 0) == WAIT_TIMEOUT && (LONG)(End - GetTickCount()) > 0)
        PumpUntil(10);
    CloseHandle(Thread);
    CloseHandle(ReadyEvent);
    DestroyWindow(MainWindow);
}
