/*
 * PROJECT:     Orosi Pen and Touch
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: press and hold and double-tap settings of touch input
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <commctrl.h>
#include <cpl.h>
#include <strsafe.h>
#include <undocuser.h>

#include "resource.h"

#ifndef SM_DIGITIZER
#define SM_DIGITIZER            94
#endif
#define NID_TOUCH_MASK          0x03    /* integrated or external touch */

/* Slider steps: hold time in 100 ms, distance in pixels at 96 DPI */
#define HOLD_MIN                2
#define HOLD_MAX                30
#define HOLD_DEFAULT            5
#define DIST_MIN                1     /* the range win32k accepts */
#define DIST_MAX                100

static HINSTANCE g_hApplet;

static VOID
ShowHoldTime(HWND hDlg)
{
    int Steps = (int)SendDlgItemMessageW(hDlg, IDC_HOLDTIME, TBM_GETPOS, 0, 0);
    WCHAR szFormat[64], szText[64];

    LoadStringW(g_hApplet, IDS_SECONDS, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, Steps / 10, Steps % 10);
    SetDlgItemTextW(hDlg, IDC_HOLDVALUE, szText);
}

static VOID
ShowDistance(HWND hDlg)
{
    int Pixels = (int)SendDlgItemMessageW(hDlg, IDC_DISTANCE, TBM_GETPOS, 0, 0);
    WCHAR szFormat[64], szText[64];

    LoadStringW(g_hApplet, IDS_PIXELS, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, Pixels);
    SetDlgItemTextW(hDlg, IDC_DISTVALUE, szText);
}

static VOID
EnableHold(HWND hDlg)
{
    BOOL bOn = IsDlgButtonChecked(hDlg, IDC_HOLD) == BST_CHECKED;

    EnableWindow(GetDlgItem(hDlg, IDC_HOLDLABEL), bOn);
    EnableWindow(GetDlgItem(hDlg, IDC_HOLDTIME), bOn);
    EnableWindow(GetDlgItem(hDlg, IDC_HOLDVALUE), bOn);
}

static INT_PTR CALLBACK
TouchPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            UINT HoldTime = 500, Distance = 17;
            int HoldSteps;

            SystemParametersInfoW(SPI_GETTOUCHHOLDTIME, 0, &HoldTime, 0);
            SystemParametersInfoW(SPI_GETTOUCHDOUBLETAPDISTANCE, 0, &Distance, 0);

            HoldSteps = HoldTime ? (int)(HoldTime + 50) / 100 : HOLD_DEFAULT;
            SendDlgItemMessageW(hDlg, IDC_HOLDTIME, TBM_SETRANGE, FALSE, MAKELPARAM(HOLD_MIN, HOLD_MAX));
            SendDlgItemMessageW(hDlg, IDC_HOLDTIME, TBM_SETPOS, TRUE, max(HOLD_MIN, min(HOLD_MAX, HoldSteps)));
            CheckDlgButton(hDlg, IDC_HOLD, HoldTime ? BST_CHECKED : BST_UNCHECKED);

            SendDlgItemMessageW(hDlg, IDC_DISTANCE, TBM_SETRANGE, FALSE, MAKELPARAM(DIST_MIN, DIST_MAX));
            SendDlgItemMessageW(hDlg, IDC_DISTANCE, TBM_SETPOS, TRUE, max(DIST_MIN, min(DIST_MAX, (int)Distance)));

            /* The settings are kept either way; say when nothing uses them yet */
            ShowWindow(GetDlgItem(hDlg, IDC_NOTOUCH),
                       (GetSystemMetrics(SM_DIGITIZER) & NID_TOUCH_MASK) ? SW_HIDE : SW_SHOW);
            ShowHoldTime(hDlg);
            ShowDistance(hDlg);
            EnableHold(hDlg);
            return TRUE;
        }

        case WM_HSCROLL:
            if ((HWND)lParam == GetDlgItem(hDlg, IDC_HOLDTIME))
                ShowHoldTime(hDlg);
            else if ((HWND)lParam == GetDlgItem(hDlg, IDC_DISTANCE))
                ShowDistance(hDlg);
            PropSheet_Changed(GetParent(hDlg), hDlg);
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_HOLD && HIWORD(wParam) == BN_CLICKED)
            {
                EnableHold(hDlg);
                PropSheet_Changed(GetParent(hDlg), hDlg);
            }
            else if (LOWORD(wParam) == IDC_DEFAULTS)
            {
                CheckDlgButton(hDlg, IDC_HOLD, BST_CHECKED);
                SendDlgItemMessageW(hDlg, IDC_HOLDTIME, TBM_SETPOS, TRUE, HOLD_DEFAULT);
                SendDlgItemMessageW(hDlg, IDC_DISTANCE, TBM_SETPOS, TRUE, 17);
                ShowHoldTime(hDlg);
                ShowDistance(hDlg);
                EnableHold(hDlg);
                PropSheet_Changed(GetParent(hDlg), hDlg);
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                BOOL bHold = IsDlgButtonChecked(hDlg, IDC_HOLD) == BST_CHECKED;
                UINT HoldTime = (UINT)SendDlgItemMessageW(hDlg, IDC_HOLDTIME, TBM_GETPOS, 0, 0) * 100;
                UINT Distance = (UINT)SendDlgItemMessageW(hDlg, IDC_DISTANCE, TBM_GETPOS, 0, 0);

                /* One WM_SETTINGCHANGE for both: the second call sends it */
                SystemParametersInfoW(SPI_SETTOUCHHOLDTIME, bHold ? HoldTime : 0, NULL, SPIF_UPDATEINIFILE);
                SystemParametersInfoW(SPI_SETTOUCHDOUBLETAPDISTANCE, Distance, NULL,
                                      SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static VOID
ShowPenAndTouch(HWND hwndParent)
{
    PROPSHEETPAGEW psp;
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];

    ZeroMemory(&psp, sizeof(psp));
    psp.dwSize = sizeof(psp);
    psp.hInstance = g_hApplet;
    psp.pszTemplate = MAKEINTRESOURCEW(IDD_TOUCH);
    psp.pfnDlgProc = TouchPageProc;

    LoadStringW(g_hApplet, IDS_CPLNAME, szCaption, _countof(szCaption));

    ZeroMemory(&psh, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hApplet;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPLICON);
    psh.pszCaption = szCaption;
    psh.nPages = 1;
    psh.ppsp = &psp;

    PropertySheetW(&psh);
}

LONG CALLBACK
CPlApplet(HWND hwndCPl, UINT uMsg, [[maybe_unused]] LPARAM lParam1, LPARAM lParam2)
{
    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
        {
            CPLINFO *pInfo = (CPLINFO *)lParam2;

            pInfo->lData = 0;
            pInfo->idIcon = IDI_CPLICON;
            pInfo->idName = IDS_CPLNAME;
            pInfo->idInfo = IDS_CPLDESCRIPTION;
            break;
        }

        case CPL_DBLCLK:
            ShowPenAndTouch(hwndCPl);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
