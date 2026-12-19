/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdStart.c
 * PURPOSE:
 *
 * PROGRAMMERS:     Magnus Olsen (greatlord@reactos.org)
 */

#include "net.h"

/* Enumerate all running services */
static
INT
EnumerateRunningServices(VOID)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    DWORD dwBufferSize = 0;
    DWORD dwServiceCount;
    DWORD dwResumeHandle = 0;
    LPENUM_SERVICE_STATUSW lpServiceBuffer = NULL;
    INT i;
    INT nError = 0;
    DWORD dwError = ERROR_SUCCESS;
    BOOL ret;

    hManager = OpenSCManagerW(NULL,
                              SERVICES_ACTIVE_DATABASE,
                              SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE);
    if (hManager == NULL)
    {
        dwError = GetLastError();
        nError = 1;
        goto done;
    }

    ret = EnumServicesStatusW(hManager,
                              SERVICE_WIN32,
                              SERVICE_ACTIVE,
                              NULL,
                              0,
                              &dwBufferSize,
                              &dwServiceCount,
                              &dwResumeHandle);
    if (ret)
    {
        /* Nothing to enumerate ?! */
        goto done;
    }
    dwError = GetLastError();
    if (dwError != ERROR_INSUFFICIENT_BUFFER)
        goto done;

    if (dwBufferSize != 0)
    {
        lpServiceBuffer = HeapAlloc(GetProcessHeap(), 0, dwBufferSize);
        if (lpServiceBuffer != NULL)
        {
            if (EnumServicesStatusW(hManager,
                                    SERVICE_WIN32,
                                    SERVICE_ACTIVE,
                                    lpServiceBuffer,
                                    dwBufferSize,
                                    &dwBufferSize,
                                    &dwServiceCount,
                                    &dwResumeHandle))
            {
                ConPuts(StdOut, L"The following services have been started:\n\n");

                for (i = 0; i < dwServiceCount; i++)
                {
                    ConPrintf(StdOut, L"  %s\n", lpServiceBuffer[i].lpDisplayName);
                }
            }

            HeapFree(GetProcessHeap(), 0, lpServiceBuffer);
        }
    }

done:
    if (hService != NULL)
        CloseServiceHandle(hService);

    if (hManager != NULL)
        CloseServiceHandle(hManager);

     if (dwError != ERROR_SUCCESS)
    {
        /* FIXME: Print proper error message */
        ConPrintf(StdErr, L"Error: %lu\n", dwError);
    }

    return nError;
}

/* Start the service argv[2]; /y and /n are accepted and ignored as net.exe does */
static
INT
StartOneService(INT argc, WCHAR **argv)
{
    SC_HANDLE hManager, hService;
    LPCWSTR *lpArgVectors;
    WCHAR szDisplay[256];
    DWORD dwError = ERROR_SUCCESS;
    INT nRet = 0, i, nArgs = 0;

    hManager = OpenSCManagerW(NULL, SERVICES_ACTIVE_DATABASE, SC_MANAGER_CONNECT);
    if (hManager == NULL)
        return NetSvcError(GetLastError(), argv[2]);

    hService = OpenServiceByAnyName(hManager, argv[2], SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
    if (hService == NULL)
    {
        nRet = NetSvcError(GetLastError(), argv[2]);
        CloseServiceHandle(hManager);
        return nRet;
    }
    NetSvcDisplayName(hService, argv[2], szDisplay, ARRAYSIZE(szDisplay));

    lpArgVectors = HeapAlloc(GetProcessHeap(), 0, (argc - 2) * sizeof(LPCWSTR));
    if (lpArgVectors == NULL)
    {
        nRet = NetSvcError(ERROR_NOT_ENOUGH_MEMORY, szDisplay);
        goto done;
    }
    for (i = 2; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"/y") == 0 || _wcsicmp(argv[i], L"/n") == 0)
            continue;
        lpArgVectors[nArgs++] = argv[i];
    }

    if (!StartServiceW(hService, nArgs, lpArgVectors))
    {
        nRet = NetSvcError(GetLastError(), szDisplay);
        goto done;
    }

    if (!NetSvcWaitState(hService, SERVICE_RUNNING, 3522, szDisplay, &dwError))
    {
        PrintNetErrorV(3523, szDisplay);
        nRet = 2;
        goto done;
    }
    ConMsgPrintf(StdOut, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3524, LANG_USER_DEFAULT, szDisplay);
    ConPuts(StdOut, L"\n");

done:
    if (lpArgVectors != NULL)
        HeapFree(GetProcessHeap(), 0, (LPVOID)lpArgVectors);
    CloseServiceHandle(hService);
    CloseServiceHandle(hManager);
    return nRet;
}

INT
cmdStart(INT argc, WCHAR **argv)
{
    INT i;

    if (argc == 2 || (argc == 3 && (_wcsicmp(argv[2], L"/y") == 0 || _wcsicmp(argv[2], L"/n") == 0)))
    {
        return EnumerateRunningServices();
    }

    for (i = 2; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_START_SYNTAX);
            PrintNetMessage(MSG_START_HELP);
            return 1;
        }
    }

    return StartOneService(argc, argv);
}
