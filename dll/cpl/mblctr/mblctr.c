/*
 * PROJECT:     Orosi Mobility Center
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: volume, battery status and power plan in one window
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <commctrl.h>
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <powrprof.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

#define TIMER_REFRESH   1

static HINSTANCE g_hApplet;

/* The built-in plans; powrprof names them in English, so they take our names */
static const GUID g_PlanBalanced = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };
static const GUID g_PlanHigh = { 0x8c5e7fda, 0xe8bf, 0x4a96, { 0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c } };
static const GUID g_PlanSaver = { 0xa1841308, 0x3541, 0x4fab, { 0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a } };
static IAudioEndpointVolume *g_pVolume;
static GUID g_Plans[16];
static UINT g_cPlans;

/* ---- Volume -------------------------------------------------------------- */

static VOID
OpenVolume(VOID)
{
    IMMDeviceEnumerator *pEnum = NULL;
    IMMDevice *pDevice = NULL;

    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IMMDeviceEnumerator, (void **)&pEnum)))
        return;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(pEnum, eRender, eMultimedia, &pDevice)))
    {
        IMMDevice_Activate(pDevice, &IID_IAudioEndpointVolume, CLSCTX_INPROC_SERVER, NULL, (void **)&g_pVolume);
        IMMDevice_Release(pDevice);
    }
    IMMDeviceEnumerator_Release(pEnum);
}

static VOID
ShowVolume(HWND hDlg)
{
    float Level = 0.0f;
    BOOL bMute = FALSE;
    BOOL bLevel = g_pVolume && SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(g_pVolume, &Level));
    BOOL bHasMute = g_pVolume && SUCCEEDED(IAudioEndpointVolume_GetMute(g_pVolume, &bMute));

    /* Without an output device the tile says so; its controls stay off */
    EnableWindow(GetDlgItem(hDlg, IDC_VOLUME), bLevel);
    EnableWindow(GetDlgItem(hDlg, IDC_MUTE), bHasMute);
    ShowWindow(GetDlgItem(hDlg, IDC_NOAUDIO), bLevel ? SW_HIDE : SW_SHOW);
    if (bLevel)
        SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETPOS, TRUE, (LPARAM)(Level * 100.0f + 0.5f));
    CheckDlgButton(hDlg, IDC_MUTE, bMute ? BST_CHECKED : BST_UNCHECKED);
}

/* ---- Battery and plan ---------------------------------------------------- */

static VOID
ShowBattery(HWND hDlg)
{
    SYSTEM_POWER_STATUS Status;
    WCHAR szFormat[128], szText[160];
    UINT idText;

    if (!GetSystemPowerStatus(&Status) || (Status.BatteryFlag & 128) || Status.BatteryFlag == 255)
    {
        idText = Status.ACLineStatus == 1 ? IDS_NOBATTERY_AC : IDS_NOBATTERY;
        LoadStringW(g_hApplet, idText, szText, _countof(szText));
    }
    else
    {
        if (Status.BatteryFlag & 8)
            idText = IDS_BATTERY_CHARGING;
        else if (Status.ACLineStatus == 1)
            idText = IDS_BATTERY_PLUGGED;
        else
            idText = IDS_BATTERY_DISCHARGING;
        LoadStringW(g_hApplet, idText, szFormat, _countof(szFormat));
        StringCchPrintfW(szText, _countof(szText), szFormat,
                         Status.BatteryLifePercent <= 100 ? Status.BatteryLifePercent : 0);
    }
    SetDlgItemTextW(hDlg, IDC_BATTERY, szText);
}

static VOID
FillPlans(HWND hDlg)
{
    HWND hCombo = GetDlgItem(hDlg, IDC_PLAN);
    GUID *pActive = NULL;

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    g_cPlans = 0;
    PowerGetActiveScheme(NULL, &pActive);
    for (ULONG i = 0; g_cPlans < _countof(g_Plans); i++)
    {
        DWORD cb = sizeof(GUID);
        WCHAR szName[128];
        DWORD cbName = sizeof(szName);
        int iItem;

        if (PowerEnumerate(NULL, NULL, NULL, ACCESS_SCHEME, i, (UCHAR *)&g_Plans[g_cPlans], &cb) != ERROR_SUCCESS)
            break;
        if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanBalanced))
            LoadStringW(g_hApplet, IDS_PLAN_BALANCED, szName, _countof(szName));
        else if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanHigh))
            LoadStringW(g_hApplet, IDS_PLAN_HIGH, szName, _countof(szName));
        else if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanSaver))
            LoadStringW(g_hApplet, IDS_PLAN_SAVER, szName, _countof(szName));
        else if (PowerReadFriendlyName(NULL, &g_Plans[g_cPlans], NULL, NULL, (UCHAR *)szName, &cbName) != ERROR_SUCCESS)
            continue;     /* a plan of the user keeps the name it was given */
        iItem = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szName);
        if (iItem < 0)
            continue;
        SendMessageW(hCombo, CB_SETITEMDATA, iItem, g_cPlans);
        if (pActive && IsEqualGUID(pActive, &g_Plans[g_cPlans]))
            SendMessageW(hCombo, CB_SETCURSEL, iItem, 0);
        g_cPlans++;
    }
    if (pActive)
        LocalFree(pActive);
    EnableWindow(hCombo, g_cPlans > 0);
}

/* ---- Window -------------------------------------------------------------- */

static INT_PTR CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));

            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETPAGESIZE, 0, 10);
            OpenVolume();
            ShowVolume(hDlg);
            ShowBattery(hDlg);
            FillPlans(hDlg);
            SetTimer(hDlg, TIMER_REFRESH, 5000, NULL);
            return TRUE;
        }

        case WM_HSCROLL:
            if ((HWND)lParam == GetDlgItem(hDlg, IDC_VOLUME) && g_pVolume)
            {
                int Pos = (int)SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_GETPOS, 0, 0);

                IAudioEndpointVolume_SetMasterVolumeLevelScalar(g_pVolume, Pos / 100.0f, NULL);
            }
            break;

        case WM_TIMER:
            if (wParam == TIMER_REFRESH)
            {
                ShowBattery(hDlg);
                /* Another program may have moved the volume meanwhile */
                if (GetFocus() != GetDlgItem(hDlg, IDC_VOLUME))
                    ShowVolume(hDlg);
            }
            break;

        case WM_POWERBROADCAST:
            ShowBattery(hDlg);
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MUTE:
                    if (g_pVolume)
                        IAudioEndpointVolume_SetMute(g_pVolume, IsDlgButtonChecked(hDlg, IDC_MUTE) == BST_CHECKED, NULL);
                    ShowVolume(hDlg);
                    return TRUE;

                case IDC_PLAN:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                    {
                        int iSel = (int)SendDlgItemMessageW(hDlg, IDC_PLAN, CB_GETCURSEL, 0, 0);
                        LRESULT iPlan = SendDlgItemMessageW(hDlg, IDC_PLAN, CB_GETITEMDATA, iSel, 0);

                        if (iSel >= 0 && iPlan >= 0 && (UINT)iPlan < g_cPlans)
                            PowerSetActiveScheme(NULL, &g_Plans[iPlan]);
                        FillPlans(hDlg);
                    }
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            KillTimer(hDlg, TIMER_REFRESH);
            if (g_pVolume)
            {
                IAudioEndpointVolume_Release(g_pVolume);
                g_pVolume = NULL;
            }
            break;
    }
    return FALSE;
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
        {
            HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

            DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_MAIN), hwndCPl, MainDlgProc);
            if (SUCCEEDED(hrInit))
                CoUninitialize();
            break;
        }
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
