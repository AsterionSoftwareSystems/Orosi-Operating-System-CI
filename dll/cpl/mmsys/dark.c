/*
 * PROJECT:     Orosi Multimedia Control Panel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Dark mode for the Sound applet pages (Windows model: a window opts in)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Language: C.
 *
 * When application windows are dark (AppsUseLightTheme = 0, ShellAppsUseDarkMode), every page of
 * the sheet opts in the way a Windows program does: the frame asks for the immersive dark frame
 * (the ReactOS.Dwm.ImmersiveDarkMode window property, DWMWA_USE_IMMERSIVE_DARK_MODE), the controls
 * take the style's dark classes through SetWindowTheme(L"DarkMode_Explorer"/L"DarkMode_CFD"), and the
 * dialog surfaces answer WM_CTLCOLOR* with the dark colors. Light mode and high contrast are untouched.
 */

#include "mmsys.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <reactos/colorscheme.h>

#define MMSYS_DARK_SUBCLASS_ID 0x4D4D4B44 /* 'MMKD' */

#define MMSYS_DARK_BACK   RGB(32, 32, 32)
#define MMSYS_DARK_FIELD  RGB(43, 43, 43)
#define MMSYS_DARK_TEXT   RGB(255, 255, 255)
#define MMSYS_DARK_DIMTEXT RGB(200, 200, 200)
#define MMSYS_DARK_EDGE   RGB(70, 70, 70)

static HBRUSH g_hDarkBack;
static HBRUSH g_hDarkField;

static LRESULT CALLBACK
MmsysDarkSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
                      UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    UNREFERENCED_PARAMETER(uIdSubclass);
    UNREFERENCED_PARAMETER(dwRefData);

    switch (uMsg)
    {
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor((HDC)wParam, MMSYS_DARK_TEXT);
            SetBkColor((HDC)wParam, MMSYS_DARK_BACK);
            return (LRESULT)g_hDarkBack;

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            SetTextColor((HDC)wParam, MMSYS_DARK_TEXT);
            SetBkColor((HDC)wParam, MMSYS_DARK_FIELD);
            return (LRESULT)g_hDarkField;

        case WM_ERASEBKGND:
        {
            /* The sheet gives its pages the light tab-body texture; a dark page paints its own surface */
            RECT rc;
            GetClientRect(hwnd, &rc);
            FillRect((HDC)wParam, &rc, g_hDarkBack);
            return TRUE;
        }

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, MmsysDarkSubclassProc, MMSYS_DARK_SUBCLASS_ID);
            break;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

