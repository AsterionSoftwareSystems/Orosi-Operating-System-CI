/*
 * PROJECT:     ReactOS Timedate Control Panel
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/cpl/timedate/dateandtime.c
 * PURPOSE:     Date and Time page and the Date and Time Settings dialog
 * COPYRIGHT:   Copyright 2004-2007 Eric Kohl
 *              Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 *              Copyright 2006 Thomas Weidenmueller <w3seek@reactos.com>
 *              Copyright 2026 Leeway Open Software
 *
 */

#include "timedate.h"

static WNDPROC pOldWndProc = NULL;

/* HKCU value behind "Notify me when the clock changes" (Windows keeps it here) */
static const WCHAR szDateTimeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\DateTime";
static const WCHAR szDstNotification[] = L"DstNotification";

BOOL
SystemSetLocalTime(LPSYSTEMTIME lpSystemTime)
{
    HANDLE hToken;
    DWORD PrevSize;
    TOKEN_PRIVILEGES priv, previouspriv;
    BOOL Ret = FALSE;

    /*
     * Enable the SeSystemtimePrivilege privilege
     */

    if (OpenProcessToken(GetCurrentProcess(),
                         TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY,
                         &hToken))
    {
        priv.PrivilegeCount = 1;
        priv.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

        if (LookupPrivilegeValueW(NULL,
                                  SE_SYSTEMTIME_NAME,
                                  &priv.Privileges[0].Luid))
        {
            if (AdjustTokenPrivileges(hToken,
                                      FALSE,
                                      &priv,
                                      sizeof(previouspriv),
                                      &previouspriv,
                                      &PrevSize) &&
                GetLastError() == ERROR_SUCCESS)
            {
                /*
                 * We successfully enabled it, we're permitted to change the time.
                 * Call SetLocalTime twice to ensure correct results.
                 */
                Ret = SetLocalTime(lpSystemTime) &&
                      SetLocalTime(lpSystemTime);

                /*
                 * For the sake of security, restore the previous status again
                 */
                if (previouspriv.PrivilegeCount > 0)
                {
                    AdjustTokenPrivileges(hToken,
                                          FALSE,
                                          &previouspriv,
                                          0,
                                          NULL,
                                          0);
                }
            }
        }
        CloseHandle(hToken);
    }

    return Ret;
}


/* ---------------------------------------------------------------------------
 * Date and Time Settings dialog: calendar on the left, clock and time on the right
 */

static VOID
FillMonthsComboBox(HWND hCombo)
{
    SYSTEMTIME LocalDate = {0};
    WCHAR szBuf[64];
    INT i;
    UINT Month;

    GetLocalTime(&LocalDate);

    SendMessageW(hCombo,
                 CB_RESETCONTENT,
                 0,
                 0);

    for (Month = 1;
         Month <= 13;
         Month++)
    {
        i = GetLocaleInfoW(LOCALE_USER_DEFAULT,
                           ((Month < 13) ? LOCALE_SMONTHNAME1 + Month - 1 : LOCALE_SMONTHNAME13),
                           szBuf,
                           sizeof(szBuf) / sizeof(szBuf[0]));
        if (i > 1)
        {
            i = (INT)SendMessageW(hCombo,
                                  CB_ADDSTRING,
                                  0,
                                  (LPARAM)szBuf);
            if (i != CB_ERR)
            {
                SendMessageW(hCombo,
                             CB_SETITEMDATA,
                             (WPARAM)i,
                             Month);

                if (Month == (UINT)LocalDate.wMonth)
                {
                    SendMessageW(hCombo,
                                 CB_SETCURSEL,
                                 (WPARAM)i,
                                 0);
                }
            }
        }
    }
}


static WORD
GetCBSelectedMonth(HWND hCombo)
{
    INT i;
    WORD Ret = (WORD)-1;

    i = (INT)SendMessageW(hCombo,
                          CB_GETCURSEL,
                          0,
                          0);
    if (i != CB_ERR)
    {
        i = (INT)SendMessageW(hCombo,
                              CB_GETITEMDATA,
                              (WPARAM)i,
                              0);

        if (i >= 1 && i <= 13)
            Ret = (WORD)i;
    }

    return Ret;
}


static VOID
ChangeMonthCalDate(HWND hMonthCal,
                   WORD Day,
                   WORD Month,
                   WORD Year)
{
    SendMessageW(hMonthCal,
                 MCCM_SETDATE,
                 MAKEWPARAM(Day,
                            Month),
                 MAKELPARAM(Year,
                            0));
}


static INT_PTR CALLBACK
DTPProc(HWND hwnd,
        UINT uMsg,
        WPARAM wParam,
        LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_KEYDOWN:
            /* Stop the timer when the user is about to change the time */
            if ((wParam != VK_LEFT) & (wParam != VK_RIGHT))
                KillTimer(GetParent(hwnd), ID_TIMER);
            break;
    }

    return CallWindowProcW(pOldWndProc, hwnd, uMsg, wParam, lParam);
}


