/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A created address is tentative, then becomes bindable on its own
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>

/* Test addresses on an interface that already works. The point is not the
   addresses but whether a socket can use them afterwards, so they go on an
   ordinary Ethernet interface rather than on loopback, where duplicate
   address detection is skipped and nothing would be proven. */
#define TEST_ADDRESS_V4     0x0a4d0005  /* 10.77.0.5, host order */
#define TEST_PREFIX_V4      24
#define TEST_PREFIX_V6      64

/* An address created this way is reported tentative while duplicate address
   detection runs, and a bind on it fails with WSAEADDRNOTAVAIL until
   detection finishes. That is what RFC 4862 requires of detection and what
   Windows is documented as doing; the probe counts and their spacing are a
   configuration, so this test waits for the state to change rather than
   asserting a timing. Being briefly unusable is the behaviour to match, not
   a defect, and this test guards it.

   The wait watches for the state to change rather than sleeping a fixed
   time, so a failure says when the address actually became usable rather
   than when a guessed timeout expired. The promotion is not evenly spaced,
   so no particular delay is required here, only that it happens, depending on
   where the create falls relative to the detection tick - so an exact time
   would be a flaky check. */
#define DAD_WAIT_MS         12000
#define DAD_POLL_MS         50

static NET_LUID TestLuid;

static const IN6_ADDR TestAddressV6 =
    {{{ 0xfd, 0x00, 0x00, 0x77, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x05 }}};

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
        /*
         * Up and not loopback is not enough. The table also carries rows for
         * filter interfaces and for software interfaces that have no address
         * binding at all, and on Windows 11 26100 one of those sorts ahead of
         * the real adapter: adding an address to it fails with
         * ERROR_NOT_FOUND, which this test would read as the machine refusing
         * the family. A row that is real hardware and not a filter is the one
         * an address can be put on.
         */
        if (Row->InterfaceAndOperStatusFlags.FilterInterface)
            continue;
        if (!Row->InterfaceAndOperStatusFlags.HardwareInterface)
            continue;

        TestLuid = Row->InterfaceLuid;
        Found = TRUE;
        trace("testing on interface %lu, type %lu, media %lu\n",
              (ULONG)Row->InterfaceIndex, (ULONG)Row->Type,
              (ULONG)Row->MediaType);
        break;
    }

    FreeMibTable(Table);

    if (!Found)
        skip("no interface that is up and not loopback\n");

    return Found;
}

static VOID FillRow(_Out_ PMIB_UNICASTIPADDRESS_ROW Row, _In_ ADDRESS_FAMILY Family)
{
    InitializeUnicastIpAddressEntry(Row);
    Row->InterfaceLuid = TestLuid;
    Row->Address.si_family = Family;

    if (Family == AF_INET)
    {
        Row->Address.Ipv4.sin_family = AF_INET;
        Row->Address.Ipv4.sin_addr.s_addr = htonl(TEST_ADDRESS_V4);
    }
    else
    {
        Row->Address.Ipv6.sin6_family = AF_INET6;
        Row->Address.Ipv6.sin6_addr = TestAddressV6;
    }
}

/* Returns the winsock error, or 0 when the address could be bound. */
static int TryBind(_In_ ADDRESS_FAMILY Family)
{
    SOCKADDR_STORAGE Local;
    SOCKET Socket;
    int Length, Error = 0;

    Socket = socket(Family, SOCK_DGRAM, IPPROTO_UDP);
    if (Socket == INVALID_SOCKET)
    {
        skip("socket() failed: %d\n", WSAGetLastError());
        return -1;
    }

    ZeroMemory(&Local, sizeof(Local));
    if (Family == AF_INET)
    {
        SOCKADDR_IN *In = (SOCKADDR_IN *)&Local;
        In->sin_family = AF_INET;
        In->sin_addr.s_addr = htonl(TEST_ADDRESS_V4);
        Length = sizeof(*In);
    }
    else
    {
        SOCKADDR_IN6 *In6 = (SOCKADDR_IN6 *)&Local;
        In6->sin6_family = AF_INET6;
        In6->sin6_addr = TestAddressV6;
        Length = sizeof(*In6);
    }

    if (bind(Socket, (SOCKADDR *)&Local, Length) == SOCKET_ERROR)
        Error = WSAGetLastError();

    closesocket(Socket);
    return Error;
}

