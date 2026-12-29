/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for the DHCPv4 server that GetAdaptersAddresses reports
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <iphlpapi.h>
#include <stdlib.h>

static PIP_ADAPTER_INFO
FindAdapterInfo(PIP_ADAPTER_INFO Info, PCSTR Name)
{
    for (; Info; Info = Info->Next)
    {
        if (!strcmp(Info->AdapterName, Name))
            return Info;
    }
    return NULL;
}

static void
TestDhcpv4Server(void)
{
    PIP_ADAPTER_ADDRESSES Addresses, Adapter;
    PIP_ADAPTER_INFO Info = NULL, Entry;
    ULONG Size = 0, InfoSize = 0, Err, Checked = 0;
    SOCKADDR_IN *Server;
    ULONG Expected;

    Err = GetAdaptersInfo(NULL, &InfoSize);
    ok(Err == ERROR_BUFFER_OVERFLOW || Err == ERROR_NO_DATA, "GetAdaptersInfo returned %lu\n", Err);
    if (Err == ERROR_BUFFER_OVERFLOW)
    {
        Info = malloc(InfoSize);
        Err = GetAdaptersInfo(Info, &InfoSize);
        ok(Err == ERROR_SUCCESS, "GetAdaptersInfo returned %lu\n", Err);
    }

    Err = GetAdaptersAddresses(AF_INET, 0, NULL, NULL, &Size);
    ok(Err == ERROR_BUFFER_OVERFLOW, "GetAdaptersAddresses returned %lu\n", Err);
    Addresses = malloc(Size);
    Err = GetAdaptersAddresses(AF_INET, 0, NULL, Addresses, &Size);
    ok(Err == ERROR_SUCCESS, "GetAdaptersAddresses returned %lu\n", Err);
    if (Err != ERROR_SUCCESS)
    {
        free(Addresses);
        free(Info);
        return;
    }

    for (Adapter = Addresses; Adapter; Adapter = Adapter->Next)
    {
        Entry = FindAdapterInfo(Info, Adapter->AdapterName);
        if (!Adapter->Dhcpv4Enabled || Adapter->OperStatus != IfOperStatusUp || !Entry || !Entry->DhcpEnabled)
            continue;
        Expected = inet_addr(Entry->DhcpServer.IpAddress.String);
        if (!Entry->DhcpServer.IpAddress.String[0] || Expected == INADDR_NONE || Expected == INADDR_ANY)
            continue;

        Checked++;
        ok(Adapter->Dhcpv4Server.lpSockaddr != NULL, "%s: no Dhcpv4Server, GetAdaptersInfo has %s\n",
           Adapter->AdapterName, Entry->DhcpServer.IpAddress.String);
        if (!Adapter->Dhcpv4Server.lpSockaddr)
            continue;
        ok(Adapter->Dhcpv4Server.iSockaddrLength == sizeof(SOCKADDR_IN), "%s: length %d\n",
           Adapter->AdapterName, Adapter->Dhcpv4Server.iSockaddrLength);
        ok((BYTE *)Adapter->Dhcpv4Server.lpSockaddr >= (BYTE *)Addresses &&
           (BYTE *)Adapter->Dhcpv4Server.lpSockaddr + sizeof(SOCKADDR_IN) <= (BYTE *)Addresses + Size,
           "%s: Dhcpv4Server is outside the caller's buffer\n", Adapter->AdapterName);
        Server = (SOCKADDR_IN *)Adapter->Dhcpv4Server.lpSockaddr;
        ok(Server->sin_family == AF_INET, "%s: family %u\n", Adapter->AdapterName, Server->sin_family);
        ok(Server->sin_addr.s_addr == Expected, "%s: server %08lx, GetAdaptersInfo has %s\n",
           Adapter->AdapterName, Server->sin_addr.s_addr, Entry->DhcpServer.IpAddress.String);
    }

    if (!Checked)
        skip("no up adapter with a DHCPv4 lease\n");
    else
        trace("checked %lu DHCP adapter(s)\n", Checked);

    free(Addresses);
    free(Info);
}

START_TEST(GetAdaptersAddresses)
{
    TestDhcpv4Server();
}
