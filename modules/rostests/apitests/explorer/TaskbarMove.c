/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Dragging the taskbar to every screen edge, and keeping it out of window snapping
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <apitest.h>

#include <windows.h>
#include <shellapi.h>
#include <stdio.h>

#define TRAYCMD_LOCK_TASKBAR 424
#define SNAP_PREVIEW_CLASS  L"ReactOSSnapPreview"
#define DRAG_STEPS          24

static int g_cx, g_cy;
static BOOL g_Shots;
static char g_HeldShot[48];

static void
Mark(const char *Name)
{
    char Line[96];

    if (!g_Shots)
        return;
    sprintf(Line, "SECVAL-SHOT %s\n", Name);
    OutputDebugStringA(Line);
    Sleep(3000);
}

static void
MouseTo(int x, int y, DWORD Flags)
{
    INPUT In = { 0 };

    In.type = INPUT_MOUSE;
    In.mi.dx = MulDiv(x, 65535, g_cx - 1);
    In.mi.dy = MulDiv(y, 65535, g_cy - 1);
    In.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | Flags;
    SendInput(1, &In, sizeof(In));
}

static BOOL
SnapPreviewVisible(void)
{
    HWND hwnd = FindWindowW(SNAP_PREVIEW_CLASS, NULL);
    return hwnd != NULL && IsWindowVisible(hwnd);
}

/* Press at From, move to To in steps and release; TRUE if a snap preview showed on the way.
   With hTray, *prcHeld is the taskbar as the user sees it on the new edge before the release. */
static BOOL
Drag(POINT From, POINT To, HWND hTray, RECT *prcHeld)
{
    BOOL Preview = FALSE;
    int i;

    MouseTo(From.x, From.y, 0);
    Sleep(150);
    MouseTo(From.x, From.y, MOUSEEVENTF_LEFTDOWN);
    Sleep(150);
    for (i = 1; i <= DRAG_STEPS; i++)
    {
        MouseTo(From.x + MulDiv(To.x - From.x, i, DRAG_STEPS),
                From.y + MulDiv(To.y - From.y, i, DRAG_STEPS), 0);
        Sleep(40);
        if (SnapPreviewVisible())
            Preview = TRUE;
    }
    Sleep(300);
    if (SnapPreviewVisible())
        Preview = TRUE;
    if (hTray)
    {
        GetWindowRect(hTray, prcHeld);
        Mark(g_HeldShot);
    }
    MouseTo(To.x, To.y, MOUSEEVENTF_LEFTUP);
    Sleep(1500);
    return Preview;
}

/* A point of the taskbar's own empty area: the middle of its length, away from the buttons */
static POINT
GrabPoint(HWND hTray)
{
    RECT rc;
    POINT pt;

    GetWindowRect(hTray, &rc);
    if (rc.right - rc.left >= rc.bottom - rc.top)
    {
        pt.x = rc.left + (rc.right - rc.left) * 2 / 3;
        pt.y = (rc.top + rc.bottom) / 2;
    }
    else
    {
        pt.x = (rc.left + rc.right) / 2;
        pt.y = rc.top + (rc.bottom - rc.top) * 2 / 3;
    }
    return pt;
}

static BOOL
TrayLocked(HWND hTray)
{
    POINT pt = GrabPoint(hTray);
    return SendMessageW(hTray, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y)) == HTBORDER;
}

static void
CheckDocked(HWND hTray, UINT Edge, const char *Step)
{
    static const char *Names[] = { "left", "top", "right", "bottom" };
    APPBARDATA abd = { sizeof(abd) };
    RECT rc, wa;
    LONG Thick;

    GetWindowRect(hTray, &rc);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    trace("%s: tray (%ld,%ld)-(%ld,%ld) visible %d, work area (%ld,%ld)-(%ld,%ld)\n", Step,
          rc.left, rc.top, rc.right, rc.bottom, IsWindowVisible(hTray), wa.left, wa.top, wa.right, wa.bottom);

    ok(IsWindowVisible(hTray), "%s: the taskbar is hidden\n", Step);
    abd.hWnd = hTray;
    ok(SHAppBarMessage(ABM_GETTASKBARPOS, &abd) != 0, "%s: ABM_GETTASKBARPOS failed\n", Step);
    ok(abd.uEdge == Edge, "%s: appbar edge %u, expected %s\n", Step, abd.uEdge, Names[Edge]);

    Thick = (Edge == ABE_LEFT || Edge == ABE_RIGHT) ? rc.right - rc.left : rc.bottom - rc.top;
    ok(Thick > 0 && Thick < ((Edge == ABE_LEFT || Edge == ABE_RIGHT) ? g_cx : g_cy) / 2,
       "%s: thickness %ld\n", Step, Thick);
    switch (Edge)
    {
    case ABE_LEFT:
        ok(rc.left <= 0 && rc.top <= 0 && rc.bottom >= g_cy, "%s: not docked to the left edge\n", Step);
        ok(wa.left == rc.right && wa.top == 0 && wa.right == g_cx && wa.bottom == g_cy,
           "%s: work area does not leave out the bar\n", Step);
        break;
    case ABE_TOP:
        ok(rc.top <= 0 && rc.left <= 0 && rc.right >= g_cx, "%s: not docked to the top edge\n", Step);
        ok(wa.top == rc.bottom && wa.left == 0 && wa.right == g_cx && wa.bottom == g_cy,
           "%s: work area does not leave out the bar\n", Step);
        break;
    case ABE_RIGHT:
        ok(rc.right >= g_cx && rc.top <= 0 && rc.bottom >= g_cy, "%s: not docked to the right edge\n", Step);
        ok(wa.right == rc.left && wa.left == 0 && wa.top == 0 && wa.bottom == g_cy,
           "%s: work area does not leave out the bar\n", Step);
        break;
    default:
        ok(rc.bottom >= g_cy && rc.left <= 0 && rc.right >= g_cx, "%s: not docked to the bottom edge\n", Step);
        ok(wa.bottom == rc.top && wa.left == 0 && wa.top == 0 && wa.right == g_cx,
           "%s: work area does not leave out the bar\n", Step);
        break;
    }
}

