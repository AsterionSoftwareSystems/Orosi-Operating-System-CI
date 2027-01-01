/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Closing a socket that still holds data the peer has not read
 * COPYRIGHT:   Leeway Open Software
 */

#include "ws2_32.h"
#include <winreg.h>

#define ESCNL  "\n"
#define ESCBS  "\\"
#define CHUNK       8192
#define PUSH_CAP    (32 * 1024 * 1024)
#define CLOSE_WAIT  5000        /* a close that has not returned by now is hung */
#define DRAIN_WAIT  10000
#define RESET_WAIT  5000        /* a reset not reported by now was not reported */

/* closesocket is called on its own thread so that a close which never returns
 * fails this case instead of stopping the run. The thread is left behind when
 * that happens: it is holding the very transport state under test, and there
 * is no way to take it back. */
typedef struct _CLOSE_CALL
{
    SOCKET Socket;
    BOOLEAN SendDirectionOnly;
    int Result;
    int Error;
    DWORD Elapsed;
} CLOSE_CALL;

static DWORD WINAPI
CloseThread(LPVOID Parameter)
{
    CLOSE_CALL *Call = Parameter;
    DWORD Start = GetTickCount();

    if (Call->SendDirectionOnly)
        Call->Result = shutdown(Call->Socket, SD_SEND);
    else
        Call->Result = closesocket(Call->Socket);
    Call->Error = (Call->Result == 0) ? 0 : WSAGetLastError();
    Call->Elapsed = GetTickCount() - Start;
    return 0;
}

/* TRUE when the close returned at all; Call then holds what it returned. */
static BOOLEAN
CloseWithin(SOCKET Socket, DWORD Limit, CLOSE_CALL *Call)
{
    HANDLE Thread;
    DWORD Waited;

    Call->Socket = Socket;
    Call->Result = 0;
    Call->Error = 0;
    Call->Elapsed = 0;

    Thread = CreateThread(NULL, 0, CloseThread, Call, 0, NULL);
    if (Thread == NULL)
        return FALSE;

    Waited = WaitForSingleObject(Thread, Limit);
    CloseHandle(Thread);
    return (Waited == WAIT_OBJECT_0);
}

static SOCKET
MakeListener(USHORT *PortOut)
{
    SOCKET Listener;
    struct sockaddr_in Address;
    int Length = sizeof(Address);

    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET)
        return INVALID_SOCKET;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) ||
        listen(Listener, 4) ||
        getsockname(Listener, (struct sockaddr *)&Address, &Length))
    {
        closesocket(Listener);
        return INVALID_SOCKET;
    }
    *PortOut = Address.sin_port;
    return Listener;
}

static BOOLEAN
MakePair(SOCKET *ClientOut, SOCKET *ServerOut)
{
    SOCKET Listener, Client, Server;
    struct sockaddr_in Address;
    USHORT Port = 0;

    Listener = MakeListener(&Port);
    if (Listener == INVALID_SOCKET)
        return FALSE;

    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Client == INVALID_SOCKET)
    {
        closesocket(Listener);
        return FALSE;
    }

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr("127.0.0.1");
    Address.sin_port = Port;

    if (connect(Client, (struct sockaddr *)&Address, sizeof(Address)))
    {
        closesocket(Client);
        closesocket(Listener);
        return FALSE;
    }

    Server = accept(Listener, NULL, NULL);
    closesocket(Listener);
    if (Server == INVALID_SOCKET)
    {
        closesocket(Client);
        return FALSE;
    }

    *ClientOut = Client;
    *ServerOut = Server;
    return TRUE;
}

/* As MakePair, but the listener is handed back instead of being closed, so a
   case can decide for itself whether the listening socket is still open when
   the connection it produced is reset. MakePair closes it immediately after
   accept, which makes every other case in this file a listener-already-closed
   case without ever saying so. */
static BOOLEAN
MakePairKeepingListener(SOCKET *ClientOut, SOCKET *ServerOut, SOCKET *ListenerOut)
{
    SOCKET Listener, Client, Server;
    struct sockaddr_in Address;
    USHORT Port = 0;

    Listener = MakeListener(&Port);
    if (Listener == INVALID_SOCKET)
        return FALSE;

    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Client == INVALID_SOCKET)
    {
        closesocket(Listener);
        return FALSE;
    }

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr("127.0.0.1");
    Address.sin_port = Port;

    if (connect(Client, (struct sockaddr *)&Address, sizeof(Address)))
    {
        closesocket(Client);
        closesocket(Listener);
        return FALSE;
    }

    Server = accept(Listener, NULL, NULL);
    if (Server == INVALID_SOCKET)
    {
        closesocket(Client);
        closesocket(Listener);
        return FALSE;
    }

    *ClientOut = Client;
    *ServerOut = Server;
    *ListenerOut = Listener;
    return TRUE;
}

/* Fills the path until the sender is refused, reading nothing at the far end.
   Returns the number of bytes the sender was allowed to hand over. */
