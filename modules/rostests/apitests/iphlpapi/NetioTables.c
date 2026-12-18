/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests ConvertIpv4MaskToLength, GetIpErrorString, the interface stack tables,
 *              the multicast address table and NotifyStableUnicastIpAddressTable
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>

static VOID
TestMaskToLength(VOID)
{
    static const struct
    {
        ULONG Mask;
        DWORD Error;
        UINT8 Length;
    } Cases[] =
    {
        { 0x00ffffff, NO_ERROR, 24 },
        { 0x00000000, NO_ERROR, 0 },
        { 0xffffffff, NO_ERROR, 32 },
        { 0x0000ffff, NO_ERROR, 16 },
        { 0x00ff00ff, ERROR_INVALID_PARAMETER, 0xEE },
        { 0xfcffffff, NO_ERROR, 30 },
        { 0x00000080, NO_ERROR, 1 },
    };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        UINT8 Length = 0xEE;
        DWORD Error = ConvertIpv4MaskToLength(Cases[i].Mask, &Length);

        ok(Error == Cases[i].Error, "mask %08lx: error %lu\n", Cases[i].Mask, Error);
        ok(Length == Cases[i].Length, "mask %08lx: length %u\n", Cases[i].Mask, Length);
    }
}

static VOID
TestStackTables(VOID)
{
    PMIB_IFSTACK_TABLE Stack = NULL;
    PMIB_INVERTEDIFSTACK_TABLE Inverted = NULL;
    ULONG i;

    ok(GetIfStackTable(NULL) == ERROR_INVALID_PARAMETER, "GetIfStackTable(NULL) accepted\n");
    ok(GetInvertedIfStackTable(NULL) == ERROR_INVALID_PARAMETER, "GetInvertedIfStackTable(NULL) accepted\n");
    ok(GetIfStackTable(&Stack) == NO_ERROR && Stack, "GetIfStackTable failed\n");
    ok(GetInvertedIfStackTable(&Inverted) == NO_ERROR && Inverted, "GetInvertedIfStackTable failed\n");
    if (Stack && Inverted)
    {
        /* The inverted table is the same relation seen from below */
        ok(Stack->NumEntries == Inverted->NumEntries, "stack %lu rows, inverted %lu\n",
           Stack->NumEntries, Inverted->NumEntries);
        for (i = 0; i < Stack->NumEntries && i < Inverted->NumEntries; i++)
        {
            ok(Stack->Table[i].HigherLayerInterfaceIndex != Stack->Table[i].LowerLayerInterfaceIndex,
               "row %lu stacks an interface on itself\n", i);
        }
    }
    if (Stack) FreeMibTable(Stack);
    if (Inverted) FreeMibTable(Inverted);
}

static BOOL
HasGroup(PMIB_MULTICASTIPADDRESS_TABLE Table, ULONG Group, NET_IFINDEX Index)
{
    ULONG i;

    for (i = 0; i < Table->NumEntries; i++)
    {
        const MIB_MULTICASTIPADDRESS_ROW *Row = &Table->Table[i];

        if (Row->Address.si_family == AF_INET && Row->Address.Ipv4.sin_addr.s_addr == Group &&
            (!Index || Row->InterfaceIndex == Index))
            return TRUE;
    }
    return FALSE;
}

