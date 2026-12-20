/*
 * PROJECT:     ReactOS Timedate Control Panel
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/cpl/timedate/timezone.c
 * PURPOSE:     Time zone list, daylight saving text and the Time Zone Settings dialog
 * COPYRIGHT:   Copyright 2004-2005 Eric Kohl
 *              Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 *              Copyright 2006 Christoph v. Wittich <Christoph@ActiveVB.de>
 *              Copyright 2026 Leeway Open Software
 *
 */

#include "timedate.h"

static PTIMEZONE_ENTRY TimeZoneListHead = NULL;
static PTIMEZONE_ENTRY TimeZoneListTail = NULL;
static LONG TimeZoneListUsers = 0;


/* ---------------------------------------------------------------------------
 * List of the time zones in the registry, sorted by bias then name
 */

static
PTIMEZONE_ENTRY
GetLargerTimeZoneEntry(
    LONG Bias,
    LPWSTR lpDescription)
{
    PTIMEZONE_ENTRY Entry;

    Entry = TimeZoneListHead;
    while (Entry != NULL)
    {
        if (Entry->TimezoneInfo.Bias < Bias)
            return Entry;
        if (Entry->TimezoneInfo.Bias == Bias)
        {
            if (_wcsicmp(Entry->Description, lpDescription) > 0)
                return Entry;
        }

        Entry = Entry->Next;
    }

    return NULL;
}

static LONG
RetrieveTimeZone(
    IN HKEY hZoneKey,
    IN PVOID Context)
{
    LONG lError;
    PTIMEZONE_ENTRY Entry;
    PTIMEZONE_ENTRY Current;
    ULONG DescriptionSize;
    ULONG StandardNameSize;
    ULONG DaylightNameSize;

    Entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(TIMEZONE_ENTRY));
    if (Entry == NULL)
    {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    DescriptionSize  = sizeof(Entry->Description);
    StandardNameSize = sizeof(Entry->StandardName);
    DaylightNameSize = sizeof(Entry->DaylightName);

    lError = QueryTimeZoneData(hZoneKey,
                               NULL,
                               &Entry->TimezoneInfo,
                               Entry->Description,
                               &DescriptionSize,
                               Entry->StandardName,
                               &StandardNameSize,
                               Entry->DaylightName,
                               &DaylightNameSize);
    if (lError != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, Entry);
        return lError;
    }

    if (TimeZoneListHead == NULL &&
        TimeZoneListTail == NULL)
    {
        Entry->Prev = NULL;
        Entry->Next = NULL;
        TimeZoneListHead = Entry;
        TimeZoneListTail = Entry;
    }
    else
    {
        Current = GetLargerTimeZoneEntry(Entry->TimezoneInfo.Bias, Entry->Description);
        if (Current != NULL)
        {
            if (Current == TimeZoneListHead)
            {
                /* Prepend to head */
                Entry->Prev = NULL;
                Entry->Next = TimeZoneListHead;
                TimeZoneListHead->Prev = Entry;
                TimeZoneListHead = Entry;
            }
            else
            {
                /* Insert before current */
                Entry->Prev = Current->Prev;
                Entry->Next = Current;
                Current->Prev->Next = Entry;
                Current->Prev = Entry;
            }
        }
        else
        {
            /* Append to tail */
            Entry->Prev = TimeZoneListTail;
            Entry->Next = NULL;
            TimeZoneListTail->Next = Entry;
            TimeZoneListTail = Entry;
        }
    }

    return ERROR_SUCCESS;
}

/* The pages and dialogs share one list; the last user frees it */
VOID
CreateTimeZoneList(VOID)
{
    if (TimeZoneListUsers++ == 0)
        EnumerateTimeZoneList(RetrieveTimeZone, NULL);
}

VOID
DestroyTimeZoneList(VOID)
{
    PTIMEZONE_ENTRY Entry;

    if (TimeZoneListUsers == 0 || --TimeZoneListUsers > 0)
        return;

    while (TimeZoneListHead != NULL)
    {
        Entry = TimeZoneListHead;

        TimeZoneListHead = Entry->Next;
        if (TimeZoneListHead != NULL)
        {
            TimeZoneListHead->Prev = NULL;
        }

        HeapFree(GetProcessHeap(), 0, Entry);
    }

    TimeZoneListTail = NULL;
}


