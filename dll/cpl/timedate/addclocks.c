/*
 * PROJECT:     ReactOS Timedate Control Panel
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/cpl/timedate/addclocks.c
 * PURPOSE:     Additional Clocks page: two optional clocks in other time zones
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 */

#include "timedate.h"

/* The same keys Windows keeps for the taskbar clock fly-out */
static const WCHAR szClocksKey[] = L"Control Panel\\TimeDate\\AdditionalClocks";
static const WCHAR szEnable[] = L"Enable";
static const WCHAR szTzRegKeyName[] = L"TzRegKeyName";
static const WCHAR szDisplayName[] = L"DisplayName";

#define CLOCK_COUNT 2
#define CLOCK_NAME_LENGTH 12

typedef struct _CLOCK_CONTROLS
{
    UINT idEnable;
    UINT idTzText;
    UINT idTz;
    UINT idNameText;
    UINT idName;
} CLOCK_CONTROLS;

static const CLOCK_CONTROLS Clocks[CLOCK_COUNT] =
{
    { IDC_CLOCK1_ENABLE, IDC_CLOCK1_TZTEXT, IDC_CLOCK1_TZ, IDC_CLOCK1_NMTEXT, IDC_CLOCK1_NAME },
    { IDC_CLOCK2_ENABLE, IDC_CLOCK2_TZTEXT, IDC_CLOCK2_TZ, IDC_CLOCK2_NMTEXT, IDC_CLOCK2_NAME },
};


static VOID
EnableClockControls(HWND hwndDlg, const CLOCK_CONTROLS *Clock)
{
    BOOL bEnable = (IsDlgButtonChecked(hwndDlg, Clock->idEnable) == BST_CHECKED);

    EnableWindow(GetDlgItem(hwndDlg, Clock->idTzText), bEnable);
    EnableWindow(GetDlgItem(hwndDlg, Clock->idTz), bEnable);
    EnableWindow(GetDlgItem(hwndDlg, Clock->idNameText), bEnable);
    EnableWindow(GetDlgItem(hwndDlg, Clock->idName), bEnable);
}


static VOID
LoadClock(HWND hwndDlg, const CLOCK_CONTROLS *Clock, UINT Index)
{
    WCHAR szKey[128], szZone[64] = L"", szName[64] = L"";
    DWORD dwEnable = 0, dwSize, dwType;
    PTIMEZONE_ENTRY Entry;
    HKEY hKey;

    StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"%s\\%u", szClocksKey, Index);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, szKey, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        dwSize = sizeof(dwEnable);
        if (RegQueryValueExW(hKey, szEnable, NULL, &dwType, (LPBYTE)&dwEnable, &dwSize) != ERROR_SUCCESS || dwType != REG_DWORD)
            dwEnable = 0;
        dwSize = sizeof(szZone) - sizeof(WCHAR);
        if (RegQueryValueExW(hKey, szTzRegKeyName, NULL, &dwType, (LPBYTE)szZone, &dwSize) != ERROR_SUCCESS || dwType != REG_SZ)
            szZone[0] = UNICODE_NULL;
        szZone[ARRAYSIZE(szZone) - 1] = UNICODE_NULL;
        dwSize = sizeof(szName) - sizeof(WCHAR);
        if (RegQueryValueExW(hKey, szDisplayName, NULL, &dwType, (LPBYTE)szName, &dwSize) != ERROR_SUCCESS || dwType != REG_SZ)
            szName[0] = UNICODE_NULL;
        szName[ARRAYSIZE(szName) - 1] = UNICODE_NULL;
        RegCloseKey(hKey);
    }

    if (!szName[0])
        LoadStringW(hApplet, IDS_CLOCK_DEFAULTNAME, szName, ARRAYSIZE(szName));

    Entry = FindTimeZoneEntryByStandardName(szZone);
    if (Entry == NULL)
        Entry = FindCurrentTimeZoneEntry();

    CheckDlgButton(hwndDlg, Clock->idEnable, dwEnable ? BST_CHECKED : BST_UNCHECKED);
    FillTimeZoneCombo(GetDlgItem(hwndDlg, Clock->idTz), Entry);
    SendDlgItemMessageW(hwndDlg, Clock->idName, EM_LIMITTEXT, CLOCK_NAME_LENGTH, 0);
    SetDlgItemTextW(hwndDlg, Clock->idName, szName);
    EnableClockControls(hwndDlg, Clock);
}


static VOID
SaveClock(HWND hwndDlg, const CLOCK_CONTROLS *Clock, UINT Index)
{
    WCHAR szKey[128], szName[64];
    DWORD dwEnable;
    PTIMEZONE_ENTRY Entry;
    HKEY hKey;

    StringCchPrintfW(szKey, ARRAYSIZE(szKey), L"%s\\%u", szClocksKey, Index);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, szKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return;

    dwEnable = (IsDlgButtonChecked(hwndDlg, Clock->idEnable) == BST_CHECKED) ? 1 : 0;
    RegSetValueExW(hKey, szEnable, 0, REG_DWORD, (LPBYTE)&dwEnable, sizeof(dwEnable));

    Entry = GetSelectedTimeZoneEntry(GetDlgItem(hwndDlg, Clock->idTz));
    if (Entry != NULL)
    {
        RegSetValueExW(hKey, szTzRegKeyName, 0, REG_SZ, (LPBYTE)Entry->StandardName,
                       (DWORD)(wcslen(Entry->StandardName) + 1) * sizeof(WCHAR));
    }

    GetDlgItemTextW(hwndDlg, Clock->idName, szName, ARRAYSIZE(szName));
    RegSetValueExW(hKey, szDisplayName, 0, REG_SZ, (LPBYTE)szName, (DWORD)(wcslen(szName) + 1) * sizeof(WCHAR));

    RegCloseKey(hKey);
}


/* Property page dialog callback */
INT_PTR CALLBACK
AddClocksPageProc(HWND hwndDlg,
                  UINT uMsg,
                  WPARAM wParam,
                  LPARAM lParam)
{
    UINT i;

    switch (uMsg)
    {
        case WM_INITDIALOG:
            CreateTimeZoneList();
            for (i = 0; i < CLOCK_COUNT; i++)
                LoadClock(hwndDlg, &Clocks[i], i + 1);
            break;

        case WM_COMMAND:
            for (i = 0; i < CLOCK_COUNT; i++)
            {
                if (LOWORD(wParam) == Clocks[i].idEnable && HIWORD(wParam) == BN_CLICKED)
                {
                    EnableClockControls(hwndDlg, &Clocks[i]);
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                }
                else if ((LOWORD(wParam) == Clocks[i].idTz && HIWORD(wParam) == CBN_SELCHANGE) ||
                         (LOWORD(wParam) == Clocks[i].idName && HIWORD(wParam) == EN_CHANGE))
                {
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                }
            }
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                for (i = 0; i < CLOCK_COUNT; i++)
                    SaveClock(hwndDlg, &Clocks[i], i + 1);
                SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;

        case WM_DESTROY:
            DestroyTimeZoneList();
            break;
    }

    return FALSE;
}
