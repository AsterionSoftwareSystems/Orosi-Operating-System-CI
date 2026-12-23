/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A WS_EX_NOACTIVATE window activates in its own queue; the foreground only moves
 *              when that queue already has it (Windows 11 26100.1742, fgprobe 50 cases
 *              and fgprobe2 with SetActiveWindow and real clicks)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define GECKO_EXSTYLE (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)

static HWND CreateTestWindow(DWORD exStyle, DWORD style, LPCWSTR name);
static void PumpMessages(void);

static HWND g_main;
static volatile LONG g_clickCount;

static LRESULT CALLBACK ClickWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_LBUTTONDOWN)
        InterlockedIncrement(&g_clickCount);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static HWND CreateTestWindow(DWORD exStyle, DWORD style, LPCWSTR name)
{
    return CreateWindowExW(exStyle, L"FnActCls", name, style,
                           40, 40, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static void PumpMessages(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

static void CheckFront(HWND expect, const char *where)
{
    ok(GetForegroundWindow() == expect, "%s: the foreground is not on window %p\n", where, expect);
    ok(GetActiveWindow() == expect, "%s: the active window is not %p\n", where, expect);
}

static void RestoreMain(HWND main, const char *where)
{
    SetForegroundWindow(main);
    PumpMessages();
    ok(GetForegroundWindow() == main, "%s: SetForegroundWindow did not bring the main window back\n", where);
}

static void ClickOn(HWND hwnd)
{
    RECT rc;
    INPUT input[2];

    GetWindowRect(hwnd, &rc);
    SetCursorPos(rc.left + rc.right / 2, rc.top + rc.bottom / 2);
    ZeroMemory(input, sizeof(input));
    input[0].type = input[1].type = INPUT_MOUSE;
    input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, input, sizeof(INPUT));
    PumpMessages();
    Sleep(300);
    PumpMessages();
}

/* Case 1a: the foreground thread's own no-activate window takes the foreground
 * like any window when moved with SetWindowPos flags 0 (Windows 11 measured). */
static void test_gecko_shape_own_thread(HWND main)
{
    HWND trans = CreateTestWindow(GECKO_EXSTYLE, 0, L"Transition");

    ok(trans != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!trans)
        return;

    SetWindowPos(trans, HWND_TOPMOST, 40, 40, 320, 200, 0);
    PumpMessages();
    CheckFront(trans, "SetWindowPos(HWND_TOPMOST, flags 0) on an invisible no-activate window");

    ShowWindow(trans, SW_SHOWNA);
    PumpMessages();
    CheckFront(trans, "SW_SHOWNA leaves the no-activate window as it was");

    DestroyWindow(trans);
    PumpMessages();
    RestoreMain(main, "After case 1a");
}

/* Control for case 1a: the same shape without WS_EX_NOACTIVATE proves the test
 * sees a foreground change. */
static void test_gecko_shape_control(HWND main)
{
    HWND trans = CreateTestWindow(GECKO_EXSTYLE & ~WS_EX_NOACTIVATE, 0, L"TransitionAct");

    ok(trans != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!trans)
        return;

    SetWindowPos(trans, HWND_TOPMOST, 40, 40, 320, 200, 0);
    PumpMessages();
    CheckFront(trans, "SetWindowPos(HWND_TOPMOST, flags 0) did not foreground the window without no-activate");

    DestroyWindow(trans);
    PumpMessages();
    RestoreMain(main, "After the control row");
}

/* Case 2: the same shape, but the window belongs to a second thread (the Firefox
 * fullscreen-transition shape): the foreground stays with the main window and the
 * no-activate window becomes the active window of its own thread. */
static DWORD WINAPI SecondThreadGecko(LPVOID arg)
{
    HWND trans = CreateTestWindow(GECKO_EXSTYLE, 0, L"TransitionTT");
    HWND *report = arg;

    if (!trans)
        return 2;
    SetWindowPos(trans, HWND_TOPMOST, 60, 60, 320, 200, 0);
    Sleep(300);
    ShowWindow(trans, SW_SHOWNA);
    Sleep(300);
    *report = GetActiveWindow();
    DestroyWindow(trans);
    return 0;
}

static void test_gecko_shape_second_thread(HWND main)
{
    HWND threadActive = NULL;
    HANDLE t = CreateThread(NULL, 0, SecondThreadGecko, &threadActive, 0, NULL);

    ok(t != NULL, "CreateThread failed, error %lu\n", GetLastError());
    if (!t)
        return;
    WaitForSingleObject(t, 15000);
    CloseHandle(t);
    PumpMessages();
    ok(GetForegroundWindow() == main,
       "A second thread's no-activate window took the foreground (Gecko shape)\n");
    ok(threadActive != NULL && threadActive != main,
       "The no-activate window did not become the active window of its own thread (%p)\n",
       threadActive);
}

/* Case 1b: SW_SHOW of a no-activate window by the foreground thread (measured: foreground moves). */
static void test_noactivate_show_own_thread(HWND main)
{
    HWND hwnd = CreateTestWindow(WS_EX_NOACTIVATE, WS_POPUP, L"NoActShow");

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    ShowWindow(hwnd, SW_SHOW);
    PumpMessages();
    CheckFront(hwnd, "SW_SHOW of a no-activate window by the foreground thread");

    DestroyWindow(hwnd);
    PumpMessages();
    RestoreMain(main, "After case 1b");
}

/* Case 1c: SetActiveWindow on a no-activate window of the foreground thread (measured: it activates). */
static void test_noactivate_setactive_own_thread(HWND main)
{
    HWND hwnd = CreateTestWindow(WS_EX_NOACTIVATE, WS_POPUP, L"NoActSetActive");
    HWND prev;

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    prev = SetActiveWindow(hwnd);
    PumpMessages();
    ok(prev == main, "SetActiveWindow did not return the old active window (%p)\n", prev);
    CheckFront(hwnd, "SetActiveWindow on a no-activate window");

    DestroyWindow(hwnd);
    PumpMessages();
    RestoreMain(main, "After case 1c");
}

/* Case 1e: a real (SendInput) click on a no-activate window of the foreground thread:
 * the window activates and takes the foreground, and the click is delivered. */
static void test_noactivate_click_own_thread(HWND main)
{
    HWND hwnd = CreateTestWindow(WS_EX_NOACTIVATE, WS_POPUP, L"NoActClick");
    LONG before = g_clickCount;

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;
    ShowWindow(hwnd, SW_SHOW);
    PumpMessages();
    RestoreMain(main, "Before the own-thread click");

    ClickOn(hwnd);
    ok(InterlockedCompareExchange(&g_clickCount, 0, 0) > before,
       "The own-thread click never reached the no-activate window\n");
    CheckFront(hwnd, "Click on a no-activate window of the foreground thread");

    DestroyWindow(hwnd);
    PumpMessages();
    RestoreMain(main, "After the own-thread click");
}

/* Case 2b: a real click on a second thread's no-activate window: the foreground
 * stays with the main window, the window becomes active in its own thread, and
 * the click is delivered there. */
struct click_thread_arg
{
    HWND hwnd;
    HWND threadActive;
};

static DWORD WINAPI SecondThreadClick(LPVOID arg)
{
    struct click_thread_arg *a = arg;

    a->hwnd = CreateTestWindow(WS_EX_NOACTIVATE, WS_POPUP, L"NoActClickTT");
    if (!a->hwnd)
        return 2;
    ShowWindow(a->hwnd, SW_SHOW);
    /* Stay alive while the main thread clicks the window, then report the
     * active window of this thread. */
    Sleep(1500);
    a->threadActive = GetActiveWindow();
    return 0;
}

static void test_noactivate_click_second_thread(HWND main)
{
    struct click_thread_arg a = { 0 };
    HANDLE t, ready;
    MSG msg;
    LONG before;

    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    t = CreateThread(NULL, 0, SecondThreadClick, &a, 0, NULL);
    ok(t != NULL, "CreateThread failed, error %lu\n", GetLastError());
    if (!t)
    {
        CloseHandle(ready);
        return;
    }
    /* Wait until the worker's window exists and is shown. */
    while (!a.hwnd)
        Sleep(50);
    Sleep(500);
    before = g_clickCount;
    ClickOn(a.hwnd);
    Sleep(400);
    PumpMessages();
    ok(InterlockedCompareExchange(&g_clickCount, 0, 0) > before,
       "The second-thread click never reached the no-activate window\n");
    ok(GetForegroundWindow() == main,
       "A click on a second thread's no-activate window took the foreground\n");
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    CloseHandle(ready);
    if (a.hwnd)
        DestroyWindow(a.hwnd);
    PumpMessages();
}

/* Case 1d: SetWindowPos flags 0 on a hidden ordinary window activates it (unchanged row). */
static void test_hidden_ordinary_window(HWND main)
{
    HWND hwnd = CreateTestWindow(0, WS_OVERLAPPEDWINDOW, L"HiddenOrdinary");

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, 0);
    PumpMessages();
    ok(GetForegroundWindow() == hwnd,
       "SetWindowPos(flags 0) on a hidden ordinary window did not activate it\n");

    DestroyWindow(hwnd);
    PumpMessages();
    RestoreMain(main, "After case 1d");
}

/* Case 3 (splash, child process): a no-activate splash uses up the start right, so the
 * child's main window does NOT come to the front (measured on Windows 11); the foreground
 * returns to the parent's main window. */
static DWORD RunChild(void)
{
    HWND splash = CreateTestWindow(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WS_POPUP, L"Splash");
    HWND main;
    DWORD ret;

    if (!splash)
        return 2;
    ShowWindow(splash, SW_SHOW);
    PumpMessages();

    main = CreateTestWindow(0, WS_OVERLAPPEDWINDOW, L"MainAfterSplash");
    if (!main)
    {
        DestroyWindow(splash);
        return 2;
    }
    ShowWindow(main, SW_SHOWNORMAL);
    PumpMessages();
    ret = (GetForegroundWindow() == main) ? 0 : 1;
    DestroyWindow(main);
    DestroyWindow(splash);
    return ret;
}

START_TEST(ForegroundNoActivate)
{
    char **test_argv;
    int argc = winetest_get_mainargs(&test_argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = { 0 };
    char cmdline[MAX_PATH + 32];
    DWORD code = 0xdeadbeef;
    WNDCLASSW wc = { 0 };
    HWND main;

    if (argc >= 3 && !strcmp(test_argv[2], "child"))
        ExitProcess(RunChild());

    wc.lpfnWndProc = ClickWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"FnActCls";
    RegisterClassW(&wc);

    main = CreateTestWindow(0, WS_OVERLAPPEDWINDOW, L"ForegroundNoActivate");
    ok(main != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!main)
        return;
    ShowWindow(main, SW_SHOWNORMAL);
    PumpMessages();
    if (GetForegroundWindow() != main)
    {
        skip("The test process is not the foreground process\n");
        DestroyWindow(main);
        return;
    }

    test_gecko_shape_own_thread(main);
    test_gecko_shape_control(main);
    test_gecko_shape_second_thread(main);
    test_noactivate_show_own_thread(main);
    test_noactivate_setactive_own_thread(main);
    test_hidden_ordinary_window(main);
    test_noactivate_click_own_thread(main);
    test_noactivate_click_second_thread(main);

    sprintf(cmdline, "\"%s\" ForegroundNoActivate child", test_argv[0]);
    ok(CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi),
       "CreateProcessA failed, error %lu\n", GetLastError());
    if (pi.hProcess)
    {
        WaitForSingleObject(pi.hProcess, 30000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    ok(code == 1, "The splash did not use up the start right (child code %lu, expected 1)\n", code);
    PumpMessages();
    ok(GetForegroundWindow() == main, "The foreground did not return to the main window after the child\n");

    DestroyWindow(main);
}
