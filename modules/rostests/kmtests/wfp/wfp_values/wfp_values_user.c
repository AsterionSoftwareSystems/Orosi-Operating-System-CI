/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform classification value probe, user-mode part.
 *              Prints the incoming values each ALE classification of a set of socket
 *              operations carries, for comparison with another system run of this test.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>

#include "wfp_values.h"

static WFPVALUES_LOG Log;

static
VOID
Arm(
    _In_ DWORD ProcessId)
{
    ULONG Buffer = ProcessId;
    DWORD Length = 0;

    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPVALUES_ARM, &Buffer, sizeof(Buffer), &Length), ERROR_SUCCESS);
}

/* One line per classification: layer, IRQL, value count, then index:type=value for every
   value that is present */
static
VOID
Report(
    _In_ PCSTR Scenario,
    _In_ BOOLEAN ExpectAny)
{
    CHAR Line[1024];
    DWORD Length = sizeof(Log);
    ULONG Entry, Index, Count;
    int Used;

    Arm(0);
    ZeroMemory(&Log, sizeof(Log));
    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPVALUES_QUERY, &Log, 0, &Length), ERROR_SUCCESS);
    if (ExpectAny)
    {
        ok(Log.Count != 0, "%s: no classification recorded\n", Scenario);
    }
    trace("%s: %lu classifications\n", Scenario, Log.Count);
    for (Entry = 0; Entry < min(Log.Count, WFPVALUES_MAX_ENTRIES); Entry++)
    {
        Used = _snprintf(Line, sizeof(Line), "%s L%lu irql%lu n%lu", Scenario,
                         Log.Entries[Entry].LayerId, Log.Entries[Entry].Irql, Log.Entries[Entry].ValueCount);
        Count = min(Log.Entries[Entry].ValueCount, WFPVALUES_MAX_VALUES);
        for (Index = 0; Index < Count && Used > 0 && Used < (int)sizeof(Line) - 40; Index++)
        {
            if (Log.Entries[Entry].Values[Index].Type != 0)
            {
                Used += _snprintf(Line + Used, sizeof(Line) - Used, " %lu:%lu=%I64x", Index,
                                  Log.Entries[Entry].Values[Index].Type,
                                  Log.Entries[Entry].Values[Index].Value);
            }
        }
        Line[sizeof(Line) - 1] = 0;
        trace("%s\n", Line);
    }
}

static
SOCKET
Bound(
    _In_ int Type,
    _In_ ULONG Address,
    _In_ USHORT Port)
{
    struct sockaddr_in Local;
    SOCKET Socket = socket(AF_INET, Type, Type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP);

    ZeroMemory(&Local, sizeof(Local));
    Local.sin_family = AF_INET;
    Local.sin_addr.s_addr = htonl(Address);
    Local.sin_port = htons(Port);
    ok(bind(Socket, (struct sockaddr *)&Local, sizeof(Local)) == 0, "bind %lx:%u failed: %d\n",
       Address, Port, WSAGetLastError());
    return Socket;
}

static
VOID
SendTo(
    _In_ SOCKET Socket,
    _In_ ULONG Address,
    _In_ USHORT Port)
{
    struct sockaddr_in Remote;
    char Byte = 'v';

    ZeroMemory(&Remote, sizeof(Remote));
    Remote.sin_family = AF_INET;
    Remote.sin_addr.s_addr = htonl(Address);
    Remote.sin_port = htons(Port);
    ok(sendto(Socket, &Byte, 1, 0, (struct sockaddr *)&Remote, sizeof(Remote)) == 1,
       "sendto %lx:%u failed: %d\n", Address, Port, WSAGetLastError());
}

/* The address this host would use to reach the network, or 0 when it has none: the local
   address of a connected UDP socket, else the first host address outside 127/8 */
static
ULONG
OwnAddress(VOID)
{
    struct sockaddr_in Remote, Local;
    int Length = sizeof(Local);
    SOCKET Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct hostent *Host;
    char Name[256];
    ULONG Address = 0, Candidate, Index;

    ZeroMemory(&Remote, sizeof(Remote));
    Remote.sin_family = AF_INET;
    Remote.sin_addr.s_addr = htonl(0xC0000201);   /* 192.0.2.1, documentation range: nothing is sent */
    Remote.sin_port = htons(9);
    if (connect(Socket, (struct sockaddr *)&Remote, sizeof(Remote)) == 0 &&
        getsockname(Socket, (struct sockaddr *)&Local, &Length) == 0)
    {
        Address = ntohl(Local.sin_addr.s_addr);
    }
    closesocket(Socket);
    trace("connected udp local address %lx\n", Address);
    if (Address != 0 && (Address >> 24) != 127)
    {
        return Address;
    }

    Address = 0;
    if (gethostname(Name, sizeof(Name)) == 0 && (Host = gethostbyname(Name)) != NULL && Host->h_addrtype == AF_INET)
    {
        for (Index = 0; Host->h_addr_list[Index] != NULL; Index++)
        {
            CopyMemory(&Candidate, Host->h_addr_list[Index], sizeof(Candidate));
            Candidate = ntohl(Candidate);
            if ((Candidate >> 24) != 127 && Candidate != 0)
            {
                Address = Candidate;
                break;
            }
        }
    }
    return Address;
}