static BOOL
ApplyDateTimeSettings(HWND hwnd)
{
    SYSTEMTIME Time;

    if (DateTime_GetSystemtime(GetDlgItem(hwnd, IDC_TIMEPICKER), &Time) != GDT_VALID ||
        !SendMessageW(GetDlgItem(hwnd, IDC_MONTHCALENDAR), MCCM_GETDATE, (WPARAM)&Time, 0))
    {
        return FALSE;
    }

    if (!SystemSetLocalTime(&Time))
    {
        DisplayWin32Error(GetLastError());
        return FALSE;
    }

    /* Broadcast the time change message */
    SendMessageW(HWND_BROADCAST, WM_TIMECHANGE, 0, 0);
    return TRUE;
}


static INT_PTR CALLBACK
DateTimeSettingsDlgProc(HWND hwndDlg,
                        UINT uMsg,
                        WPARAM wParam,
                        LPARAM lParam)
{
    SYSTEMTIME st;
    GetLocalTime(&st);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            FillMonthsComboBox(GetDlgItem(hwndDlg, IDC_MONTHCB));

            /* Set range and current year */
            SendMessageW(GetDlgItem(hwndDlg, IDC_YEAR), UDM_SETRANGE, 0, MAKELONG ((short) 9999, (short) 1900));
            SendMessageW(GetDlgItem(hwndDlg, IDC_YEAR), UDM_SETPOS, 0, MAKELONG( (short) st.wYear, 0));

            pOldWndProc = (WNDPROC)SetWindowLongPtrW(GetDlgItem(hwndDlg, IDC_TIMEPICKER), GWLP_WNDPROC, (LONG_PTR)DTPProc);

            SetTimer(hwndDlg, ID_TIMER, 1000 - st.wMilliseconds, NULL);
            return TRUE;

        case WM_TIMER:
            SendMessageW(GetDlgItem(hwndDlg, IDC_TIMEPICKER), DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM) &st);

            // Reset timeout.
            SetTimer(hwndDlg, ID_TIMER, 1000 - st.wMilliseconds, NULL);
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MONTHCB:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                    {
                        ChangeMonthCalDate(GetDlgItem(hwndDlg, IDC_MONTHCALENDAR),
                                           (WORD) -1,
                                           GetCBSelectedMonth((HWND)lParam),
                                           (WORD) -1);
                    }
                    break;

                case IDOK:
                    if (ApplyDateTimeSettings(hwndDlg))
                        EndDialog(hwndDlg, IDOK);
                    break;

                case IDCANCEL:
                    EndDialog(hwndDlg, IDCANCEL);
                    break;
            }
            break;

        case WM_CTLCOLORSTATIC:
            if ((HWND)lParam == GetDlgItem(hwndDlg, IDC_YEARTEXT))
                return (INT_PTR)GetSysColorBrush(COLOR_WINDOW);
            break;

        case WM_NOTIFY:
        {
            LPNMHDR lpnm = (LPNMHDR)lParam;

            switch (lpnm->idFrom)
            {
                case IDC_YEAR:
                    if (lpnm->code == UDN_DELTAPOS)
                    {
                        SHORT wYear;
                        LPNMUPDOWN updown = (LPNMUPDOWN)lpnm;
                        wYear = (SHORT)SendMessageW(GetDlgItem(hwndDlg, IDC_YEAR), UDM_GETPOS, 0, 0);
                        ChangeMonthCalDate(GetDlgItem(hwndDlg, IDC_MONTHCALENDAR),
                                           (WORD) -1,
                                           (WORD) -1,
                                           (WORD) (wYear + updown->iDelta));
                    }
                    break;

                case IDC_TIMEPICKER:
                    if (lpnm->code == DTN_DATETIMECHANGE)
                    {
                        /* Stop the timer: the user is editing the time */
                        KillTimer(hwndDlg, ID_TIMER);

                        /* Tell the clock to stop ticking */
                        SendDlgItemMessageW(hwndDlg, IDC_CLOCKWND, CLM_STOPCLOCK, 0, 0);
                    }
                    break;

                case IDC_MONTHCALENDAR:
                    if (lpnm->code == MCCN_AUTOUPDATE)
                        FillMonthsComboBox(GetDlgItem(hwndDlg, IDC_MONTHCB));
                    break;
            }
            break;
        }

        case WM_DESTROY:
            KillTimer(hwndDlg, ID_TIMER);
            break;
    }

    return FALSE;
}


BOOL
ShowDateTimeSettingsDialog(HWND hwndParent)
{
    return DialogBoxW(hApplet, MAKEINTRESOURCEW(IDD_DATETIMESETTINGS), hwndParent, DateTimeSettingsDlgProc) == IDOK;
}


/* ---------------------------------------------------------------------------
 * Date and Time page: clock, current date and time, time zone and daylight saving
 */

static BOOL
GetDstNotification(VOID)
{
    HKEY hKey;
    DWORD dwValue = 1, dwSize = sizeof(dwValue), dwType;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, szDateTimeKey, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, szDstNotification, NULL, &dwType, (LPBYTE)&dwValue, &dwSize) != ERROR_SUCCESS ||
            dwType != REG_DWORD)
        {
            dwValue = 1;
        }
        RegCloseKey(hKey);
    }

    return dwValue != 0;
}


