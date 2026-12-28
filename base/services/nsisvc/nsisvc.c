/*
 * PROJECT:     Orosi Network Store Interface Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Network Store Interface Service (nsi)
 * COPYRIGHT:   Leeway Open Software
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(nsisvc);

/* GLOBALS ******************************************************************/

HINSTANCE hDllInstance;
PSVCHOST_GLOBAL_DATA lpServiceGlobals;

static WCHAR ServiceName[] = L"nsi";

static SERVICE_STATUS_HANDLE ServiceStatusHandle;
static SERVICE_STATUS ServiceStatus;

/* The store this service fronts. It is served by nsiproxy.sys, which is a
 * declared dependency, so a handle to it is the one thing the service can
 * hold that says something true about whether the store is there. */
static HANDLE NsiDeviceHandle = NULL;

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
        ServiceStatus.dwControlsAccepted = SERVICE_ACCEPT_STOP |
                                           SERVICE_ACCEPT_SHUTDOWN;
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

/*
 * Open the store the service exists to front. This is not a liveness check
 * for its own sake: the service's whole contract to a dependent is "when I am
 * running, the network store is there", and without this it would be
 * reporting that without having looked.
 */
static
DWORD
OpenNsiDevice(VOID)
{
    UNICODE_STRING DeviceName = RTL_CONSTANT_STRING(L"\\Device\\Nsi");
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatusBlock;
    NTSTATUS Status;
    HANDLE Handle;

    InitializeObjectAttributes(&ObjectAttributes,
                               &DeviceName,
                               OBJ_CASE_INSENSITIVE,
                               NULL,
                               NULL);

    Status = NtOpenFile(&Handle,
                        SYNCHRONIZE | FILE_READ_DATA,
                        &ObjectAttributes,
                        &IoStatusBlock,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        ERR("Cannot open \\Device\\Nsi (Status 0x%08lx)\n", Status);
        return RtlNtStatusToDosError(Status);
    }

    NsiDeviceHandle = Handle;
    return ERROR_SUCCESS;
}

static
VOID
CloseNsiDevice(VOID)
{
    if (NsiDeviceHandle != NULL)
    {
        NtClose(NsiDeviceHandle);
        NsiDeviceHandle = NULL;
    }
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
    UNREFERENCED_PARAMETER(dwEventType);
    UNREFERENCED_PARAMETER(lpEventData);
    UNREFERENCED_PARAMETER(lpContext);

    TRACE("ServiceControlHandlerEx(%lu)\n", dwControl);

    switch (dwControl)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            UpdateServiceStatus(SERVICE_STOP_PENDING, NO_ERROR);
            CloseNsiDevice();
            UpdateServiceStatus(SERVICE_STOPPED, NO_ERROR);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            SetServiceStatus(ServiceStatusHandle, &ServiceStatus);
            return ERROR_SUCCESS;

        default:
            TRACE("  Control %lu received\n", dwControl);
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
    _In_ DWORD argc,
    _In_ LPWSTR *argv)
{
    DWORD dwError;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);

    TRACE("ServiceMain()\n");

    ServiceStatusHandle = RegisterServiceCtrlHandlerExW(ServiceName,
                                                        ServiceControlHandlerEx,
                                                        NULL);
    if (ServiceStatusHandle == NULL)
    {
        ERR("RegisterServiceCtrlHandlerExW() failed (Error %lu)\n", GetLastError());
        return;
    }

    UpdateServiceStatus(SERVICE_START_PENDING, NO_ERROR);

    dwError = OpenNsiDevice();
    if (dwError != ERROR_SUCCESS)
    {
        /* Report the real reason rather than a bare stop, so that a dependent
         * that cannot start is told why. */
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

    switch (fdwReason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hinstDLL);
            hDllInstance = hinstDLL;
            break;
    }

    return TRUE;
}

/* EOF */
