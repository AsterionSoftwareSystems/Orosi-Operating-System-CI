/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Turning high contrast on applies the named scheme's colors; turning it off restores them
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winreg.h>

static BOOL
SchemeInstalled(void)
{
    HKEY Key;
    LONG Error = RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Appearance\\New Schemes", 0, KEY_READ, &Key);

    if (Error == ERROR_SUCCESS)
        RegCloseKey(Key);
    return Error == ERROR_SUCCESS;
}

static BOOL
SetHighContrast(BOOL On, LPWSTR Scheme)
{
    HIGHCONTRASTW Request = { sizeof(Request) };

    Request.dwFlags = HCF_AVAILABLE | (On ? HCF_HIGHCONTRASTON : 0);
    Request.lpszDefaultScheme = Scheme;
    return SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(Request), &Request, 0);
}

static BOOL
SetHighContrastA(BOOL On, LPSTR Scheme)
{
    HIGHCONTRASTA Request = { sizeof(Request) };

    Request.dwFlags = HCF_AVAILABLE | (On ? HCF_HIGHCONTRASTON : 0);
    Request.lpszDefaultScheme = Scheme;
    return SystemParametersInfoA(SPI_SETHIGHCONTRAST, sizeof(Request), &Request, 0);
}

#define ok_colors(window, text, what) \
    do { \
        ok(GetSysColor(COLOR_WINDOW) == (window), "%s: window color %06lx, expected %06lx\n", what, \
           GetSysColor(COLOR_WINDOW), (COLORREF)(window)); \
        ok(GetSysColor(COLOR_WINDOWTEXT) == (text), "%s: window text color %06lx, expected %06lx\n", what, \
           GetSysColor(COLOR_WINDOWTEXT), (COLORREF)(text)); \
    } while (0)

START_TEST(HighContrastScheme)
{
    static WCHAR Black[] = L"High Contrast Black";
    static WCHAR White[] = L"High Contrast White";
    static CHAR BlackA[] = "High Contrast Black";
    HIGHCONTRASTW Initial = { sizeof(Initial) };
    COLORREF Window, Text, Highlight;

    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Initial), &Initial, 0))
    {
        skip("SPI_GETHIGHCONTRAST failed\n");
        return;
    }
    if (Initial.dwFlags & HCF_HIGHCONTRASTON)
    {
        skip("High contrast is already on\n");
        return;
    }
    if (!SchemeInstalled())
    {
        skip("No color schemes in this profile\n");
        return;
    }

    Window = GetSysColor(COLOR_WINDOW);
    Text = GetSysColor(COLOR_WINDOWTEXT);
    Highlight = GetSysColor(COLOR_HIGHLIGHT);

    /* Off while already off changes nothing */
    ok(SetHighContrast(FALSE, NULL), "off->off failed (%lu)\n", GetLastError());
    ok_colors(Window, Text, "off->off");

    ok(SetHighContrast(TRUE, Black), "turning high contrast on failed (%lu)\n", GetLastError());
    ok_colors(RGB(0, 0, 0), RGB(255, 255, 255), "High Contrast Black");

    /* Switching scheme while on keeps the colors saved before high contrast */
    ok(SetHighContrast(TRUE, White), "switching to High Contrast White failed (%lu)\n", GetLastError());
    ok_colors(RGB(255, 255, 255), RGB(0, 0, 0), "High Contrast White");

    /* No name keeps the stored scheme (White), not the default (Black) */
    ok(SetHighContrast(TRUE, NULL), "on without a scheme name failed (%lu)\n", GetLastError());
    ok_colors(RGB(255, 255, 255), RGB(0, 0, 0), "on without a name");

    ok(SetHighContrast(FALSE, NULL), "turning high contrast off failed (%lu)\n", GetLastError());
    ok_colors(Window, Text, "after high contrast");
    ok(GetSysColor(COLOR_HIGHLIGHT) == Highlight, "highlight color %06lx, expected %06lx after high contrast\n",
       GetSysColor(COLOR_HIGHLIGHT), Highlight);

    /* The ANSI entry point applies and restores the same way */
    ok(SetHighContrastA(TRUE, BlackA), "ANSI on failed (%lu)\n", GetLastError());
    ok_colors(RGB(0, 0, 0), RGB(255, 255, 255), "ANSI High Contrast Black");
    ok(SetHighContrastA(FALSE, NULL), "ANSI off failed (%lu)\n", GetLastError());
    ok_colors(Window, Text, "after ANSI high contrast");

    /* Put back the scheme name the profile had */
    SetHighContrast(FALSE, Initial.lpszDefaultScheme);
    LocalFree(Initial.lpszDefaultScheme);
}