static ULONG
StuffSender(SOCKET Client)
{
    char *Buffer;
    ULONG Pushed = 0;
    ULONG NonBlocking = 1;
    int Sent;

    Buffer = HeapAlloc(GetProcessHeap(), 0, CHUNK);
    if (Buffer == NULL)
        return 0;
    FillMemory(Buffer, CHUNK, 'x');

    ioctlsocket(Client, FIONBIO, &NonBlocking);
    while (Pushed < PUSH_CAP)
    {
        Sent = send(Client, Buffer, CHUNK, 0);
        if (Sent == SOCKET_ERROR || Sent == 0)
            break;
        Pushed += Sent;
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return Pushed;
}

/* Reads until the peer says there is no more. Reports the byte count, and the
   error or zero that ended it. */
static ULONG
DrainReceiver(SOCKET Server, int *EndError)
{
    char *Buffer;
    ULONG Got = 0;
    ULONG NonBlocking = 1;
    DWORD Start = GetTickCount();
    int Read;

    *EndError = -1;
    Buffer = HeapAlloc(GetProcessHeap(), 0, CHUNK);
    if (Buffer == NULL)
        return 0;

    ioctlsocket(Server, FIONBIO, &NonBlocking);
    while (GetTickCount() - Start < DRAIN_WAIT)
    {
        Read = recv(Server, Buffer, CHUNK, 0);
        if (Read > 0)
        {
            Got += Read;
            continue;
        }
        if (Read == 0)
        {
            *EndError = 0;          /* orderly end of stream */
            break;
        }
        if (WSAGetLastError() != WSAEWOULDBLOCK)
        {
            *EndError = WSAGetLastError();
            break;
        }
        Sleep(1);
    }

    HeapFree(GetProcessHeap(), 0, Buffer);
    return Got;
}

static void
SetLinger(SOCKET Socket, int OnOff, int Seconds)
{
    struct linger Linger;

    Linger.l_onoff = (u_short)OnOff;
    Linger.l_linger = (u_short)Seconds;
    ok(setsockopt(Socket, SOL_SOCKET, SO_LINGER, (char *)&Linger, sizeof(Linger)) == 0,
       "SO_LINGER %d,%d could not be set: %d\n", OnOff, Seconds, WSAGetLastError());
}

/* Linger on with a zero timeout: the connection is reset, and what the peer
   had not read is thrown away. Measured on Windows 11 26100. */
static void test_abortive_close_discards(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, Got;
    int EndError;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair\n");
        return;
    }

    SetLinger(Client, 1, 0);
    Pushed = StuffSender(Client);
    trace("abortive: the sender handed over %lu bytes\n", Pushed);

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "an abortive closesocket had not returned after %u ms\n", CLOSE_WAIT);
        closesocket(Server);
        return;
    }
    ok(Call.Result == 0, "an abortive closesocket returned %d, error %d\n",
       Call.Result, Call.Error);

    Got = DrainReceiver(Server, &EndError);
    ok(Got == 0, "an abortive close left %lu of %lu bytes readable, expected none\n",
       Got, Pushed);
    ok(EndError == WSAECONNRESET,
       "after an abortive close the receiver ended with %d, expected %d\n",
       EndError, (int)WSAECONNRESET);

    closesocket(Server);
}

/* Linger on with a timeout, on a non-blocking socket: the close does not
   happen, it is refused, and the handle is still open. */
static void test_linger_nonblocking_refuses(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, NonBlocking = 1;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair\n");
        return;
    }

    SetLinger(Client, 1, 5);
    Pushed = StuffSender(Client);
    ioctlsocket(Client, FIONBIO, &NonBlocking);
    trace("linger non-blocking: the sender handed over %lu bytes\n", Pushed);

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "closesocket on a non-blocking lingering socket had not returned "
              "after %u ms, when it should refuse at once\n", CLOSE_WAIT);
        closesocket(Server);
        return;
    }

    ok(Call.Result == SOCKET_ERROR && Call.Error == WSAEWOULDBLOCK,
       "closesocket on a non-blocking lingering socket returned %d error %d, "
       "expected -1 and %d\n", Call.Result, Call.Error, (int)WSAEWOULDBLOCK);

    closesocket(Server);
}

/* Linger on with a timeout, on a blocking socket: the close waits for the
   timeout, and then resets, losing what was queued. */
static void test_linger_blocking_waits_then_resets(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, Got;
    int EndError;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair\n");
        return;
    }

    SetLinger(Client, 1, 2);
    Pushed = StuffSender(Client);
    trace("linger blocking: the sender handed over %lu bytes\n", Pushed);

    /* The socket was made non-blocking to fill it; the linger wait is a
       property of a blocking close, so hand it back first. */
    {
        ULONG Blocking = 0;
        ioctlsocket(Client, FIONBIO, &Blocking);
    }

    if (!CloseWithin(Client, 2 * 2000 + CLOSE_WAIT, &Call))
    {
        ok(0, "a lingering closesocket had not returned well after its own "
              "2 second timeout\n");
        closesocket(Server);
        return;
    }
    ok(Call.Result == 0, "a lingering closesocket returned %d, error %d\n",
       Call.Result, Call.Error);
    ok(Call.Elapsed >= 1500,
       "a lingering closesocket returned after %lu ms, expected it to wait "
       "about its 2 second timeout\n", Call.Elapsed);

    Got = DrainReceiver(Server, &EndError);
    ok(Got == 0, "an expired linger left %lu of %lu bytes readable, expected none\n",
       Got, Pushed);
    ok(EndError == WSAECONNRESET,
       "after an expired linger the receiver ended with %d, expected %d\n",
       EndError, (int)WSAECONNRESET);

    closesocket(Server);
}

/* Shutting down the send direction takes the same route through the
   transport as a default close, and is specified to return at once. The
   peer must still receive everything already accepted and then the end of
   the stream. The handle stays open throughout, so this case sees the
   disconnect on its own, with the lifetime of the socket not involved: if
   this passes and the default close does not, what is missing is the
   teardown, not the disconnect. */
