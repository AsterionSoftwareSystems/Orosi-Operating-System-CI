/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Creating, changing and deleting IPv4 routes
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

/* 10.214.0.0/16, in network byte order */
#define TEST_PREFIX 0x0000d60aUL
#define TEST_MASK   0x0000ffffUL

static BOOL
FindDefaultRoute(MIB_IPFORWARD_ROW2 *Out)
{
    PMIB_IPFORWARD_TABLE2 Table = NULL;
    BOOL Found = FALSE;
    ULONG i;

    if (GetIpForwardTable2(AF_INET, &Table) != NO_ERROR)
        return FALSE;
    for (i = 0; i < Table->NumEntries; i++)
    {
        if (Table->Table[i].DestinationPrefix.PrefixLength == 0 && Table->Table[i].NextHop.Ipv4.sin_addr.s_addr != 0)
        {
            *Out = Table->Table[i];
            Found = TRUE;
            break;
        }
    }
    FreeMibTable(Table);
    return Found;
}

static DWORD
ReadMetric(const MIB_IPFORWARD_ROW2 *Route, ULONG *Metric)
{
    MIB_IPFORWARD_ROW2 Row = *Route;
    DWORD Error;

    Error = GetIpForwardEntry2(&Row);
    *Metric = Error ? ~0u : Row.Metric;
    return Error;
}

START_TEST(IpForwardEntry)
{
    MIB_IPFORWARD_ROW2 Default, Row;
    MIB_IPFORWARDROW Legacy;
    MIB_IPFORWARD_ROW2 SecondHop;
    MIB_IPINTERFACE_ROW Interface;
    ULONG Metric, InterfaceMetric;
    DWORD Error;

    if (!FindDefaultRoute(&Default))
    {
        skip("no IPv4 default route\n");
        return;
    }

    /* CreateIpForwardEntry2 through the default gateway */
    InitializeIpForwardEntry(&Row);
    Row.InterfaceLuid = Default.InterfaceLuid;
    Row.DestinationPrefix.Prefix.si_family = AF_INET;
    Row.DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr = TEST_PREFIX;
    Row.DestinationPrefix.PrefixLength = 16;
    Row.NextHop = Default.NextHop;
    Row.Metric = 31;
    ok(ReadMetric(&Row, &Metric) == ERROR_NOT_FOUND, "10.214.0.0/16 exists before the test\n");
    Error = CreateIpForwardEntry2(&Row);
    ok(Error == NO_ERROR, "CreateIpForwardEntry2: %lu\n", Error);
    Error = ReadMetric(&Row, &Metric);
    ok(Error == NO_ERROR && Metric == 31, "after create: error %lu, metric %lu\n", Error, Metric);
    Error = CreateIpForwardEntry2(&Row);
    ok(Error == ERROR_OBJECT_ALREADY_EXISTS, "CreateIpForwardEntry2 again: %lu\n", Error);

    /* The next hop is part of the key: the same prefix through another gateway is a second
       route, and both stay in the table */
    SecondHop = Row;
    SecondHop.NextHop.Ipv4.sin_addr.s_addr = htonl(ntohl(Default.NextHop.Ipv4.sin_addr.s_addr) + 1);
    SecondHop.Metric = 32;
    Error = CreateIpForwardEntry2(&SecondHop);
    ok(Error == NO_ERROR, "CreateIpForwardEntry2 with a second next hop: %lu\n", Error);
    if (Error == NO_ERROR)
    {
        Error = ReadMetric(&SecondHop, &Metric);
        ok(Error == NO_ERROR && Metric == 32, "second next hop: error %lu, metric %lu\n", Error, Metric);
        Error = ReadMetric(&Row, &Metric);
        ok(Error == NO_ERROR && Metric == 31, "first route after the second: error %lu, metric %lu\n",
           Error, Metric);
        Error = DeleteIpForwardEntry2(&SecondHop);
        ok(Error == NO_ERROR, "DeleteIpForwardEntry2 of the second next hop: %lu\n", Error);
    }

    /* SetIpForwardEntry2 changes the metric */
    Row.Metric = 33;
    Error = SetIpForwardEntry2(&Row);
    ok(Error == NO_ERROR, "SetIpForwardEntry2: %lu\n", Error);
    Error = ReadMetric(&Row, &Metric);
    ok(Error == NO_ERROR && Metric == 33, "after SetIpForwardEntry2: error %lu, metric %lu\n", Error, Metric);

    /* The legacy SetIpForwardEntry changes it too. Its dwForwardMetric1 counts the interface metric
       as well: Windows 11 26100 stores dwForwardMetric1 minus the interface metric as the route
       metric (35 became 10 on an interface with metric 25). */
    InitializeIpInterfaceEntry(&Interface);
    Interface.Family = AF_INET;
    Interface.InterfaceLuid = Default.InterfaceLuid;
    Error = GetIpInterfaceEntry(&Interface);
    ok(Error == NO_ERROR, "GetIpInterfaceEntry: %lu\n", Error);
    InterfaceMetric = Error ? 0 : Interface.Metric;
    memset(&Legacy, 0, sizeof(Legacy));
    Legacy.dwForwardDest = TEST_PREFIX;
    Legacy.dwForwardMask = TEST_MASK;
    Legacy.dwForwardNextHop = Default.NextHop.Ipv4.sin_addr.s_addr;
    Legacy.dwForwardIfIndex = Default.InterfaceIndex;
    Legacy.dwForwardType = MIB_IPROUTE_TYPE_INDIRECT;
    Legacy.dwForwardProto = MIB_IPPROTO_NETMGMT;
    Legacy.dwForwardMetric1 = InterfaceMetric + 35;
    Error = SetIpForwardEntry(&Legacy);
    ok(Error == NO_ERROR, "SetIpForwardEntry: %lu\n", Error);
    Error = ReadMetric(&Row, &Metric);
    ok(Error == NO_ERROR && Metric == 35, "after SetIpForwardEntry: error %lu, metric %lu\n", Error, Metric);

    /* DeleteIpForwardEntry2 removes it */
    Error = DeleteIpForwardEntry2(&Row);
    ok(Error == NO_ERROR, "DeleteIpForwardEntry2: %lu\n", Error);
    ok(ReadMetric(&Row, &Metric) == ERROR_NOT_FOUND, "route still there after DeleteIpForwardEntry2\n");
    Error = DeleteIpForwardEntry2(&Row);
    ok(Error != NO_ERROR, "DeleteIpForwardEntry2 of a missing route succeeded\n");
    Error = SetIpForwardEntry2(&Row);
    ok(Error != NO_ERROR, "SetIpForwardEntry2 of a missing route succeeded\n");

    /* The legacy pair */
    Error = CreateIpForwardEntry(&Legacy);
    ok(Error == NO_ERROR, "CreateIpForwardEntry: %lu\n", Error);
    Error = ReadMetric(&Row, &Metric);
    ok(Error == NO_ERROR && Metric == 35, "after CreateIpForwardEntry: error %lu, metric %lu\n", Error, Metric);
    Error = DeleteIpForwardEntry(&Legacy);
    ok(Error == NO_ERROR, "DeleteIpForwardEntry: %lu\n", Error);
    ok(ReadMetric(&Row, &Metric) == ERROR_NOT_FOUND, "route still there after DeleteIpForwardEntry\n");
}