PTIMEZONE_ENTRY
FindTimeZoneEntryByStandardName(LPCWSTR StandardName)
{
    PTIMEZONE_ENTRY Entry;

    if (StandardName == NULL || !*StandardName)
        return NULL;

    for (Entry = TimeZoneListHead; Entry != NULL; Entry = Entry->Next)
    {
        if (wcscmp(Entry->StandardName, StandardName) == 0)
            return Entry;
    }

    return NULL;
}


PTIMEZONE_ENTRY
FindCurrentTimeZoneEntry(VOID)
{
    TIME_ZONE_INFORMATION TimeZoneInfo;
    PTIMEZONE_ENTRY Entry;

    if (GetTimeZoneInformation(&TimeZoneInfo) == TIME_ZONE_ID_INVALID)
        return NULL;

    /* Compare by name first, then by the dates and biases */
    Entry = FindTimeZoneEntryByStandardName(TimeZoneInfo.StandardName);
    if (Entry != NULL)
        return Entry;

    for (Entry = TimeZoneListHead; Entry != NULL; Entry = Entry->Next)
    {
        if ((Entry->TimezoneInfo.Bias == TimeZoneInfo.Bias) &&
            (Entry->TimezoneInfo.StandardBias == TimeZoneInfo.StandardBias) &&
            (Entry->TimezoneInfo.DaylightBias == TimeZoneInfo.DaylightBias) &&
            (memcmp(&Entry->TimezoneInfo.StandardDate, &TimeZoneInfo.StandardDate, sizeof(SYSTEMTIME)) == 0) &&
            (memcmp(&Entry->TimezoneInfo.DaylightDate, &TimeZoneInfo.DaylightDate, sizeof(SYSTEMTIME)) == 0))
        {
            return Entry;
        }
    }

    return NULL;
}


VOID
FillTimeZoneCombo(HWND hwndCombo, PTIMEZONE_ENTRY Select)
{
    PTIMEZONE_ENTRY Entry;
    DWORD dwCount;
    DWORD dwIndex = 0;

    SendMessageW(hwndCombo, CB_RESETCONTENT, 0, 0);

    for (Entry = TimeZoneListHead; Entry != NULL; Entry = Entry->Next)
    {
        dwCount = (DWORD)SendMessageW(hwndCombo, CB_ADDSTRING, 0, (LPARAM)Entry->Description);
        if (dwCount == CB_ERR || dwCount == CB_ERRSPACE)
            continue;

        SendMessageW(hwndCombo, CB_SETITEMDATA, dwCount, (LPARAM)Entry);
        if (Entry == Select)
            dwIndex = dwCount;
    }

    SendMessageW(hwndCombo, CB_SETCURSEL, (WPARAM)dwIndex, 0);
}


PTIMEZONE_ENTRY
GetSelectedTimeZoneEntry(HWND hwndCombo)
{
    LRESULT lIndex, lData;

    lIndex = SendMessageW(hwndCombo, CB_GETCURSEL, 0, 0);
    if (lIndex == CB_ERR)
        return NULL;

    lData = SendMessageW(hwndCombo, CB_GETITEMDATA, (WPARAM)lIndex, 0);
    if (lData == CB_ERR)
        return NULL;

    return (PTIMEZONE_ENTRY)lData;
}


static BOOL
HasDaylightSaving(PTIMEZONE_ENTRY Entry)
{
    /* If StandardDate.wMonth is 0, DST does not apply to this timezone */
    return (Entry != NULL && Entry->TimezoneInfo.StandardDate.wMonth != 0);
}


BOOL
TimeZoneObservesDaylight(VOID)
{
    TIME_ZONE_INFORMATION TimeZoneInfo;

    if (GetTimeZoneInformation(&TimeZoneInfo) == TIME_ZONE_ID_INVALID)
        return FALSE;

    return TimeZoneInfo.StandardDate.wMonth != 0;
}