static void test_shutdown_send_returns_and_still_delivers(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, Got;
    int EndError;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair" ESCNL);
        return;
    }

    Pushed = StuffSender(Client);
    trace("shutdown: the sender handed over %lu bytes, none of them read" ESCNL,
          Pushed);

    Call.SendDirectionOnly = TRUE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "shutdown(SD_SEND) did not return within %u ms on a socket "
              "holding %lu bytes the peer had not read; it has to return at "
              "once and finish behind the call" ESCNL, CLOSE_WAIT, Pushed);
        closesocket(Server);
        return;
    }

    ok(Call.Result == 0, "shutdown(SD_SEND) returned %d, error %d" ESCNL,
       Call.Result, Call.Error);
    ok(Call.Elapsed < 1000,
       "shutdown(SD_SEND) took %lu ms, expected it to return at once" ESCNL,
       Call.Elapsed);

    Got = DrainReceiver(Server, &EndError);
    ok(Got == Pushed,
       "after the sender shut its send direction down, the receiver got %lu "
       "of the %lu bytes handed over; shutting down the send direction must "
       "still deliver them" ESCNL, Got, Pushed);
    ok(EndError == 0,
       "after shutdown(SD_SEND) the receiver ended with %d, expected an "
       "orderly end of stream" ESCNL, EndError);

    closesocket(Client);
    closesocket(Server);
}

/* The default, and the case that matters: no SO_LINGER at all. The close
   returns at once, the connection outlives the handle, every byte already
   accepted is still delivered, and the stream then ends in order.
   Measured on Windows 11 26100: the close took 0.091 ms and the receiver
   afterwards read every one of the bytes that had been handed over.
   This case is last because a close that never returns leaves a thread
   holding transport state, which would cost the other cases their run. */
static void test_default_close_returns_and_still_delivers(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, Got;
    int EndError;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair\n");
        return;
    }

    Pushed = StuffSender(Client);
    trace("default: the sender handed over %lu bytes, none of them read\n", Pushed);

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "closesocket did not return within %u ms on a socket holding %lu "
              "bytes the peer had not read; with no SO_LINGER set it has to "
              "return at once and finish the close behind the handle\n",
           CLOSE_WAIT, Pushed);
        closesocket(Server);
        return;
    }

    ok(Call.Result == 0, "closesocket returned %d, error %d\n", Call.Result, Call.Error);
    ok(Call.Elapsed < 1000,
       "closesocket took %lu ms with no SO_LINGER set, expected it to return "
       "at once\n", Call.Elapsed);

    Got = DrainReceiver(Server, &EndError);
    ok(Got == Pushed,
       "after the sender closed, the receiver got %lu of the %lu bytes the "
       "sender had handed over; a default close must still deliver them\n",
       Got, Pushed);
    ok(EndError == 0,
       "after a default close the receiver ended with %d, expected an orderly "
       "end of stream\n", EndError);

    closesocket(Server);
}

/* How long an endpoint may outlive its handle, and how many may do so at
   once, are bounds this driver sets for itself. They have no documented
   Windows equivalent, and they are deliberately far above anything a
   normal workload reaches, which also puts them out of reach of a test:
   thousands of endpoints each holding a stalled connection, or minutes
   of waiting.

   So this case asks the driver what its bound is and runs only when it
   has been set low enough to reach. What it requires is that an endpoint
   refused the wait still ends, and ends abortively, rather than hanging
   or quietly behaving as though it had been granted it. The endpoint
   that was granted the wait is checked in the same breath, so a run
   where nothing is delivered at all cannot pass. */
static ULONG OrphanEndpointLimit(void)
{
    HKEY Key;
    DWORD Value = 0, Size = sizeof(Value), Type = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM" ESCBS "CurrentControlSet" ESCBS "Services" ESCBS "Afd" ESCBS "Parameters",
                      0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return (ULONG)-1;

    if (RegQueryValueExW(Key, L"MaxOrphanedEndpoints", NULL, &Type,
                         (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        RegCloseKey(Key);
        return (ULONG)-1;
    }

    RegCloseKey(Key);
    return (ULONG)Value;
}

static void test_orphan_limit_ends_abortive(void)
{
    SOCKET ClientA = INVALID_SOCKET, ServerA = INVALID_SOCKET;
    SOCKET ClientB = INVALID_SOCKET, ServerB = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Limit, PushedA, PushedB, GotA, GotB;
    int EndErrorA, EndErrorB;

    Limit = OrphanEndpointLimit();
    if (Limit == (ULONG)-1)
    {
        skip("the endpoint wait limit is not set, so the driver is using its "
             "own; this case needs it set to 1" ESCNL);
        return;
    }
    if (Limit != 1)
    {
        skip("the endpoint wait limit is %lu; this case needs it set to 1" ESCNL,
             Limit);
        return;
    }

    if (!MakePair(&ClientA, &ServerA))
    {
        skip("no loopback pair" ESCNL);
        return;
    }
    if (!MakePair(&ClientB, &ServerB))
    {
        skip("no second loopback pair" ESCNL);
        closesocket(ClientA);
        closesocket(ServerA);
        return;
    }

    PushedA = StuffSender(ClientA);
    PushedB = StuffSender(ClientB);
    trace("limit: the senders handed over %lu and %lu bytes, none of them read"
          ESCNL, PushedA, PushedB);

    /* The first close takes the one wait the driver is allowing. Its peer
       is not reading, so it is still holding it when the second closes. */
    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(ClientA, CLOSE_WAIT, &Call))
    {
        ok(0, "the first closesocket did not return within %u ms" ESCNL, CLOSE_WAIT);
        closesocket(ServerA);
        closesocket(ClientB);
        closesocket(ServerB);
        return;
    }

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(ClientB, CLOSE_WAIT, &Call))
    {
        ok(0, "the closesocket refused the wait did not return within %u ms; "
              "being over the limit has to end it, not hang it" ESCNL, CLOSE_WAIT);
        closesocket(ServerA);
        closesocket(ServerB);
        return;
    }

    ok(Call.Result == 0, "the closesocket refused the wait returned %d, error %d"
       ESCNL, Call.Result, Call.Error);

    GotB = DrainReceiver(ServerB, &EndErrorB);
    GotA = DrainReceiver(ServerA, &EndErrorA);

    trace("limit: refused got %lu of %lu ending %d, granted got %lu of %lu "
          "ending %d" ESCNL, GotB, PushedB, EndErrorB, GotA, PushedA, EndErrorA);

    ok(GotB < PushedB,
       "the endpoint refused the wait delivered all %lu bytes; over the limit "
       "it has to end abortively instead" ESCNL, PushedB);
    ok(EndErrorB != 0,
       "the endpoint refused the wait ended its stream in order; over the "
       "limit the peer has to be told the connection is gone, not left to "
       "read a stream that stops short and looks complete" ESCNL);
    ok(GotA == PushedA,
       "the endpoint granted the wait got %lu of %lu bytes; the limit must "
       "only affect the one it refused" ESCNL, GotA, PushedA);

    closesocket(ServerA);
    closesocket(ServerB);
}

