/*
 * PROJECT:     Orosi Pen and Touch
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: touch actions (double-tap, press and hold) and touch feedback
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <commctrl.h>
#include <cpl.h>
#include <strsafe.h>
#include <undocuser.h>

#include "resource.h"

/* The touch actions in the list, in this order */
enum { ACTION_DOUBLETAP, ACTION_HOLD, ACTION_COUNT };

/* What the page and its dialogs edit; written on Apply. Positions are the 0..100
   slider positions Windows keeps, converted by the undocuser.h macros */
typedef struct _TOUCHSETTINGS
{
    UINT DtapTimePos;
    UINT DtapDistPos;
    UINT HoldPos;
    BOOL bHold;
} TOUCHSETTINGS;

static HINSTANCE g_hApplet;
static TOUCHSETTINGS g_Settings;

static UINT
ClampPos(int Pos)
{
    return (UINT)max(0, min(TOUCH_POS_MAX, Pos));
}

/* Press and hold off: the SPI reports 0, the position the user chose stays in the registry */
static UINT
StoredHoldPos(VOID)
{
    DWORD Pos = TOUCH_POS_DEFAULT, cb = sizeof(Pos);

    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Wisp\\Touch", L"TouchModeN_HoldTime_BeforeAnimation",
                     RRF_RT_REG_DWORD, NULL, &Pos, &cb) != ERROR_SUCCESS || Pos > TOUCH_POS_MAX)
    {
        Pos = TOUCH_POS_DEFAULT;
    }
    return Pos;
}

static VOID
LoadSettings(TOUCHSETTINGS *pSettings)
{
    UINT HoldTime = TOUCH_HOLD_MS(TOUCH_POS_DEFAULT);
    UINT Distance = TOUCH_DTAP_PX(TOUCH_POS_DEFAULT);
    UINT DtapTime = TOUCH_DTAP_MS(TOUCH_POS_DEFAULT);

    SystemParametersInfoW(SPI_GETTOUCHHOLDTIME, 0, &HoldTime, 0);
    SystemParametersInfoW(SPI_GETTOUCHDOUBLETAPDISTANCE, 0, &Distance, 0);
    SystemParametersInfoW(SPI_GETTOUCHDOUBLETAPTIME, 0, &DtapTime, 0);

    pSettings->bHold = HoldTime != 0;
    pSettings->HoldPos = HoldTime ? ClampPos((int)TOUCH_HOLD_MS_POS(HoldTime)) : StoredHoldPos();
    pSettings->DtapDistPos = ClampPos((int)TOUCH_DTAP_PX_POS(Distance));
    pSettings->DtapTimePos = ClampPos((int)TOUCH_DTAP_MS_POS(DtapTime));
}

static VOID
InitSlider(HWND hDlg, UINT id, UINT Pos)
{
    SendDlgItemMessageW(hDlg, id, TBM_SETRANGE, FALSE, MAKELPARAM(0, TOUCH_POS_MAX));
    SendDlgItemMessageW(hDlg, id, TBM_SETTICFREQ, 10, 0);
    SendDlgItemMessageW(hDlg, id, TBM_SETPAGESIZE, 0, 10);
    SendDlgItemMessageW(hDlg, id, TBM_SETPOS, TRUE, Pos);
}

static UINT
SliderPos(HWND hDlg, UINT id)
{
    return ClampPos((int)SendDlgItemMessageW(hDlg, id, TBM_GETPOS, 0, 0));
}

/* ---- Double-tap Settings ------------------------------------------------ */

/* The test picture follows the sliders as they are now, not the saved settings */
typedef struct _TAPTEST
{
    HWND hDlg;
    BOOL bOn;
    DWORD LastTime;
    POINT LastPoint;
    BOOL bHaveLast;
} TAPTEST;

static TAPTEST g_Test;

static VOID
DrawTestPicture(const DRAWITEMSTRUCT *pdis)
{
    RECT rc = pdis->rcItem;
    HDC hdc = pdis->hDC;
    int cx = rc.right - rc.left, cy = rc.bottom - rc.top;
    int r = min(cx, cy) / 4;
    int xc = rc.left + cx / 2, yc = rc.top + cy * 2 / 5;
    HBRUSH hbrSky = CreateSolidBrush(g_Test.bOn ? RGB(0x24, 0x2E, 0x52) : RGB(0xB9, 0xD7, 0xEA));
    HBRUSH hbrGround = CreateSolidBrush(RGB(0x7A, 0x8F, 0x5C));
    HBRUSH hbrBody = CreateSolidBrush(g_Test.bOn ? RGB(0xFF, 0xD5, 0x4A) : RGB(0xF7, 0xF7, 0xF2));
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(0x50, 0x50, 0x50));
    RECT rcGround = { rc.left, rc.top + cy * 3 / 4, rc.right, rc.bottom };
    HGDIOBJ hOldBrush, hOldPen;

    /* Our own picture: a field under a pale day moon; a good double-tap turns it to night */
    FillRect(hdc, &rc, hbrSky);
    FillRect(hdc, &rcGround, hbrGround);
    hOldPen = SelectObject(hdc, hPen);
    hOldBrush = SelectObject(hdc, hbrBody);
    Ellipse(hdc, xc - r, yc - r, xc + r, yc + r);
    if (g_Test.bOn)
    {
        /* A few stars */
        for (int i = 0; i < 5; i++)
        {
            int xs = rc.left + (cx * (2 * i + 1)) / 10, ys = rc.top + (cy * (i % 2 ? 1 : 2)) / 9;
            SetPixel(hdc, xs, ys, RGB(0xFF, 0xFF, 0xFF));
            SetPixel(hdc, xs + 1, ys, RGB(0xFF, 0xFF, 0xFF));
        }
    }
    SelectObject(hdc, hOldBrush);
    SelectObject(hdc, hOldPen);
    FrameRect(hdc, &rc, GetSysColorBrush(COLOR_3DSHADOW));

    DeleteObject(hbrSky);
    DeleteObject(hbrGround);
    DeleteObject(hbrBody);
    DeleteObject(hPen);
}