static VOID
EntryToTimeZoneInformation(PTIMEZONE_ENTRY Entry, BOOL bAutoDaylight, LPTIME_ZONE_INFORMATION TimeZoneInformation)
{
    ZeroMemory(TimeZoneInformation, sizeof(*TimeZoneInformation));

    wcscpy(TimeZoneInformation->StandardName, Entry->StandardName);
    wcscpy(TimeZoneInformation->DaylightName, Entry->DaylightName);

    TimeZoneInformation->Bias = Entry->TimezoneInfo.Bias;
    TimeZoneInformation->StandardBias = Entry->TimezoneInfo.StandardBias;
    TimeZoneInformation->DaylightBias = Entry->TimezoneInfo.DaylightBias;

    memcpy(&TimeZoneInformation->StandardDate, &Entry->TimezoneInfo.StandardDate, sizeof(SYSTEMTIME));
    memcpy(&TimeZoneInformation->DaylightDate, &Entry->TimezoneInfo.DaylightDate, sizeof(SYSTEMTIME));

    if (!bAutoDaylight)
    {
        /* Without automatic adjustment the zone stays on standard time */
        TimeZoneInformation->StandardDate.wMonth = 0;
        TimeZoneInformation->DaylightDate.wMonth = 0;
        TimeZoneInformation->DaylightBias = 0;
    }
}


static VOID
SetLocalTimeZone(PTIMEZONE_ENTRY Entry, BOOL bAutoDaylight)
{
    TIME_ZONE_INFORMATION TimeZoneInformation;
    DYNAMIC_TIME_ZONE_INFORMATION DynamicInformation;

    if (Entry == NULL)
        return;

    /* Without automatic adjustment the zone is saved on standard time (no transition dates) */
    EntryToTimeZoneInformation(Entry, bAutoDaylight, &TimeZoneInformation);

    /*
     * Windows model: save the zone with its key under Time Zones (the key name is the zone's
     * standard name) and the DynamicDaylightTimeDisabled flag, so TimeZoneKeyName follows the
     * selection. The kernel part needs SeTimeZonePrivilege.
     */
    ZeroMemory(&DynamicInformation, sizeof(DynamicInformation));
    DynamicInformation.Bias = TimeZoneInformation.Bias;
    StringCchCopyW(DynamicInformation.StandardName, ARRAYSIZE(DynamicInformation.StandardName), TimeZoneInformation.StandardName);
    DynamicInformation.StandardDate = TimeZoneInformation.StandardDate;
    DynamicInformation.StandardBias = TimeZoneInformation.StandardBias;
    StringCchCopyW(DynamicInformation.DaylightName, ARRAYSIZE(DynamicInformation.DaylightName), TimeZoneInformation.DaylightName);
    DynamicInformation.DaylightDate = TimeZoneInformation.DaylightDate;
    DynamicInformation.DaylightBias = TimeZoneInformation.DaylightBias;
    StringCchCopyW(DynamicInformation.TimeZoneKeyName, ARRAYSIZE(DynamicInformation.TimeZoneKeyName), Entry->StandardName);
    DynamicInformation.DynamicDaylightTimeDisabled = !bAutoDaylight;

    if (!SetDynamicTimeZoneInformation(&DynamicInformation) &&
        (GetLastError() == ERROR_PRIVILEGE_NOT_HELD || !SetTimeZoneInformation(&TimeZoneInformation)))
    {
        /* No key of that name (a zone whose key differs from its standard name) falls back above */
        DisplayWin32Error(GetLastError());
        return;
    }

    /* Broadcast the time change message */
    SendMessageW(HWND_BROADCAST, WM_TIMECHANGE, 0, 0);
}


/* ---------------------------------------------------------------------------
 * Daylight saving sentence of the Date and Time page
 */

static WORD
DaysInMonth(WORD wYear, WORD wMonth)
{
    static const WORD Days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (wMonth == 2 && ((wYear % 4 == 0 && wYear % 100 != 0) || wYear % 400 == 0))
        return 29;
    return Days[wMonth - 1];
}

static BOOL
SystemTimeToUInt64(const SYSTEMTIME *st, ULONGLONG *Value)
{
    FILETIME ft;

    if (!SystemTimeToFileTime(st, &ft))
        return FALSE;
    *Value = ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return TRUE;
}

