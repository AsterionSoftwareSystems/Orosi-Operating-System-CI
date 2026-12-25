/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for the dark mode ordinals of uxtheme and the classes they select
 * COPYRIGHT:   Copyright 2026 Leeway Software
 */

#include <apitest.h>
#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>

#define DARK_FRAME_ATTRIBUTE 20

enum { MODE_DEFAULT, MODE_ALLOW_DARK, MODE_FORCE_DARK, MODE_FORCE_LIGHT };

typedef BOOLEAN (WINAPI *PFN_SHOULD_APPS_USE_DARK)(void);
typedef BOOLEAN (WINAPI *PFN_ALLOW_DARK)(HWND, BOOLEAN);
typedef int (WINAPI *PFN_SET_APP_MODE)(int);
typedef BOOLEAN (WINAPI *PFN_IS_DARK_ALLOWED)(HWND);
typedef HRESULT (WINAPI *PFN_SET_ATTRIBUTE)(HWND, DWORD, LPCVOID, DWORD);

/* 1: light on dark, 0: dark on light, -1: no answer */
static int IsDarkClass(HWND hwnd, LPCWSTR class, int part, int state)
{
    HTHEME theme = OpenThemeData(hwnd, class);
    COLORREF fill = 0, text = 0;
    HRESULT hr, hr2;

    if (!theme)
        return -1;
    hr = GetThemeColor(theme, part, state, TMT_FILLCOLOR, &fill);
    hr2 = GetThemeColor(theme, part, state, TMT_TEXTCOLOR, &text);
    CloseThemeData(theme);
    if (hr != S_OK || hr2 != S_OK)
        return -1;
    return GetGValue(text) > GetGValue(fill);
}

static WPARAM ThemeWParam;
static LPARAM ThemeLParam;

static LRESULT CALLBACK ThemeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_THEMECHANGED)
    {
        ThemeWParam = wParam;
        ThemeLParam = lParam;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* A program may set the theme of its window while it paints: the client area must stay valid. */
static void TestThemeWhilePainting(DWORD style)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;

    wc.lpfnWndProc = ThemeWndProc;
    wc.lpszClassName = L"DarkModeRepaint";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);
    hwnd = CreateWindowW(wc.lpszClassName, L"Repaint", style, 10, 10, 200, 200, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "No window\n");
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "0x%lx: the window is not painted yet\n", style);
    SetWindowTheme(hwnd, L"Explorer", NULL);
    ok(ThemeWParam == (WPARAM)-1 && ThemeLParam == 0x80000001, "got %Ix %Ix\n", ThemeWParam, (UINT_PTR)ThemeLParam);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "0x%lx: a new theme asks for a new client area\n", style);
    SetWindowTheme(hwnd, NULL, NULL);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "0x%lx: no theme asks for a new client area\n", style);
    DestroyWindow(hwnd);
}

static WNDPROC ControlWndProc;
static int FramesPainted;

static LRESULT CALLBACK CountFramesProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCPAINT)
        FramesPainted++;
    return CallWindowProcW(ControlWndProc, hwnd, msg, wParam, lParam);
}

/* Scroll bars have the colors of the theme, so a control paints them again. */
static void TestControlFrame(HWND parent, LPCWSTR class, DWORD style)
{
    HWND hwnd = CreateWindowW(class, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | style, 0, 0, 100, 100, parent, NULL, NULL, NULL);

    ok(hwnd != NULL, "%S: no window\n", class);
    if (!hwnd)
        return;
    ControlWndProc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)CountFramesProc);
    RedrawWindow(parent, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "%S: not painted yet\n", class);
    FramesPainted = 0;
    SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW);
    ok(FramesPainted > 0, "%S: the scroll bar keeps the colors of the old theme\n", class);
    DestroyWindow(hwnd);
}

static COLORREF FrameColor(HWND hwnd)
{
    HTHEME theme = OpenThemeDataEx(hwnd, L"WINDOW", OTD_NONCLIENT);
    COLORREF color = CLR_INVALID;

    GetThemeColor(theme, WP_CAPTION, CS_ACTIVE, TMT_FILLCOLORHINT, &color);
    CloseThemeData(theme);
    return color;
}

static void TestFrameAttribute(HWND hwnd)
{
    PFN_SET_ATTRIBUTE pSetAttribute = (PFN_SET_ATTRIBUTE)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute");
    BOOL dark = TRUE;
    HRESULT hr;

    ok(pSetAttribute != NULL, "DwmSetWindowAttribute is missing\n");
    if (!pSetAttribute)
        return;

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    hr = pSetAttribute(hwnd, DARK_FRAME_ATTRIBUTE, &dark, sizeof(dark));
    ok(hr == S_OK, "got 0x%lx\n", hr);
    RedrawWindow(hwnd, NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "The window is not painted yet\n");
    hr = pSetAttribute(hwnd, DARK_FRAME_ATTRIBUTE, &dark, sizeof(dark));
    ok(hr == S_OK, "got 0x%lx\n", hr);
    ok(!GetUpdateRect(hwnd, NULL, FALSE), "The same value again asks for a new picture\n");
}