static VOID
SetDstNotification(BOOL bEnable)
{
    HKEY hKey;
    DWORD dwValue = bEnable ? 1 : 0;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, szDateTimeKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, szDstNotification, 0, REG_DWORD, (LPBYTE)&dwValue, sizeof(dwValue));
        RegCloseKey(hKey);
    }
}


static VOID
UpdateDateTimeText(HWND hwndDlg)
{
    SYSTEMTIME st;
    WCHAR szBuffer[128];

    GetLocalTime(&st);

    if (GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &st, NULL, szBuffer, ARRAYSIZE(szBuffer)))
        SetDlgItemTextW(hwndDlg, IDC_DATEVALUE, szBuffer);

    if (GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, NULL, szBuffer, ARRAYSIZE(szBuffer)))
        SetDlgItemTextW(hwndDlg, IDC_TIMEVALUE, szBuffer);
}


static VOID
UpdateTimeZoneText(HWND hwndDlg)
{
    TIME_ZONE_INFORMATION TimeZoneInfo;
    PTIMEZONE_ENTRY Entry;
    WCHAR szBuffer[512];
    BOOL bDaylight;

    Entry = FindCurrentTimeZoneEntry();
    if (Entry != NULL)
    {
        SetDlgItemTextW(hwndDlg, IDC_TIMEZONENAME, Entry->Description);
    }
    else if (GetTimeZoneInformation(&TimeZoneInfo) != TIME_ZONE_ID_INVALID && TimeZoneInfo.StandardName[0])
    {
        SetDlgItemTextW(hwndDlg, IDC_TIMEZONENAME, TimeZoneInfo.StandardName);
    }
    else
    {
        LoadStringW(hApplet, IDS_TIMEZONEUNKNOWN, szBuffer, ARRAYSIZE(szBuffer));
        SetDlgItemTextW(hwndDlg, IDC_TIMEZONENAME, szBuffer);
    }

    GetDaylightSavingText(szBuffer, ARRAYSIZE(szBuffer));
    SetDlgItemTextW(hwndDlg, IDC_DSTTEXT, szBuffer);

    /* The clock change notice only makes sense where the clock changes */
    bDaylight = TimeZoneObservesDaylight() && GetAutoDaylight();
    EnableWindow(GetDlgItem(hwndDlg, IDC_DSTNOTIFY), bDaylight);
}


/* Property page dialog callback */
INT_PTR CALLBACK
DateTimePageProc(HWND hwndDlg,
                 UINT uMsg,
                 WPARAM wParam,
                 LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            SYSTEMTIME st;

            CreateTimeZoneList();

            /* Changing the time needs the privilege: shield like Windows */
            Button_SetElevationRequiredState(GetDlgItem(hwndDlg, IDC_CHANGEDATETIME), TRUE);

            CheckDlgButton(hwndDlg, IDC_DSTNOTIFY, GetDstNotification() ? BST_CHECKED : BST_UNCHECKED);

            UpdateDateTimeText(hwndDlg);
            UpdateTimeZoneText(hwndDlg);

            GetLocalTime(&st);
            SetTimer(hwndDlg, ID_TIMER, 1000 - st.wMilliseconds, NULL);
            break;
        }

        case WM_TIMER:
        {
            SYSTEMTIME st;

            UpdateDateTimeText(hwndDlg);
            GetLocalTime(&st);
            SetTimer(hwndDlg, ID_TIMER, 1000 - st.wMilliseconds, NULL);
            break;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_CHANGEDATETIME:
                    if (HIWORD(wParam) == BN_CLICKED)
                    {
                        if (ShowDateTimeSettingsDialog(GetParent(hwndDlg)))
                        {
                            UpdateDateTimeText(hwndDlg);
                            UpdateTimeZoneText(hwndDlg);
                        }
                    }
                    break;

                case IDC_CHANGETIMEZONE:
                    if (HIWORD(wParam) == BN_CLICKED)
                    {
                        if (ShowTimeZoneSettingsDialog(GetParent(hwndDlg)))
                        {
                            UpdateDateTimeText(hwndDlg);
                            UpdateTimeZoneText(hwndDlg);
                        }
                    }
                    break;

                case IDC_DSTNOTIFY:
                    if (HIWORD(wParam) == BN_CLICKED)
                        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
        {
            LPNMHDR lpnm = (LPNMHDR)lParam;

            switch (lpnm->code)
            {
                case PSN_SETACTIVE:
                    UpdateDateTimeText(hwndDlg);
                    UpdateTimeZoneText(hwndDlg);
                    break;

                case PSN_APPLY:
                    SetDstNotification(IsDlgButtonChecked(hwndDlg, IDC_DSTNOTIFY) == BST_CHECKED);
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
            }
            break;
        }

        case WM_TIMECHANGE:
            UpdateDateTimeText(hwndDlg);
            UpdateTimeZoneText(hwndDlg);
            break;

        case WM_DESTROY:
            KillTimer(hwndDlg, ID_TIMER);
            DestroyTimeZoneList();
            break;
    }

    return FALSE;
}