/* Resolves a transition rule (wYear == 0: the wDay-th wDayOfWeek of wMonth, 5 = last) for a year */
static BOOL
ResolveTransition(const SYSTEMTIME *Rule, WORD wYear, SYSTEMTIME *Result)
{
    SYSTEMTIME First;
    FILETIME ft;
    WORD wDay, wLast;

    if (Rule->wMonth < 1 || Rule->wMonth > 12)
        return FALSE;

    ZeroMemory(Result, sizeof(*Result));
    Result->wYear = Rule->wYear ? Rule->wYear : wYear;
    Result->wMonth = Rule->wMonth;
    Result->wHour = Rule->wHour;
    Result->wMinute = Rule->wMinute;

    if (Rule->wYear)
    {
        Result->wDay = Rule->wDay;
        return TRUE;
    }

    /* Day of the week of the first day of the month */
    ZeroMemory(&First, sizeof(First));
    First.wYear = Result->wYear;
    First.wMonth = Result->wMonth;
    First.wDay = 1;
    if (!SystemTimeToFileTime(&First, &ft) || !FileTimeToSystemTime(&ft, &First))
        return FALSE;

    wDay = 1 + ((Rule->wDayOfWeek + 7 - First.wDayOfWeek) % 7) + (Rule->wDay - 1) * 7;
    wLast = DaysInMonth(Result->wYear, Result->wMonth);
    while (wDay > wLast)
        wDay -= 7;
    Result->wDay = wDay;
    return TRUE;
}

VOID
GetDaylightSavingText(LPWSTR Buffer, SIZE_T Count)
{
    TIME_ZONE_INFORMATION TimeZoneInfo;
    SYSTEMTIME Now, Transition;
    const SYSTEMTIME *Rule;
    ULONGLONG ullNow, ullTransition;
    WCHAR szFormat[256], szDate[128], szTime[64];
    DWORD dwId;
    LONG lDiff;
    UINT uHours;
    BOOL bEnds;

    Buffer[0] = UNICODE_NULL;

    if (!GetAutoDaylight())
    {
        /* Saved on standard time: the zone's own rules say whether it has daylight time at all */
        DYNAMIC_TIME_ZONE_INFORMATION Dynamic;
        TIME_ZONE_INFORMATION Rules;

        GetLocalTime(&Now);
        if (GetDynamicTimeZoneInformation(&Dynamic) != TIME_ZONE_ID_INVALID &&
            GetTimeZoneInformationForYear(Now.wYear, &Dynamic, &Rules) &&
            Rules.StandardDate.wMonth != 0)
        {
            LoadStringW(hApplet, IDS_DST_OFF, Buffer, (int)Count);
        }
        else
        {
            LoadStringW(hApplet, IDS_DST_NONE, Buffer, (int)Count);
        }
        return;
    }

    dwId = GetTimeZoneInformation(&TimeZoneInfo);
    if (dwId == TIME_ZONE_ID_INVALID || TimeZoneInfo.StandardDate.wMonth == 0)
    {
        LoadStringW(hApplet, IDS_DST_NONE, Buffer, (int)Count);
        return;
    }

    /* Next transition: the end of daylight time while it is in force, its start otherwise */
    bEnds = (dwId == TIME_ZONE_ID_DAYLIGHT);
    Rule = bEnds ? &TimeZoneInfo.StandardDate : &TimeZoneInfo.DaylightDate;

    GetLocalTime(&Now);
    if (!ResolveTransition(Rule, Now.wYear, &Transition) ||
        !SystemTimeToUInt64(&Now, &ullNow) ||
        !SystemTimeToUInt64(&Transition, &ullTransition))
    {
        LoadStringW(hApplet, IDS_DST_NONE, Buffer, (int)Count);
        return;
    }
    if (ullTransition <= ullNow && !Rule->wYear)
        ResolveTransition(Rule, Now.wYear + 1, &Transition);

    lDiff = TimeZoneInfo.StandardBias - TimeZoneInfo.DaylightBias;
    if (lDiff < 0)
        lDiff = -lDiff;
    uHours = (UINT)(lDiff / 60);
    if (uHours == 0)
        uHours = 1;

    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &Transition, NULL, szDate, ARRAYSIZE(szDate));
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &Transition, NULL, szTime, ARRAYSIZE(szTime));
    LoadStringW(hApplet, bEnds ? IDS_DST_ENDS : IDS_DST_BEGINS, szFormat, ARRAYSIZE(szFormat));
    StringCchPrintfW(Buffer, Count, szFormat, szDate, szTime, uHours);
}


/* ---------------------------------------------------------------------------
 * Time Zone Settings dialog
 */

