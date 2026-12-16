/*
 * PROJECT:     Orosi AutoPlay settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: turn AutoPlay on or off and choose what it does with removable drives
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winreg.h>
#include <commctrl.h>
#include <cpl.h>

#include "resource.h"

/* The values autoplay.dll reads when a drive arrives */
#define AUTOPLAY_KEY        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers"
#define CHOSEN_KEY          AUTOPLAY_KEY L"\\UserChosenExecuteHandlers"
#define EVENT_STORAGE       L"StorageOnArrival"

/* Combo order: the handler names autoplay.dll knows */
static const PCWSTR g_Handlers[] = { L"MSPromptEachTime", L"MSOpenFolder", L"MSTakeNoAction" };
static const UINT g_HandlerNames[] = { IDS_PROMPT, IDS_OPENFOLDER, IDS_NOACTION };

static HINSTANCE g_hApplet;

static BOOL
ReadEnabled(VOID)
{
    DWORD dwDisabled = 0, dwType = 0, cb = sizeof(dwDisabled);
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOPLAY_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return TRUE;
    if (RegQueryValueExW(hKey, L"DisableAutoplay", NULL, &dwType, (LPBYTE)&dwDisabled, &cb) != ERROR_SUCCESS ||
        dwType != REG_DWORD)
    {
        dwDisabled = 0;
    }
    RegCloseKey(hKey);
    return !dwDisabled;
}

static int
ReadHandler(VOID)
{
    WCHAR szChoice[64] = L"";
    DWORD cb = sizeof(szChoice) - sizeof(WCHAR), dwType = 0;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, EVENT_STORAGE, NULL, &dwType, (LPBYTE)szChoice, &cb) != ERROR_SUCCESS ||
            dwType != REG_SZ)
        {
            szChoice[0] = UNICODE_NULL;
        }
        RegCloseKey(hKey);
    }
    for (int i = 0; i < (int)_countof(g_Handlers); i++)
    {
        if (!wcscmp(szChoice, g_Handlers[i]))
            return i;
    }
    return 0;   /* ask every time */
}

static BOOL
Save(BOOL bEnabled, int iHandler)
{
    DWORD dwDisabled = bEnabled ? 0 : 1;
    PCWSTR pszHandler = g_Handlers[(iHandler >= 0 && iHandler < (int)_countof(g_Handlers)) ? iHandler : 0];
    BOOL bOk = FALSE;
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, AUTOPLAY_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        bOk = RegSetValueExW(hKey, L"DisableAutoplay", 0, REG_DWORD, (const BYTE *)&dwDisabled,
                             sizeof(dwDisabled)) == ERROR_SUCCESS;
        RegCloseKey(hKey);
    }
    if (RegCreateKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        bOk &= RegSetValueExW(hKey, EVENT_STORAGE, 0, REG_SZ, (const BYTE *)pszHandler,
                              (DWORD)(wcslen(pszHandler) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS;
        RegCloseKey(hKey);
    }
    return bOk;
}

static VOID
EnableChoices(HWND hDlg)
{
    BOOL bOn = IsDlgButtonChecked(hDlg, IDC_USEAUTOPLAY) == BST_CHECKED;

    EnableWindow(GetDlgItem(hDlg, IDC_REMOVABLE_LABEL), bOn);
    EnableWindow(GetDlgItem(hDlg, IDC_REMOVABLE), bOn);
}

static INT_PTR CALLBACK
AutoPlayPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            WCHAR szText[128];

            for (int i = 0; i < (int)_countof(g_HandlerNames); i++)
            {
                LoadStringW(g_hApplet, g_HandlerNames[i], szText, _countof(szText));
                SendDlgItemMessageW(hDlg, IDC_REMOVABLE, CB_ADDSTRING, 0, (LPARAM)szText);
            }
            SendDlgItemMessageW(hDlg, IDC_REMOVABLE, CB_SETCURSEL, ReadHandler(), 0);
            CheckDlgButton(hDlg, IDC_USEAUTOPLAY, ReadEnabled() ? BST_CHECKED : BST_UNCHECKED);
            EnableChoices(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_USEAUTOPLAY:
                    EnableChoices(hDlg);
                    PropSheet_Changed(GetParent(hDlg), hDlg);
                    break;

                case IDC_REMOVABLE:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        PropSheet_Changed(GetParent(hDlg), hDlg);
                    break;

                case IDC_RESET:
                    /* The defaults: AutoPlay on, ask every time */
                    CheckDlgButton(hDlg, IDC_USEAUTOPLAY, BST_CHECKED);
                    SendDlgItemMessageW(hDlg, IDC_REMOVABLE, CB_SETCURSEL, 0, 0);
                    EnableChoices(hDlg);
                    PropSheet_Changed(GetParent(hDlg), hDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                if (!Save(IsDlgButtonChecked(hDlg, IDC_USEAUTOPLAY) == BST_CHECKED,
                          (int)SendDlgItemMessageW(hDlg, IDC_REMOVABLE, CB_GETCURSEL, 0, 0)))
                {
                    WCHAR szText[128], szTitle[64];

                    LoadStringW(g_hApplet, IDS_ERR_SAVE, szText, _countof(szText));
                    LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
                    MessageBoxW(hDlg, szText, szTitle, MB_OK | MB_ICONERROR);
                    /* Keep the sheet open so the choice is not lost */
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                    return TRUE;
                }
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static VOID
ShowAutoPlay(HWND hwndParent)
{
    PROPSHEETPAGEW psp;
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];

    ZeroMemory(&psp, sizeof(psp));
    psp.dwSize = sizeof(psp);
    psp.hInstance = g_hApplet;
    psp.pszTemplate = MAKEINTRESOURCEW(IDD_AUTOPLAY);
    psp.pfnDlgProc = AutoPlayPageProc;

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
            ShowAutoPlay(hwndCPl);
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
