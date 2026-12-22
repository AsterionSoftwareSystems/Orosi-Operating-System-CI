/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Full-size frames received over the vwifi adapter reach the IP stack
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <apitest.h>

#include <winreg.h>
#include <winuser.h>
#include <wlanapi.h>
#include <setupapi.h>
#include <winsock2.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include "vwifi.h"

static const UCHAR VwifiMac[6] = {0x02, 0x52, 0x4F, 0x53, 0x57, 0x31};

static const WCHAR OpenProfileXml[] =
    L"<?xml version=\"1.0\"?>"
    L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
    L"<name>ReactOS-Open</name>"
    L"<SSIDConfig><SSID><name>ReactOS-Open</name></SSID></SSIDConfig>"
    L"<connectionType>ESS</connectionType><connectionMode>manual</connectionMode>"
    L"<MSM><security><authEncryption><authentication>open</authentication>"
    L"<encryption>none</encryption><useOneX>false</useOneX></authEncryption></security></MSM>"
    L"</WLANProfile>";

static DWORD
VwifiAdapterIndex(VOID)
{
    IP_ADAPTER_INFO Info[16];
    ULONG Size = sizeof(Info);
    PIP_ADAPTER_INFO Adapter;

    if (GetAdaptersInfo(Info, &Size) != ERROR_SUCCESS)
        return 0;
    for (Adapter = Info; Adapter != NULL; Adapter = Adapter->Next)
    {
        if (Adapter->AddressLength == 6 && memcmp(Adapter->Address, VwifiMac, 6) == 0)
            return Adapter->Index;
    }
    return 0;
}

static VOID
PingSize(IPAddr Peer, DWORD Size)
{
    HANDLE Icmp = IcmpCreateFile();
    PUCHAR Request = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    DWORD ReplySize = sizeof(ICMP_ECHO_REPLY) + Size + 16;
    PICMP_ECHO_REPLY Reply = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ReplySize);
    IP_OPTION_INFORMATION Options = {64, 0, IP_FLAG_DF, 0, NULL};
    DWORD Count, i;

    ok(Icmp != INVALID_HANDLE_VALUE && Request != NULL && Reply != NULL, "setup failed\n");
    if (Icmp != INVALID_HANDLE_VALUE && Request != NULL && Reply != NULL)
    {
        for (i = 0; i < Size; i++)
            Request[i] = (UCHAR)i;
        Count = IcmpSendEcho(Icmp, Peer, Request, (WORD)Size, &Options, Reply, ReplySize, 3000);
        ok(Count == 1 && Reply->Status == IP_SUCCESS, "Echo of %lu bytes (IP length %lu): count %lu, status %lu, error %lu\n",
           Size, Size + 28, Count, Count ? Reply->Status : 0, GetLastError());
        if (Count == 1)
            ok(Reply->DataSize == Size && memcmp(Reply->Data, Request, Size) == 0, "Echo of %lu bytes came back damaged\n", Size);
    }
    HeapFree(GetProcessHeap(), 0, Reply);
    HeapFree(GetProcessHeap(), 0, Request);
    if (Icmp != INVALID_HANDLE_VALUE)
        IcmpCloseHandle(Icmp);
}

START_TEST(WlanFullFrame)
{
    SP_DEVINFO_DATA Device;
    HDEVINFO Devices = INVALID_HANDLE_VALUE;
    DWORD NegotiatedVersion, Error, Index, i;
    WLAN_CONNECTION_PARAMETERS Params;
    WLAN_REASON_CODE Reason = 0;
    ULONG Context, Instance;
    IPAddr Peer = 0x010200C0; /* 192.0.2.1 */
    HANDLE Client;
    GUID Interface;
    BOOL Up = FALSE;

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
            Error = WlanSetProfile(Client, &Interface, 0, OpenProfileXml, NULL, TRUE, NULL, &Reason);
            ok(Error == ERROR_SUCCESS, "WlanSetProfile failed: %lu\n", Error);
            ZeroMemory(&Params, sizeof(Params));
            Params.wlanConnectionMode = wlan_connection_mode_profile;
            Params.strProfile = L"ReactOS-Open";
            Params.dot11BssType = dot11_BSS_type_infrastructure;
            Error = WlanConnect(Client, &Interface, &Params, NULL);
            ok(Error == ERROR_SUCCESS, "WlanConnect failed: %lu\n", Error);

            for (i = 0; i < 100 && !Up; i++)
            {
                PWLAN_INTERFACE_STATE State = NULL;
                DWORD Size;

                if (WlanQueryInterface(Client, &Interface, wlan_intf_opcode_interface_state, NULL, &Size,
                                       (PVOID *)&State, NULL) == ERROR_SUCCESS && State != NULL)
                {
                    Up = *State == wlan_interface_state_connected;
                    WlanFreeMemory(State);
                }
                if (!Up)
                    Sleep(100);
            }
            ok(Up, "The vwifi interface did not connect\n");

            Index = 0;
            for (i = 0; i < 50 && Index == 0; i++)
            {
                Index = VwifiAdapterIndex();
                if (Index == 0)
                    Sleep(100);
            }
            ok(Index != 0, "The vwifi adapter is not in the IP adapter list\n");
            if (Up && Index != 0)
            {
                Error = AddIPAddress(0x020200C0, 0x00FFFFFF, Index, &Context, &Instance);
                ok(Error == NO_ERROR, "AddIPAddress failed: %lu\n", Error);
                if (Error == NO_ERROR)
                {
                    PingSize(Peer, 32);
                    PingSize(Peer, 1000);
                    PingSize(Peer, 1448);
                    PingSize(Peer, 1472);
                    DeleteIPAddress(Context);
                }
            }
            WlanDisconnect(Client, &Interface, NULL);
            WlanDeleteProfile(Client, &Interface, L"ReactOS-Open", NULL);
        }
        else
        {
            ok(FALSE, "No wireless interface appeared for the vwifi adapter\n");
        }
        RemoveVwifi(Devices, &Device);
    }
    WlanCloseHandle(Client, NULL);
}
