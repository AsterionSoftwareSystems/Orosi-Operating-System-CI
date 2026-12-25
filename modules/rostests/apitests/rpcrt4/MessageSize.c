/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Sizes of requests and replies, with and without MaxRpcSize
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <winsock2.h>
#include <rpc.h>
#include <rpcdcep.h>
#include <tlhelp32.h>

#define LIMIT 0x10000
#define PART 5816
#define ENDED ((ULONG)-1)
#define ANY_ERROR ((RPC_STATUS)-1)

enum { LIMITED, UNLIMITED, ONE_PART, INTERFACES };

typedef struct
{
    BYTE Version, Minor, Type, Flags;
    ULONG Representation;
    USHORT Length, AuthLength;
    ULONG CallId;
    ULONG AllocHint;
    USHORT Context, Operation;
} PACKET;

static const RPC_SYNTAX_IDENTIFIER Ndr =
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}};
static RPC_SERVER_INTERFACE Server[INTERFACES];
static RPC_CLIENT_INTERFACE Client[INTERFACES];
static LONG Calls;

/* answers with the size of the request, in a reply of the wanted size */
static void __RPC_STUB Size(PRPC_MESSAGE Message)
{
    ULONG Length = Message->BufferLength, Reply = *(ULONG *)Message->Buffer;

    InterlockedIncrement(&Calls);
    Message->BufferLength = max(Reply, sizeof(ULONG));
    if (I_RpcGetBuffer(Message) != RPC_S_OK)
        RpcRaiseException(RPC_S_OUT_OF_MEMORY);
    *(ULONG *)Message->Buffer = Length;
}

static RPC_DISPATCH_FUNCTION Functions[] = { Size };
static RPC_DISPATCH_TABLE Dispatch = { 1, Functions, 0 };

static RPC_STATUS CALLBACK Allow(RPC_IF_HANDLE Interface, void *Context)
{
    return RPC_S_OK;
}

static BOOL ReceivePacket(SOCKET Socket, BYTE *Buffer, ULONG Size)
{
    ULONG Done = 0, Wanted = 16;
    int Got;

    while (Done < Wanted)
    {
        Got = recv(Socket, (char *)Buffer + Done, Wanted - Done, 0);
        if (Got <= 0)
            return FALSE;
        Done += Got;
        if (Done == 16)
            Wanted = min(((PACKET *)Buffer)->Length, Size);
    }
    return TRUE;
}

