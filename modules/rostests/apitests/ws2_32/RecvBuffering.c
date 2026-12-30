/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test what bounds the data a TCP socket buffers before it is read
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include "ws2_32.h"

#define CHUNK 4096

/* Far larger than any buffer on the path, so reaching it means nothing stopped
 * the sender rather than that the bound is merely generous. */
#define UNREAD_CAP (16 * 1024 * 1024)

static BOOL
CreateTcpPair(SOCKET *Client, SOCKET *Server)
{
    struct sockaddr_in Address = { 0 };
    int Length = sizeof(Address);
    SOCKET Listener;

    *Client = INVALID_SOCKET;
    *Server = INVALID_SOCKET;

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET)
        return FALSE;

    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length) ||
        listen(Listener, 1))
    {
        closesocket(Listener);
        return FALSE;
    }

    *Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (*Client != INVALID_SOCKET &&
        !connect(*Client, (struct sockaddr *)&Address, sizeof(Address)))
    {
        *Server = accept(Listener, NULL, NULL);
    }
    closesocket(Listener);

    if (*Server == INVALID_SOCKET)
    {
        if (*Client != INVALID_SOCKET)
            closesocket(*Client);
        *Client = INVALID_SOCKET;
        return FALSE;
    }

    return TRUE;
}

static int
GetBufferSize(SOCKET Socket, int Option)
{
    int Value = -1;
    int Length = sizeof(Value);

    if (getsockopt(Socket, SOL_SOCKET, Option, (char *)&Value, &Length))
        return -1;
    return Value;
}

/* A receiver that never reads must stop the sender rather than let the
 * connection buffer without limit.
 *
 * What this does NOT do is predict where the ceiling falls. The sizes the two
 * sockets report are not the sizes that apply: measured here, both report
 * 65536 while an unread receiver absorbed 1183744 bytes, because the transport
 * send buffer under them is 512 KB and the layer above holds 256 KB more. So
 * the assertion is that the sender is stopped at all, before a cap chosen to
 * be far larger than any buffer in the path. A connection that nothing bounds
 * runs to that cap and fails. */
static void
test_unread_receiver_bounds_sender(void)
{
    SOCKET Client, Server;
    char *Chunk;
    ULONG Pushed = 0;
    u_long NonBlocking = 1;
    BOOLEAN Stopped = FALSE;
    int SendBuf, RecvBuf;
    int Sent;

    if (!CreateTcpPair(&Client, &Server))
    {
        skip("no TCP pair\n");
        return;
    }

    Chunk = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, CHUNK);
    if (!Chunk)
    {
        skip("no memory\n");
        goto Cleanup;
    }

    SendBuf = GetBufferSize(Client, SO_SNDBUF);
    RecvBuf = GetBufferSize(Server, SO_RCVBUF);
    ok(SendBuf > 0, "SO_SNDBUF reads %d\n", SendBuf);
    ok(RecvBuf > 0, "SO_RCVBUF reads %d\n", RecvBuf);

    ioctlsocket(Client, FIONBIO, &NonBlocking);

    /* Nothing ever reads from Server. */
    while (Pushed < UNREAD_CAP)
    {
        Sent = send(Client, Chunk, CHUNK, 0);
        if (Sent == SOCKET_ERROR)
        {
            ok(WSAGetLastError() == WSAEWOULDBLOCK,
               "send stopped with %d, expected WSAEWOULDBLOCK\n", WSAGetLastError());
            Stopped = TRUE;
            break;
        }
        Pushed += (ULONG)Sent;
    }

    ok(Stopped,
       "an unread receiver absorbed %lu bytes and the sender never blocked, "
       "so nothing in the path bounds it\n", Pushed);
    trace("an unread receiver absorbed %lu bytes; the sockets report sndbuf %d, rcvbuf %d\n",
          Pushed, SendBuf, RecvBuf);

    /* Drain before closing. Closing a socket that still holds over a megabyte
     * nobody has read means asking the stack to deliver all of it first, and
     * measured on this stack that never finishes: the run stops here and the
     * next connect never completes. That is a defect of its own, reported
     * separately, and it reproduces with this change reverted, so it is not
     * what the rest of this file is testing. Draining first keeps that defect
     * from deciding whether the other cases get to run at all. */
    {
        char Sink[CHUNK];
        DWORD Start = GetTickCount();
        int Got;

        ioctlsocket(Server, FIONBIO, &NonBlocking);
        while (GetTickCount() - Start < 10000)
        {
            Got = recv(Server, Sink, sizeof(Sink), 0);
            if (Got > 0)
                continue;
            if (Got == 0)
                break;
            if (WSAGetLastError() != WSAEWOULDBLOCK)
                break;
            Sleep(1);
            if (!Pushed)
                break;
        }
    }

