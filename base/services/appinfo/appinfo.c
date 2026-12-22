/*
 * PROJECT:     LiberNT Application Information Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Service entry points
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(appinfo);


/* GLOBALS ******************************************************************/

HINSTANCE hDllInstance;
PSVCHOST_GLOBAL_DATA lpServiceGlobals;

static WCHAR ServiceName[] = L"Appinfo";

static SERVICE_STATUS_HANDLE ServiceStatusHandle;
static SERVICE_STATUS ServiceStatus;


/* FUNCTIONS *****************************************************************/

static
VOID
UpdateServiceStatus(
    _In_ DWORD dwState,
    _In_ DWORD dwExitCode)
{
    ServiceStatus.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    ServiceStatus.dwCurrentState = dwState;

    if (dwState == SERVICE_RUNNING)
        ServiceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    else
        ServiceStatus.dwControlsAccepted = 0;

    ServiceStatus.dwWin32ExitCode = dwExitCode;
    ServiceStatus.dwServiceSpecificExitCode = 0;
    ServiceStatus.dwCheckPoint = 0;

    if (dwState == SERVICE_START_PENDING || dwState == SERVICE_STOP_PENDING)
        ServiceStatus.dwWaitHint = 10000;
    else
        ServiceStatus.dwWaitHint = 0;

    SetServiceStatus(ServiceStatusHandle, &ServiceStatus);
}


static
DWORD
WINAPI
ServiceControlHandlerEx(
    _In_ DWORD dwControl,
    _In_ DWORD dwEventType,
    _In_ LPVOID lpEventData,
    _In_ LPVOID lpContext)
{
    TRACE("ServiceControlHandlerEx(%lu)\n", dwControl);

    switch (dwControl)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            UpdateServiceStatus(SERVICE_STOP_PENDING, NO_ERROR);
            StopRpcServer();
            UpdateServiceStatus(SERVICE_STOPPED, NO_ERROR);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(ServiceStatusHandle, &ServiceStatus);
            return ERROR_SUCCESS;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}


VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PSVCHOST_GLOBAL_DATA lpGlobals)
{
    TRACE("SvchostPushServiceGlobals(%p)\n", lpGlobals);
    lpServiceGlobals = lpGlobals;
}


VOID
WINAPI
ServiceMain(
    _In_ DWORD ArgCount,
    _In_ PWSTR *ArgVector)
{
    DWORD dwError;

    UNREFERENCED_PARAMETER(ArgCount);
    UNREFERENCED_PARAMETER(ArgVector);

    TRACE("ServiceMain(%lu %p)\n", ArgCount, ArgVector);

    ServiceStatusHandle = RegisterServiceCtrlHandlerExW(ServiceName, ServiceControlHandlerEx, NULL);
    if (!ServiceStatusHandle)
    {
        ERR("RegisterServiceCtrlHandlerExW() failed with error %lu\n", GetLastError());
        return;
    }

    UpdateServiceStatus(SERVICE_START_PENDING, NO_ERROR);

    SweepLuaStages();

    dwError = StartRpcServer();
    if (dwError != ERROR_SUCCESS)
    {
        ERR("The service stops: StartRpcServer() failed with error %lu\n", dwError);
        UpdateServiceStatus(SERVICE_STOPPED, dwError);
        return;
    }

    UpdateServiceStatus(SERVICE_RUNNING, NO_ERROR);
}


BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hinstDLL,
    _In_ DWORD fdwReason,
    _In_ PVOID pvReserved)
{
    UNREFERENCED_PARAMETER(pvReserved);

    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinstDLL);
        hDllInstance = hinstDLL;
    }

    return TRUE;
}

/* EOF */
