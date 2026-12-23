/*
 * PROJECT:     Orosi Multimedia Control Panel
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Windows-compatible communications preference page
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "mmsys.h"

#define AUDIO_PREFERENCES_KEY L"Software\\Microsoft\\Multimedia\\Audio"
#define DUCKING_VALUE_NAME L"UserDuckingPreference"

static DWORD
ReadDuckingPreference(VOID)
{
    DWORD value = 1, type, size = sizeof(value);
    HKEY key;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUDIO_PREFERENCES_KEY, 0, KEY_QUERY_VALUE, &key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(key, DUCKING_VALUE_NAME, NULL, &type, (BYTE *)&value, &size) != ERROR_SUCCESS ||
            type != REG_DWORD || value > 3)
            value = 1;
        RegCloseKey(key);
    }
    return value;
}

static BOOL
WriteDuckingPreference(DWORD value)
{
    HKEY key;
    LONG error = RegCreateKeyExW(HKEY_CURRENT_USER, AUDIO_PREFERENCES_KEY, 0, NULL, 0,
                                 KEY_SET_VALUE, NULL, &key, NULL);
    if (error != ERROR_SUCCESS)
        return FALSE;

    error = RegSetValueExW(key, DUCKING_VALUE_NAME, 0, REG_DWORD,
                           (const BYTE *)&value, sizeof(value));
    RegCloseKey(key);
    return error == ERROR_SUCCESS;
}

INT_PTR CALLBACK
CommunicationsDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            DWORD value = ReadDuckingPreference();
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, FALSE);
            CheckRadioButton(hwndDlg, IDC_COMM_MUTE, IDC_COMM_NONE,
                             IDC_COMM_MUTE + value);
            for (UINT id = IDC_COMM_MUTE; id <= IDC_COMM_NONE; ++id)
                EnableWindow(GetDlgItem(hwndDlg, id), FALSE);
            MmsysApplyDark(hwndDlg);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) >= IDC_COMM_MUTE && LOWORD(wParam) <= IDC_COMM_NONE &&
                HIWORD(wParam) == BN_CLICKED)
            {
                SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, TRUE);
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                return TRUE;
            }
            break;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_APPLY)
            {
                if (!GetWindowLongPtrW(hwndDlg, GWLP_USERDATA))
                {
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }
                DWORD value;
                for (value = 0; value < 4; value++)
                {
                    if (IsDlgButtonChecked(hwndDlg, IDC_COMM_MUTE + value) == BST_CHECKED)
                        break;
                }
                if (value == 4 || !WriteDuckingPreference(value))
                {
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                    return TRUE;
                }
                SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, FALSE);
                SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}
