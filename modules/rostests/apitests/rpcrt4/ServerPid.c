/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests a local RPC client naming the process its server must run in
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcdcep.h>

#define SERVER_ENDPOINT L"LiberNTServerPid"

typedef RPC_STATUS (WINAPI *FN_I_RpcBindingSetExpectedServerPID)(RPC_BINDING_HANDLE, ULONG);
static FN_I_RpcBindingSetExpectedServerPID pSetExpectedServerPID;

static void __RPC_STUB ServerEcho(PRPC_MESSAGE Message)
{
    Message->BufferLength = sizeof(DWORD);
    if (I_RpcGetBuffer(Message) == RPC_S_OK)
        *(DWORD *)Message->Buffer = 0x5678;
}

static RPC_DISPATCH_FUNCTION ServerFunctions[] = { ServerEcho };
static RPC_DISPATCH_TABLE ServerDispatch = { 1, ServerFunctions, 0 };
#define TEST_INTERFACE {{0x6b0f3e21, 0x2d4c, 0x4a77, {0x8e, 0x13, 0x40, 0x9c, 0x2b, 0x71, 0xd5, 0x06}}, {1, 0}}
#define NDR_SYNTAX {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}}
static RPC_SERVER_INTERFACE ServerInterface =
    { sizeof(RPC_SERVER_INTERFACE), TEST_INTERFACE, NDR_SYNTAX, &ServerDispatch, 0, NULL, NULL, NULL, 0 };
static RPC_CLIENT_INTERFACE ClientInterface =
    { sizeof(RPC_CLIENT_INTERFACE), TEST_INTERFACE, NDR_SYNTAX, NULL, 0, NULL, 0, NULL, 0 };

static RPC_STATUS Bind(PCWSTR Protseq, PCWSTR Address, PCWSTR Endpoint, RPC_BINDING_HANDLE *Binding)
{
    RPC_WSTR StringBinding;
    RPC_STATUS Status;

    Status = RpcStringBindingComposeW(NULL, (RPC_WSTR)Protseq, (RPC_WSTR)Address, (RPC_WSTR)Endpoint, NULL, &StringBinding);
    if (Status != RPC_S_OK)
        return Status;
    Status = RpcBindingFromStringBindingW(StringBinding, Binding);
    RpcStringFreeW(&StringBinding);
    return Status;
}

static RPC_STATUS Call(RPC_BINDING_HANDLE Binding)
{
    RPC_MESSAGE Message;
    RPC_STATUS Status;

    ZeroMemory(&Message, sizeof(Message));
    Message.Handle = Binding;
    Message.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    Message.RpcInterfaceInformation = &ClientInterface;
    Message.BufferLength = sizeof(DWORD);
    Status = I_RpcGetBuffer(&Message);
    if (Status != RPC_S_OK)
        return Status;
    *(DWORD *)Message.Buffer = 0;
    Status = I_RpcSendReceive(&Message);
    if (Status == RPC_S_OK)
    {
        ok(Message.BufferLength >= sizeof(DWORD) && *(DWORD *)Message.Buffer == 0x5678, "Unexpected reply\n");
        I_RpcFreeBuffer(&Message);
    }
    else
    {
        I_RpcFreeBuffer(&Message);
    }
    return Status;
}

START_TEST(ServerPid)
{
    RPC_BINDING_HANDLE Binding, Copy;
    ULONG Self = GetCurrentProcessId(), Other = GetCurrentProcessId() + 4;
    RPC_STATUS Status;

    pSetExpectedServerPID = (FN_I_RpcBindingSetExpectedServerPID)
        GetProcAddress(GetModuleHandleW(L"rpcrt4.dll"), "I_RpcBindingSetExpectedServerPID");
    if (!pSetExpectedServerPID)
    {
        skip("I_RpcBindingSetExpectedServerPID is not exported (not a LiberNT rpcrt4)\n");
        return;
    }

    /* Only a local RPC binding can name its server's process */
    Status = Bind(L"ncacn_ip_tcp", L"127.0.0.1", L"4747", &Binding);
    ok(Status == RPC_S_OK, "Bind(tcp) returned %ld\n", Status);
    if (Status == RPC_S_OK)
    {
        Status = pSetExpectedServerPID(Binding, Self);
        ok(Status == RPC_S_INVALID_BINDING, "SetExpectedServerPID(tcp) returned %ld\n", Status);
        RpcBindingFree(&Binding);
    }

    Status = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)SERVER_ENDPOINT, NULL);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEpW returned %ld\n", Status);
    Status = RpcServerRegisterIf(&ServerInterface, NULL, NULL);
    ok(Status == RPC_S_OK, "RpcServerRegisterIf returned %ld\n", Status);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(Status == RPC_S_OK, "RpcServerListen returned %ld\n", Status);

    /* The server runs in this process */
    Status = Bind(L"ncalrpc", NULL, SERVER_ENDPOINT, &Binding);
    ok(Status == RPC_S_OK, "Bind returned %ld\n", Status);
    if (Status != RPC_S_OK)
        goto stop;
    Status = pSetExpectedServerPID(Binding, Self);
    ok(Status == RPC_S_OK, "SetExpectedServerPID returned %ld\n", Status);
    Status = Call(Binding);
    ok(Status == RPC_S_OK, "Call with the right process returned %ld\n", Status);

    /* The idle connection checked for Self must not serve a binding that expects another process */
    Status = pSetExpectedServerPID(Binding, Other);
    ok(Status == RPC_S_OK, "SetExpectedServerPID returned %ld\n", Status);
    Status = Call(Binding);
    ok(Status == RPC_S_ACCESS_DENIED, "Call with another process returned %ld\n", Status);
    Status = Call(Binding);
    ok(Status == RPC_S_ACCESS_DENIED, "Second call with another process returned %ld\n", Status);

    /* A copy keeps the expectation */
    Status = RpcBindingCopy(Binding, &Copy);
    ok(Status == RPC_S_OK, "RpcBindingCopy returned %ld\n", Status);
    if (Status == RPC_S_OK)
    {
        Status = Call(Copy);
        ok(Status == RPC_S_ACCESS_DENIED, "Call on the copy returned %ld\n", Status);
        RpcBindingFree(&Copy);
    }

    Status = pSetExpectedServerPID(Binding, Self);
    ok(Status == RPC_S_OK, "SetExpectedServerPID returned %ld\n", Status);
    Status = Call(Binding);
    ok(Status == RPC_S_OK, "Call with the right process again returned %ld\n", Status);

    /* 0 names no process */
    Status = pSetExpectedServerPID(Binding, 0);
    ok(Status == RPC_S_OK, "SetExpectedServerPID(0) returned %ld\n", Status);
    Status = Call(Binding);
    ok(Status == RPC_S_OK, "Call with no expectation returned %ld\n", Status);
    RpcBindingFree(&Binding);

stop:
    RpcMgmtStopServerListening(NULL);
    RpcMgmtWaitServerListen();
    RpcServerUnregisterIf(&ServerInterface, NULL, FALSE);
}