/* An endpoint that outlives its handle still has a transport connection
   under it, so the peer can still send to it, and nothing will ever read
   what arrives. Measured on Windows 11 26100, the peer's send is refused
   with WSAECONNRESET and the receiver loses what it had not already read.

   Either way the endpoint has to survive the attempt for the whole time it
   waits, which is what catches a receive buffer released while a receive is
   still posted against it. The damage from that is a write into freed pool,
   so the thing to watch on the run is the kernel log, not only these
   assertions: this case is worth keeping for that even where the two
   expectations below are marked. */
static void test_peer_sends_during_the_wait(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed, Got, Sent = 0;
    char *Block;
    int EndError, i, Result;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair" ESCNL);
        return;
    }

    Block = malloc(CHUNK);
    if (Block == NULL)
    {
        skip("out of memory" ESCNL);
        closesocket(Client);
        closesocket(Server);
        return;
    }
    memset(Block, 'W', CHUNK);

    Pushed = StuffSender(Client);
    trace("sends-during-wait: the sender handed over %lu bytes, none read"
          ESCNL, Pushed);

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "closesocket did not return within %u ms" ESCNL, CLOSE_WAIT);
        free(Block);
        closesocket(Server);
        return;
    }

    /* Send into it while it is waiting. The handle is gone, so there is
       nobody to read this; it only has to be survivable. */
    for (i = 0; i < 16; i++)
    {
        Result = send(Server, Block, CHUNK, 0);
        if (Result <= 0)
            break;
        Sent += (ULONG)Result;
    }
    trace("sends-during-wait: sent %lu bytes back into the waiting endpoint, "
          "last result %d error %d" ESCNL, Sent, Result,
          Result <= 0 ? (int)WSAGetLastError() : 0);

    Got = DrainReceiver(Server, &EndError);
    /* Measured on Windows 11 26100: sending into an endpoint whose handle has
       gone is refused with WSAECONNRESET, and that reset costs the receiver
       everything it had not already read. The send above is traced rather
       than asserted because it is the reset that this case is about.

       These two expectations are what Windows does, so they hold there as
       plain checks. This platform delivers all of it and ends the stream in
       order instead, which is why they are marked here and only here, until
       the transport resets such an endpoint itself. */
    todo_ros
    {
    ok(Got == 0,
       "with the peer sending during the wait, the receiver got %lu of the "
       "%lu bytes handed over; a peer that sends to an endpoint whose handle "
       "has gone resets it, which costs the receiver the rest" ESCNL,
       Got, Pushed);
    ok(EndError == WSAECONNRESET,
       "after the wait finished the receiver ended with %d, expected %d from "
       "the reset the peer's send provoked" ESCNL,
       EndError, (int)WSAECONNRESET);
    }

    free(Block);
    closesocket(Server);
}

/* WSAPoll is not in every import library this test is built against, and a
   platform without it should report that rather than fail to load. */
typedef struct _NRT_POLLFD
{
    SOCKET fd;
    SHORT events;
    SHORT revents;
} NRT_POLLFD;

typedef int (WSAAPI *NRT_WSAPOLL)(NRT_POLLFD *, ULONG, INT);

#define NRT_POLLRDNORM  0x0100
#define NRT_POLLERR     0x0001
#define NRT_POLLHUP     0x0002

/* What a receiver can observe at the instant its peer resets a connection it
   has not read from, with data still buffered for it.

   This is the edge the notification is about. Our transport tells the socket
   layer a connection was reset only by failing a receive that is posted
   against it, and with a full buffer there is none posted, so the endpoint is
   not told at all until a reader has drained everything. Whatever a reader
   can see at this moment on Windows is therefore the contract the
   notification has to produce, and each of the five things below is a
   separate observable: how much the socket says is available, whether it
   selects readable, whether it selects exceptional, what a poll reports, and
   what a one-byte receive does.

   Only the two that Windows 11 26100 is already known to produce are
   asserted; the rest are traced, because this case exists to be measured on
   Windows before the mechanism is designed, not to encode a guess about it. */
