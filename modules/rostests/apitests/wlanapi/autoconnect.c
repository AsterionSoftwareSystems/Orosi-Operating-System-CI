/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A known network connects by itself, also after a failed or late first try
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#include <winreg.h>
#include <winuser.h>
#include <wlanapi.h>
#include <setupapi.h>

#include "vwifi.h"

static volatile LONG FailEvents;
static volatile LONG ConnectEvents;
static volatile LONG EmptyFailEvents;

static VOID WINAPI
CountCallback(PWLAN_NOTIFICATION_DATA Data, PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);

    if (Data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM)
        return;
    if (Data->NotificationCode == wlan_notification_acm_connection_attempt_fail)
    {
        PWLAN_CONNECTION_NOTIFICATION_DATA Info = Data->pData;

        InterlockedIncrement(&FailEvents);
        if (Info == NULL || Data->dwDataSize < sizeof(*Info) || Info->strProfileName[0] == UNICODE_NULL)
            InterlockedIncrement(&EmptyFailEvents);
    }
    else if (Data->NotificationCode == wlan_notification_acm_connection_complete)
        InterlockedIncrement(&ConnectEvents);
}

static WLAN_INTERFACE_STATE
QueryState(HANDLE Client, const GUID *Interface)
{
    WLAN_INTERFACE_STATE State = wlan_interface_state_not_ready;
    WLAN_INTERFACE_STATE *Data = NULL;
    DWORD Size = 0;

    if (WlanQueryInterface(Client, Interface, wlan_intf_opcode_interface_state, NULL,
                           &Size, (PVOID *)&Data, NULL) == ERROR_SUCCESS && Data != NULL && Size >= sizeof(*Data))
        State = *Data;
    if (Data != NULL)
        WlanFreeMemory(Data);
    return State;
}

/* Returns the milliseconds until the interface is connected, or -1 after TimeoutMs. */
static LONG
WaitConnected(HANDLE Client, const GUID *Interface, ULONGLONG Start, DWORD TimeoutMs)
{
    while (GetTickCount64() - Start < TimeoutMs)
    {
        if (QueryState(Client, Interface) == wlan_interface_state_connected)
            return (LONG)(GetTickCount64() - Start);
        Sleep(200);
    }
    return -1;
}

static BOOL
SetAutoProfile(HANDLE Client, const GUID *Interface, PCWSTR Name)
{
    WCHAR Xml[768];
    WLAN_REASON_CODE Reason = 0;
    DWORD Error;

    swprintf(Xml, _countof(Xml),
             L"<?xml version=\"1.0\"?>"
             L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
             L"<name>%s</name><SSIDConfig><SSID><name>%s</name></SSID></SSIDConfig>"
             L"<connectionType>ESS</connectionType><connectionMode>auto</connectionMode>"
             L"<MSM><security><authEncryption><authentication>open</authentication>"
             L"<encryption>none</encryption><useOneX>false</useOneX></authEncryption></security></MSM>"
             L"</WLANProfile>", Name, Name);
    Error = WlanSetProfile(Client, Interface, 0, Xml, NULL, TRUE, NULL, &Reason);
    ok(Error == ERROR_SUCCESS, "WlanSetProfile(%ls) failed: %lu, reason %lu\n", Name, Error, Reason);
    return Error == ERROR_SUCCESS;
}

