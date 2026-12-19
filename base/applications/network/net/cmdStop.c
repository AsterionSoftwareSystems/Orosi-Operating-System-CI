/*
 * PROJECT:     Orosi net command
 * LICENSE:     GPL-2.0-or-later (see COPYING in the top level directory)
 * PURPOSE:     net stop: stop a service and the services that depend on it
 */

#include "net.h"

#define NET_MSG_SVC_NOT_STARTED  3521
#define NET_MSG_SVC_STOPPING     3527
#define NET_MSG_SVC_STOP_FAILED  3528
#define NET_MSG_SVC_STOPPED      3529
#define NET_MSG_SVC_DEPENDENTS   3530
#define NET_MSG_NO_VALID_RESP    3757

/* Display name of the service behind hService (falls back to pszFallback) */
VOID
NetSvcDisplayName(
    SC_HANDLE hService,
    PCWSTR pszFallback,
    PWSTR pszOut,
    DWORD cchOut)
{
    DWORD cb = 0;
    LPQUERY_SERVICE_CONFIGW pCfg;

    StringCchCopyW(pszOut, cchOut, pszFallback);
    QueryServiceConfigW(hService, NULL, 0, &cb);
    if (cb == 0)
        return;
    pCfg = HeapAlloc(GetProcessHeap(), 0, cb);
    if (pCfg == NULL)
        return;
    if (QueryServiceConfigW(hService, pCfg, cb, &cb) && pCfg->lpDisplayName && pCfg->lpDisplayName[0])
        StringCchCopyW(pszOut, cchOut, pCfg->lpDisplayName);
    HeapFree(GetProcessHeap(), 0, pCfg);
}

/* Report a service control failure the way Windows net.exe does; returns the exit code (2) */
INT
NetSvcError(
    DWORD dwError,
    PCWSTR pszDisplay)
{
    switch (dwError)
    {
        case ERROR_SERVICE_DOES_NOT_EXIST:
            PrintErrorMessage(NERR_BadServiceName);
            break;
        case ERROR_SERVICE_ALREADY_RUNNING:
            PrintErrorMessage(NERR_ServiceInstalled);
            break;
        case ERROR_SERVICE_NOT_ACTIVE:
            PrintNetErrorV(NET_MSG_SVC_NOT_STARTED, pszDisplay);
            break;
        case ERROR_INVALID_SERVICE_CONTROL:
        case ERROR_SERVICE_CANNOT_ACCEPT_CTRL:
            PrintErrorMessage(NERR_ServiceCtlNotValid);
            break;
        default:
            PrintErrorMessage(dwError);
            break;
    }
    return 2;
}

/* "The X service is <stopping|starting>." then a dot per second until the state is reached */
BOOL
NetSvcWaitState(
    SC_HANDLE hService,
    DWORD dwWanted,
    DWORD dwMsg,
    PCWSTR pszDisplay,
    PDWORD pdwError)
{
    SERVICE_STATUS st;
    DWORD dwTicks = 0;

    ConMsgPrintf(StdOut, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, dwMsg, LANG_USER_DEFAULT, pszDisplay);
    ConPuts(StdOut, L".");
    for (;;)
    {
        if (!QueryServiceStatus(hService, &st))
        {
            *pdwError = GetLastError();
            ConPuts(StdOut, L"\n");
            return FALSE;
        }
        if (st.dwCurrentState == dwWanted)
            break;
        if (dwWanted == SERVICE_RUNNING && st.dwCurrentState == SERVICE_STOPPED && dwTicks > 0)
        {
            *pdwError = st.dwWin32ExitCode ? st.dwWin32ExitCode : ERROR_SERVICE_SPECIFIC_ERROR;
            ConPuts(StdOut, L"\n");
            return FALSE;
        }
        if (++dwTicks > 120)
        {
            *pdwError = ERROR_SERVICE_REQUEST_TIMEOUT;
            ConPuts(StdOut, L"\n");
            return FALSE;
        }
        Sleep(1000);
        ConPuts(StdOut, L".");
    }
    ConPuts(StdOut, L"\n");
    return TRUE;
}

/* Stop one open service and report it; the caller printed nothing yet */
static INT
StopAndReport(
    SC_HANDLE hService,
    PCWSTR pszDisplay)
{
    SERVICE_STATUS st;
    DWORD dwError = ERROR_SUCCESS;

    if (!ControlService(hService, SERVICE_CONTROL_STOP, &st))
        return NetSvcError(GetLastError(), pszDisplay);

    if (!NetSvcWaitState(hService, SERVICE_STOPPED, NET_MSG_SVC_STOPPING, pszDisplay, &dwError))
    {
        PrintNetErrorV(NET_MSG_SVC_STOP_FAILED, pszDisplay);
        return 2;
    }
    ConMsgPrintf(StdOut, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, NET_MSG_SVC_STOPPED, LANG_USER_DEFAULT, pszDisplay);
    ConPuts(StdOut, L"\n");
    return 0;
}

/* The Y/N prompt reads the console; redirected stdin is not an answer. Returns 1 yes, 0 no, -1 no valid response */
static INT
AskContinue(VOID)
{
    WCHAR szAnswer[8];
    DWORD dwMode;
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);

    ConPuts(StdOut, L"Do you want to continue this operation? (Y/N) [N]: ");
    if (!GetConsoleMode(hIn, &dwMode))
    {
        ConPuts(StdOut, L"\n");
        return -1;
    }
    ReadFromConsole(szAnswer, ARRAYSIZE(szAnswer), TRUE);
    if (szAnswer[0] == L'y' || szAnswer[0] == L'Y')
        return 1;
    if (szAnswer[0] == L'n' || szAnswer[0] == L'N' || szAnswer[0] == L'\n' || szAnswer[0] == L'\0')
        return 0;
    ConPuts(StdOut, L"\n");
    return -1;
}