typedef struct _DRAG_ARGS
{
    POINT From;
    POINT To;
    BOOL Preview;
} DRAG_ARGS;

static DWORD WINAPI
DragThread(LPVOID Param)
{
    DRAG_ARGS *Args = Param;
    Args->Preview = Drag(Args->From, Args->To, NULL, NULL);
    return 0;
}

static LRESULT CALLBACK
ControlProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* A normal window dragged by its caption to the left edge does get the preview,
   so a missing preview for the taskbar is not just a missed sample */
static void
TestControlWindow(void)
{
    WNDCLASSW wc = { 0 };
    BOOL Arranging = FALSE;
    HWND hwnd;
    RECT rc;
    POINT From, To;
    MSG msg;

    if (!SystemParametersInfoW(SPI_GETWINARRANGING, 0, &Arranging, 0) || !Arranging)
    {
        skip("window arranging is off\n");
        return;
    }

    wc.lpfnWndProc = ControlProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"TaskbarMoveControl";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"Snap control", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           g_cx / 3, g_cy / 3, g_cx / 3, g_cy / 3, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;
    SetForegroundWindow(hwnd);
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);

    GetWindowRect(hwnd, &rc);
    From.x = (rc.left + rc.right) / 2;
    From.y = rc.top + GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CYCAPTION) / 2;
    To.x = 0;
    To.y = g_cy / 2;
    /* The move loop runs in this thread, so the drag runs on another one */
    {
        DRAG_ARGS Args;
        HANDLE hThread;

        Args.From = From;
        Args.To = To;
        Args.Preview = FALSE;
        hThread = CreateThread(NULL, 0, DragThread, &Args, 0, NULL);
        ok(hThread != NULL, "CreateThread failed: %lu\n", GetLastError());
        if (hThread)
        {
            while (MsgWaitForMultipleObjects(1, &hThread, FALSE, 30000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
            {
                while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            CloseHandle(hThread);
            ok(Args.Preview, "a normal window dragged to the left edge showed no snap preview\n");
        }
    }
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

START_TEST(TaskbarMove)
{
    static const struct { UINT Edge; const char *Name; } Steps[] =
    {
        { ABE_LEFT,   "bottom-to-left" },
        { ABE_TOP,    "left-to-top" },
        { ABE_RIGHT,  "top-to-right" },
        { ABE_BOTTOM, "right-to-bottom" },
        { ABE_TOP,    "bottom-to-top" },
        { ABE_LEFT,   "top-to-left" },
        { ABE_RIGHT,  "left-to-right" },
        { ABE_BOTTOM, "right-to-bottom-2" },
    };
    HWND hTray;
    BOOL WasLocked;
    UINT i;

    g_Shots = GetEnvironmentVariableW(L"SECVAL_SHOTS", NULL, 0) != 0;
    g_cx = GetSystemMetrics(SM_CXSCREEN);
    g_cy = GetSystemMetrics(SM_CYSCREEN);

    hTray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hTray)
    {
        skip("no taskbar\n");
        return;
    }

    WasLocked = TrayLocked(hTray);
    if (WasLocked)
    {
        SendMessageW(hTray, WM_COMMAND, TRAYCMD_LOCK_TASKBAR, 0);
        Sleep(500);
    }
    ok(!TrayLocked(hTray), "the taskbar could not be unlocked\n");
    CheckDocked(hTray, ABE_BOTTOM, "start");
    Mark("tb-00-start");

    for (i = 0; i < _countof(Steps); i++)
    {
        POINT To;
        BOOL Preview;
        RECT rcHeld;
        LONG Held;
        char Shot[48];

        switch (Steps[i].Edge)
        {
        case ABE_LEFT:   To.x = 2;          To.y = g_cy / 2;   break;
        case ABE_TOP:    To.x = g_cx / 2;   To.y = 2;          break;
        case ABE_RIGHT:  To.x = g_cx - 3;   To.y = g_cy / 2;   break;
        default:         To.x = g_cx / 2;   To.y = g_cy - 3;   break;
        }
        sprintf(g_HeldShot, "tb-%02u-%s-held", i + 1, Steps[i].Name);
        Preview = Drag(GrabPoint(hTray), To, hTray, &rcHeld);
        ok(!Preview, "%s: the snap preview showed while the taskbar was dragged\n", Steps[i].Name);
        Held = (Steps[i].Edge == ABE_LEFT || Steps[i].Edge == ABE_RIGHT) ? rcHeld.right - rcHeld.left
                                                                          : rcHeld.bottom - rcHeld.top;
        ok(Held >= GetSystemMetrics(SM_CYCAPTION), "%s: held on the new edge the taskbar is (%ld,%ld)-(%ld,%ld)\n",
           Steps[i].Name, rcHeld.left, rcHeld.top, rcHeld.right, rcHeld.bottom);
        CheckDocked(hTray, Steps[i].Edge, Steps[i].Name);
        sprintf(Shot, "tb-%02u-%s", i + 1, Steps[i].Name);
        Mark(Shot);
    }

    TestControlWindow();

    if (WasLocked)
        SendMessageW(hTray, WM_COMMAND, TRAYCMD_LOCK_TASKBAR, 0);
}
