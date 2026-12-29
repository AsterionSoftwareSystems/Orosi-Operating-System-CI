/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     IP, TCP, UDP and ICMP statistics
 */

#include <apitest.h>
#include <iphlpapi.h>

/* These four entry points are the ones M1 stage 5 has to reimplement on NSI: today they are served by
   the TDI ioctl path in ipstats_reactos.c. The test pins what can be pinned BEFORE that work, so the
   reimplementation can be shown to preserve the behaviour instead of asserted to.

   What is asserted here is only what is documented or structurally true whatever the traffic has been:
   the return codes, the rejection of a NULL buffer, the enumerated fields and the ordering of the
   retransmission bounds. The counters themselves are TRACED, never asserted against a value and never
   compared between two reads - they are live and they move for reasons that have nothing to do with
   this test. The one exception is that a counter must not go backwards, which is asserted; a 32-bit
   counter could in principle wrap between two adjacent calls, but that needs four billion events in
   the microseconds between them. */

static VOID
TestIpStatistics(VOID)
{
    MIB_IPSTATS First, Second;
    DWORD Error;

    Error = GetIpStatistics(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "GetIpStatistics(NULL) returned %lu\n", Error);

    memset(&First, 0xaa, sizeof(First));
    Error = GetIpStatistics(&First);
    ok_eq_ulong(Error, (DWORD)NO_ERROR);
    if (Error != NO_ERROR)
        return;

    ok(First.dwForwarding == MIB_IP_FORWARDING || First.dwForwarding == MIB_IP_NOT_FORWARDING,
       "dwForwarding is %lu, expected 1 or 2\n", First.dwForwarding);
    ok(First.dwDefaultTTL >= 1 && First.dwDefaultTTL <= 255,
       "dwDefaultTTL is %lu, expected 1 to 255\n", First.dwDefaultTTL);
    /* The stack always has at least the loopback interface and an address on it */
    ok(First.dwNumIf >= 1, "dwNumIf is %lu\n", First.dwNumIf);
    ok(First.dwNumAddr >= 1, "dwNumAddr is %lu\n", First.dwNumAddr);

    trace("ip: ttl %lu, in %lu (hdr err %lu, addr err %lu, unknown proto %lu, discard %lu, deliver %lu), "
          "fwd %lu, out req %lu (discard %lu, no route %lu), routes %lu\n",
          First.dwDefaultTTL, First.dwInReceives, First.dwInHdrErrors, First.dwInAddrErrors,
          First.dwInUnknownProtos, First.dwInDiscards, First.dwInDelivers, First.dwForwDatagrams,
          First.dwOutRequests, First.dwOutDiscards, First.dwOutNoRoutes, First.dwNumRoutes);

    Error = GetIpStatistics(&Second);
    ok_eq_ulong(Error, (DWORD)NO_ERROR);
    if (Error == NO_ERROR)
    {
        ok(Second.dwInReceives >= First.dwInReceives,
           "dwInReceives went backwards: %lu then %lu\n", First.dwInReceives, Second.dwInReceives);
        ok(Second.dwOutRequests >= First.dwOutRequests,
           "dwOutRequests went backwards: %lu then %lu\n", First.dwOutRequests, Second.dwOutRequests);
        /* dwNumIf, dwNumAddr and dwNumRoutes are not counters and may legitimately change either way */
    }
}

static VOID
TestTcpStatistics(VOID)
{
    MIB_TCPSTATS Stats;
    DWORD Error;

    Error = GetTcpStatistics(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "GetTcpStatistics(NULL) returned %lu\n", Error);

    memset(&Stats, 0xaa, sizeof(Stats));
    Error = GetTcpStatistics(&Stats);
    ok_eq_ulong(Error, (DWORD)NO_ERROR);
    if (Error != NO_ERROR)
        return;

    ok(Stats.dwRtoAlgorithm >= MIB_TCP_RTO_OTHER && Stats.dwRtoAlgorithm <= MIB_TCP_RTO_VANJ,
       "dwRtoAlgorithm is %lu, expected 1 to 4\n", Stats.dwRtoAlgorithm);
    ok(Stats.dwRtoMin <= Stats.dwRtoMax,
       "dwRtoMin %lu is above dwRtoMax %lu\n", Stats.dwRtoMin, Stats.dwRtoMax);
    /* A dynamic connection limit is reported as -1; any other value is a real limit */
    ok(Stats.dwMaxConn == (DWORD)-1 || Stats.dwMaxConn <= 0x7fffffff,
       "dwMaxConn is %lu\n", Stats.dwMaxConn);

    trace("tcp: rto alg %lu, rto %lu-%lu, maxconn %ld, active %lu, passive %lu, failed %lu, reset %lu, "
          "established %lu, in %lu, out %lu, retrans %lu, errs %lu, outrst %lu\n",
          Stats.dwRtoAlgorithm, Stats.dwRtoMin, Stats.dwRtoMax, (LONG)Stats.dwMaxConn,
          Stats.dwActiveOpens, Stats.dwPassiveOpens, Stats.dwAttemptFails, Stats.dwEstabResets,
          Stats.dwCurrEstab, Stats.dwInSegs, Stats.dwOutSegs, Stats.dwRetransSegs, Stats.dwInErrs,
          Stats.dwOutRsts);
}

static VOID
TestUdpStatistics(VOID)
{
    MIB_UDPSTATS Stats;
    DWORD Error;

    Error = GetUdpStatistics(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "GetUdpStatistics(NULL) returned %lu\n", Error);

    memset(&Stats, 0xaa, sizeof(Stats));
    Error = GetUdpStatistics(&Stats);
    ok_eq_ulong(Error, (DWORD)NO_ERROR);
    if (Error != NO_ERROR)
        return;

    trace("udp: in %lu, no port %lu, errs %lu, out %lu, addrs %lu\n",
          Stats.dwInDatagrams, Stats.dwNoPorts, Stats.dwInErrors, Stats.dwOutDatagrams,
          Stats.dwNumAddrs);
}

static VOID
TestIcmpStatistics(VOID)
{
    MIB_ICMP Stats;
    DWORD Error;

    Error = GetIcmpStatistics(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "GetIcmpStatistics(NULL) returned %lu\n", Error);

    memset(&Stats, 0xaa, sizeof(Stats));
    Error = GetIcmpStatistics(&Stats);
    ok_eq_ulong(Error, (DWORD)NO_ERROR);
    if (Error != NO_ERROR)
        return;

    trace("icmp in: msgs %lu, errs %lu, echo %lu, echo reply %lu, unreach %lu, ttl %lu\n",
          Stats.stats.icmpInStats.dwMsgs, Stats.stats.icmpInStats.dwErrors,
          Stats.stats.icmpInStats.dwEchos, Stats.stats.icmpInStats.dwEchoReps,
          Stats.stats.icmpInStats.dwDestUnreachs, Stats.stats.icmpInStats.dwTimeExcds);
    trace("icmp out: msgs %lu, errs %lu, echo %lu, echo reply %lu, unreach %lu, ttl %lu\n",
          Stats.stats.icmpOutStats.dwMsgs, Stats.stats.icmpOutStats.dwErrors,
          Stats.stats.icmpOutStats.dwEchos, Stats.stats.icmpOutStats.dwEchoReps,
          Stats.stats.icmpOutStats.dwDestUnreachs, Stats.stats.icmpOutStats.dwTimeExcds);
}

START_TEST(IpStatistics)
{
    TestIpStatistics();
    TestTcpStatistics();
    TestUdpStatistics();
    TestIcmpStatistics();
}
