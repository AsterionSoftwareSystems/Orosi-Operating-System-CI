/*
 * PROJECT:     Orosi Tablet PC Settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: pen and touch input of the display, and handedness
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

#include "resource.h"

/* Digitizer bits of GetSystemMetrics(SM_DIGITIZER), as winuser.h defines them on newer SDKs */
#ifndef SM_DIGITIZER
#define SM_DIGITIZER            94
#endif
#ifndef SM_MAXIMUMTOUCHES
#define SM_MAXIMUMTOUCHES       95
#endif
#ifndef NID_INTEGRATED_TOUCH
#define NID_INTEGRATED_TOUCH    0x01
#define NID_EXTERNAL_TOUCH      0x02
#define NID_INTEGRATED_PEN      0x04
#define NID_EXTERNAL_PEN        0x08
#define NID_READY               0x80
#endif

static HINSTANCE g_hApplet;

static VOID
SetDlgItemRes(HWND hDlg, int idCtl, UINT idStr)
{
    WCHAR szText[256];

    if (LoadStringW(g_hApplet, idStr, szText, _countof(szText)))
        SetDlgItemTextW(hDlg, idCtl, szText);
}

/* Display: what the digitizer reports. There is no calibration backend,
   so the page states the input that exists and offers nothing it cannot do */
static VOID
ShowInputState(HWND hDlg)
{
    int Digitizer = GetSystemMetrics(SM_DIGITIZER);
    int Touches = GetSystemMetrics(SM_MAXIMUMTOUCHES);
    BOOL bTouch = (Digitizer & (NID_INTEGRATED_TOUCH | NID_EXTERNAL_TOUCH)) != 0;
    BOOL bPen = (Digitizer & (NID_INTEGRATED_PEN | NID_EXTERNAL_PEN)) != 0;
    WCHAR szFormat[128], szText[160];

    if (!bTouch && !bPen)
    {
        SetDlgItemRes(hDlg, IDC_INPUT_STATE, IDS_NOINPUT);
        SetDlgItemRes(hDlg, IDC_INPUT_DETAIL, IDS_NOINPUT_DETAIL);
        return;
    }

    SetDlgItemRes(hDlg, IDC_INPUT_STATE, bTouch && bPen ? IDS_PENANDTOUCH : (bTouch ? IDS_TOUCH : IDS_PEN));

    if (!(Digitizer & NID_READY))
    {
        SetDlgItemRes(hDlg, IDC_INPUT_DETAIL, IDS_NOTREADY);
    }
    else if (bTouch && Touches > 0)
    {
        if (Touches == 1)
        {
            SetDlgItemRes(hDlg, IDC_INPUT_DETAIL, IDS_TOUCHPOINT_ONE);
        }
        else if (LoadStringW(g_hApplet, IDS_TOUCHPOINTS, szFormat, _countof(szFormat)))
        {
            StringCchPrintfW(szText, _countof(szText), szFormat, Touches);
            SetDlgItemTextW(hDlg, IDC_INPUT_DETAIL, szText);
        }
    }
    else
    {
        SetDlgItemTextW(hDlg, IDC_INPUT_DETAIL, L"");
    }
}

static INT_PTR CALLBACK
DisplayPageProc(HWND hDlg, UINT uMsg, [[maybe_unused]] WPARAM wParam, [[maybe_unused]] LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            ShowInputState(hDlg);
            return TRUE;

        case WM_SETTINGCHANGE:
        case WM_DEVICECHANGE:
            ShowInputState(hDlg);
            break;
    }
    return FALSE;
}

/* Other: handedness. Right-handed puts menus to the left of the hand, which
   is the right drop alignment (SPI_SETMENUDROPALIGNMENT TRUE) */
static INT_PTR CALLBACK
OtherPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            BOOL bRight = FALSE;

            SystemParametersInfoW(SPI_GETMENUDROPALIGNMENT, 0, &bRight, 0);
            CheckRadioButton(hDlg, IDC_RIGHTHANDED, IDC_LEFTHANDED, bRight ? IDC_RIGHTHANDED : IDC_LEFTHANDED);
            return TRUE;
        }

        case WM_COMMAND:
            if ((LOWORD(wParam) == IDC_RIGHTHANDED || LOWORD(wParam) == IDC_LEFTHANDED) &&
                HIWORD(wParam) == BN_CLICKED)
            {
                PropSheet_Changed(GetParent(hDlg), hDlg);
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                BOOL bRight = IsDlgButtonChecked(hDlg, IDC_RIGHTHANDED) == BST_CHECKED;

                SystemParametersInfoW(SPI_SETMENUDROPALIGNMENT, bRight, NULL,
                                      SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static int CALLBACK
PropSheetProc([[maybe_unused]] HWND hwndDlg, UINT uMsg, LPARAM lParam)
{
    /* The sheet title carries the item name; the icon comes from the header */
    if (uMsg == PSCB_PRECREATE)
        ((LPDLGTEMPLATE)lParam)->style &= ~DS_CONTEXTHELP;
    return 0;
}

static VOID
ShowSettings(HWND hwndParent)
{
    PROPSHEETPAGEW psp[2];
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];

    ZeroMemory(psp, sizeof(psp));
    psp[0].dwSize = sizeof(psp[0]);
    psp[0].hInstance = g_hApplet;
    psp[0].pszTemplate = MAKEINTRESOURCEW(IDD_DISPLAY);
    psp[0].pfnDlgProc = DisplayPageProc;
    psp[1] = psp[0];
    psp[1].pszTemplate = MAKEINTRESOURCEW(IDD_OTHER);
    psp[1].pfnDlgProc = OtherPageProc;

    LoadStringW(g_hApplet, IDS_CPLNAME, szCaption, _countof(szCaption));

    ZeroMemory(&psh, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID | PSH_NOAPPLYNOW | PSH_USECALLBACK;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hApplet;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPLICON);
    psh.pszCaption = szCaption;
    psh.nPages = _countof(psp);
    psh.ppsp = psp;
    psh.pfnCallback = PropSheetProc;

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
            ShowSettings(hwndCPl);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