static SOCKET Open(ULONG Interface, USHORT Port)
{
    struct sockaddr_in Address = { AF_INET };
    BYTE Buffer[4096] = { 0 };
    PACKET *Bind = (PACKET *)Buffer;
    DWORD Timeout = 10000;
    SOCKET Socket;

    Socket = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(Socket, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    Address.sin_port = htons(Port);
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    Bind->Version = 5;
    Bind->Type = 11;
    Bind->Flags = 3;
    Bind->Representation = 0x10;
    Bind->Length = 72;
    Bind->CallId = 1;
    *(USHORT *)(Buffer + 16) = *(USHORT *)(Buffer + 18) = 5840;
    Buffer[24] = 1;
    Buffer[30] = 1;
    memcpy(Buffer + 32, &Server[Interface].InterfaceId, sizeof(RPC_SYNTAX_IDENTIFIER));
    memcpy(Buffer + 52, &Ndr, sizeof(Ndr));
    if (connect(Socket, (struct sockaddr *)&Address, sizeof(Address)) ||
        send(Socket, (char *)Buffer, 72, 0) != 72 ||
        !ReceivePacket(Socket, Buffer, sizeof(Buffer)) || Bind->Type != 12)
    {
        closesocket(Socket);
        return INVALID_SOCKET;
    }
    return Socket;
}

static BOOL SendPart(SOCKET Socket, BYTE Flags, ULONG AllocHint, ULONG Length)
{
    BYTE Buffer[sizeof(PACKET) + PART] = { 0 };
    PACKET *Request = (PACKET *)Buffer;

    Request->Version = 5;
    Request->Flags = Flags;
    Request->Representation = 0x10;
    Request->Length = (USHORT)(sizeof(PACKET) + Length);
    Request->CallId = 2;
    Request->AllocHint = AllocHint;
    return send(Socket, (char *)Buffer, Request->Length, 0) == Request->Length;
}

/* the size that the server saw, or ENDED for a fault with status 5 and for a closed connection */
static ULONG Answer(SOCKET Socket)
{
    BYTE Buffer[256];
    ULONG Value;

    if (!ReceivePacket(Socket, Buffer, sizeof(Buffer)))
    {
        ok(WSAGetLastError() != WSAETIMEDOUT, "No answer\n");
        return ENDED;
    }
    Value = *(ULONG *)(Buffer + sizeof(PACKET));
    if (Buffer[2] == 2)
        return Value;
    ok(Buffer[2] == 3 && Value == RPC_S_ACCESS_DENIED, "Type %u, status %lu\n", Buffer[2], Value);
    return ENDED;
}

static void TestParts(USHORT Port, ULONG Interface, ULONG Total, ULONG AllocHint, BOOL Accepted)
{
    ULONG Done = 0, Length, Seen;
    LONG Before = Calls;
    SOCKET Socket;

    winetest_push_context("Interface %lu, %lu bytes, announced %#lx", Interface, Total, AllocHint);
    Socket = Open(Interface, Port);
    ok(Socket != INVALID_SOCKET, "No connection\n");
    if (Socket != INVALID_SOCKET)
    {
        do
        {
            Length = min(Total - Done, PART);
            if (!SendPart(Socket, (Done ? 0 : 1) | (Done + Length == Total ? 2 : 0), AllocHint, Length))
                break;
            Done += Length;
        } while (Done < Total);

        Seen = Answer(Socket);
        ok(Seen == (Accepted ? Total : ENDED), "Answer %lu\n", Seen);
        ok(Calls - Before == (Accepted ? 1 : 0), "%ld calls\n", Calls - Before);

        /* a refused request ends the connection */
        Seen = SendPart(Socket, 3, 8, 8) ? Answer(Socket) : ENDED;
        ok(Seen == (Accepted ? 8 : ENDED), "Answer of the next request %lu\n", Seen);
        closesocket(Socket);
    }
    winetest_pop_context();
}

static void TestCall(const char *Protocol, const char *Endpoint, ULONG Interface, ULONG Length, ULONG Reply, ULONG Level, RPC_STATUS Expected)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_MESSAGE Message = { 0 };
    RPC_STATUS Status;
    RPC_CSTR String;

    winetest_push_context("%s, interface %lu, %lu bytes, reply %lu, level %lu", Protocol, Interface, Length, Reply, Level);
    Status = RpcStringBindingComposeA(NULL, (RPC_CSTR)Protocol, NULL, (RPC_CSTR)Endpoint, NULL, &String);
    ok(Status == RPC_S_OK, "Compose: %ld\n", Status);
    Status = RpcBindingFromStringBindingA(String, &Binding);
    ok(Status == RPC_S_OK, "Binding: %ld\n", Status);
    RpcStringFreeA(&String);
    if (Level)
    {
        Status = RpcBindingSetAuthInfoA(Binding, NULL, Level, RPC_C_AUTHN_WINNT, NULL, RPC_C_AUTHZ_NONE);
        ok(Status == RPC_S_OK, "Authentication: %ld\n", Status);
    }

    Message.Handle = Binding;
    Message.RpcInterfaceInformation = &Client[Interface];
    Message.BufferLength = Length;
    Message.DataRepresentation = 0x10;
    Status = I_RpcGetBuffer(&Message);
    ok(Status == RPC_S_OK, "Buffer: %ld\n", Status);
    if (Status == RPC_S_OK)
    {
        memset(Message.Buffer, 0, Length);
        *(ULONG *)Message.Buffer = Reply;
        Message.BufferLength = Length;
        Status = I_RpcSendReceive(&Message);
        ok(Expected == ANY_ERROR ? Status != RPC_S_OK : Status == Expected, "Status %ld\n", Status);
        if (Status == RPC_S_OK)
        {
            ok(Message.BufferLength == max(Reply, sizeof(ULONG)), "Reply of %u bytes\n", Message.BufferLength);
            ok(*(ULONG *)Message.Buffer == Length, "The server saw %lu\n", *(ULONG *)Message.Buffer);
            I_RpcFreeBuffer(&Message);
        }
    }
    RpcBindingFree(&Binding);
    winetest_pop_context();
}

static ULONG CountThreads(void)
{
    THREADENTRY32 Entry = { sizeof(Entry) };
    HANDLE Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    ULONG Count = 0;
    BOOL More;

    for (More = Thread32First(Snapshot, &Entry); More; More = Thread32Next(Snapshot, &Entry))
        Count += Entry.th32OwnerProcessID == GetCurrentProcessId();
    CloseHandle(Snapshot);
    return Count;
}

static void TestPipe(const char *Endpoint)
{
    ULONG Threads, Start, i;

    TestCall("ncacn_np", Endpoint, LIMITED, LIMIT, 0, 0, RPC_S_OK);
    TestCall("ncacn_np", Endpoint, LIMITED, 8, 0x1000000, 0, RPC_S_OK);
    TestCall("ncacn_np", Endpoint, UNLIMITED, 0x1000000, 0, 0, RPC_S_OK);
    if (!is_reactos())
    {
        skip("Windows 11 does not return from larger requests\n");
        return;
    }

    TestCall("ncacn_np", Endpoint, LIMITED, LIMIT + 8, 0, 0, RPC_S_ACCESS_DENIED);
    for (i = Threads = 0; i < 12; i++)
    {
        if (i == 4)
            Threads = CountThreads();
        Start = GetTickCount();
        TestCall("ncacn_np", Endpoint, LIMITED, LIMIT * 2, 0, 0, ANY_ERROR);
        ok(GetTickCount() - Start < 2000, "%lu ms\n", GetTickCount() - Start);
    }
    TestCall("ncacn_np", Endpoint, LIMITED, 8, 0, 0, RPC_S_OK);
    for (i = 0; i < 50 && CountThreads() > Threads; i++)
        Sleep(100);
    ok(CountThreads() <= Threads, "%lu threads, %lu before\n", CountThreads(), Threads);
}

