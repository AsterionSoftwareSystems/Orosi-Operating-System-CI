/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A caption drag past the top of the work area ends with the caption reachable
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

typedef struct _DRAG
{
    POINT Start;
    POINT End;
} DRAG;

static void
flush_messages(DWORD Timeout)
{
    DWORD Deadline = GetTickCount() + Timeout;
    MSG Message;

    do
    {
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        if ((LONG)(Deadline - GetTickCount()) <= 0)
            break;
        MsgWaitForMultipleObjects(0, NULL, FALSE, 25, QS_ALLINPUT);
    } while (TRUE);
}

static void
send_button(DWORD Flags)
{
    INPUT Input = { 0 };

    Input.type = INPUT_MOUSE;
    Input.mi.dwFlags = Flags;
    SendInput(1, &Input, sizeof(Input));
}

static DWORD WINAPI
drag_thread(LPVOID Parameter)
{
    DRAG *Drag = (DRAG *)Parameter;
    int Step;

    SetCursorPos(Drag->Start.x, Drag->Start.y);
    Sleep(150);
    send_button(MOUSEEVENTF_LEFTDOWN);
    Sleep(200);
    for (Step = 1; Step <= 20; Step++)
    {
        SetCursorPos(Drag->Start.x + (Drag->End.x - Drag->Start.x) * Step / 20,
                     Drag->Start.y + (Drag->End.y - Drag->Start.y) * Step / 20);
        Sleep(30);
    }
    Sleep(300);
    send_button(MOUSEEVENTF_LEFTUP);
    Sleep(300);
    return 0;
}

static void
drag(HWND Window, LONG StartX, LONG StartY, LONG EndX, LONG EndY)
{
    DRAG Drag = { { StartX, StartY }, { EndX, EndY } };
    HANDLE Thread;
    DWORD Deadline;

    Thread = CreateThread(NULL, 0, drag_thread, &Drag, 0, NULL);
    ok(Thread != NULL, "CreateThread failed, error %lu\n", GetLastError());
    if (!Thread)
        return;
    Deadline = GetTickCount() + 5000;
    while (MsgWaitForMultipleObjects(1, &Thread, FALSE, 25, QS_ALLINPUT) != WAIT_OBJECT_0 &&
           (LONG)(Deadline - GetTickCount()) > 0)
        flush_messages(0);
    CloseHandle(Thread);
    flush_messages(500);
}

static HWND
create_window(void)
{
    HWND Window = CreateWindowExW(0, L"CaptionDragTop", L"Caption drag", WS_OVERLAPPEDWINDOW,
                                  200, 200, 500, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);

    ok(Window != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!Window)
        return NULL;
    ShowWindow(Window, SW_SHOWNORMAL);
    SetForegroundWindow(Window);
    flush_messages(300);
    return Window;
}

START_TEST(CaptionDragTop)
{
    TITLEBARINFO TitleBar = { sizeof(TitleBar) };
    WNDCLASSW Class = { 0 };
    RECT Work, Before, After;
    LONG GrabX, GrabY;
    LRESULT Hit;
    HWND Window;
    BOOL Arranging = FALSE;

    SystemParametersInfoW(SPI_GETWINARRANGING, 0, &Arranging, 0);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = L"CaptionDragTop";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed, error %lu\n", GetLastError());

    Window = create_window();
    if (!Window)
        return;
    GetWindowRect(Window, &Before);
    ok(GetTitleBarInfo(Window, &TitleBar), "GetTitleBarInfo failed, error %lu\n", GetLastError());
    GrabX = (TitleBar.rcTitleBar.left + TitleBar.rcTitleBar.right) / 2;
    GrabY = TitleBar.rcTitleBar.bottom - 2;
    Hit = SendMessageW(Window, WM_NCHITTEST, 0, MAKELPARAM(GrabX, GrabY));
    ok(Hit == HTCAPTION, "grab point hit %Id, expected HTCAPTION\n", (ptrdiff_t)Hit);

    drag(Window, GrabX, GrabY, GrabX, Work.top + 2);
    GetWindowRect(Window, &After);
    if (Arranging && IsZoomed(Window))
    {
        skip("the drag snapped the window to the top\n");
    }
    else
    {
        ok(After.top == Work.top, "window top %ld after the drag, expected the work area top %ld\n",
           After.top, Work.top);
        ok(After.bottom - After.top == Before.bottom - Before.top, "window height changed from %ld to %ld\n",
           Before.bottom - Before.top, After.bottom - After.top);
    }
    DestroyWindow(Window);

    Window = create_window();
    if (!Window)
        return;
    GetWindowRect(Window, &Before);
    GetTitleBarInfo(Window, &TitleBar);
    GrabX = (TitleBar.rcTitleBar.left + TitleBar.rcTitleBar.right) / 2;
    GrabY = (TitleBar.rcTitleBar.top + TitleBar.rcTitleBar.bottom) / 2;
    /* Win11 still snaps left with the pointer 60 px from the edge; 150 px does not. */
    drag(Window, GrabX, GrabY, Work.left + 200, GrabY);
    GetWindowRect(Window, &After);
    ok(After.left < Work.left, "window left %ld after a drag to the left edge, expected it past %ld\n",
       After.left, Work.left);
    ok(After.top == Before.top, "window top moved from %ld to %ld on a sideways drag\n", Before.top, After.top);

    ok(SetWindowPos(Window, NULL, 100, Work.top - 50, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE),
       "SetWindowPos failed, error %lu\n", GetLastError());
    flush_messages(200);
    GetWindowRect(Window, &After);
    ok(After.top == Work.top - 50, "SetWindowPos above the work area gave top %ld, expected %ld\n",
       After.top, Work.top - 50);

    DestroyWindow(Window);
    UnregisterClassW(L"CaptionDragTop", GetModuleHandleW(NULL));
}
