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

START_TEST(HighContrastScheme)
{
    static WCHAR Black[] = L"High Contrast Black";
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

    ok(SetHighContrast(TRUE, Black), "turning high contrast on failed (%lu)\n", GetLastError());
    ok(GetSysColor(COLOR_WINDOW) == RGB(0, 0, 0), "window color is %06lx in High Contrast Black\n", GetSysColor(COLOR_WINDOW));
    ok(GetSysColor(COLOR_WINDOWTEXT) == RGB(255, 255, 255), "window text color is %06lx in High Contrast Black\n",
       GetSysColor(COLOR_WINDOWTEXT));

    ok(SetHighContrast(FALSE, NULL), "turning high contrast off failed (%lu)\n", GetLastError());
    ok(GetSysColor(COLOR_WINDOW) == Window, "window color %06lx, expected %06lx after high contrast\n",
       GetSysColor(COLOR_WINDOW), Window);
    ok(GetSysColor(COLOR_WINDOWTEXT) == Text, "window text color %06lx, expected %06lx after high contrast\n",
       GetSysColor(COLOR_WINDOWTEXT), Text);
    ok(GetSysColor(COLOR_HIGHLIGHT) == Highlight, "highlight color %06lx, expected %06lx after high contrast\n",
       GetSysColor(COLOR_HIGHLIGHT), Highlight);
}
