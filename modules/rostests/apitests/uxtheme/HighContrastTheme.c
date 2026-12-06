/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Under high contrast the visual style is not used (classic drawing from the scheme's colors)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windows.h>
#include <uxtheme.h>

static LONG ThemeChanged[2];

static LRESULT CALLBACK
CountProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_THEMECHANGED)
        InterlockedIncrement(&ThemeChanged[GetParent(hwnd) ? 1 : 0]);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void
Pump(void)
{
    MSG msg;
    DWORD start = GetTickCount();

    while (GetTickCount() - start < 500)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
}

static BOOL
SetHighContrast(BOOL On, LPWSTR Scheme)
{
    HIGHCONTRASTW Request = { sizeof(Request) };

    Request.dwFlags = HCF_AVAILABLE | (On ? HCF_HIGHCONTRASTON : 0);
    Request.lpszDefaultScheme = Scheme;
    return SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(Request), &Request, 0);
}

START_TEST(HighContrastTheme)
{
    static WCHAR Aquatic[] = L"Aquatic";
    HIGHCONTRASTW Initial = { sizeof(Initial) };
    WNDCLASSW cls = { 0 };
    HWND top, child;
    HTHEME theme;

    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Initial), &Initial, 0) ||
        (Initial.dwFlags & HCF_HIGHCONTRASTON))
    {
        skip("high contrast state unavailable or already on\n");
        return;
    }
    if (!IsThemeActive())
    {
        skip("no visual style is active\n");
        LocalFree(Initial.lpszDefaultScheme);
        return;
    }

    cls.lpfnWndProc = CountProc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.lpszClassName = L"HighContrastThemeCount";
    RegisterClassW(&cls);
    top = CreateWindowExW(0, cls.lpszClassName, L"hc", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, cls.hInstance, NULL);
    child = CreateWindowExW(0, cls.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 50, 50, top, NULL, cls.hInstance, NULL);
    ok(top && child, "windows not created (%lu)\n", GetLastError());

    theme = OpenThemeData(top, L"BUTTON");
    ok(theme != NULL, "BUTTON theme not opened with the style active\n");
    if (theme)
        CloseThemeData(theme);

    ThemeChanged[0] = ThemeChanged[1] = 0;
    ok(SetHighContrast(TRUE, Aquatic), "turning high contrast on failed (%lu)\n", GetLastError());
    Pump();
    ok(ThemeChanged[0] > 0, "the top-level window got no WM_THEMECHANGED\n");
    ok(ThemeChanged[1] > 0, "the child window got no WM_THEMECHANGED\n");
    ok(!IsThemeActive(), "IsThemeActive is TRUE under high contrast\n");
    ok(!IsAppThemed(), "IsAppThemed is TRUE under high contrast\n");
    theme = OpenThemeData(top, L"BUTTON");
    ok(theme == NULL, "OpenThemeData returned a theme under high contrast\n");
    if (theme)
        CloseThemeData(theme);
    ok(GetSysColor(COLOR_WINDOW) == RGB(0x20, 0x20, 0x20), "Aquatic window color %06lx\n", GetSysColor(COLOR_WINDOW));
    ok(GetSysColor(COLOR_HOTLIGHT) == RGB(0x75, 0xE9, 0xFC), "Aquatic hot-light color %06lx\n", GetSysColor(COLOR_HOTLIGHT));

    ThemeChanged[0] = ThemeChanged[1] = 0;
    ok(SetHighContrast(FALSE, NULL), "turning high contrast off failed (%lu)\n", GetLastError());
    Pump();
    ok(ThemeChanged[1] > 0, "the child window got no WM_THEMECHANGED when high contrast went off\n");
    ok(IsThemeActive(), "IsThemeActive is FALSE after high contrast\n");
    theme = OpenThemeData(top, L"BUTTON");
    ok(theme != NULL, "BUTTON theme not reopened after high contrast\n");
    if (theme)
        CloseThemeData(theme);

    DestroyWindow(top);
    UnregisterClassW(cls.lpszClassName, cls.hInstance);
    SetHighContrast(FALSE, Initial.lpszDefaultScheme);
    LocalFree(Initial.lpszDefaultScheme);
}