static VOID TestFamily(_In_ ADDRESS_FAMILY Family, _In_ UINT8 PrefixLength,
                       _In_ PCSTR Name)
{
    MIB_UNICASTIPADDRESS_ROW Row, Read;
    NL_DAD_STATE DadAfterCreate = (NL_DAD_STATE)-1;
    BOOLEAN BecamePreferred = FALSE, SawLeaveTentative = FALSE;
    BOOLEAN AlreadyReported = FALSE;
    int BindError, BindErrorAfterWait = -1;
    ULONG Waited = 0, LeftTentative = 0;
    DWORD Error;

    trace("--- %s ---\n", Name);

    /* Leave nothing behind from an earlier run, and do not report the
       tidy-up as a result of its own. */
    FillRow(&Row, Family);
    DeleteUnicastIpAddressEntry(&Row);

    FillRow(&Row, Family);
    Row.OnLinkPrefixLength = PrefixLength;

    Error = CreateUnicastIpAddressEntry(&Row);
    if (Error == ERROR_ACCESS_DENIED)
    {
        skip("%s: creating an address needs administrative rights\n", Name);
        return;
    }
    if (Error == ERROR_NOT_FOUND || Error == ERROR_INVALID_PARAMETER)
    {
        /* The family can be disabled on the interface, which is a
           configuration and not a result. */
        skip("%s: the interface did not accept an address of this family: %lu\n",
             Name, Error);
        return;
    }
    ok(Error == NO_ERROR, "%s: CreateUnicastIpAddressEntry returned %lu\n",
       Name, Error);
    if (Error != NO_ERROR)
        return;

    /* The address must come back, or there is nothing to say about binding
       it. Checked before the bind so that a failure here is not reported as
       a bind failure. */
    FillRow(&Read, Family);
    Error = GetUnicastIpAddressEntry(&Read);
    ok(Error == NO_ERROR, "%s: GetUnicastIpAddressEntry after the create: %lu\n",
       Name, Error);
    if (Error == NO_ERROR)
    {
        DadAfterCreate = Read.DadState;
        ok(Read.OnLinkPrefixLength == PrefixLength,
           "%s: prefix length read back as %u, expected %u\n",
           Name, Read.OnLinkPrefixLength, PrefixLength);
    }

    /* While detection is still running the address must be tentative and
       must not be bindable. A stack that handed it out at once would be
       answering with an address it has not yet established is free. */
    BindError = TryBind(Family);
    if (BindError < 0)
    {
        DeleteUnicastIpAddressEntry(&Row);
        return;
    }
    ok(DadAfterCreate == IpDadStateTentative,
       "%s: DadState right after the create is %d, expected %d (tentative)\n",
       Name, (int)DadAfterCreate, (int)IpDadStateTentative);
    ok(BindError == WSAEADDRNOTAVAIL,
       "%s: bind while the address is tentative returned %d, expected %d\n",
       Name, BindError, (int)WSAEADDRNOTAVAIL);

    /* And it must then become usable on its own. An address that stays
       tentative for ever is a real defect, and a different one from an
       address that is briefly unusable, so the two are reported apart. */
    if (BindError != 0)
    {
        while (Waited < DAD_WAIT_MS)
        {
            Sleep(DAD_POLL_MS);
            Waited += DAD_POLL_MS;

            FillRow(&Read, Family);
            if (GetUnicastIpAddressEntry(&Read) != NO_ERROR)
            {
                ok(FALSE, "%s: the address stopped being readable after %lu ms\n",
                   Name, Waited);
                AlreadyReported = TRUE;
                break;
            }

            if (!SawLeaveTentative && Read.DadState != IpDadStateTentative)
            {
                SawLeaveTentative = TRUE;
                BecamePreferred = (BOOLEAN)(Read.DadState == IpDadStatePreferred);
                LeftTentative = Waited;
                ok(BecamePreferred,
                   "%s: the address left tentative for state %d, not preferred\n",
                   Name, (int)Read.DadState);
                /* Duplicate, deprecated or invalid is where it stays. Going
                   round again would report the same thing once per poll. */
                if (!BecamePreferred)
                {
                    AlreadyReported = TRUE;
                    break;
                }
            }

            BindErrorAfterWait = TryBind(Family);
            if (BindErrorAfterWait == 0)
                break;
            if (BindErrorAfterWait < 0)
            {
                /* Without a socket there is nothing further to learn here,
                   but the address this test created is still this test's to
                   remove, so this leaves by the same road as a success. */
                AlreadyReported = TRUE;
                break;
            }
        }

        trace("%s: left tentative after %lu ms, bound after %lu ms\n",
              Name, LeftTentative, Waited);

        /* Each way out of the wait has said what went wrong already, and
           saying it again here would count one defect twice. */
        if (!AlreadyReported)
            ok(BindErrorAfterWait == 0,
               "%s: the address never became usable: still %d after %lu ms, "
               "DadState last read %d\n",
               Name, BindErrorAfterWait, Waited, (int)Read.DadState);
    }

    FillRow(&Row, Family);
    Error = DeleteUnicastIpAddressEntry(&Row);
    ok(Error == NO_ERROR, "%s: DeleteUnicastIpAddressEntry returned %lu\n",
       Name, Error);

    /* Once deleted the address must stop working, or the delete is as
       cosmetic as the create would have been. */
    if (Error == NO_ERROR)
    {
        BindError = TryBind(Family);
        ok(BindError != 0, "%s: the address still bound after it was deleted\n",
           Name);
    }
}

START_TEST(CreateUnicastIpAddressEntry)
{
    WSADATA WsaData;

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

    /* Both families, because they do not share a path: IPv4 goes through
       AddIPAddress and the transport's own address list, IPv6 through a
       separate set-address request. A defect in one says nothing about the
       other. */
    TestFamily(AF_INET, TEST_PREFIX_V4, "IPv4");
    TestFamily(AF_INET6, TEST_PREFIX_V6, "IPv6");

    WSACleanup();
}