static VOID
TestMulticastTable(VOID)
{
    PMIB_MULTICASTIPADDRESS_TABLE Table = NULL, Joined = NULL, Left = NULL, Four = NULL, Six = NULL;
    MIB_MULTICASTIPADDRESS_ROW Row;
    struct ip_mreq Request;
    ULONG Group = htonl(0xEF7B2D11); /* 239.123.45.17 */
    WSADATA Data;
    SOCKET Socket;
    ULONG i;

    ok(GetMulticastIpAddressTable(AF_UNSPEC, NULL) == ERROR_INVALID_PARAMETER, "NULL table accepted\n");
    ok(GetMulticastIpAddressTable(99, &Table) == ERROR_INVALID_PARAMETER, "family 99 accepted\n");
    ok(GetMulticastIpAddressEntry(NULL) == ERROR_INVALID_PARAMETER, "NULL row accepted\n");

    ok(GetMulticastIpAddressTable(AF_UNSPEC, &Table) == NO_ERROR && Table, "AF_UNSPEC table failed\n");
    ok(GetMulticastIpAddressTable(AF_INET, &Four) == NO_ERROR && Four, "AF_INET table failed\n");
    ok(GetMulticastIpAddressTable(AF_INET6, &Six) == NO_ERROR && Six, "AF_INET6 table failed\n");
    if (!Table || !Four || !Six)
        goto done;
    ok(Table->NumEntries == Four->NumEntries + Six->NumEntries, "%lu rows, %lu IPv4 + %lu IPv6\n",
       Table->NumEntries, Four->NumEntries, Six->NumEntries);
    ok(HasGroup(Four, htonl(0xE0000001), 0), "no interface lists 224.0.0.1\n");

    for (i = 0; i < Table->NumEntries; i++)
    {
        const MIB_MULTICASTIPADDRESS_ROW *Entry = &Table->Table[i];
        BOOL Multicast = Entry->Address.si_family == AF_INET ?
                         IN_MULTICAST(ntohl(Entry->Address.Ipv4.sin_addr.s_addr)) :
                         Entry->Address.Ipv6.sin6_addr.s6_addr[0] == 0xFF;

        ok(Multicast, "row %lu is not a multicast address\n", i);
        ok(Entry->InterfaceIndex && Entry->InterfaceLuid.Value, "row %lu has no interface\n", i);

        Row = *Entry;
        Row.ScopeId.Value = 0xdead;
        ok(GetMulticastIpAddressEntry(&Row) == NO_ERROR, "row %lu not found again\n", i);
        ok(Row.ScopeId.Value == Entry->ScopeId.Value, "row %lu zone %lu, then %lu\n", i,
           Entry->ScopeId.Value, Row.ScopeId.Value);
    }

    if (Table->NumEntries)
    {
        Row = Table->Table[0];
        Row.InterfaceIndex = 9999;
        Row.InterfaceLuid.Value = 0;
        ok(GetMulticastIpAddressEntry(&Row) == ERROR_FILE_NOT_FOUND, "unknown interface found\n");
    }

    /* A join shows in the table, and leaves it when the socket closes */
    ok(!HasGroup(Four, Group, 0), "239.123.45.17 listed before the join\n");
    WSAStartup(MAKEWORD(2, 2), &Data);
    Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Socket != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Socket != INVALID_SOCKET)
    {
        Request.imr_multiaddr.s_addr = Group;
        Request.imr_interface.s_addr = htonl(INADDR_ANY);
        if (setsockopt(Socket, IPPROTO_IP, IP_ADD_MEMBERSHIP, (char *)&Request, sizeof(Request)) == 0)
        {
            ok(GetMulticastIpAddressTable(AF_INET, &Joined) == NO_ERROR && Joined, "table after join failed\n");
            if (Joined)
                ok(HasGroup(Joined, Group, 0), "joined group missing from the table\n");
        }
        else
            skip("IP_ADD_MEMBERSHIP failed: %d\n", WSAGetLastError());
        closesocket(Socket);
        ok(GetMulticastIpAddressTable(AF_INET, &Left) == NO_ERROR && Left, "table after close failed\n");
        if (Left)
            ok(!HasGroup(Left, Group, 0), "group still listed after the socket closed\n");
    }
    WSACleanup();

done:
    if (Table) FreeMibTable(Table);
    if (Four) FreeMibTable(Four);
    if (Six) FreeMibTable(Six);
    if (Joined) FreeMibTable(Joined);
    if (Left) FreeMibTable(Left);
}

static LONG StableCalls;

static VOID WINAPI
StableCallback(PVOID Context, PMIB_UNICASTIPADDRESS_TABLE Table)
{
    InterlockedIncrement(&StableCalls);
    if (Table) FreeMibTable(Table);
    SetEvent((HANDLE)Context);
}