static void test_what_a_reset_reports_with_a_full_buffer(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed;
    u_long Available = (u_long)-1;
    fd_set Readable, Exceptional;
    struct timeval Immediately;
    NRT_WSAPOLL PollEntry;
    NRT_POLLFD Poll;
    int ReadableResult, ExceptionalResult, PollResult = -2, Received, Error;
    char One;
    HMODULE Ws2;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair" ESCNL);
        return;
    }

    SetLinger(Client, 1, 0);
    Pushed = StuffSender(Client);
    trace("reset-reports: the sender handed over %lu bytes, none read" ESCNL,
          Pushed);

    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "an abortive closesocket had not returned after %u ms" ESCNL,
           CLOSE_WAIT);
        closesocket(Server);
        return;
    }

    /* Deliberately no wait here: the question is what is observable at once.
       A delay would measure what the stack settles to, which is a different
       question and one the drain in the other cases already answers. */
    if (ioctlsocket(Server, FIONREAD, &Available) != 0)
        Available = (u_long)-1;

    FD_ZERO(&Readable);
    FD_SET(Server, &Readable);
    Immediately.tv_sec = 0;
    Immediately.tv_usec = 0;
    ReadableResult = select(0, &Readable, NULL, NULL, &Immediately);

    FD_ZERO(&Exceptional);
    FD_SET(Server, &Exceptional);
    Immediately.tv_sec = 0;
    Immediately.tv_usec = 0;
    ExceptionalResult = select(0, NULL, NULL, &Exceptional, &Immediately);

    Poll.fd = Server;
    Poll.events = NRT_POLLRDNORM;
    Poll.revents = 0;
    Ws2 = GetModuleHandleW(L"ws2_32.dll");
    PollEntry = Ws2 ? (NRT_WSAPOLL)GetProcAddress(Ws2, "WSAPoll") : NULL;
    if (PollEntry != NULL)
        PollResult = PollEntry(&Poll, 1, 0);

    Received = recv(Server, &One, 1, 0);
    Error = Received < 0 ? WSAGetLastError() : 0;

    trace("reset-reports: FIONREAD %ld, select readable %d, select "
          "exceptional %d, WSAPoll %d revents 0x%04x, recv %d error %d" ESCNL,
          (long)Available, ReadableResult, ExceptionalResult, PollResult,
          (unsigned)(USHORT)Poll.revents, Received, Error);

    if (PollEntry == NULL)
        trace("reset-reports: WSAPoll is not exported here, so its column "
              "above is not a measurement" ESCNL);

    /* The two Windows 11 26100 already answers, through the drain in
       test_abortive_close_discards: nothing of the unread data survives a
       reset, and a receive after one fails with it. */
    ok(Available == 0,
       "with a reset peer the socket says %ld bytes are available; a reset "
       "leaves nothing to read" ESCNL, (long)Available);
    ok(Received < 0 && Error == WSAECONNRESET,
       "a receive after the peer reset returned %d error %d, expected a "
       "failure with %d" ESCNL, Received, Error, (int)WSAECONNRESET);

    /* The two readiness views of the same socket at the same moment, both
       measured on Windows 11 26100. select calls it readable, because a
       failing receive is something a reader must be woken for, while WSAPoll
       reports error and hangup and does NOT set POLLRDNORM, because there is
       nothing there to read. A reset endpoint therefore has to answer those
       two interfaces differently out of one state, and pinning both is the
       point: satisfying one of them is what an implementation does when it
       has understood only half of this. */
    ok(ReadableResult == 1,
       "select reported %d sockets readable on a reset endpoint, expected 1: "
       "a reader has to be woken to collect the failure" ESCNL,
       ReadableResult);
    ok(ExceptionalResult == 0,
       "select reported %d sockets exceptional on a reset endpoint, expected "
       "0: a reset is reported to the reader, not as an out-of-band "
       "condition" ESCNL, ExceptionalResult);

    if (PollEntry != NULL)
    {
        ok((Poll.revents & (NRT_POLLERR | NRT_POLLHUP)) ==
               (NRT_POLLERR | NRT_POLLHUP),
           "WSAPoll gave revents 0x%04x on a reset endpoint, expected both "
           "POLLERR and POLLHUP in it" ESCNL,
           (unsigned)(USHORT)Poll.revents);
        ok((Poll.revents & NRT_POLLRDNORM) == 0,
           "WSAPoll gave revents 0x%04x on a reset endpoint, which claims "
           "POLLRDNORM; a reset leaves nothing normal to read, so this must "
           "not be set even though select calls the socket readable" ESCNL,
           (unsigned)(USHORT)Poll.revents);
    }
    else
    {
        skip("WSAPoll is not exported here, so its two columns above are "
             "not measurements" ESCNL);
    }

    closesocket(Server);
}

/* A reset that arrives after the handle is gone.

   An endpoint that outlives its handle is the population this change is
   about: it is still registered with the transport, so a disconnect can
   still be indicated against it, and there is no handle left for that
   indication to be delivered through. The report is handled on a work
   item rather than on the thread that raised it, so the endpoint can be
   on its way out while the report about it is still being acted on.

   What this case pins is that the endpoint survives that overlap. There
   is no Windows figure to compare against: the wait an endpoint is
   granted after its handle closes is this driver's own bound, so the
   overlap has no documented equivalent to measure. The observable is
   that the stack is still serving sockets afterwards, and the kernel log
   on the run says more than the assertion below does, because a teardown
   that races the report writes into freed pool, which a later socket
   call need not notice. */