/* One scenario on a fresh adapter: the profile is stored and nothing connects it by hand. */
static VOID
Scenario(PCWSTR Name, BOOL ManualDuringAttempt, DWORD LimitMs, BOOL Hung)
{
    SP_DEVINFO_DATA Device;
    HDEVINFO Devices = INVALID_HANDLE_VALUE;
    DWORD NegotiatedVersion;
    HANDLE Client;
    GUID Interface;
    ULONGLONG Start;
    LONG Took, Fails;
    DWORD Error;

    Error = WlanOpenHandle(WLAN_API_VERSION_2_0, NULL, &NegotiatedVersion, &Client);
    if (Error == ERROR_SERVICE_NOT_ACTIVE)
    {
        skip("WlanSvc is not running\n");
        return;
    }
    ok(Error == ERROR_SUCCESS, "WlanOpenHandle failed: %lu\n", Error);
    if (Error != ERROR_SUCCESS)
        return;

    if (InstallVwifi(&Devices, &Device))
    {
        if (WaitInterface(Client, &Interface))
        {
            FailEvents = 0;
            ConnectEvents = 0;
            EmptyFailEvents = 0;
            WlanRegisterNotification(Client, WLAN_NOTIFICATION_SOURCE_ACM, FALSE, CountCallback, NULL, NULL, NULL);
            Start = GetTickCount64();
            if (SetAutoProfile(Client, &Interface, Name))
            {
                if (ManualDuringAttempt)
                {
                    WLAN_CONNECTION_PARAMETERS Params;
                    ULONGLONG Wait = GetTickCount64();

                    while (QueryState(Client, &Interface) != wlan_interface_state_associating &&
                           GetTickCount64() - Wait < 30000)
                        Sleep(100);
                    ok(QueryState(Client, &Interface) == wlan_interface_state_associating,
                       "%ls: the automatic attempt never started\n", Name);
                    ZeroMemory(&Params, sizeof(Params));
                    Params.wlanConnectionMode = wlan_connection_mode_profile;
                    Params.strProfile = Name;
                    Params.dot11BssType = dot11_BSS_type_infrastructure;
                    Error = WlanConnect(Client, &Interface, &Params, NULL);
                    ok(Error == ERROR_SUCCESS, "%ls: the manual connect failed: %lu\n", Name, Error);
                }
                Took = WaitConnected(Client, &Interface, Start, LimitMs);
                trace("%ls: connected after %ld ms (limit %lu), %ld failure notifications\n",
                      Name, Took, LimitMs, (LONG)FailEvents);
                ok(Took >= 0, "%ls: not connected after %lu ms without a manual connect\n", Name, LimitMs);
                Fails = FailEvents;
                ok(EmptyFailEvents == 0, "%ls: %ld failure notifications named no profile\n", Name, (LONG)EmptyFailEvents);
                if (ManualDuringAttempt && !Hung)
                    ok(Fails == 0, "%ls: the manual connect during an automatic attempt reported %ld failures\n", Name, Fails);
            }
            WlanRegisterNotification(Client, WLAN_NOTIFICATION_SOURCE_NONE, FALSE, NULL, NULL, NULL, NULL);
            WlanDisconnect(Client, &Interface, NULL);
            WlanDeleteProfile(Client, &Interface, Name, NULL);
        }
        else
        {
            ok(FALSE, "No wireless interface appeared for the vwifi adapter\n");
        }
        RemoveVwifi(Devices, &Device);
    }
    WlanCloseHandle(Client, NULL);
}

START_TEST(WlanAutoConnect)
{
    /* The access point answers at once: baseline, within the first passes of the service */
    Scenario(L"ReactOS-Open", FALSE, 25000, FALSE);
    /* The first association is refused after 3 s: the second attempt must follow without help */
    Scenario(L"ReactOS-Flaky", FALSE, 40000, FALSE);
    /* The access point is absent from scans for the first 20 s */
    Scenario(L"ReactOS-Late", FALSE, 45000, FALSE);
    /* The access point answers 8 s late */
    Scenario(L"ReactOS-Slow", FALSE, 35000, FALSE);
    /* A click during the automatic attempt that is going to fail must neither fail nor be lost */
    Scenario(L"ReactOS-Flaky", TRUE, 40000, FALSE);
    /* The first association hangs past the 45 s the service waits: a click during it must not lose the profile */
    Scenario(L"ReactOS-Hung", TRUE, 130000, TRUE);
}
