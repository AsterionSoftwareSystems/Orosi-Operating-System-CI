/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test that connects right after an abortive close of a busy receiver succeed
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ws2_32.h"
#include <stdio.h>

/* A receiver that closes a socket with unread data resets that connection. The next
   connections to the same peer must still complete: Windows connects all of them.
   The loopback case always runs. Set WS2_CONNECT_PEER=<ipv4>:<port> to repeat it against a
   remote source/discard server (netsrv.py protocol: 'R' + seconds streams, 'S' discards). */

#define SOCKETS 16
#define CONNECT_TIMEOUT_MS 5000

static SOCKET Listener;
static volatile LONG StopAccepting;

static DWORD WINAPI
SourceThread(PVOID Parameter)
{
    static char Block[65536];
    SOCKET Peer;
    int i;

    UNREFERENCED_PARAMETER(Parameter);

    /* The first connection is the busy one: stream until the receiver resets it. */
    Peer = accept(Listener, NULL, NULL);
    if (Peer == INVALID_SOCKET)
        return 1;
    memset(Block, 'y', sizeof(Block));
    while (send(Peer, Block, sizeof(Block), 0) > 0)
        ;
    closesocket(Peer);
    /* The rest only need to be accepted. */
    for (i = 0; i < SOCKETS && !StopAccepting; i++)
    {
        Peer = accept(Listener, NULL, NULL);
        if (Peer == INVALID_SOCKET)
            break;
        closesocket(Peer);
    }
    return 0;
}

static int
ConnectTimed(const struct sockaddr_in *Address, SOCKET *Out, DWORD *Elapsed)
{
    SOCKET Socket;
    u_long NonBlocking = 1;
    fd_set Write, Except;
    struct timeval Timeout = { CONNECT_TIMEOUT_MS / 1000, (CONNECT_TIMEOUT_MS % 1000) * 1000 };
    DWORD Start = GetTickCount();
    int Error = 0, Length = sizeof(Error);

    *Out = INVALID_SOCKET;
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Socket == INVALID_SOCKET)
        return WSAGetLastError();
    ioctlsocket(Socket, FIONBIO, &NonBlocking);
    if (connect(Socket, (const struct sockaddr *)Address, sizeof(*Address)) == SOCKET_ERROR &&
        WSAGetLastError() != WSAEWOULDBLOCK)
    {
        Error = WSAGetLastError();
        closesocket(Socket);
        return Error;
    }
    FD_ZERO(&Write);
    FD_ZERO(&Except);
    FD_SET(Socket, &Write);
    FD_SET(Socket, &Except);
    if (select(0, NULL, &Write, &Except, &Timeout) != 1)
        Error = WSAETIMEDOUT;
    else if (FD_ISSET(Socket, &Except))
        getsockopt(Socket, SOL_SOCKET, SO_ERROR, (char *)&Error, &Length);
    *Elapsed = GetTickCount() - Start;
    if (Error)
    {
        closesocket(Socket);
        return Error;
    }
    NonBlocking = 0;
    ioctlsocket(Socket, FIONBIO, &NonBlocking);
    *Out = Socket;
    return 0;
}

/* Receive from Busy for Milliseconds, then close it with data still arriving. */
static void
ReceiveThenAbort(SOCKET Busy, DWORD Milliseconds)
{
    static char Buffer[65536];
    DWORD Start = GetTickCount();
    LONGLONG Total = 0;
    int Received;

    while (GetTickCount() - Start < Milliseconds)
    {
        Received = recv(Busy, Buffer, sizeof(Buffer), 0);
        if (Received <= 0)
            break;
        Total += Received;
    }
    ok(Total > 0, "received nothing before the close\n");
    closesocket(Busy);
}

static void
ConnectBurst(const char *Name, const struct sockaddr_in *Address, BOOL Discard)
{
    SOCKET Sockets[SOCKETS];
    DWORD Elapsed, Slowest = 0;
    int i, Error, Connected = 0;

    for (i = 0; i < SOCKETS; i++)
    {
        Elapsed = 0;
        Error = ConnectTimed(Address, &Sockets[i], &Elapsed);
        ok(Error == 0, "%s: connect %d failed with %d after %lu ms\n", Name, i, Error, Elapsed);
        if (!Error)
        {
            Connected++;
            if (Elapsed > Slowest)
                Slowest = Elapsed;
            if (Discard)
                send(Sockets[i], "S", 1, 0);
        }
    }
    trace("%s: %d/%d connected, slowest %lu ms\n", Name, Connected, SOCKETS, Slowest);
    for (i = 0; i < SOCKETS; i++)
    {
        if (Sockets[i] != INVALID_SOCKET)
            closesocket(Sockets[i]);
    }
}

static void
TestLoopback(void)
{
    struct sockaddr_in Address;
    int Length = sizeof(Address);
    SOCKET Busy;
    HANDLE Thread;
    DWORD Elapsed;

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Listener != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Listener == INVALID_SOCKET)
        return;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, SOMAXCONN) == 0, "listen failed: %d\n", WSAGetLastError());
    getsockname(Listener, (struct sockaddr *)&Address, &Length);
    StopAccepting = 0;
    Thread = CreateThread(NULL, 0, SourceThread, NULL, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());

    ok(ConnectTimed(&Address, &Busy, &Elapsed) == 0, "busy connect failed\n");
    if (Busy != INVALID_SOCKET)
        ReceiveThenAbort(Busy, 2000);
    ConnectBurst("loopback", &Address, FALSE);

    InterlockedExchange(&StopAccepting, 1);
    closesocket(Listener);
    if (Thread)
    {
        ok(WaitForSingleObject(Thread, 10000) == WAIT_OBJECT_0, "source thread did not end\n");
        CloseHandle(Thread);
    }
}

static void
TestPeer(const char *Peer)
{
    struct sockaddr_in Address;
    char Host[64], *Colon;
    SOCKET Busy;
    DWORD Elapsed;

    lstrcpynA(Host, Peer, sizeof(Host));
    if (!(Colon = strchr(Host, ':')))
    {
        skip("WS2_CONNECT_PEER '%s' has no port\n", Peer);
        return;
    }
    *Colon = 0;
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr(Host);
    Address.sin_port = htons((u_short)atoi(Colon + 1));

    ok(ConnectTimed(&Address, &Busy, &Elapsed) == 0, "busy connect to %s failed\n", Peer);
    if (Busy == INVALID_SOCKET)
        return;
    /* 'R' and the stream length in seconds, as netsrv.py reads it */
    send(Busy, "R5       ", 9, 0);
    ReceiveThenAbort(Busy, 3000);
    ConnectBurst(Peer, &Address, TRUE);
}

START_TEST(connect_after_abort)
{
    WSADATA Data;
    char Peer[64];

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    TestLoopback();
    if (GetEnvironmentVariableA("WS2_CONNECT_PEER", Peer, sizeof(Peer)))
        TestPeer(Peer);
    else
        skip("WS2_CONNECT_PEER is not set: remote case not run\n");
    WSACleanup();
}