static void test_reset_arrives_after_the_handle_is_gone(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    SOCKET AfterClient = INVALID_SOCKET, AfterServer = INVALID_SOCKET;
    CLOSE_CALL Call;
    ULONG Pushed;
    char Probe[16] = "after the reset";
    char Echo[sizeof(Probe)];
    int Moved = 0;

    if (!MakePair(&Client, &Server))
    {
        skip("no loopback pair" ESCNL);
        return;
    }

    Pushed = StuffSender(Client);
    trace("orphan reset: the sender handed over %lu bytes, none of them read"
          ESCNL, Pushed);

    /* A default close while the peer is not reading: the endpoint keeps the
       connection under it and outlives the handle. */
    Call.SendDirectionOnly = FALSE;
    if (!CloseWithin(Client, CLOSE_WAIT, &Call))
    {
        ok(0, "the closesocket that orphans the endpoint did not return within "
              "%u ms" ESCNL, CLOSE_WAIT);
        closesocket(Server);
        return;
    }
    ok(Call.Result == 0, "the closesocket that orphans the endpoint returned %d,"
       " error %d" ESCNL, Call.Result, Call.Error);

    /* Reset it from the far end, with no handle left on this one. */
    SetLinger(Server, 1, 0);
    ok(closesocket(Server) == 0,
       "the abortive close that resets the orphaned endpoint failed with %d"
       ESCNL, WSAGetLastError());

    /* Leave the report a moment of its own, so that it is acted on while the
       endpoint is being taken down rather than long after it is gone. */
    Sleep(500);

    if (!MakePair(&AfterClient, &AfterServer))
    {
        ok(0, "no loopback pair could be made after the reset; the stack has to "
              "keep serving sockets through it" ESCNL);
        return;
    }

    if (send(AfterClient, Probe, sizeof(Probe), 0) == (int)sizeof(Probe))
        Moved = recv(AfterServer, Echo, sizeof(Echo), 0);

    ok(Moved == (int)sizeof(Probe) && memcmp(Echo, Probe, sizeof(Probe)) == 0,
       "a loopback pair made after the reset moved %d of %u bytes; the stack has"
       " to still carry traffic once a disconnect has been reported about an "
       "endpoint whose handle was already gone" ESCNL,
       Moved, (unsigned)sizeof(Probe));

    closesocket(AfterClient);
    closesocket(AfterServer);
}

/* Does an accepted connection still learn of a reset once the socket that
   accepted it has been closed?

   An accepted socket never binds, so it has no address file of its own: the
   registration that asks the transport for disconnect events belongs to the
   address file the LISTENER bound. If that registration is torn down when the
   listening handle closes, then every connection taken from that listener
   stops being told about a reset the moment the listener goes away - which is
   the ordinary shape of a server, and is also what MakePair does to every
   other case in this file.

   So the two cases below differ in one step and one step only: whether the
   listening socket is closed before the peer resets. Both then ask the same
   question of the accepted socket, and both must answer it the same way. A
   difference between them is not a timing artefact; it says the reporting is
   tied to a handle that has nothing to do with the connection.

   Nothing is pushed through the connection first, deliberately. What is being
   measured here is whether the reset is REPORTED, not what it does to data
   already queued, and keeping the path empty means the answer cannot be
   confused with a discard policy. The receive timeout is what keeps a missing
   report from hanging the run: a reset that is never reported shows up as
   WSAETIMEDOUT, which is a different answer from the wrong error rather than
   no answer at all. */
static void CheckAResetIsReported(SOCKET Server, const char *Listening)
{
    DWORD Timeout = RESET_WAIT;
    char One;
    int Received, Error;

    setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout,
               sizeof(Timeout));

    Received = recv(Server, &One, 1, 0);
    Error = (Received < 0) ? WSAGetLastError() : 0;

    ok(Received < 0 && Error == WSAECONNRESET,
       "with the listening socket %s, recv on the reset connection answered "
       "%d with error %d; it must answer -1 with %d. %d means the reset was "
       "never reported to this endpoint at all, and a graceful 0 means it was "
       "reported as an orderly end instead of a reset" ESCNL,
       Listening, Received, Error, (int)WSAECONNRESET, (int)WSAETIMEDOUT);
}

static void test_a_reset_reaches_a_connection_whose_listener_closed(void)
{
    SOCKET Client = INVALID_SOCKET, Server = INVALID_SOCKET;
    SOCKET Listener = INVALID_SOCKET;

    /* First, with the listener still open. This is the case that has a
       registration covering it either way, so it says whether the rest of
       the path works before the ordering is changed under it. */
    if (!MakePairKeepingListener(&Client, &Server, &Listener))
    {
        skip("no loopback pair" ESCNL);
        return;
    }

    SetLinger(Client, 1, 0);
    closesocket(Client);

    CheckAResetIsReported(Server, "still open");

    closesocket(Server);
    closesocket(Listener);

    /* Then the same thing with the listener closed first. Only the order of
       the two closes differs from the case above. */
    Client = Server = Listener = INVALID_SOCKET;
    if (!MakePairKeepingListener(&Client, &Server, &Listener))
    {
        skip("no loopback pair for the listener-closed case" ESCNL);
        return;
    }

    closesocket(Listener);
    Listener = INVALID_SOCKET;

    SetLinger(Client, 1, 0);
    closesocket(Client);

    CheckAResetIsReported(Server, "already closed");

    closesocket(Server);
}