/* Two taps or clicks on the picture within the chosen time and distance flip it */
static LRESULT CALLBACK
TestSubclassProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uId, [[maybe_unused]] DWORD_PTR dwRef)
{
    if (uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK)
    {
        POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
        DWORD Now = GetMessageTime();
        HDC hdc = GetDC(hwnd);
        int Dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
        UINT MaxTime = TOUCH_DTAP_MS(SliderPos(g_Test.hDlg, IDC_SPEED));
        int Tolerance = MulDiv((int)TOUCH_DTAP_PX(SliderPos(g_Test.hDlg, IDC_TOLERANCE)), Dpi, 96);

        if (hdc)
            ReleaseDC(hwnd, hdc);
        if (g_Test.bHaveLast && (Now - g_Test.LastTime) < MaxTime &&
            abs(pt.x - g_Test.LastPoint.x) <= Tolerance && abs(pt.y - g_Test.LastPoint.y) <= Tolerance)
        {
            g_Test.bOn = !g_Test.bOn;
            g_Test.bHaveLast = FALSE;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else
        {
            g_Test.bHaveLast = TRUE;
            g_Test.LastTime = Now;
            g_Test.LastPoint = pt;
        }
        return 0;
    }
    if (uMsg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, TestSubclassProc, uId);
    return DefSubclassProc(hwnd, uMsg, wParam, lParam);
}

static INT_PTR CALLBACK
DoubleTapDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            ZeroMemory(&g_Test, sizeof(g_Test));
            g_Test.hDlg = hDlg;
            InitSlider(hDlg, IDC_SPEED, g_Settings.DtapTimePos);
            InitSlider(hDlg, IDC_TOLERANCE, g_Settings.DtapDistPos);
            SetWindowSubclass(GetDlgItem(hDlg, IDC_TEST), TestSubclassProc, 1, 0);
            return TRUE;

        case WM_DRAWITEM:
            if (wParam == IDC_TEST)
            {
                DrawTestPicture((const DRAWITEMSTRUCT *)lParam);
                return TRUE;
            }
            break;

        case WM_HSCROLL:
            /* A new setting starts the test over */
            g_Test.bHaveLast = FALSE;
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                    g_Settings.DtapTimePos = SliderPos(hDlg, IDC_SPEED);
                    g_Settings.DtapDistPos = SliderPos(hDlg, IDC_TOLERANCE);
                    EndDialog(hDlg, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* ---- Press and Hold Settings -------------------------------------------- */

static INT_PTR CALLBACK
HoldDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, [[maybe_unused]] LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            CheckDlgButton(hDlg, IDC_HOLDON, g_Settings.bHold ? BST_CHECKED : BST_UNCHECKED);
            InitSlider(hDlg, IDC_HOLDSPEED, g_Settings.HoldPos);
            SendMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDC_HOLDON, BN_CLICKED), 0);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_HOLDON:
                {
                    BOOL bOn = IsDlgButtonChecked(hDlg, IDC_HOLDON) == BST_CHECKED;
                    static const UINT Ids[] = { IDC_HOLDGROUP, IDC_HOLDTEXT, IDC_HOLDLABEL, IDC_HOLDSHORT,
                                                IDC_HOLDSPEED, IDC_HOLDLONG };

                    for (int i = 0; i < (int)_countof(Ids); i++)
                        EnableWindow(GetDlgItem(hDlg, Ids[i]), bOn);
                    return TRUE;
                }
                case IDOK:
                    g_Settings.bHold = IsDlgButtonChecked(hDlg, IDC_HOLDON) == BST_CHECKED;
                    g_Settings.HoldPos = SliderPos(hDlg, IDC_HOLDSPEED);
                    EndDialog(hDlg, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

/* ---- The Touch page ----------------------------------------------------- */

static VOID
InitActions(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_ACTIONS);
    static const UINT Columns[] = { IDS_COL_ACTION, IDS_COL_MOUSE };
    static const UINT Items[ACTION_COUNT][2] =
    {
        { IDS_DOUBLETAP, IDS_DOUBLECLICK },
        { IDS_HOLD, IDS_RIGHTCLICK },
    };
    WCHAR szText[96];
    RECT rc;

    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
    GetClientRect(hList, &rc);
    for (int i = 0; i < (int)_countof(Columns); i++)
    {
        LVCOLUMNW lvc = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };

        LoadStringW(g_hApplet, Columns[i], szText, _countof(szText));
        lvc.pszText = szText;
        lvc.cx = rc.right / 2;
        lvc.iSubItem = i;
        ListView_InsertColumn(hList, i, &lvc);
    }
    for (int i = 0; i < ACTION_COUNT; i++)
    {
        LVITEMW lvi = { LVIF_TEXT };

        LoadStringW(g_hApplet, Items[i][0], szText, _countof(szText));
        lvi.iItem = i;
        lvi.pszText = szText;
        ListView_InsertItem(hList, &lvi);
        LoadStringW(g_hApplet, Items[i][1], szText, _countof(szText));
        ListView_SetItemText(hList, i, 1, szText);
    }
    ListView_SetItemState(hList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

static VOID
EnableFeedback(HWND hDlg)
{
    EnableWindow(GetDlgItem(hDlg, IDC_PROJECTION), IsDlgButtonChecked(hDlg, IDC_FEEDBACK) == BST_CHECKED);
}

/* Settings... opens the dialog of the selected action */
static VOID
OpenActionSettings(HWND hDlg)
{
    int iSel = ListView_GetNextItem(GetDlgItem(hDlg, IDC_ACTIONS), -1, LVNI_SELECTED);
    TOUCHSETTINGS Before = g_Settings;
    INT_PTR Result;

    if (iSel == ACTION_DOUBLETAP)
        Result = DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_DOUBLETAP), hDlg, DoubleTapDlgProc);
    else if (iSel == ACTION_HOLD)
        Result = DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_HOLD), hDlg, HoldDlgProc);
    else
        return;
    if (Result == IDOK && memcmp(&Before, &g_Settings, sizeof(Before)))
        PropSheet_Changed(GetParent(hDlg), hDlg);
}

