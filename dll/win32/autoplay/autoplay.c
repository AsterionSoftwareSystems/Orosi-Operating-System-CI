/*
 * PROJECT:     Orosi AutoPlay
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Ask what to do with a drive that just arrived, or do what the user chose
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <strsafe.h>

#include "resource.h"

/* The values the AutoPlay Control Panel item writes, with the Windows names */
#define AUTOPLAY_KEY        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers"
#define CHOSEN_KEY          AUTOPLAY_KEY L"\\UserChosenExecuteHandlers"
#define EVENT_STORAGE       L"StorageOnArrival"
#define HANDLER_PROMPT      L"MSPromptEachTime"
#define HANDLER_OPENFOLDER  L"MSOpenFolder"
#define HANDLER_NOACTION    L"MSTakeNoAction"

static HINSTANCE g_hInstance;

typedef struct _ARRIVAL
{
    WCHAR szRoot[4];        /* "X:\" */
    PCWSTR pszChoice;       /* what the user picked in the dialog */
} ARRIVAL;

static BOOL
AutoPlayDisabled(PCWSTR pszRoot)
{
    DWORD dwDisabled = 0, dwType, cb = sizeof(dwDisabled);
    UINT uType = GetDriveTypeW(pszRoot);
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOPLAY_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, L"DisableAutoplay", NULL, &dwType, (LPBYTE)&dwDisabled, &cb) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
        {
            dwDisabled = 0;
        }
        RegCloseKey(hKey);
        if (dwDisabled)
            return TRUE;
    }
    /* The NoDriveTypeAutoRun policy turns it off per drive type */
    return uType < 32 && (SHRestricted(REST_NODRIVETYPEAUTORUN) & (1u << uType)) != 0;
}

static VOID
ReadChoice(PWSTR pszChoice, DWORD cchChoice)
{
    DWORD cb = (cchChoice - 1) * sizeof(WCHAR), dwType = 0;
    LONG lResult = ERROR_FILE_NOT_FOUND;
    HKEY hKey;

    ZeroMemory(pszChoice, cchChoice * sizeof(WCHAR));
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        lResult = RegQueryValueExW(hKey, EVENT_STORAGE, NULL, &dwType, (LPBYTE)pszChoice, &cb);
        RegCloseKey(hKey);
    }
    if (lResult != ERROR_SUCCESS || dwType != REG_SZ ||
        (wcscmp(pszChoice, HANDLER_OPENFOLDER) != 0 && wcscmp(pszChoice, HANDLER_NOACTION) != 0))
    {
        /* Ask every time unless the user chose otherwise; a handler we do not know is asked about */
        StringCchCopyW(pszChoice, cchChoice, HANDLER_PROMPT);
    }
}

static VOID
SaveChoice(PCWSTR pszChoice)
{
    HKEY hKey;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, EVENT_STORAGE, 0, REG_SZ, (const BYTE *)pszChoice,
                       (DWORD)(wcslen(pszChoice) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
}

/* Only the built-in actions run: nothing from the medium itself (autorun.inf) ever does */
static VOID
RunChoice(PCWSTR pszChoice, PCWSTR pszRoot)
{
    if (!wcscmp(pszChoice, HANDLER_OPENFOLDER))
        ShellExecuteW(NULL, L"open", pszRoot, NULL, NULL, SW_SHOWNORMAL);
}

static INT_PTR CALLBACK
AutoPlayDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    ARRIVAL *pArrival = (ARRIVAL *)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            WCHAR szLabel[MAX_PATH] = L"", szFormat[64], szTitle[MAX_PATH + 16];
            HICON hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDR_RES_1));

            pArrival = (ARRIVAL *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pArrival);
            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);

            /* "Label (X:)", or the drive alone when it has no label */
            GetVolumeInformationW(pArrival->szRoot, szLabel, _countof(szLabel), NULL, NULL, NULL, NULL, 0);
            if (szLabel[0])
            {
                LoadStringW(g_hInstance, IDS_DRIVE_LABEL, szFormat, _countof(szFormat));
                StringCchPrintfW(szTitle, _countof(szTitle), szFormat, szLabel, pArrival->szRoot[0]);
            }
            else
            {
                LoadStringW(g_hInstance, IDS_DRIVE_NOLABEL, szFormat, _countof(szFormat));
                StringCchPrintfW(szTitle, _countof(szTitle), szFormat, pArrival->szRoot[0]);
            }
            SetDlgItemTextW(hDlg, IDC_DRIVE, szTitle);

            SetForegroundWindow(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_OPENFOLDER:
                case IDC_NOACTION:
                    pArrival->pszChoice = LOWORD(wParam) == IDC_OPENFOLDER ? HANDLER_OPENFOLDER : HANDLER_NOACTION;
                    if (IsDlgButtonChecked(hDlg, IDC_ALWAYS) == BST_CHECKED)
                        SaveChoice(pArrival->pszChoice);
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

/* rundll32 autoplay.dll,AutoPlayW X:\  - the desktop runs it when a removable drive arrives */
VOID WINAPI
AutoPlayW([[maybe_unused]] HWND hwnd, [[maybe_unused]] HINSTANCE hinst, LPWSTR pszCmdLine, [[maybe_unused]] int nCmdShow)
{
    ARRIVAL Arrival = { 0 };
    WCHAR szChoice[64];
    UINT uType;

    if (!pszCmdLine)
        return;
    while (*pszCmdLine == L' ' || *pszCmdLine == L'"')
        pszCmdLine++;
    if (!((pszCmdLine[0] >= L'A' && pszCmdLine[0] <= L'Z') || (pszCmdLine[0] >= L'a' && pszCmdLine[0] <= L'z')) ||
        pszCmdLine[1] != L':')
    {
        return;
    }
    Arrival.szRoot[0] = (pszCmdLine[0] >= L'a') ? (WCHAR)(pszCmdLine[0] - L'a' + L'A') : pszCmdLine[0];
    Arrival.szRoot[1] = L':';
    Arrival.szRoot[2] = L'\\';
    Arrival.szRoot[3] = UNICODE_NULL;

    /* Removable drives and discs; fixed and network drives never play */
    uType = GetDriveTypeW(Arrival.szRoot);
    if (uType != DRIVE_REMOVABLE && uType != DRIVE_CDROM)
        return;
    /* A disc drive without a disc, or a reader without a card, has no volume to show */
    if (!GetVolumeInformationW(Arrival.szRoot, NULL, 0, NULL, NULL, NULL, NULL, 0))
        return;
    if (AutoPlayDisabled(Arrival.szRoot))
        return;

    ReadChoice(szChoice, _countof(szChoice));
    if (wcscmp(szChoice, HANDLER_PROMPT) != 0)
    {
        RunChoice(szChoice, Arrival.szRoot);
        return;
    }

    if (DialogBoxParamW(g_hInstance, MAKEINTRESOURCEW(IDD_AUTOPLAY), NULL, AutoPlayDlgProc, (LPARAM)&Arrival) == IDOK &&
        Arrival.pszChoice)
    {
        RunChoice(Arrival.pszChoice, Arrival.szRoot);
    }
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