/* A connection that has arrived but has not been accepted belongs to no
   socket yet. If its peer resets it in that window, the LISTENER must be
   left alone: it is not the peer of anything, and a client that connects
   and then vanishes - a scanner, or one that gives up waiting - is ordinary
   traffic rather than an event on the listening socket.

   Both halves are asserted because either alone can pass for the wrong
   reason. A listener that reports no error might still have had its
   receive side closed underneath, which only shows when it is asked to do
   its job; and a listener that still accepts might have reported a spurious
   hangup to a poll loop first, which is what a server actually watches. */
static VOID
test_a_reset_while_queued_leaves_the_listener_alone(VOID)
{
    SOCKET Listener, Client, Second, Dead, Healthy, Extra;
    struct sockaddr_in Address;
    struct linger Hard;
    USHORT Port = 0;
    NRT_WSAPOLL PollEntry;
    NRT_POLLFD Poll;
    HMODULE Ws2;
    ULONG NonBlocking = 1;
    char Buffer[64];
    int DeadRecv, DeadError, ExtraError;

    Listener = MakeListener(&Port);
    if (Listener == INVALID_SOCKET)
    {
        skip("no listener" ESCNL);
        return;
    }

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = inet_addr("127.0.0.1");
    Address.sin_port = Port;

    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Client == INVALID_SOCKET ||
        connect(Client, (struct sockaddr *)&Address, sizeof(Address)))
    {
        if (Client != INVALID_SOCKET)
            closesocket(Client);
        closesocket(Listener);
        skip("could not queue a connection" ESCNL);
        return;
    }

    /* Deliberately NOT accepted: the connection sits in the queue, owned by
       nobody, which is the window this case is about. */
    Hard.l_onoff = 1;
    Hard.l_linger = 0;
    setsockopt(Client, SOL_SOCKET, SO_LINGER, (char *)&Hard, sizeof(Hard));
    closesocket(Client);

    /* The indication is delivered from a work item, so give it time to be
       applied to whatever it names before asking the listener anything. */
    Sleep(500);

    Poll.fd = Listener;
    Poll.events = NRT_POLLRDNORM;
    Poll.revents = 0;
    Ws2 = GetModuleHandleW(L"ws2_32.dll");
    PollEntry = Ws2 ? (NRT_WSAPOLL)GetProcAddress(Ws2, "WSAPoll") : NULL;
    if (PollEntry != NULL)
        (void)PollEntry(&Poll, 1, 0);

    trace("queued-reset: listener revents 0x%04x" ESCNL,
          (unsigned)(USHORT)Poll.revents);

    if (PollEntry != NULL)
        ok((Poll.revents & (NRT_POLLERR | NRT_POLLHUP)) == 0,
           "a reset on a connection that was never accepted gave the "
           "LISTENER revents 0x%04x; the listener is not the peer of that "
           "connection, so it must report neither error nor hangup" ESCNL,
           (unsigned)(USHORT)Poll.revents);

    /* What the queue does with the dead entry, measured on Windows 11 26100
       and asserted here rather than assumed: the reset connection is NOT
       dropped. It is handed out by the first accept as a valid socket, and
       it fails on first use with 10054; the healthy connection behind it
       comes out next; a third accept finds nothing. The listener is put in
       non-blocking mode first so a queue that is shorter than this cannot
       hang the run. */
    Second = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Second != INVALID_SOCKET &&
        !connect(Second, (struct sockaddr *)&Address, sizeof(Address)))
    {
        Sleep(200);
        ioctlsocket(Listener, FIONBIO, &NonBlocking);

        Dead = accept(Listener, NULL, NULL);
        ok(Dead != INVALID_SOCKET,
           "the first accept after a queued connection was reset returned "
           "nothing, error %d; the reset entry is still the queue's to hand "
           "over" ESCNL, WSAGetLastError());

        if (Dead != INVALID_SOCKET)
        {
            DeadRecv = recv(Dead, Buffer, sizeof(Buffer), 0);
            DeadError = DeadRecv < 0 ? WSAGetLastError() : 0;
            trace("queued-reset: accepted the reset connection, recv %d "
                  "error %d" ESCNL, DeadRecv, DeadError);
            ok(DeadRecv < 0 && DeadError == WSAECONNRESET,
               "a receive on the accepted reset connection returned %d error "
               "%d, expected a failure with %d: the socket that accepts a "
               "connection already reset has to be told, since the reset "
               "arrived before it owned it" ESCNL,
               DeadRecv, DeadError, (int)WSAECONNRESET);
            closesocket(Dead);
        }

        Healthy = accept(Listener, NULL, NULL);
        ok(Healthy != INVALID_SOCKET,
           "the connection queued behind the reset one was not handed over, "
           "error %d" ESCNL, WSAGetLastError());
        if (Healthy != INVALID_SOCKET)
            closesocket(Healthy);

        Extra = accept(Listener, NULL, NULL);
        ExtraError = Extra == INVALID_SOCKET ? WSAGetLastError() : 0;
        if (Extra != INVALID_SOCKET)
            closesocket(Extra);
        ok(Extra == INVALID_SOCKET && ExtraError == WSAEWOULDBLOCK,
           "a third accept gave socket %d error %d, expected none with %d: "
           "the queue held exactly the reset connection and the healthy one"
           ESCNL, (int)(Extra != INVALID_SOCKET), ExtraError,
           (int)WSAEWOULDBLOCK);
    }
    else
    {
        skip("could not offer the listener a second connection" ESCNL);
    }

    if (Second != INVALID_SOCKET)
        closesocket(Second);
    closesocket(Listener);
}