START_TEST(DarkMode)
{
    HMODULE uxtheme = LoadLibraryW(L"uxtheme.dll");
    PFN_SHOULD_APPS_USE_DARK pShouldAppsUseDarkMode = (PFN_SHOULD_APPS_USE_DARK)GetProcAddress(uxtheme, MAKEINTRESOURCEA(132));
    PFN_ALLOW_DARK pAllowDarkModeForWindow = (PFN_ALLOW_DARK)GetProcAddress(uxtheme, MAKEINTRESOURCEA(133));
    PFN_SET_APP_MODE pSetPreferredAppMode = (PFN_SET_APP_MODE)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
    PFN_IS_DARK_ALLOWED pIsDarkModeAllowedForWindow = (PFN_IS_DARK_ALLOWED)GetProcAddress(uxtheme, MAKEINTRESOURCEA(137));
    COLORREF frame;
    HWND hwnd;
    int mode;

    ok(pShouldAppsUseDarkMode && pAllowDarkModeForWindow && pSetPreferredAppMode && pIsDarkModeAllowedForWindow, "An ordinal is missing\n");
    if (!pShouldAppsUseDarkMode || !pAllowDarkModeForWindow || !pSetPreferredAppMode || !pIsDarkModeAllowedForWindow)
        return;

    hwnd = CreateWindowW(L"static", L"DarkMode", WS_OVERLAPPEDWINDOW, 10, 10, 200, 200, NULL, NULL, NULL, NULL);
    ok(hwnd != NULL, "No window\n");

    mode = pSetPreferredAppMode(MODE_FORCE_DARK);
    ok(mode == MODE_DEFAULT, "got %d\n", mode);
    ok(pShouldAppsUseDarkMode(), "Forced dark, but light\n");
    ok(!pIsDarkModeAllowedForWindow(hwnd), "Allowed without a request\n");
    pAllowDarkModeForWindow(hwnd, TRUE);
    ok(pIsDarkModeAllowedForWindow(hwnd), "Not allowed\n");

    if (IsThemeActive())
    {
        ok(IsDarkClass(NULL, L"ItemsView", 0, 0) == 1, "ItemsView without a window is not dark\n");
        ok(IsDarkClass(hwnd, L"ItemsView", 0, 0) == 1, "ItemsView is not dark\n");
        ok(IsDarkClass(hwnd, L"Toolbar", 0, 0) == 1, "Toolbar is not dark\n");
        frame = FrameColor(hwnd);
        SetWindowTheme(hwnd, L"Explorer", NULL);
        ok(FrameColor(hwnd) == frame, "The frame changed from 0x%lx to 0x%lx\n", frame, FrameColor(hwnd));
        ok(IsDarkClass(hwnd, L"ItemsView", 0, 0) == 1, "ItemsView of Explorer is not dark\n");
        SetWindowTheme(hwnd, NULL, NULL);
        pAllowDarkModeForWindow(hwnd, FALSE);
        ok(!pIsDarkModeAllowedForWindow(hwnd), "Still allowed\n");
        ok(IsDarkClass(hwnd, L"ItemsView", 0, 0) == 0, "ItemsView is not light\n");
        ok(IsDarkClass(hwnd, L"Toolbar", 0, 0) == 0, "Toolbar is not light\n");
        pAllowDarkModeForWindow(hwnd, TRUE);
    }
    else
    {
        skip("No visual style\n");
    }

    mode = pSetPreferredAppMode(MODE_FORCE_LIGHT);
    ok(mode == MODE_FORCE_DARK, "got %d\n", mode);
    ok(!pShouldAppsUseDarkMode(), "Forced light, but dark\n");
    ok(!pIsDarkModeAllowedForWindow(hwnd), "Allowed in a light program\n");
    if (IsThemeActive())
    {
        ok(IsDarkClass(NULL, L"ItemsView", 0, 0) == 0, "ItemsView without a window is not light\n");
        ok(IsDarkClass(hwnd, L"ItemsView", 0, 0) == 0, "ItemsView is not light\n");
    }

    mode = pSetPreferredAppMode(MODE_ALLOW_DARK);
    ok(mode == MODE_FORCE_LIGHT, "got %d\n", mode);
    ok(pIsDarkModeAllowedForWindow(hwnd), "Not allowed\n");
    if (IsThemeActive())
        ok(IsDarkClass(hwnd, L"ItemsView", 0, 0) == pShouldAppsUseDarkMode(), "ItemsView does not follow the user's choice\n");
    pSetPreferredAppMode(MODE_DEFAULT);

    TestFrameAttribute(hwnd);
    if (IsThemeActive())
    {
        InitCommonControls();
        TestControlFrame(hwnd, WC_LISTVIEWW, LVS_REPORT);
        TestControlFrame(hwnd, WC_TREEVIEWW, 0);
        TestControlFrame(hwnd, L"Edit", ES_MULTILINE);
        TestControlFrame(hwnd, L"ListBox", LBS_DISABLENOSCROLL);
    }
    TestThemeWhilePainting(WS_OVERLAPPEDWINDOW);
    TestThemeWhilePainting(WS_OVERLAPPEDWINDOW | WS_VSCROLL);
    TestThemeWhilePainting(WS_POPUP);
    DestroyWindow(hwnd);
}