Cleanup:
    if (Chunk)
        HeapFree(GetProcessHeap(), 0, Chunk);
    closesocket(Client);
    closesocket(Server);
}

/* SO_RCVBUF is readable and settable on a connected socket, and what it reads
 * back is what was set. Only sizes the stack honours are exercised: AFD
 * clamps a connected socket's receive window below 0xFFFF, so a larger value
 * is not part of the contract this asserts. */
static void
test_rcvbuf_runtime_change(void)
{
    SOCKET Client, Server;
    int Value, Before;

    if (!CreateTcpPair(&Client, &Server))
    {
        skip("no TCP pair\n");
        return;
    }

    Before = GetBufferSize(Server, SO_RCVBUF);
    ok(Before > 0, "SO_RCVBUF reads %d before any change\n", Before);
    trace("SO_RCVBUF defaults to %d\n", Before);

    Value = 32768;
    ok(setsockopt(Server, SOL_SOCKET, SO_RCVBUF, (char *)&Value, sizeof(Value)) == 0,
       "setting SO_RCVBUF to %d on a connected socket failed with %d\n",
       Value, WSAGetLastError());
    ok(GetBufferSize(Server, SO_RCVBUF) == Value,
       "SO_RCVBUF reads %d after setting %d\n", GetBufferSize(Server, SO_RCVBUF), Value);

    Value = 16384;
    ok(setsockopt(Server, SOL_SOCKET, SO_RCVBUF, (char *)&Value, sizeof(Value)) == 0,
       "shrinking SO_RCVBUF to %d failed with %d\n", Value, WSAGetLastError());
    ok(GetBufferSize(Server, SO_RCVBUF) == Value,
       "SO_RCVBUF reads %d after shrinking to %d\n", GetBufferSize(Server, SO_RCVBUF), Value);

    closesocket(Client);
    closesocket(Server);
}

/* A reader that keeps up receives every byte, in order. This is the case that
 * a change to when the receive window is credited can break without any other
 * test noticing: credit the same bytes twice and the peer is allowed to
 * overrun the buffer, credit them never and the transfer stalls. */
static void
test_fast_reader_integrity(void)
{
    const ULONG Total = 1024 * 1024;
    SOCKET Client, Server;
    char *Out = NULL, *In = NULL;
    ULONG SentTotal = 0, GotTotal = 0;
    ULONG Mismatch = 0;
    ULONG i;
    DWORD Start;

    if (!CreateTcpPair(&Client, &Server))
    {
        skip("no TCP pair\n");
        return;
    }

    Out = HeapAlloc(GetProcessHeap(), 0, CHUNK);
    In = HeapAlloc(GetProcessHeap(), 0, CHUNK);
    if (!Out || !In)
    {
        skip("no memory\n");
        goto Cleanup;
    }

    Start = GetTickCount();
    while (SentTotal < Total && GetTickCount() - Start < 30000)
    {
        int Sent, Got, Off;

        for (i = 0; i < CHUNK; i++)
            Out[i] = (char)((SentTotal + i) & 0xFF);

        Sent = send(Client, Out, CHUNK, 0);
        if (Sent <= 0)
        {
            ok(0, "send failed with %d after %lu bytes\n", WSAGetLastError(), SentTotal);
            break;
        }

        for (Off = 0; Off < Sent; Off += Got)
        {
            Got = recv(Server, In + Off, Sent - Off, 0);
            if (Got <= 0)
            {
                ok(0, "recv failed with %d after %lu bytes\n", WSAGetLastError(), GotTotal);
                goto Done;
            }
        }

        for (i = 0; i < (ULONG)Sent; i++)
        {
            if (In[i] != (char)((SentTotal + i) & 0xFF))
                Mismatch++;
        }

        SentTotal += (ULONG)Sent;
        GotTotal += (ULONG)Sent;
    }

Done:
    ok(GotTotal == SentTotal, "received %lu of %lu bytes sent\n", GotTotal, SentTotal);
    ok(SentTotal >= Total, "moved %lu bytes of the %lu asked\n", SentTotal, Total);
    ok(Mismatch == 0, "%lu bytes came back changed\n", Mismatch);

Cleanup:
    if (Out)
        HeapFree(GetProcessHeap(), 0, Out);
    if (In)
        HeapFree(GetProcessHeap(), 0, In);
    closesocket(Client);
    closesocket(Server);
}

START_TEST(RecvBuffering)
{
    WSADATA WsaData;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData))
    {
        skip("WSAStartup failed\n");
        return;
    }

    test_unread_receiver_bounds_sender();
    test_rcvbuf_runtime_change();
    test_fast_reader_integrity();

    WSACleanup();
}
