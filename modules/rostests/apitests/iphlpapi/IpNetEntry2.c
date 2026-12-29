/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for CreateIpNetEntry2, SetIpNetEntry2, DeleteIpNetEntry2 and FlushIpNetTable2 (IPv4)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <icmpapi.h>

/* The state of the entry for Row's address, or 0 when there is none; Last gets the last MAC byte */
static ULONG ReadEntry(const MIB_IPNET_ROW2 *Row, BYTE *Last)
{
    MIB_IPNET_ROW2 Read;

    memset(&Read, 0, sizeof(Read));
    Read.InterfaceIndex = Row->InterfaceIndex;
    Read.Address = Row->Address;
    *Last = 0;
    if (GetIpNetEntry2(&Read) != NO_ERROR)
        return 0;
    *Last = Read.PhysicalAddressLength == 6 ? Read.PhysicalAddress[5] : 0;
    return Read.State;
}

/* Windows 11 26100: the neighbour for the directed broadcast of a prefix that is on the interface is
   stored with the broadcast hardware address, whatever the caller passed. The all-ones host part of a
   shorter prefix is an ordinary neighbour and keeps the address it was given. */
static void TestDirectedBroadcast(DWORD IfIndex, DWORD IfAddr, DWORD IfMask)
{
    static const BYTE Mac[6] = { 0x02, 0x00, 0x5e, 0x10, 0x20, 0x42 };
    static const BYTE AllOnes[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const BYTE Written[6] = { 0x02, 0x00, 0x5e, 0x10, 0x5a, 0x77 };
    MIB_IPNET_ROW2 Row, Read;
    ULONG Host, Mask;
    DWORD Error;

    memset(&Row, 0, sizeof(Row));
    Row.InterfaceIndex = IfIndex;
    Row.Address.si_family = AF_INET;
    Row.Address.Ipv4.sin_family = AF_INET;
    Row.Address.Ipv4.sin_addr.s_addr = IfAddr | ~IfMask;
    Row.PhysicalAddressLength = sizeof(Mac);
    memcpy(Row.PhysicalAddress, Mac, sizeof(Mac));
    Error = CreateIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "CreateIpNetEntry2 of the directed broadcast: %lu\n", Error);
    if (Error == NO_ERROR)
    {
        memset(&Read, 0, sizeof(Read));
        Read.InterfaceIndex = IfIndex;
        Read.Address = Row.Address;
        Error = GetIpNetEntry2(&Read);
        ok(Error == NO_ERROR, "GetIpNetEntry2 of the directed broadcast: %lu\n", Error);
        if (Error == NO_ERROR)
        {
            ok(Read.PhysicalAddressLength == sizeof(AllOnes),
               "directed broadcast address length %lu\n", Read.PhysicalAddressLength);
            ok(memcmp(Read.PhysicalAddress, AllOnes, sizeof(AllOnes)) == 0,
               "directed broadcast stored %02x-%02x-%02x-%02x-%02x-%02x, expected all ones\n",
               Read.PhysicalAddress[0], Read.PhysicalAddress[1], Read.PhysicalAddress[2],
               Read.PhysicalAddress[3], Read.PhysicalAddress[4], Read.PhysicalAddress[5]);
        }

        /* A write to the entry once it exists is not derived: measured on Windows 11 26100, an
           explicit hardware address written over a directed broadcast is stored as it was given. */
        memcpy(Row.PhysicalAddress, Written, sizeof(Written));
        Error = SetIpNetEntry2(&Row);
        ok(Error == NO_ERROR, "SetIpNetEntry2 over the directed broadcast: %lu\n", Error);
        if (Error == NO_ERROR)
        {
            memset(&Read, 0, sizeof(Read));
            Read.InterfaceIndex = IfIndex;
            Read.Address = Row.Address;
            Error = GetIpNetEntry2(&Read);
            ok(Error == NO_ERROR, "GetIpNetEntry2 after the write: %lu\n", Error);
            if (Error == NO_ERROR)
            {
                ok(memcmp(Read.PhysicalAddress, Written, sizeof(Written)) == 0,
                   "a write over the directed broadcast stored %02x-%02x-%02x-%02x-%02x-%02x, "
                   "expected the address it was given\n",
                   Read.PhysicalAddress[0], Read.PhysicalAddress[1], Read.PhysicalAddress[2],
                   Read.PhysicalAddress[3], Read.PhysicalAddress[4], Read.PhysicalAddress[5]);
            }
        }
        memcpy(Row.PhysicalAddress, Mac, sizeof(Mac));
        DeleteIpNetEntry2(&Row);
    }

    /* Only run the counter-case when a strictly shorter prefix gives a different address that is
       still not the interface's own broadcast */
    Mask = ntohl(IfMask);
    Host = ntohl(IfAddr);
    if (Mask == 0 || (Mask << 8) == 0)
        return;
    Mask <<= 8;
    if ((Host | ~Mask) == (ntohl(IfAddr) | ~ntohl(IfMask)))
        return;
    Row.Address.Ipv4.sin_addr.s_addr = htonl(Host | ~Mask);
    Row.PhysicalAddressLength = sizeof(Mac);
    memcpy(Row.PhysicalAddress, Mac, sizeof(Mac));
    Error = CreateIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "CreateIpNetEntry2 of a shorter prefix broadcast: %lu\n", Error);
    if (Error == NO_ERROR)
    {
        memset(&Read, 0, sizeof(Read));
        Read.InterfaceIndex = IfIndex;
        Read.Address = Row.Address;
        if (GetIpNetEntry2(&Read) == NO_ERROR)
            ok(memcmp(Read.PhysicalAddress, Mac, sizeof(Mac)) == 0,
               "a shorter prefix broadcast did not keep the address it was given\n");
        DeleteIpNetEntry2(&Row);
    }
}