static INT_PTR CALLBACK
TouchPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            ULONG Visualization = CONTACTVISUALIZATION_ON;

            LoadSettings(&g_Settings);
            InitActions(hDlg);
            SystemParametersInfoW(SPI_GETCONTACTVISUALIZATION, 0, &Visualization, 0);
            CheckDlgButton(hDlg, IDC_FEEDBACK, Visualization != CONTACTVISUALIZATION_OFF ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(hDlg, IDC_PROJECTION,
                           Visualization == CONTACTVISUALIZATION_PRESENTATIONMODE ? BST_CHECKED : BST_UNCHECKED);
            EnableFeedback(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SETTINGS:
                    OpenActionSettings(hDlg);
                    break;
                case IDC_FEEDBACK:
                    EnableFeedback(hDlg);
                    PropSheet_Changed(GetParent(hDlg), hDlg);
                    break;
                case IDC_PROJECTION:
                    PropSheet_Changed(GetParent(hDlg), hDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
        {
            LPNMHDR pnmh = (LPNMHDR)lParam;

            if (pnmh->idFrom == IDC_ACTIONS)
            {
                if (pnmh->code == NM_DBLCLK)
                    OpenActionSettings(hDlg);
                else if (pnmh->code == LVN_ITEMCHANGED)
                    EnableWindow(GetDlgItem(hDlg, IDC_SETTINGS),
                                 ListView_GetNextItem(pnmh->hwndFrom, -1, LVNI_SELECTED) >= 0);
                break;
            }
            if (pnmh->code == PSN_APPLY)
            {
                ULONG Visualization = CONTACTVISUALIZATION_OFF;

                if (IsDlgButtonChecked(hDlg, IDC_FEEDBACK) == BST_CHECKED)
                {
                    Visualization = (IsDlgButtonChecked(hDlg, IDC_PROJECTION) == BST_CHECKED) ?
                                    CONTACTVISUALIZATION_PRESENTATIONMODE : CONTACTVISUALIZATION_ON;
                }
                SystemParametersInfoW(SPI_SETCONTACTVISUALIZATION, 0, &Visualization, SPIF_UPDATEINIFILE);
                SystemParametersInfoW(SPI_SETTOUCHHOLDTIME, g_Settings.bHold ? TOUCH_HOLD_MS(g_Settings.HoldPos) : 0,
                                      NULL, SPIF_UPDATEINIFILE);
                SystemParametersInfoW(SPI_SETTOUCHDOUBLETAPDISTANCE, TOUCH_DTAP_PX(g_Settings.DtapDistPos), NULL,
                                      SPIF_UPDATEINIFILE);
                /* One WM_SETTINGCHANGE for all of them: the last call sends it */
                SystemParametersInfoW(SPI_SETTOUCHDOUBLETAPTIME, TOUCH_DTAP_MS(g_Settings.DtapTimePos), NULL,
                                      SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
        }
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
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