static VOID
UpdateDstCheckbox(HWND hwndDlg)
{
    HWND hwndCheckbox = GetDlgItem(hwndDlg, IDC_AUTODAYLIGHT);
    PTIMEZONE_ENTRY Entry;

    Entry = GetSelectedTimeZoneEntry(GetDlgItem(hwndDlg, IDC_TIMEZONELIST));

    /* Enable or disable the checkbox based on DST support, and respect user preference when DST is supported */
    if (HasDaylightSaving(Entry))
    {
        EnableWindow(hwndCheckbox, TRUE);
        SendMessageW(hwndCheckbox, BM_SETCHECK, GetAutoDaylight() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    else
    {
        EnableWindow(hwndCheckbox, FALSE);
        SendMessageW(hwndCheckbox, BM_SETCHECK, BST_UNCHECKED, 0);
    }
}


/* "Current date and time" in the selected zone, as the clock would read after OK */
static VOID
UpdateCurrentDateTime(HWND hwndDlg)
{
    TIME_ZONE_INFORMATION TimeZoneInfo;
    SYSTEMTIME Utc, Local;
    PTIMEZONE_ENTRY Entry;
    WCHAR szDate[128], szTime[64], szText[200];
    BOOL bAutoDaylight;

    Entry = GetSelectedTimeZoneEntry(GetDlgItem(hwndDlg, IDC_TIMEZONELIST));
    if (Entry == NULL)
        return;

    bAutoDaylight = (IsDlgButtonChecked(hwndDlg, IDC_AUTODAYLIGHT) == BST_CHECKED);
    EntryToTimeZoneInformation(Entry, bAutoDaylight, &TimeZoneInfo);

    GetSystemTime(&Utc);
    if (!SystemTimeToTzSpecificLocalTime(&TimeZoneInfo, &Utc, &Local))
        GetLocalTime(&Local);

    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &Local, NULL, szDate, ARRAYSIZE(szDate));
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &Local, NULL, szTime, ARRAYSIZE(szTime));
    StringCchPrintfW(szText, ARRAYSIZE(szText), L"%s, %s", szDate, szTime);
    SetDlgItemTextW(hwndDlg, IDC_CURRENTDATETIME, szText);
}


static INT_PTR CALLBACK
TimeZoneSettingsDlgProc(HWND hwndDlg,
                        UINT uMsg,
                        WPARAM wParam,
                        LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            CreateTimeZoneList();
            FillTimeZoneCombo(GetDlgItem(hwndDlg, IDC_TIMEZONELIST), FindCurrentTimeZoneEntry());
            UpdateDstCheckbox(hwndDlg);
            UpdateCurrentDateTime(hwndDlg);
            SetTimer(hwndDlg, ID_TIMER, 1000, NULL);
            return TRUE;

        case WM_TIMER:
            UpdateCurrentDateTime(hwndDlg);
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_TIMEZONELIST && HIWORD(wParam) == CBN_SELCHANGE)
            {
                UpdateDstCheckbox(hwndDlg);
                UpdateCurrentDateTime(hwndDlg);
            }
            else if (LOWORD(wParam) == IDC_AUTODAYLIGHT && HIWORD(wParam) == BN_CLICKED)
            {
                UpdateCurrentDateTime(hwndDlg);
            }
            else if (LOWORD(wParam) == IDOK)
            {
                PTIMEZONE_ENTRY Entry = GetSelectedTimeZoneEntry(GetDlgItem(hwndDlg, IDC_TIMEZONELIST));

                if (Entry != NULL)
                {
                    BOOL bAutoDaylight = HasDaylightSaving(Entry) &&
                                         (IsDlgButtonChecked(hwndDlg, IDC_AUTODAYLIGHT) == BST_CHECKED);

                    SetAutoDaylight(bAutoDaylight);
                    SetLocalTimeZone(Entry, bAutoDaylight);
                }
                EndDialog(hwndDlg, IDOK);
            }
            else if (LOWORD(wParam) == IDCANCEL)
            {
                EndDialog(hwndDlg, IDCANCEL);
            }
            break;

        case WM_DESTROY:
            KillTimer(hwndDlg, ID_TIMER);
            DestroyTimeZoneList();
            break;
    }

    return FALSE;
}


BOOL
ShowTimeZoneSettingsDialog(HWND hwndParent)
{
    return DialogBoxW(hApplet, MAKEINTRESOURCEW(IDD_TIMEZONESETTINGS), hwndParent, TimeZoneSettingsDlgProc) == IDOK;
}