/* The "dependent services" notice: the message text carries literal \n sequences */
static VOID
PrintDependentsHeader(PCWSTR pszDisplay)
{
    PWSTR pBuf = NULL, p, q;
    DWORD_PTR Args[1];

    Args[0] = (DWORD_PTR)pszDisplay;
    if (!FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE |
                        FORMAT_MESSAGE_ARGUMENT_ARRAY, hModuleNetMsg, NET_MSG_SVC_DEPENDENTS,
                        LANG_USER_DEFAULT, (PWSTR)&pBuf, 0, (va_list *)Args) || pBuf == NULL)
        return;

    for (p = q = pBuf; *p; p++)
    {
        if (p[0] == L'\\' && p[1] == L'n')
        {
            *q++ = L'\n';
            p++;
        }
        else
            *q++ = *p;
    }
    *q = UNICODE_NULL;
    while (q > pBuf && (q[-1] == L'\n' || q[-1] == L'\r'))
        *--q = UNICODE_NULL;
    ConPrintf(StdOut, L"%s\n\n", pBuf);
    LocalFree(pBuf);
}

INT cmdStop(INT argc, WCHAR **argv)
{
    SC_HANDLE hManager, hService;
    LPENUM_SERVICE_STATUSW pDep = NULL;
    DWORD cb = 0, cDep = 0, i, dwError;
    BOOL bYes = FALSE, bNo = FALSE;
    PCWSTR pszName = NULL;
    WCHAR szDisplay[256];
    INT nRet = 0, nAns;
    SERVICE_STATUS svcStatus;

    for (i = 2; i < (DWORD)argc; i++)
    {
        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_STOP_SYNTAX);
            PrintNetMessage(MSG_STOP_HELP);
            return 1;
        }
        if (_wcsicmp(argv[i], L"/y") == 0 || _wcsicmp(argv[i], L"/yes") == 0)
            bYes = TRUE;
        else if (_wcsicmp(argv[i], L"/n") == 0 || _wcsicmp(argv[i], L"/no") == 0)
            bNo = TRUE;
        else if (argv[i][0] == L'/')
            return PrintUnknownOption(argv[i], MSG_STOP_SYNTAX);
        else if (pszName == NULL)
            pszName = argv[i];
        else
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_STOP_SYNTAX);
            return 1;
        }
    }

    if (pszName == NULL)
    {
        PrintMessageString(4381);
        ConPuts(StdOut, L"\n");
        PrintNetMessage(MSG_STOP_SYNTAX);
        return 1;
    }

    hManager = OpenSCManagerW(NULL, SERVICES_ACTIVE_DATABASE, SC_MANAGER_CONNECT);
    if (hManager == NULL)
        return NetSvcError(GetLastError(), pszName);

    hService = OpenServiceByAnyName(hManager, pszName,
                                    SERVICE_STOP | SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG |
                                    SERVICE_ENUMERATE_DEPENDENTS);
    if (hService == NULL)
    {
        nRet = NetSvcError(GetLastError(), pszName);
        CloseServiceHandle(hManager);
        return nRet;
    }
    NetSvcDisplayName(hService, pszName, szDisplay, ARRAYSIZE(szDisplay));

    /* A stopped service, or one that does not accept stop, is refused before any dependents are listed */
    if (QueryServiceStatus(hService, &svcStatus))
    {
        if (svcStatus.dwCurrentState == SERVICE_STOPPED)
            nRet = NetSvcError(ERROR_SERVICE_NOT_ACTIVE, szDisplay);
        else if (!(svcStatus.dwControlsAccepted & SERVICE_ACCEPT_STOP))
            nRet = NetSvcError(ERROR_INVALID_SERVICE_CONTROL, szDisplay);
        if (nRet != 0)
            goto done;
    }

    /* Active dependents: list them, then ask (or honour /y and /n) */
    if (!EnumDependentServicesW(hService, SERVICE_ACTIVE, NULL, 0, &cb, &cDep) &&
        GetLastError() == ERROR_MORE_DATA && cb != 0)
    {
        pDep = HeapAlloc(GetProcessHeap(), 0, cb);
        if (pDep != NULL && !EnumDependentServicesW(hService, SERVICE_ACTIVE, pDep, cb, &cb, &cDep))
            cDep = 0;
    }

    if (cDep != 0 && pDep != NULL)
    {
        PrintDependentsHeader(szDisplay);
        for (i = 0; i < cDep; i++)
            ConPrintf(StdOut, L"   %s\n", pDep[i].lpDisplayName);
        ConPuts(StdOut, L"\n");

        if (bNo)
        {
            nRet = 2;
            goto done;
        }
        if (!bYes)
        {
            nAns = AskContinue();
            if (nAns < 0)
            {
                PrintMessageString(NET_MSG_NO_VALID_RESP);
                ConPuts(StdOut, L"\n");
                nRet = -1;
                goto done;
            }
            if (nAns == 0)
            {
                nRet = 2;
                goto done;
            }
        }

        for (i = 0; i < cDep; i++)
        {
            SC_HANDLE hDep = OpenServiceW(hManager, pDep[i].lpServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
            if (hDep == NULL)
                continue;
            nRet = StopAndReport(hDep, pDep[i].lpDisplayName);
            CloseServiceHandle(hDep);
            if (nRet != 0)
                goto done;
        }
        ConPuts(StdOut, L"\n");
    }
    else if (bNo)
    {
        /* /n with nothing depending on the service still stops it (nothing to decline) */
    }

    nRet = StopAndReport(hService, szDisplay);

done:
    if (pDep != NULL)
        HeapFree(GetProcessHeap(), 0, pDep);
    dwError = nRet;
    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return (INT)dwError;
}