static VOID
TestStableTable(VOID)
{
    PMIB_UNICASTIPADDRESS_TABLE Table = NULL;
    HANDLE Handle = (HANDLE)0x1234;
    HANDLE Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD Error;
    ULONG i;

    Error = NotifyStableUnicastIpAddressTable(99, &Table, StableCallback, Event, &Handle);
    ok(Error == ERROR_INVALID_PARAMETER, "family 99: error %lu\n", Error);
    ok(Handle == (HANDLE)0x1234, "family 99 touched the handle\n");
    Error = NotifyStableUnicastIpAddressTable(AF_INET, NULL, StableCallback, Event, &Handle);
    ok(Error == ERROR_INVALID_PARAMETER, "NULL table: error %lu\n", Error);

    Error = NotifyStableUnicastIpAddressTable(AF_UNSPEC, &Table, StableCallback, Event, &Handle);
    if (Error == NO_ERROR)
    {
        ok(Table != NULL, "no table\n");
        ok(Handle == NULL, "stable table came with a handle %p\n", Handle);
        for (i = 0; Table && i < Table->NumEntries; i++)
            ok(Table->Table[i].DadState != IpDadStateTentative, "row %lu is tentative\n", i);
        ok(WaitForSingleObject(Event, 300) == WAIT_TIMEOUT, "callback ran for a table already returned\n");
    }
    else
    {
        ok(Error == ERROR_IO_PENDING, "error %lu\n", Error);
        ok(Handle != NULL, "pending without a handle\n");
        ok(WaitForSingleObject(Event, 30000) == WAIT_OBJECT_0, "stable callback never ran\n");
        ok(StableCalls == 1, "callback ran %ld times\n", StableCalls);
        ok(CancelMibChangeNotify2(Handle) == NO_ERROR, "cancel failed\n");
    }
    if (Table) FreeMibTable(Table);
    CloseHandle(Event);
}

static VOID
TestErrorString(VOID)
{
    static const IP_STATUS General[] = { 0, 11016, 11019, 11046, 11050, 5, 87, 12345 };
    WCHAR Expected[128], Text[128];
    DWORD Size, Length, Error;
    ULONG i;

    ok(GetIpErrorString(IP_REQ_TIMED_OUT, Text, NULL) == ERROR_INVALID_PARAMETER, "NULL size accepted\n");

    Size = ARRAYSIZE(Expected);
    ok(GetIpErrorString(IP_GENERAL_FAILURE, Expected, &Size) == NO_ERROR, "general failure text failed\n");
    ok(Size == ARRAYSIZE(Expected), "size changed to %lu on success\n", Size);
    for (i = 0; i < ARRAYSIZE(General); i++)
    {
        Size = ARRAYSIZE(Text);
        Error = GetIpErrorString(General[i], Text, &Size);
        ok(Error == NO_ERROR && !wcscmp(Text, Expected), "code %lu: error %lu text %S\n", General[i], Error, Text);
    }

    Size = ARRAYSIZE(Text);
    ok(GetIpErrorString(IP_REQ_TIMED_OUT, Text, &Size) == NO_ERROR, "timed out text failed\n");
    Length = (DWORD)wcslen(Text);
    ok(Length && Text[Length - 1] == L' ', "text does not end with a space: %S\n", Text);
    ok(wcscmp(Text, Expected), "timed out has the general text\n");
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ENGLISH)
        ok(!wcscmp(Text, L"Request timed out. "), "text %S\n", Text);

    Size = 4;
    ok(GetIpErrorString(IP_REQ_TIMED_OUT, Text, &Size) == ERROR_INSUFFICIENT_BUFFER, "short buffer accepted\n");
    ok(Size == Length, "short buffer size %lu, expected %lu\n", Size, Length);
    Size = 0;
    ok(GetIpErrorString(IP_REQ_TIMED_OUT, NULL, &Size) == ERROR_INSUFFICIENT_BUFFER, "NULL buffer accepted\n");
    ok(Size == Length, "NULL buffer size %lu, expected %lu\n", Size, Length);

    /* Exactly the length succeeds, and nothing is written past it */
    for (i = 0; i < ARRAYSIZE(Text); i++) Text[i] = L'#';
    Size = Length;
    ok(GetIpErrorString(IP_REQ_TIMED_OUT, Text, &Size) == NO_ERROR, "exact buffer failed\n");
    ok(Text[Length] == L'#', "wrote past the buffer\n");
    Size = Length + 1;
    ok(GetIpErrorString(IP_REQ_TIMED_OUT, Text, &Size) == NO_ERROR && Text[Length] == 0, "not terminated\n");
}

START_TEST(NetioTables)
{
    TestMaskToLength();
    TestErrorString();
    TestStackTables();
    TestMulticastTable();
    TestStableTable();
}
