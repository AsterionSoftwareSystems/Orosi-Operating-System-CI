/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/win32/wlnotify/senssvc.c
 * PURPOSE:     SENS service logon notifications
 * PROGRAMMER:  Eric Kohl <eric.kohl@reactos.org>
 */

#include "precomp.h"

#include <sens_c.h>

WINE_DEFAULT_DEBUG_CHANNEL(wlnotify);

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), 0, len);
}


void __RPC_USER midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}


/* Hands one winlogon event to the SENS service; a stopped service just drops it */
static
VOID
SensForwardEvent(
    SENS_WINLOGON_EVENT Event,
    PWLX_NOTIFICATION_INFO pInfo)
{
    RPC_WSTR pszStringBinding = NULL;
    handle_t hBinding = NULL;
    DWORD dwSessionId = 0;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"senslogon", NULL, &pszStringBinding) != RPC_S_OK)
        return;

    if (RpcBindingFromStringBindingW(pszStringBinding, &hBinding) != RPC_S_OK)
        hBinding = NULL;
    RpcStringFreeW(&pszStringBinding);
    if (hBinding == NULL)
        return;

    ProcessIdToSessionId(GetCurrentProcessId(), &dwSessionId);

    RpcTryExcept
    {
        SensrWinlogonEvent(hBinding, Event, dwSessionId, pInfo ? pInfo->UserName : NULL, pInfo ? pInfo->Domain : NULL);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        TRACE("SensrWinlogonEvent failed 0x%lx\n", RpcExceptionCode());
    }
    RpcEndExcept;

    RpcBindingFree(&hBinding);
}


VOID
WINAPI
SensDisconnectEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventDisconnect, pInfo);
}


VOID
WINAPI
SensLockEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventLock, pInfo);
}


VOID
WINAPI
SensLogoffEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventLogoff, pInfo);
}


VOID
WINAPI
SensLogonEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventLogon, pInfo);
}


VOID
WINAPI
SensPostShellEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventPostShell, pInfo);
}


VOID
WINAPI
SensReconnectEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventReconnect, pInfo);
}


VOID
WINAPI
SensShutdownEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventShutdown, pInfo);
}


VOID
WINAPI
SensStartScreenSaverEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventStartScreenSaver, pInfo);
}


VOID
WINAPI
SensStartShellEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventStartShell, pInfo);
}


VOID
WINAPI
SensStartupEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventStartup, pInfo);
}


VOID
WINAPI
SensStopScreenSaverEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventStopScreenSaver, pInfo);
}


VOID
WINAPI
SensUnlockEvent(
    PWLX_NOTIFICATION_INFO pInfo)
{
    SensForwardEvent(SensEventUnlock, pInfo);
}