/* The sheet's tab strip: the style has no dark tab class, so the strip is drawn here in the dark colors */
static VOID
MmsysDarkPaintTabs(HWND hwnd, HDC hdc)
{
    RECT rc, rcItem;
    INT i, nCount = TabCtrl_GetItemCount(hwnd), nSel = TabCtrl_GetCurSel(hwnd);
    HFONT hOldFont = SelectObject(hdc, (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HPEN hPen = CreatePen(PS_SOLID, 1, MMSYS_DARK_EDGE), hOldPen = SelectObject(hdc, hPen);
    HBRUSH hOldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    WCHAR szText[128];
    TCITEMW item;

    GetClientRect(hwnd, &rc);
    FillRect(hdc, &rc, g_hDarkBack);

    /* the pane under the tabs: an edge around the page area */
    TabCtrl_AdjustRect(hwnd, FALSE, &rc);
    InflateRect(&rc, 1, 1);
    Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);

    SetBkMode(hdc, TRANSPARENT);
    for (i = 0; i < nCount; i++)
    {
        if (!TabCtrl_GetItemRect(hwnd, i, &rcItem))
            continue;
        if (i == nSel)
        {
            rcItem.top -= 2;
            FillRect(hdc, &rcItem, g_hDarkField);
            Rectangle(hdc, rcItem.left, rcItem.top, rcItem.right, rcItem.bottom + 1);
        }
        item.mask = TCIF_TEXT;
        item.pszText = szText;
        item.cchTextMax = _countof(szText);
        szText[0] = UNICODE_NULL;
        TabCtrl_GetItem(hwnd, i, &item);
        SetTextColor(hdc, i == nSel ? MMSYS_DARK_TEXT : MMSYS_DARK_DIMTEXT);
        DrawTextW(hdc, szText, -1, &rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
    SelectObject(hdc, hOldFont);
}

static LRESULT CALLBACK
MmsysDarkTabProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam,
                 UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    UNREFERENCED_PARAMETER(uIdSubclass);
    UNREFERENCED_PARAMETER(dwRefData);

    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        case WM_PRINTCLIENT:
        {
            PAINTSTRUCT ps;
            HDC hdc = (uMsg == WM_PAINT) ? BeginPaint(hwnd, &ps) : (HDC)wParam;
            MmsysDarkPaintTabs(hwnd, hdc);
            if (uMsg == WM_PAINT)
                EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, MmsysDarkTabProc, MMSYS_DARK_SUBCLASS_ID);
            break;
    }
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

static VOID
MmsysDarkControl(HWND hwnd)
{
    WCHAR szClass[64];

    if (!GetClassNameW(hwnd, szClass, _countof(szClass)))
        return;

    if (!lstrcmpiW(szClass, L"#32770"))
    {
        /* A child dialog (the Hardware page's device list): its own surfaces turn dark too */
        SetWindowSubclass(hwnd, MmsysDarkSubclassProc, MMSYS_DARK_SUBCLASS_ID, 0);
    }
    else if (!lstrcmpiW(szClass, WC_COMBOBOXW) || !lstrcmpiW(szClass, WC_EDITW))
    {
        SetWindowTheme(hwnd, L"DarkMode_CFD", NULL);
    }
    else if (!lstrcmpiW(szClass, WC_LISTVIEWW))
    {
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
        ListView_SetBkColor(hwnd, MMSYS_DARK_FIELD);
        ListView_SetTextBkColor(hwnd, MMSYS_DARK_FIELD);
        ListView_SetTextColor(hwnd, MMSYS_DARK_TEXT);
    }
    else if (!lstrcmpiW(szClass, WC_TREEVIEWW))
    {
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
        TreeView_SetBkColor(hwnd, MMSYS_DARK_FIELD);
        TreeView_SetTextColor(hwnd, MMSYS_DARK_TEXT);
    }
    else if (!lstrcmpiW(szClass, WC_BUTTONW) || !lstrcmpiW(szClass, WC_SCROLLBARW) ||
             !lstrcmpiW(szClass, TRACKBAR_CLASSW))
    {
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    }
    else if (!lstrcmpiW(szClass, WC_TABCONTROLW))
    {
        SetWindowSubclass(hwnd, MmsysDarkTabProc, MMSYS_DARK_SUBCLASS_ID, 0);
        InvalidateRect(hwnd, NULL, TRUE);
    }
}

static BOOL CALLBACK
MmsysDarkEnumChild(HWND hwnd, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);
    MmsysDarkControl(hwnd);
    return TRUE;
}

/* DLL_PROCESS_DETACH: the brushes live as long as the module */
VOID
MmsysFreeDark(VOID)
{
    if (g_hDarkBack)
    {
        DeleteObject(g_hDarkBack);
        g_hDarkBack = NULL;
    }
    if (g_hDarkField)
    {
        DeleteObject(g_hDarkField);
        g_hDarkField = NULL;
    }
}

/* Called from each page's WM_INITDIALOG (after the page created its children). */
VOID
MmsysApplyDark(HWND hwndPage)
{
    HWND hwndSheet = GetParent(hwndPage);

    if (!ShellAppsUseDarkMode())
        return;

    if (!g_hDarkBack)
        g_hDarkBack = CreateSolidBrush(MMSYS_DARK_BACK);
    if (!g_hDarkField)
        g_hDarkField = CreateSolidBrush(MMSYS_DARK_FIELD);

    /* The sheet: dark frame, dark surface around the pages, dark tab strip and buttons (once) */
    if (hwndSheet && !GetPropW(hwndSheet, L"ReactOS.Dwm.ImmersiveDarkMode"))
    {
        SetPropW(hwndSheet, L"ReactOS.Dwm.ImmersiveDarkMode", (HANDLE)1);
        SetWindowSubclass(hwndSheet, MmsysDarkSubclassProc, MMSYS_DARK_SUBCLASS_ID, 0);
        EnumChildWindows(hwndSheet, MmsysDarkEnumChild, 0);
        SetWindowPos(hwndSheet, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    SetWindowSubclass(hwndPage, MmsysDarkSubclassProc, MMSYS_DARK_SUBCLASS_ID, 0);
    EnumChildWindows(hwndPage, MmsysDarkEnumChild, 0);
}