START_TEST(WfpValues)
{
    const USHORT Port = WFPVALUES_PORT_BASE;
    struct sockaddr_in Remote;
    SOCKET Socket, Other, Listener, Accepted;
    WSADATA WsaData;
    DWORD Pid = GetCurrentProcessId(), Error;
    ULONG Own;
    BOOL On = TRUE;
    char Byte;

    Error = WSAStartup(MAKEWORD(2, 2), &WsaData);
    ok_eq_int(Error, 0);
    if (Error)
    {
        return;
    }
    Error = KmtLoadAndOpenDriver(L"WfpValues", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
    {
        WSACleanup();
        return;
    }
    ok_eq_int(KmtSendToDriver(IOCTL_WFPVALUES_SETUP), ERROR_SUCCESS);
    Own = OwnAddress();
    trace("own address %lx\n", Own);

    /* Binds */
    Arm(Pid);
    Socket = Bound(SOCK_DGRAM, INADDR_ANY, Port);
    Report("udp-bind-any-port", TRUE);
    closesocket(Socket);

    Arm(Pid);
    Socket = Bound(SOCK_DGRAM, INADDR_LOOPBACK, Port + 1);
    Report("udp-bind-loopback-port", TRUE);
    closesocket(Socket);

    Arm(Pid);
    Socket = Bound(SOCK_DGRAM, INADDR_ANY, 0);
    Report("udp-bind-any-0", TRUE);
    closesocket(Socket);

    Arm(Pid);
    Socket = Bound(SOCK_STREAM, INADDR_ANY, 0);
    Report("tcp-bind-any-0", TRUE);
    closesocket(Socket);

    if (Own != 0)
    {
        Arm(Pid);
        Socket = Bound(SOCK_STREAM, Own, Port + 2);
        Report("tcp-bind-own-port", TRUE);
        closesocket(Socket);
    }

    /* TCP listen, loopback connect and accept */
    Arm(Pid);
    Listener = Bound(SOCK_STREAM, INADDR_ANY, Port + 3);
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());
    Report("tcp-listen-any", TRUE);

    Arm(Pid);
    ZeroMemory(&Remote, sizeof(Remote));
    Remote.sin_family = AF_INET;
    Remote.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Remote.sin_port = htons(Port + 3);
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Socket, (struct sockaddr *)&Remote, sizeof(Remote)) == 0, "connect failed: %d\n", WSAGetLastError());
    Accepted = accept(Listener, NULL, NULL);
    Report("tcp-connect-loopback", TRUE);
    closesocket(Accepted);
    closesocket(Socket);

    if (Own != 0)
    {
        Arm(Pid);
        Remote.sin_addr.s_addr = htonl(Own);
        Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(connect(Socket, (struct sockaddr *)&Remote, sizeof(Remote)) == 0, "connect failed: %d\n", WSAGetLastError());
        Accepted = accept(Listener, NULL, NULL);
        Report("tcp-connect-own", TRUE);
        closesocket(Accepted);
        closesocket(Socket);
    }
    closesocket(Listener);

    /* UDP datagrams by destination kind */
    Other = Bound(SOCK_DGRAM, INADDR_ANY, Port + 4);

    Arm(Pid);
    Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    SendTo(Socket, INADDR_LOOPBACK, Port + 4);
    recv(Other, &Byte, 1, 0);
    Report("udp-send-loopback", TRUE);
    closesocket(Socket);

    if (Own != 0)
    {
        Arm(Pid);
        Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        SendTo(Socket, Own, Port + 4);
        recv(Other, &Byte, 1, 0);
        Report("udp-send-own", TRUE);
        closesocket(Socket);

        Arm(Pid);
        Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        setsockopt(Socket, SOL_SOCKET, SO_BROADCAST, (char *)&On, sizeof(On));
        SendTo(Socket, INADDR_BROADCAST, Port + 5);
        Report("udp-send-broadcast", TRUE);
        closesocket(Socket);

        Arm(Pid);
        Socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        SendTo(Socket, 0xEF010203, Port + 5);   /* 239.1.2.3 */
        Report("udp-send-multicast", TRUE);
        closesocket(Socket);
    }
    else
    {
        skip(FALSE, "No address outside the loopback network\n");
    }
    closesocket(Other);

    ok_eq_int(KmtSendToDriver(IOCTL_WFPVALUES_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