START_TEST(MessageSize)
{
    static const UINT Limits[INTERFACES] = { LIMIT, (UINT)-1, 0 };
    static char Tcp[] = "47124", Local[] = "apitest_message_size";
    static char Pipe[] = "\\pipe\\apitest_message_size";
    static const ULONG Levels[] = { RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    RPC_STATUS Status;
    WSADATA Wsa;
    ULONG i;

    ok(WSAStartup(MAKEWORD(2, 2), &Wsa) == 0, "WSAStartup failed\n");
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_ip_tcp", 10, (RPC_CSTR)Tcp, NULL);
    ok(Status == RPC_S_OK, "ncacn_ip_tcp: %ld\n", Status);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncalrpc", 10, (RPC_CSTR)Local, NULL);
    ok(Status == RPC_S_OK, "ncalrpc: %ld\n", Status);
    Status = RpcServerUseProtseqEpA((RPC_CSTR)"ncacn_np", 10, (RPC_CSTR)Pipe, NULL);
    ok(Status == RPC_S_OK, "ncacn_np: %ld\n", Status);
    Status = RpcServerRegisterAuthInfoA(NULL, RPC_C_AUTHN_WINNT, NULL, NULL);
    ok(Status == RPC_S_OK, "Authentication: %ld\n", Status);

    for (i = 0; i < INTERFACES; i++)
    {
        static const RPC_SYNTAX_IDENTIFIER Base =
            {{0x5b1f7b00, 0x3c1d, 0x4e55, {0x91, 0x20, 0x77, 0x15, 0x6a, 0x0e, 0x4d, 0x00}}, {1, 0}};

        Server[i].Length = sizeof(Server[i]);
        Server[i].InterfaceId = Base;
        Server[i].InterfaceId.SyntaxGUID.Data1 += i;
        Server[i].TransferSyntax = Ndr;
        Server[i].DispatchTable = &Dispatch;
        Client[i].Length = sizeof(Client[i]);
        Client[i].InterfaceId = Server[i].InterfaceId;
        Client[i].TransferSyntax = Ndr;
        Status = RpcServerRegisterIf2(&Server[i], NULL, NULL, RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH,
                                      RPC_C_LISTEN_MAX_CALLS_DEFAULT, Limits[i], Allow);
        ok(Status == RPC_S_OK, "Interface %lu: %ld\n", i, Status);
    }
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(Status == RPC_S_OK, "Listen: %ld\n", Status);

    TestParts(47124, LIMITED, LIMIT - 8, LIMIT - 8, TRUE);
    TestParts(47124, LIMITED, LIMIT, LIMIT, TRUE);
    TestParts(47124, LIMITED, LIMIT + 8, LIMIT + 8, FALSE);
    TestParts(47124, LIMITED, LIMIT, 8, TRUE);
    TestParts(47124, LIMITED, LIMIT + 8, 8, FALSE);
    TestParts(47124, LIMITED, 8, LIMIT + 1, TRUE);
    TestParts(47124, UNLIMITED, 0x800000, 8, TRUE);
    TestParts(47124, UNLIMITED, 0x800000, 0x800000, TRUE);
    TestParts(47124, ONE_PART, 8, 8, TRUE);
    TestParts(47124, ONE_PART, PART, PART, TRUE);
    TestParts(47124, ONE_PART, PART + 8, PART + 8, FALSE);

    TestCall("ncacn_ip_tcp", Tcp, LIMITED, LIMIT, 0, 0, RPC_S_OK);
    TestCall("ncacn_ip_tcp", Tcp, LIMITED, LIMIT + 8, 0, 0, RPC_S_ACCESS_DENIED);
    TestCall("ncacn_ip_tcp", Tcp, LIMITED, 8, 0x1000000, 0, RPC_S_OK);
    TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 0x1000000, 0, 0, RPC_S_OK);

    for (i = 0; i < ARRAYSIZE(Levels); i++)
    {
        TestCall("ncacn_ip_tcp", Tcp, LIMITED, LIMIT, 0, Levels[i], RPC_S_OK);
        TestCall("ncacn_ip_tcp", Tcp, LIMITED, LIMIT + 8, 0, Levels[i], ANY_ERROR);
        TestCall("ncacn_ip_tcp", Tcp, LIMITED, LIMIT * 2, 0, Levels[i], ANY_ERROR);
        TestCall("ncacn_ip_tcp", Tcp, LIMITED, 8, 0, Levels[i], RPC_S_OK);
    }

    TestPipe(Pipe);

    /* local calls have no limit */
    TestCall("ncalrpc", Local, LIMITED, LIMIT * 2, 0, 0, RPC_S_OK);
    TestCall("ncalrpc", Local, LIMITED, 8, 0x1000000, 0, RPC_S_OK);
    TestCall("ncalrpc", Local, ONE_PART, 10000, 0, 0, RPC_S_OK);

    RpcMgmtStopServerListening(NULL);
    for (i = 0; i < INTERFACES; i++)
        RpcServerUnregisterIf(&Server[i], NULL, FALSE);
    WSACleanup();
}
