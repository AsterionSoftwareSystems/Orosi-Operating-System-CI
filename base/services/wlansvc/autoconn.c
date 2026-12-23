/*
 * PROJECT:     LiberNT WLAN Service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * FILE:        base/services/wlansvc/autoconn.c
 * PURPOSE:     Automatic connection: failed attempts, retry back-off, event log
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * All routines run with WlanSvcLock held by the caller. No network name or key
 * is ever written to the event log.
 */

#include "precomp.h"

#define DEBUG_PREFIX "WLANSVC: "
#include <debug.h>

#define WLANSVC_EVENT_SOURCE L"Microsoft-Windows-WLAN-AutoConfig"

static const ULONG WlanSvcRetryDelayMs[] = { 2000, 5000, 10000, 20000, 30000 };

VOID
WlanSvcLogEvent(WORD Type, DWORD Id, PCWSTR Format, ...)
{
    static HANDLE Source;
    WCHAR text[192];
    PCWSTR strings[1];
    va_list args;

    if (Source == NULL)
    {
        HANDLE opened = RegisterEventSourceW(NULL, WLANSVC_EVENT_SOURCE);

        if (opened != NULL && InterlockedCompareExchangePointer(&Source, opened, NULL) != NULL)
            DeregisterEventSource(opened);
    }
    if (Source == NULL)
        return;

    va_start(args, Format);
    _vsnwprintf(text, RTL_NUMBER_OF(text) - 1, Format, args);
    va_end(args);
    text[RTL_NUMBER_OF(text) - 1] = UNICODE_NULL;
    strings[0] = text;
    ReportEventW(Source, Type, 0, Id, NULL, 1, 0, strings, NULL);
}

static VOID
WlanSvcScheduleRetry(PWLANSVC_INTERFACE Iface, DWORD Reason)
{
    ULONG index = Iface->AutoFailures;
    ULONG delay;

    if (index >= RTL_NUMBER_OF(WlanSvcRetryDelayMs))
        index = RTL_NUMBER_OF(WlanSvcRetryDelayMs) - 1;
    delay = WlanSvcRetryDelayMs[index];
    Iface->AutoFailures++;
    Iface->NextAutoTick = GetTickCount64() + delay;
    WlanSvcLogEvent(EVENTLOG_WARNING_TYPE, 8002,
                    L"Connection attempt %lu failed (%ls), reason 0x%lx. The next automatic attempt is in %lu s.",
                    Iface->AutoFailures, Iface->AttemptAuto ? L"automatic" : L"manual", Reason, delay / 1000);
}

/* A failed attempt leaves nwifi idle, so the service must leave "associating" too (lock held).
 * Returns TRUE when a manual connect that joined the attempt was retried and no failure is to be shown yet. */
BOOL
WlanSvcAttemptFailed(PWLANSVC_INTERFACE Iface, DWORD Reason)
{
    WLAN_CONNECTION_PARAMETERS params;
    WCHAR profile[WLAN_MAX_NAME_LENGTH];

    if (Iface->AttemptStartTick == 0)
        return TRUE;

    Iface->Connected = FALSE;
    Iface->State = wlan_interface_state_disconnected;
    Iface->Rssi = -100;
    Iface->LinkQuality = 0;
    Iface->AttemptStartTick = 0;
    wcsncpy(profile, Iface->ConnectedProfile, WLAN_MAX_NAME_LENGTH - 1);
    profile[WLAN_MAX_NAME_LENGTH - 1] = UNICODE_NULL;

    if (Iface->ManualJoined && !Iface->ManualRetried && profile[0] != UNICODE_NULL)
    {
        Iface->ManualJoined = FALSE;
        Iface->ManualRetried = TRUE;
        WlanSvcLogEvent(EVENTLOG_WARNING_TYPE, 8004,
                        L"The automatic attempt that a manual connect joined failed (reason 0x%lx); trying once more for the manual connect.",
                        Reason);
        ZeroMemory(&params, sizeof(params));
        params.wlanConnectionMode = wlan_connection_mode_profile;
        params.strProfile = profile;
        params.dot11BssType = Iface->ConnectedBssType;
        WlanSvcConnect(Iface, &params);
        return TRUE;
    }

    WlanSvcScheduleRetry(Iface, Reason);
    Iface->ManualJoined = FALSE;
    Iface->ManualRetried = FALSE;
    return FALSE;
}

VOID
WlanSvcAttemptSucceeded(PWLANSVC_INTERFACE Iface)
{
    ULONGLONG now = GetTickCount64();

    if (Iface->AttemptStartTick != 0)
        WlanSvcLogEvent(EVENTLOG_INFORMATION_TYPE, 8001,
                    L"Connected (%ls attempt %lu) %lu ms after the attempt began, %lu s after the adapter became ready.",
                    Iface->AttemptAuto ? L"automatic" : L"manual", Iface->AutoFailures + 1,
                    Iface->AttemptStartTick ? (ULONG)(now - Iface->AttemptStartTick) : 0,
                    (ULONG)((now - Iface->ReadyTick) / 1000));
    Iface->AutoFailures = 0;
    Iface->NextAutoTick = 0;
    Iface->AttemptStartTick = 0;
    Iface->ManualJoined = FALSE;
    Iface->ManualRetried = FALSE;
}

/* The driver has its own join timeouts; this is the backstop for an attempt that never reports back. */
VOID
WlanSvcAbortStuckAttempts(ULONGLONG Now)
{
    PLIST_ENTRY entry;

    for (entry = WlanSvcInterfaceListHead.Flink; entry != &WlanSvcInterfaceListHead; entry = entry->Flink)
    {
        PWLANSVC_INTERFACE iface = CONTAINING_RECORD(entry, WLANSVC_INTERFACE, ListEntry);
        WCHAR saved[WLAN_MAX_NAME_LENGTH];

        if ((iface->State != wlan_interface_state_associating && iface->State != wlan_interface_state_authenticating) ||
            iface->AttemptStartTick == 0 || Now - iface->AttemptStartTick < WLANSVC_ATTEMPT_TIMEOUT_MS)
        {
            continue;
        }
        WlanSvcLogEvent(EVENTLOG_WARNING_TYPE, 8003,
                        L"A connection attempt did not finish within %lu s and was stopped.",
                        WLANSVC_ATTEMPT_TIMEOUT_MS / 1000);
        wcsncpy(saved, iface->ConnectedProfile, WLAN_MAX_NAME_LENGTH - 1);
        saved[WLAN_MAX_NAME_LENGTH - 1] = UNICODE_NULL;
        WlanSvcDisconnect(iface);
        wcscpy(iface->ConnectedProfile, saved);
        if (!WlanSvcAttemptFailed(iface, WLAN_REASON_CODE_UNKNOWN))
        {
            WlanSvcIndicateConnection(iface, wlan_notification_acm_connection_attempt_fail,
                                      wlan_connection_mode_profile, saved,
                                      WLAN_REASON_CODE_UNKNOWN);
            iface->ConnectedProfile[0] = UNICODE_NULL;
        }
    }
}
