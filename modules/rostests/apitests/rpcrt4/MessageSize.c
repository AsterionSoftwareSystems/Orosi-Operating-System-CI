/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Sizes of requests and replies
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <rpc.h>
#include <rpcdcep.h>

enum { UNLIMITED, INTERFACES };

static const RPC_SYNTAX_IDENTIFIER Ndr =
    {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}};
static RPC_SERVER_INTERFACE Server[INTERFACES];
static RPC_CLIENT_INTERFACE Client[INTERFACES];

/* answers with the size of the request, in a reply of the wanted size */
static void __RPC_STUB Size(PRPC_MESSAGE Message)
{
    ULONG Length = Message->BufferLength, Reply = *(ULONG *)Message->Buffer;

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
        ok(Status == Expected, "Status %ld\n", Status);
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

START_TEST(MessageSize)
{
    static const UINT Limits[INTERFACES] = { (UINT)-1 };
    static char Tcp[] = "47124", Local[] = "apitest_message_size";
    static char Pipe[] = "\\pipe\\apitest_message_size";
    static const ULONG Levels[] = { RPC_C_AUTHN_LEVEL_PKT_INTEGRITY, RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    RPC_STATUS Status;
    ULONG i;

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

    TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 0x10000, 0, 0, RPC_S_OK);
    TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 8, 0x1000000, 0, RPC_S_OK);
    TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 0x1000000, 0, 0, RPC_S_OK);

    for (i = 0; i < ARRAYSIZE(Levels); i++)
    {
        TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 0x10000, 0, Levels[i], RPC_S_OK);
        TestCall("ncacn_ip_tcp", Tcp, UNLIMITED, 8, 0, Levels[i], RPC_S_OK);
    }

    TestCall("ncacn_np", Pipe, UNLIMITED, 0x10000, 0, 0, RPC_S_OK);
    TestCall("ncacn_np", Pipe, UNLIMITED, 8, 0x1000000, 0, RPC_S_OK);
    TestCall("ncacn_np", Pipe, UNLIMITED, 0x1000000, 0, 0, RPC_S_OK);

    TestCall("ncalrpc", Local, UNLIMITED, 8, 0x1000000, 0, RPC_S_OK);

    RpcMgmtStopServerListening(NULL);
    for (i = 0; i < INTERFACES; i++)
        RpcServerUnregisterIf(&Server[i], NULL, FALSE);
}