/* A reset must not follow the pool to the next connection.

   What the transport hands back with an indication used to be the cookie's
   address, and an indication can be queued from one thread and run from a
   work item, so it can outlive the connection it was about. Once a dropped
   connection frees its cookie, the next one is the same size and tag and is
   likely to be allocated at the same address, so a stale reset could be
   applied to whoever took that place. This walks the ordinary sequence that
   makes it happen - a connection resets, the application closes it, and opens
   another - and checks that the new connection is not told about the old
   one's reset.

   It is a probabilistic case, not a deterministic one: it needs the freed
   block to come back AND the indication to run in that window. It is run many
   times for that reason. If a run reports zero misdeliveries that is evidence
   and not proof, which is why the count is traced rather than only asserted. */
static VOID
test_a_reset_does_not_follow_the_pool(VOID)
{
    static const int Iterations = 200;
    static const int Payload = 64;
    char Buffer[64];
    SOCKET ClientA, ServerA, ClientB, ServerB, Listener, Queued;
    struct sockaddr_in Address;
    struct linger Hard;
    USHORT Port = 0;
    int Misdeliveries = 0;
    int Short = 0;
    int Ran = 0;
    int ListenerRounds = 0;
    int i;
    int Got;

    Hard.l_onoff = 1;
    Hard.l_linger = 0;

    for (i = 0; i < Iterations; i++)
    {
        if (!MakePair(&ClientA, &ServerA))
            break;

        /* The peer resets, and the application does what applications do with
           a reset connection: closes it at once. That frees the cookie. */
        setsockopt(ClientA, SOL_SOCKET, SO_LINGER, (char *)&Hard, sizeof(Hard));
        closesocket(ClientA);
        closesocket(ServerA);

        /* And then opens another, which may well land on the same block. */
        if (!MakePair(&ClientB, &ServerB))
            break;

        Ran++;

        if (send(ClientB, Buffer, Payload, 0) == Payload)
        {
            Got = recv(ServerB, Buffer, Payload, 0);
            if (Got < 0 && WSAGetLastError() == WSAECONNRESET)
                Misdeliveries++;
            else if (Got != Payload)
                Short++;
        }

        closesocket(ClientB);
        closesocket(ServerB);
    }

    /* The same shape with the connection reset while it is still QUEUED, and
       the listener closed immediately afterwards, which is the work-item
       window for a connection that was never accepted. */
    for (i = 0; i < Iterations; i++)
    {
        Listener = MakeListener(&Port);
        if (Listener == INVALID_SOCKET)
            break;

        ZeroMemory(&Address, sizeof(Address));
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = inet_addr("127.0.0.1");
        Address.sin_port = Port;

        Queued = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (Queued == INVALID_SOCKET)
        {
            closesocket(Listener);
            break;
        }

        if (!connect(Queued, (struct sockaddr *)&Address, sizeof(Address)))
        {
            setsockopt(Queued, SOL_SOCKET, SO_LINGER, (char *)&Hard,
                       sizeof(Hard));
            closesocket(Queued);
            closesocket(Listener);
            ListenerRounds++;
        }
        else
        {
            closesocket(Queued);
            closesocket(Listener);
            break;
        }
    }

    trace("pool-reuse: %d reset-then-reopen rounds, %d misdeliveries, "
          "%d short reads; %d queued-reset-then-close-listener rounds" ESCNL,
          Ran, Misdeliveries, Short, ListenerRounds);

    ok(Misdeliveries == 0,
       "%d of %d fresh connections were told about the PREVIOUS connection's "
       "reset; a reset belongs to the connection it happened on and must not "
       "follow the pool to the next one" ESCNL, Misdeliveries, Ran);

    ok(Short == 0,
       "%d of %d fresh connections lost data without reporting a reset, "
       "which is the same fault arriving quietly" ESCNL, Short, Ran);

    /* A run that did not actually exercise the window proves nothing, so say
       so rather than let two passing counts look like coverage. */
    ok(Ran >= Iterations / 2 && ListenerRounds >= Iterations / 2,
       "only %d of %d reopen rounds and %d of %d listener rounds ran, so this "
       "case did not exercise the window it exists for" ESCNL,
       Ran, Iterations, ListenerRounds, Iterations);
}

START_TEST(CloseUnread)
{
    WSADATA Data;
    int Error = WSAStartup(MAKEWORD(2, 2), &Data);

    ok_int(Error, 0);
    if (Error)
        return;

    test_abortive_close_discards();
    test_linger_nonblocking_refuses();
    test_linger_blocking_waits_then_resets();
    test_orphan_limit_ends_abortive();
    test_shutdown_send_returns_and_still_delivers();
    test_default_close_returns_and_still_delivers();
    test_what_a_reset_reports_with_a_full_buffer();
    test_peer_sends_during_the_wait();
    test_reset_arrives_after_the_handle_is_gone();
    test_a_reset_reaches_a_connection_whose_listener_closed();
    test_a_reset_while_queued_leaves_the_listener_alone();
    test_a_reset_does_not_follow_the_pool();

    /* Winsock is deliberately not shut down, and this is a worked-out
       decision rather than an omission.

       Shutting it down here costs the run its result line. Instrumenting
       it said why: with the output flushed first, the line printed after
       the call never appears, and the process exits with 0xC0000374,
       STATUS_HEAP_CORRUPTION. So it is neither a buffered line nor a call
       that fails to return. It was then measured again with nothing
       injected at all, on a stack carrying none of the changes this test
       was written for, and it corrupts the heap there too.

       That is a defect of its own, filed separately, and it is not what
       this test is about. Calling it here would cost every run its result
       line, and a failing case that prints no count reads exactly like a
       case that never ran. Nothing needs the call at the end of a test
       process. Put it back once the heap corruption is fixed. */
}
