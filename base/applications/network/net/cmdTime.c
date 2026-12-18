/*
 * PROJECT:     net command
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     net time: show or set the time of a computer
 */

#include "net.h"

#define BS ((WCHAR)0x5C)

#define MSG_TIME_SUCCESS    3500
#define MSG_TIME_CURRENT    3910
#define MSG_TIME_NOSERVER   3912

static
BOOL
EnableSystemTimePrivilege(VOID)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES tp;
    BOOL bResult;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;

    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(NULL, SE_SYSTEMTIME_NAME, &tp.Privileges[0].Luid))
    {
        CloseHandle(hToken);
        return FALSE;
    }

    AdjustTokenPrivileges(hToken, FALSE, &tp, 0, NULL, NULL);
    bResult = (GetLastError() == ERROR_SUCCESS);
    CloseHandle(hToken);
    return bResult;
}

static
BOOL
ConfirmSetTime(
    PCWSTR pszServer)
{
    WCHAR szAnswer[16];

    ConPrintf(StdOut, L"Set the local computer's time to match %s? (Y/N) [Y]: ", pszServer);
    if (fgetws(szAnswer, ARRAYSIZE(szAnswer), stdin) == NULL)
        return FALSE;

    return (szAnswer[0] == L'\n' || szAnswer[0] == L'y' || szAnswer[0] == L'Y');
}

static
VOID
PrintSyntaxToStdErr(VOID)
{
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 4381, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, GetModuleHandleW(NULL), MSG_TIME_SYNTAX, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
}

/* An option net time does not know: 3506 with the option in capitals, the syntax and the hint, exit code 1 */
static
INT
UnknownOption(
    PCWSTR Arg)
{
    WCHAR Upper[64];

    StringCchCopyW(Upper, ARRAYSIZE(Upper), Arg);
    _wcsupr(Upper);
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3506, LANG_USER_DEFAULT, Upper);
    PrintSyntaxToStdErr();
    PrintHelpMsgHint(3506);
    return 1;
}

INT
cmdTime(
    INT argc,
    WCHAR **argv)
{
    PWSTR pszServer = NULL;
    WCHAR szServerBuffer[MAX_PATH];
    LPTIME_OF_DAY_INFO pTod = NULL;
    SYSTEMTIME LocalTime, UtcTime;
    FILETIME ft;
    ULARGE_INTEGER Time;
    WCHAR szDate[64], szTime[64], szStamp[160];
    BOOL bSet = FALSE, bYes = FALSE, bDomain = FALSE;
    NET_API_STATUS Status;
    INT i;

    for (i = 2; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_TIME_SYNTAX);
            PrintNetMessage(MSG_TIME_HELP);
            return 0;
        }
        else if (_wcsicmp(argv[i], L"/set") == 0)
            bSet = TRUE;
        else if (_wcsicmp(argv[i], L"/y") == 0)
            bYes = TRUE;
        else if (_wcsnicmp(argv[i], L"/domain", 7) == 0 || _wcsnicmp(argv[i], L"/rtsdomain", 10) == 0)
            bDomain = TRUE;
        else if (argv[i][0] == BS && argv[i][1] == BS && argv[i][2] != UNICODE_NULL && pszServer == NULL)
            pszServer = argv[i];
        else if (_wcsnicmp(argv[i], L"/querysntp", 10) == 0 || _wcsnicmp(argv[i], L"/setsntp", 8) == 0)
        {
            ConPuts(StdErr, L"This option of NET TIME is not implemented yet.\n");
            return 1;
        }
        else if (argv[i][0] == L'/')
        {
            return UnknownOption(argv[i]);
        }
        else
        {
            /* Not a computer name: the syntax alone, exit code 1 (Windows 11) */
            PrintSyntaxToStdErr();
            return 1;
        }
    }

    if (pszServer == NULL)
    {
        /* Without a computer name the time comes from the time server of the domain. */
        PWSTR pszDc = NULL;

        if (!bDomain && bSet)
            bDomain = TRUE;

        Status = NetGetDCName(NULL, NULL, (LPBYTE*)&pszDc);
        if (Status != NERR_Success || pszDc == NULL)
        {
            PrintMessageString(MSG_TIME_NOSERVER);
            ConPuts(StdOut, L"\n");
            return 2;
        }

        StringCchCopyW(szServerBuffer, ARRAYSIZE(szServerBuffer), pszDc);
        NetApiBufferFree(pszDc);
        pszServer = szServerBuffer;
    }

    Status = NetRemoteTOD(pszServer, (LPBYTE*)&pTod);
    if (Status != NERR_Success)
    {
        PrintErrorMessage(Status);
        return 2;
    }

    /* The server reports its own local time in the broken-down fields and UTC in tod_elapsedt. */
    ZeroMemory(&LocalTime, sizeof(LocalTime));
    LocalTime.wYear = (WORD)pTod->tod_year;
    LocalTime.wMonth = (WORD)pTod->tod_month;
    LocalTime.wDay = (WORD)pTod->tod_day;
    LocalTime.wHour = (WORD)pTod->tod_hours;
    LocalTime.wMinute = (WORD)pTod->tod_mins;
    LocalTime.wSecond = (WORD)pTod->tod_secs;

    Time.QuadPart = (ULONGLONG)pTod->tod_elapsedt * 10000000ULL + 116444736000000000ULL;
    ft.dwLowDateTime = Time.LowPart;
    ft.dwHighDateTime = Time.HighPart;
    FileTimeToSystemTime(&ft, &UtcTime);
    NetApiBufferFree(pTod);

    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &LocalTime, NULL, szDate, ARRAYSIZE(szDate));
    GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &LocalTime, NULL, szTime, ARRAYSIZE(szTime));
    StringCchPrintfW(szStamp, ARRAYSIZE(szStamp), L"%s %s", szDate, szTime);

    PrintMessageStringV(MSG_TIME_CURRENT, pszServer, szStamp);
    ConPuts(StdOut, L"\n");

    if (bSet)
    {
        if (!bYes && !ConfirmSetTime(pszServer))
            return 1;

        EnableSystemTimePrivilege();
        if (!SetSystemTime(&UtcTime))
        {
            PrintErrorMessage(GetLastError());
            return 2;
        }
    }

    PrintMessageString(MSG_TIME_SUCCESS);
    ConPuts(StdOut, L"\n");
    return 0;
}
