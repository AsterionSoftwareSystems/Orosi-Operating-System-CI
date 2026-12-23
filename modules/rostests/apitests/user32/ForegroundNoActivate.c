/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A WS_EX_NOACTIVATE window never moves the foreground (Gecko fullscreen transition shape)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define GECKO_EXSTYLE (WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)

static HWND CreateNoActivateWindow(DWORD exStyle, DWORD style, LPCWSTR name)
{
    HWND hwnd = CreateWindowExW(exStyle, L"static", name, style,
                                40, 40, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    return hwnd;
}

static void PumpMessages(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
}

/* Row 1: the exact Gecko fullscreen-transition sequence must not move the foreground. */
static void test_gecko_shape(void)
{
    HWND fg = GetForegroundWindow();
    HWND trans = CreateNoActivateWindow(GECKO_EXSTYLE, 0, L"Transition");

    ok(trans != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!trans)
        return;

    SetWindowPos(trans, HWND_TOPMOST, 40, 40, 320, 200, 0);
    PumpMessages();
    ok(GetForegroundWindow() == fg,
       "SetWindowPos(HWND_TOPMOST, flags 0) on an invisible no-activate window moved the foreground\n");

    ShowWindow(trans, SW_SHOWNA);
    PumpMessages();
    ok(GetForegroundWindow() == fg,
       "SW_SHOWNA on a no-activate window moved the foreground\n");

    DestroyWindow(trans);
    PumpMessages();
}

/* Row 2: the same shape without WS_EX_NOACTIVATE (expectation: the window is foregrounded). */
static void test_gecko_shape_without_noactivate(void)
{
    HWND fg = GetForegroundWindow();
    HWND trans = CreateNoActivateWindow(GECKO_EXSTYLE & ~WS_EX_NOACTIVATE, 0, L"TransitionAct");

    ok(trans != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!trans)
        return;

    SetWindowPos(trans, HWND_TOPMOST, 40, 40, 320, 200, 0);
    PumpMessages();
    ok(GetForegroundWindow() == trans,
       "SetWindowPos(HWND_TOPMOST, flags 0) did not foreground the window without no-activate\n");

    DestroyWindow(trans);
    PumpMessages();
    (void)fg;
}

/* Row 3: SetWindowPos flags 0 on a hidden ordinary window activates it (Windows 11 measured). */
static void test_hidden_ordinary_window(void)
{
    HWND hwnd = CreateWindowExW(0, L"static", L"HiddenOrdinary", WS_OVERLAPPEDWINDOW,
                                100, 100, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, 0);
    PumpMessages();
    ok(GetForegroundWindow() == hwnd,
       "SetWindowPos(flags 0) on a hidden ordinary window did not activate it\n");

    DestroyWindow(hwnd);
    PumpMessages();
}

/* Row 4a: a no-activate window shown with SW_SHOW by the foreground thread stays off the foreground. */
static void test_noactivate_show_same_thread(void)
{
    HWND fg = GetForegroundWindow();
    HWND hwnd = CreateNoActivateWindow(WS_EX_NOACTIVATE, WS_POPUP, L"NoActShow");

    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (!hwnd)
        return;

    ShowWindow(hwnd, SW_SHOW);
    PumpMessages();
    ok(GetForegroundWindow() == fg,
       "SW_SHOW of a no-activate window by the foreground thread moved the foreground\n");

    DestroyWindow(hwnd);
    PumpMessages();
}

/* Row 5 (same process): a no-activate splash then the main window - the main window is in front. */
static void test_splash_then_main(void)
{
    HWND splash = CreateNoActivateWindow(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WS_POPUP, L"Splash");
    HWND main;

    ok(splash != NULL, "CreateWindowExW(splash) failed, error %lu\n", GetLastError());
    if (!splash)
        return;
    ShowWindow(splash, SW_SHOW);
    PumpMessages();

    main = CreateWindowExW(0, L"static", L"MainAfterSplash", WS_OVERLAPPEDWINDOW,
                           100, 100, 200, 100, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(main != NULL, "CreateWindowExW(main) failed, error %lu\n", GetLastError());
    if (main)
    {
        ShowWindow(main, SW_SHOWNORMAL);
        PumpMessages();
        ok(GetForegroundWindow() == main,
           "The main window did not come to the front after a no-activate splash\n");
        DestroyWindow(main);
    }
    DestroyWindow(splash);
    PumpMessages();
}

START_TEST(ForegroundNoActivate)
{
    test_gecko_shape();
    test_gecko_shape_without_noactivate();
    test_hidden_ordinary_window();
    test_noactivate_show_same_thread();
    test_splash_then_main();
}
