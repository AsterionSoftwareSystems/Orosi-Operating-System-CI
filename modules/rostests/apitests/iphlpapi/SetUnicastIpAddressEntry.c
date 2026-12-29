/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     SetUnicastIpAddressEntry changes an existing IPv4 address
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>

#define TEST_ADDRESS_V4     0x0a4d0008  /* 10.77.0.8, host order */
#define ABSENT_ADDRESS_V4   0x0a4d00f8  /* 10.77.0.248, never created */
#define TEST_PREFIX_V4      24

/* Lifetimes to write. Both are finite and distinguishable from the infinite
   value the initializer leaves, so a read-back cannot pass by accident. */
#define TEST_PREFERRED      1200
#define TEST_VALID          2400

static NET_LUID TestLuid;

static BOOLEAN FindTestInterface(VOID)
{
    PMIB_IF_TABLE2 Table = NULL;
    ULONG i;
    BOOLEAN Found = FALSE;

    if (GetIfTable2(&Table) != NO_ERROR || Table == NULL)
    {
        skip("GetIfTable2 failed, no interface to test on\n");
        return FALSE;
    }

    for (i = 0; i < Table->NumEntries; i++)
    {
        MIB_IF_ROW2 *Row = &Table->Table[i];

        if (Row->Type == IF_TYPE_SOFTWARE_LOOPBACK)
            continue;
        if (Row->OperStatus != IfOperStatusUp)
            continue;

        TestLuid = Row->InterfaceLuid;
        Found = TRUE;
        trace("testing on interface %lu\n", (ULONG)Row->InterfaceIndex);
        break;
    }

    FreeMibTable(Table);

    if (!Found)
        skip("no interface that is up and not loopback\n");

    return Found;
}

static VOID FillRow(_Out_ PMIB_UNICASTIPADDRESS_ROW Row, _In_ ULONG HostAddress)
{
    InitializeUnicastIpAddressEntry(Row);
    Row->InterfaceLuid = TestLuid;
    Row->Address.si_family = AF_INET;
    Row->Address.Ipv4.sin_family = AF_INET;
    Row->Address.Ipv4.sin_addr.s_addr = htonl(HostAddress);
}

START_TEST(SetUnicastIpAddressEntry)
{
    MIB_UNICASTIPADDRESS_ROW Row, Read;
    WSADATA WsaData;
    DWORD Error;
    UINT8 PrefixBefore;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }

    if (!FindTestInterface())
    {
        WSACleanup();
        return;
    }

    /* Setting an address that is not there cannot be confused with setting
       one that is, so it is checked first and on its own. Whatever the error
       is, it must not be success: a caller that is told nothing went wrong
       will believe the address it named now holds what it asked for. */
    FillRow(&Row, ABSENT_ADDRESS_V4);
    Row.PreferredLifetime = TEST_PREFERRED;
    Row.ValidLifetime = TEST_VALID;
    Error = SetUnicastIpAddressEntry(&Row);
    ok(Error != NO_ERROR,
       "set on an address that was never created returned success\n");

    /* Everything below needs an address that exists, and creating it is not
       what is under test, so a failure here is reported as a skip rather
       than as a failure of the set. */
    FillRow(&Row, TEST_ADDRESS_V4);
    DeleteUnicastIpAddressEntry(&Row);

    FillRow(&Row, TEST_ADDRESS_V4);
    Row.OnLinkPrefixLength = TEST_PREFIX_V4;
    Error = CreateUnicastIpAddressEntry(&Row);
    if (Error != NO_ERROR)
    {
        skip("could not create the address to set: %lu\n", Error);
        WSACleanup();
        return;
    }

    FillRow(&Read, TEST_ADDRESS_V4);
    if (GetUnicastIpAddressEntry(&Read) != NO_ERROR)
    {
        skip("could not read the address back after creating it\n");
        FillRow(&Row, TEST_ADDRESS_V4);
        DeleteUnicastIpAddressEntry(&Row);
        WSACleanup();
        return;
    }
    PrefixBefore = Read.OnLinkPrefixLength;

    /* The call under test. The lifetimes are changed and the prefix length
       is left at the "unchanged" value, because a set that quietly writes
       255 into the prefix while reporting success is the failure mode most
       likely to go unnoticed. */
    FillRow(&Row, TEST_ADDRESS_V4);
    Row.PreferredLifetime = TEST_PREFERRED;
    Row.ValidLifetime = TEST_VALID;
    Error = SetUnicastIpAddressEntry(&Row);
    ok(Error == NO_ERROR,
       "SetUnicastIpAddressEntry on an IPv4 address returned %lu\n", Error);

    /* Returning success is not the same as having done anything, which is
       exactly how the create path misled me, so the change is read back
       rather than trusted. */
    FillRow(&Read, TEST_ADDRESS_V4);
    Error = GetUnicastIpAddressEntry(&Read);
    ok(Error == NO_ERROR, "GetUnicastIpAddressEntry after the set: %lu\n", Error);
    if (Error == NO_ERROR)
    {
        ok(Read.PreferredLifetime == TEST_PREFERRED,
           "PreferredLifetime read back as %lu, expected %lu\n",
           Read.PreferredLifetime, (ULONG)TEST_PREFERRED);
        ok(Read.ValidLifetime == TEST_VALID,
           "ValidLifetime read back as %lu, expected %lu\n",
           Read.ValidLifetime, (ULONG)TEST_VALID);
        ok(Read.OnLinkPrefixLength == PrefixBefore,
           "the prefix length was changed to %u by a set that did not ask "
           "for it, expected %u\n",
           Read.OnLinkPrefixLength, PrefixBefore);
    }

    /* A valid lifetime shorter than the preferred one is not a thing an
       address can be, so it has to be refused rather than stored. */
    FillRow(&Row, TEST_ADDRESS_V4);
    Row.PreferredLifetime = TEST_VALID;
    Row.ValidLifetime = TEST_PREFERRED;
    Error = SetUnicastIpAddressEntry(&Row);
    ok(Error != NO_ERROR,
       "set with a valid lifetime shorter than the preferred one was "
       "accepted\n");

    FillRow(&Row, TEST_ADDRESS_V4);
    Error = DeleteUnicastIpAddressEntry(&Row);
    ok(Error == NO_ERROR, "DeleteUnicastIpAddressEntry returned %lu\n", Error);

    WSACleanup();
}