/* Windows 11 26100: CreateIpNetEntry2 on an address whose entry was learned (a reachable or stale
   entry from ARP) succeeds and replaces it with a permanent one */
static void TestCreateOverLearned(DWORD IfIndex)
{
    static const BYTE Mac[6] = { 0x02, 0x00, 0x5e, 0x10, 0x20, 0x43 };
    PMIB_IPFORWARDTABLE Routes;
    MIB_IPNET_ROW2 Row;
    ULONG Size = 0, State, Gateway = 0, i;
    char Reply[sizeof(ICMP_ECHO_REPLY) + 32];
    HANDLE Icmp;
    BYTE Last;
    DWORD Error;

    if (GetIpForwardTable(NULL, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER || !(Routes = HeapAlloc(GetProcessHeap(), 0, Size)))
        return;
    if (GetIpForwardTable(Routes, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Routes->dwNumEntries; i++)
        {
            if (Routes->table[i].dwForwardDest == 0 && Routes->table[i].dwForwardMask == 0 &&
                Routes->table[i].dwForwardIfIndex == IfIndex)
            {
                Gateway = Routes->table[i].dwForwardNextHop;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Routes);
    if (!Gateway)
    {
        skip("No default gateway\n");
        return;
    }

    /* Learn the gateway's entry */
    Icmp = IcmpCreateFile();
    if (Icmp != INVALID_HANDLE_VALUE)
    {
        IcmpSendEcho(Icmp, Gateway, "x", 1, NULL, Reply, sizeof(Reply), 2000);
        IcmpCloseHandle(Icmp);
    }
    memset(&Row, 0, sizeof(Row));
    Row.InterfaceIndex = IfIndex;
    Row.Address.Ipv4.sin_family = AF_INET;
    Row.Address.Ipv4.sin_addr.s_addr = Gateway;
    State = ReadEntry(&Row, &Last);
    if (State == 0 || State == NlnsPermanent || State == NlnsIncomplete || State == NlnsUnreachable)
    {
        skip("The gateway has no learned entry (state %lu)\n", State);
        return;
    }

    Row.PhysicalAddressLength = sizeof(Mac);
    memcpy(Row.PhysicalAddress, Mac, sizeof(Mac));
    Error = CreateIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "CreateIpNetEntry2 over a learned entry: %lu\n", Error);
    State = ReadEntry(&Row, &Last);
    ok(State == NlnsPermanent, "entry over a learned one: state %lu\n", State);
    ok(Last == 0x43, "entry over a learned one: last MAC byte %02x\n", Last);

    /* Let the gateway be learned again */
    Error = DeleteIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "DeleteIpNetEntry2 of the gateway entry: %lu\n", Error);
}

START_TEST(IpNetEntry2)
{
    static const BYTE Mac[6] = { 0x02, 0x00, 0x5e, 0x10, 0x20, 0x41 };
    PMIB_IPADDRTABLE Addrs;
    MIB_IPNET_ROW2 Row;
    DWORD IfIndex, IfAddr = 0, IfMask = 0, Error, i;
    ULONG Size = 0, State;
    BYTE Last;

    Error = CreateIpNetEntry2(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "CreateIpNetEntry2(NULL): %lu\n", Error);

    if (GetBestInterface(inet_addr("8.8.8.8"), &IfIndex) != NO_ERROR ||
        GetIpAddrTable(NULL, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER ||
        !(Addrs = HeapAlloc(GetProcessHeap(), 0, Size)))
    {
        skip("No IPv4 interface with a default route\n");
        return;
    }
    if (GetIpAddrTable(Addrs, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addrs->dwNumEntries; i++)
        {
            if (Addrs->table[i].dwIndex == IfIndex && Addrs->table[i].dwAddr != 0)
            {
                IfAddr = Addrs->table[i].dwAddr;
                IfMask = Addrs->table[i].dwMask;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Addrs);
    if (!IfAddr)
    {
        skip("No IPv4 address on the default route's interface\n");
        return;
    }

    memset(&Row, 0, sizeof(Row));
    Row.InterfaceIndex = IfIndex;
    Row.Address.Ipv4.sin_family = AF_INET;
    Row.Address.Ipv4.sin_addr.s_addr = (IfAddr & IfMask) | (htonl(205) & ~IfMask);
    Row.PhysicalAddressLength = sizeof(Mac);
    memcpy(Row.PhysicalAddress, Mac, sizeof(Mac));

    /* It does not exist normally */
    DeleteIpNetEntry2(&Row);
    ok(ReadEntry(&Row, &Last) == 0, "an entry exists before the test\n");

    Error = CreateIpNetEntry2(&Row);
    if (Error == ERROR_ACCESS_DENIED)
    {
        skip("Changing the neighbour table needs an elevated caller\n");
        return;
    }
    ok(Error == NO_ERROR, "CreateIpNetEntry2: %lu\n", Error);
    State = ReadEntry(&Row, &Last);
    ok(State == NlnsPermanent, "created entry: state %lu\n", State);
    ok(Last == 0x41, "created entry: last MAC byte %02x\n", Last);
    Error = CreateIpNetEntry2(&Row);
    ok(Error == ERROR_OBJECT_ALREADY_EXISTS, "CreateIpNetEntry2 again: %lu\n", Error);

    Row.PhysicalAddress[5] = 0x42;
    Error = SetIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "SetIpNetEntry2: %lu\n", Error);
    State = ReadEntry(&Row, &Last);
    ok(State == NlnsPermanent, "changed entry: state %lu\n", State);
    ok(Last == 0x42, "changed entry: last MAC byte %02x\n", Last);

    Error = DeleteIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "DeleteIpNetEntry2: %lu\n", Error);
    ok(ReadEntry(&Row, &Last) == 0, "entry still there after DeleteIpNetEntry2\n");
    /* No check on a second delete: on Windows 11 the first can leave an unreachable row behind,
       which the second deletes successfully */
    Error = SetIpNetEntry2(&Row);
    ok(Error == ERROR_NOT_FOUND, "SetIpNetEntry2 of a missing entry: %lu\n", Error);

    /* FlushIpNetTable2 removes permanent entries too */
    Error = CreateIpNetEntry2(&Row);
    ok(Error == NO_ERROR, "CreateIpNetEntry2 before the flush: %lu\n", Error);
    Error = FlushIpNetTable2(AF_INET, IfIndex);
    ok(Error == NO_ERROR, "FlushIpNetTable2: %lu\n", Error);
    ok(ReadEntry(&Row, &Last) == 0, "entry still there after FlushIpNetTable2\n");

    TestDirectedBroadcast(IfIndex, IfAddr, IfMask);
    TestCreateOverLearned(IfIndex);
}
