/*
 * PROJECT:     ReactOS Services
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        base/applications/sc/sidpriv.c
 * PURPOSE:     Query/Set the service SID type and the required privileges
 */

#include "sc.h"

static SC_HANDLE
OpenConfigService(LPCTSTR ServiceName, DWORD dwDesiredAccess, SC_HANDLE *phManager)
{
    SC_HANDLE hService;

    *phManager = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT);
    if (*phManager == NULL)
    {
        _tprintf(_T("[SC] OpenSCManager FAILED %lu:\n\n"), GetLastError());
        return NULL;
    }
    hService = OpenService(*phManager, ServiceName, dwDesiredAccess);
    if (hService == NULL)
    {
        DWORD dwError = GetLastError();

        _tprintf(_T("[SC] OpenService FAILED %lu:\n\n"), dwError);
        CloseServiceHandle(*phManager);
        *phManager = NULL;
        SetLastError(dwError);
    }
    return hService;
}

BOOL QuerySidType(LPCTSTR ServiceName)
{
    SERVICE_SID_INFO Info = { 0 };
    SC_HANDLE hManager, hService;
    DWORD cbBytesNeeded = 0;
    LPCTSTR pszType;
    BOOL bResult;

    hService = OpenConfigService(ServiceName, SERVICE_QUERY_CONFIG, &hManager);
    if (hService == NULL)
    {
        ReportLastError();
        return FALSE;
    }

    bResult = QueryServiceConfig2(hService, SERVICE_CONFIG_SERVICE_SID_INFO,
                                  (LPBYTE)&Info, sizeof(Info), &cbBytesNeeded);
    if (bResult)
    {
        if (Info.dwServiceSidType == SERVICE_SID_TYPE_RESTRICTED)
            pszType = _T("RESTRICTED");
        else if (Info.dwServiceSidType == SERVICE_SID_TYPE_UNRESTRICTED)
            pszType = _T("UNRESTRICTED");
        else
            pszType = _T("NONE");

        _tprintf(_T("[SC] QueryServiceConfig2 SUCCESS\n\n"));
        _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
        _tprintf(_T("SERVICE_SID_TYPE:  %s\n"), pszType);
    }
    else
    {
        _tprintf(_T("[SC] QueryServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        ReportLastError();
    }

    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return bResult;
}

BOOL SetSidType(LPCTSTR *ServiceArgs, INT ArgCount)
{
    SERVICE_SID_INFO Info;
    SC_HANDLE hManager, hService;
    BOOL bResult;

    if (ArgCount != 2)
    {
        SetSidTypeUsage();
        return FALSE;
    }

    if (!lstrcmpi(ServiceArgs[1], _T("none")))
        Info.dwServiceSidType = SERVICE_SID_TYPE_NONE;
    else if (!lstrcmpi(ServiceArgs[1], _T("unrestricted")))
        Info.dwServiceSidType = SERVICE_SID_TYPE_UNRESTRICTED;
    else if (!lstrcmpi(ServiceArgs[1], _T("restricted")))
        Info.dwServiceSidType = SERVICE_SID_TYPE_RESTRICTED;
    else
    {
        SetSidTypeUsage();
        return FALSE;
    }

    hService = OpenConfigService(ServiceArgs[0], SERVICE_CHANGE_CONFIG, &hManager);
    if (hService == NULL)
    {
        ReportLastError();
        return FALSE;
    }

    bResult = ChangeServiceConfig2(hService, SERVICE_CONFIG_SERVICE_SID_INFO, (LPBYTE)&Info);
    if (bResult)
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 SUCCESS\n"));
    }
    else
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        ReportLastError();
    }

    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return bResult;
}

BOOL QueryPrivs(LPCTSTR ServiceName)
{
    LPSERVICE_REQUIRED_PRIVILEGES_INFO pInfo = NULL;
    SC_HANDLE hManager, hService;
    DWORD cbBytesNeeded = 0;
    LPCTSTR pszPriv;
    BOOL bResult = FALSE;
    BOOL bFirst = TRUE;

    hService = OpenConfigService(ServiceName, SERVICE_QUERY_CONFIG, &hManager);
    if (hService == NULL)
    {
        ReportLastError();
        return FALSE;
    }

    if (!QueryServiceConfig2(hService, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO,
                             NULL, 0, &cbBytesNeeded) &&
        (GetLastError() != ERROR_INSUFFICIENT_BUFFER || cbBytesNeeded == 0))
        goto fail;

    pInfo = HeapAlloc(GetProcessHeap(), 0, cbBytesNeeded);
    if (pInfo == NULL)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        goto fail;
    }

    if (!QueryServiceConfig2(hService, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO,
                             (LPBYTE)pInfo, cbBytesNeeded, &cbBytesNeeded))
        goto fail;

    _tprintf(_T("[SC] QueryServiceConfig2 SUCCESS\n\n"));
    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
    pszPriv = pInfo->pmszRequiredPrivileges;
    if (pInfo->pmszRequiredPrivileges == NULL || *pInfo->pmszRequiredPrivileges == 0)
        _tprintf(_T("        PRIVILEGES       : \n"));
    while (pszPriv != NULL && *pszPriv != 0)
    {
        _tprintf(bFirst ? _T("        PRIVILEGES       : %s\n") : _T("                         : %s\n"), pszPriv);
        bFirst = FALSE;
        pszPriv += lstrlen(pszPriv) + 1;
    }
    bResult = TRUE;
    goto done;

fail:
    _tprintf(_T("[SC] QueryServiceConfig2 FAILED %lu:\n\n"), GetLastError());
    ReportLastError();

done:
    if (pInfo != NULL)
        HeapFree(GetProcessHeap(), 0, pInfo);
    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return bResult;
}

BOOL SetPrivs(LPCTSTR *ServiceArgs, INT ArgCount)
{
    SERVICE_REQUIRED_PRIVILEGES_INFO Info;
    SC_HANDLE hManager, hService;
    LPTSTR pszMulti;
    SIZE_T cch, i;
    BOOL bResult;

    if (ArgCount != 2)
    {
        SetPrivsUsage();
        return FALSE;
    }

    /* The names are separated by slashes on the command line; the service wants a double-null list. */
    cch = lstrlen(ServiceArgs[1]);
    pszMulti = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (cch + 2) * sizeof(TCHAR));
    if (pszMulti == NULL)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        ReportLastError();
        return FALSE;
    }
    for (i = 0; i < cch; i++)
        pszMulti[i] = (ServiceArgs[1][i] == _T('/')) ? 0 : ServiceArgs[1][i];

    Info.pmszRequiredPrivileges = pszMulti;

    hService = OpenConfigService(ServiceArgs[0], SERVICE_CHANGE_CONFIG, &hManager);
    if (hService == NULL)
    {
        HeapFree(GetProcessHeap(), 0, pszMulti);
        ReportLastError();
        return FALSE;
    }

    bResult = ChangeServiceConfig2(hService, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, (LPBYTE)&Info);
    if (bResult)
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 SUCCESS\n"));
    }
    else
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        ReportLastError();
    }

    HeapFree(GetProcessHeap(), 0, pszMulti);
    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return bResult;
}
