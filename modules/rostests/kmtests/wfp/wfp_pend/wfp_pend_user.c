/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform pended classification test, user-mode part
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>

#include "wfp_pend.h"

typedef struct _CONNECT_JOB
{
    SOCKET Socket;
    int Result;
    int Error;
    DWORD Elapsed;
} CONNECT_JOB;

static struct sockaddr_in Server;

static
DWORD
WINAPI
ConnectThread(
    _In_ LPVOID Parameter)
{
    CONNECT_JOB *Job = Parameter;
    DWORD Start = GetTickCount();

    Job->Result = connect(Job->Socket, (struct sockaddr *)&Server, sizeof(Server));
    Job->Error = Job->Result ? WSAGetLastError() : 0;
    Job->Elapsed = GetTickCount() - Start;
    return 0;
}

static
VOID
SetMode(
    _In_ ULONG Mode)
{
    ok_eq_int(KmtSendUlongToDriver(IOCTL_WFPPEND_MODE, Mode), ERROR_SUCCESS);
}

static
UINT64
CheckMode(
    _In_ ULONG Mode)
{
    union
    {
        ULONG Mode;
        UINT64 Handle;
    } Buffer;
    DWORD Length = sizeof(Buffer);

    Buffer.Handle = 0;
    Buffer.Mode = Mode;
    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPPEND_CHECK, &Buffer, sizeof(ULONG), &Length), ERROR_SUCCESS);
    return Length == sizeof(UINT64) ? Buffer.Handle : 0;
}

/* Connects with the given mode and returns the result; the accepted socket is closed */
static
int
TryConnectHold(
    _In_ SOCKET Listener,
    _In_ ULONG Mode,
    _In_ DWORD HoldMs,
    _Out_ PDWORD Elapsed)
{
    CONNECT_JOB Job;
    SOCKET Accepted;
    fd_set Set;
    struct timeval Timeout = { 0, 200000 };

    SetMode(Mode);
    Job.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Job.Socket != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    ConnectThread(&Job);
    *Elapsed = Job.Elapsed;

    FD_ZERO(&Set);
    FD_SET(Listener, &Set);
    if (Job.Result == 0 && select(0, &Set, NULL, NULL, &Timeout) == 1)
    {
        Accepted = accept(Listener, NULL, NULL);
        if (Accepted != INVALID_SOCKET)
        {
            /* Closing an endpoint cancels its contexts: keep it open as long as asked */
            Sleep(HoldMs);
            closesocket(Accepted);
        }
    }
    closesocket(Job.Socket);
    return Job.Result ? Job.Error : 0;
}

static
int
TryConnect(
    _In_ SOCKET Listener,
    _In_ ULONG Mode,
    _Out_ PDWORD Elapsed)
{
    return TryConnectHold(Listener, Mode, 0, Elapsed);
}

static
VOID
SetBlock(
    _In_ ULONG Where)
{
    ok_eq_int(KmtSendUlongToDriver(IOCTL_WFPPEND_BLOCK, Where), ERROR_SUCCESS);
}

static
DWORD
WINAPI
CloseThread(
    _In_ LPVOID Parameter)
{
    closesocket(*(SOCKET *)Parameter);
    return 0;
}

static
BOOLEAN
InReauthorization(VOID)
{
    ULONG Value = 0;
    DWORD Length = sizeof(Value);

    return KmtSendBufferToDriver(IOCTL_WFPPEND_IN_REAUTH, &Value, 0, &Length) == ERROR_SUCCESS && Value != 0;
}

/* A pended PERMIT is one callout's verdict, not the classification's: a BLOCK in a lower sublayer
   still applies, and so does a BLOCK of a higher sublayer decided before the callout ran */
static
VOID
TestPermitDoesNotOverrideBlocks(
    _In_ SOCKET Listener)
{
    DWORD Elapsed;
    int Result;

    SetBlock(WFPPEND_BLOCK_LOWER);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok(Result != 0, "pended PERMIT overrode a BLOCK of a lower sublayer\n");
    CheckMode(WFPPEND_MODE_CLASSIFY_PERMIT);

    SetBlock(WFPPEND_BLOCK_HIGHER);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok(Result != 0, "pended PERMIT overrode a BLOCK of a higher sublayer\n");
    CheckMode(WFPPEND_MODE_CLASSIFY_PERMIT);

    /* Classified again after a completion, a classification keeps the flags of the one that
       pended: filters that match only a first classification still match. A completed BLOCK of
       such a filter, above the callout ... */
    SetBlock(WFPPEND_PEND_HIGHER_INITIAL);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_BLOCK, &Elapsed);
    ok(Result != 0, "completed BLOCK lost when classified again\n");
    CheckMode(WFPPEND_MODE_CLASSIFY_BLOCK);

    /* A completed BLOCK of such a filter, with the action right cleared, is final: a callout below
       that pends and completes as a reauthorization must not bring the connection back (the
       reauthorization would no longer match the higher filter, and its callout would permit) */
    SetBlock(WFPPEND_PEND_HIGHER_INITIAL);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_MIXED, &Elapsed);
    ok(Result != 0, "a reauthorizing pend below undid a completed BLOCK\n");
    CheckMode(WFPPEND_MODE_PEND_MIXED);
    /* The given-up pend is still completed and released by the worker */
    Sleep(1000);

    /* A BLOCK the pending callout may override is not lost when the operation is then
       reauthorized and the filter that gave it does not match a reauthorization: it still blocks,
       unless the callout permits explicitly, as it could have without pending */
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_SOFT, &Elapsed);
    ok(Result != 0, "a BLOCK was lost on the reauthorization after a pend below it\n");
    CheckMode(WFPPEND_MODE_PEND_SOFT);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_SOFT_PERMIT, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_PEND_SOFT_PERMIT);
    /* A lighter PERMIT in that BLOCK's own sublayer is not an override: without the pend it would
       not have been evaluated */
    SetBlock(WFPPEND_PEND_HIGHER_INITIAL_PERMIT);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_SOFT, &Elapsed);
    ok(Result != 0, "a PERMIT after a BLOCK in its own sublayer undid it after a pend\n");
    CheckMode(WFPPEND_MODE_PEND_SOFT);

    /* An inspection callout cannot override a BLOCK, and neither can its pend */
    SetBlock(WFPPEND_INSPECT_LOWER);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_INSPECT, &Elapsed);
    ok(Result != 0, "the pend of an inspection callout undid a BLOCK\n");
    CheckMode(WFPPEND_MODE_PEND_INSPECT);
    Sleep(1000);

    /* A firewall policy BLOCK is only reported in mode Off, the default: a callout below it still
       pends, and the connection goes through */
    SetBlock(WFPPEND_POLICY_HIGHER);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_POLICY, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_PEND_POLICY);

    /* ... and a static BLOCK below it, which the pend kept from being evaluated */
    SetBlock(WFPPEND_BLOCK_LOWER_INITIAL);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok(Result != 0, "pended PERMIT got past a BLOCK of a lower sublayer for first classifications\n");
    CheckMode(WFPPEND_MODE_CLASSIFY_PERMIT);

    /* Mode Off only reports a firewall policy BLOCK: a BLOCK of another filter above it still
       blocks, with or without a pend below them */
    SetBlock(WFPPEND_BLOCK_TOP_POLICY);
    Result = TryConnect(Listener, WFPPEND_MODE_NONE, &Elapsed);
    ok(Result != 0, "a policy BLOCK in mode Off cancelled a BLOCK above it\n");
    SetBlock(WFPPEND_PEND_TOP_POLICY);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_SOFT, &Elapsed);
    ok(Result != 0, "a policy BLOCK in mode Off cancelled a BLOCK above it, under a pend\n");
    Sleep(1000);
    /* A BLOCK of another filter that stands when the callout pends, and that the reauthorization
       does not match, is not replaced by a policy BLOCK that only the reauthorization matches,
       when the callout pends again under it */
    SetBlock(WFPPEND_PEND_HIGHER_POLICY_REAUTH);
    Result = TryConnect(Listener, WFPPEND_MODE_PEND_SOFT_REPEND, &Elapsed);
    ok(Result != 0, "a policy BLOCK in mode Off took the place of another filter's BLOCK on a second pend\n");
    CheckMode(WFPPEND_MODE_PEND_SOFT_REPEND);
    Sleep(1000);

    /* Two filters of the pending callout, both pend and permit: each verdict is kept */
    SetBlock(WFPPEND_PEND_HIGHER);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_CLASSIFY_PERMIT);

    SetBlock(WFPPEND_BLOCK_NONE);
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok_eq_int(Result, 0);
}

/* Releasing the classify handle right after pending (the documented order) frees the context
   once it completes: more connections than the table has slots all get through */
static
VOID
TestReleaseAfterPend(
    _In_ SOCKET Listener)
{
    DWORD Elapsed;
    ULONG Index;
    int Result = 0;

    for (Index = 0; Index < 1100; Index++)
    {
        Result = TryConnect(Listener, WFPPEND_MODE_RELEASE_FIRST, &Elapsed);
        if (Result != 0)
        {
            break;
        }
    }
    ok(Result == 0, "connect %lu failed (%d) after releasing the handle of each pended classify\n", Index, Result);
    CheckMode(WFPPEND_MODE_RELEASE_FIRST);
}

/* Outbound UDP cannot wait for a verdict: pending is refused, and the datagram is delivered */
static
VOID
TestDatagramCannotPend(VOID)
{
    struct sockaddr_in Address;
    SOCKET Receiver, Sender;
    fd_set Set;
    struct timeval Timeout = { 2, 0 };
    char Byte = 'u';

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPPEND_UDP_PORT);
    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(bind(Receiver, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    SetMode(WFPPEND_MODE_UDP);
    ok_eq_int(sendto(Sender, &Byte, 1, 0, (struct sockaddr *)&Address, sizeof(Address)), 1);
    FD_ZERO(&Set);
    FD_SET(Receiver, &Set);
    ok_eq_int(select(0, &Set, NULL, NULL, &Timeout), 1);
    CheckMode(WFPPEND_MODE_UDP);
    closesocket(Sender);
    closesocket(Receiver);
}

/* The connect is cancelled (its socket closed) while the reauthorization runs and no context is
   pended; the callout then pends again and never completes. The cancel must still end the
   connect, and the close must not hang. */
static
VOID
TestCancelDuringReauthorization(VOID)
{
    CONNECT_JOB Job;
    HANDLE Connect, Close;
    ULONG Tries;

    SetMode(WFPPEND_MODE_REAUTH_CANCEL);
    Job.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Connect = CreateThread(NULL, 0, ConnectThread, &Job, 0, NULL);
    ok(Connect != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Connect == NULL)
    {
        closesocket(Job.Socket);
        return;
    }
    for (Tries = 0; Tries < 300 && !InReauthorization(); Tries++)
    {
        Sleep(10);
    }
    ok(Tries < 300, "the reauthorization did not start\n");
    Close = CreateThread(NULL, 0, CloseThread, &Job.Socket, 0, NULL);
    ok(Close != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Close != NULL)
    {
        ok_eq_int(WaitForSingleObject(Close, 5000), WAIT_OBJECT_0);
        CloseHandle(Close);
    }
    ok_eq_int(WaitForSingleObject(Connect, 5000), WAIT_OBJECT_0);
    ok(Job.Result != 0, "connect succeeded although it was cancelled\n");
    CloseHandle(Connect);
}

START_TEST(WfpPend)
{
    SOCKET Listener;
    CONNECT_JOB Job;
    HANDLE Thread;
    WSADATA WsaData;
    UINT64 Stale;
    DWORD Error, Elapsed, Length;
    int Result;

#ifdef WFPPEND_NO_RUST
    skip(FALSE, "this build has no WFP pend support (the pend crate is not built)\n");
    return;
#endif
    Error = WSAStartup(MAKEWORD(2, 2), &WsaData);
    ok_eq_int(Error, 0);
    if (Error)
    {
        return;
    }

    Error = KmtLoadAndOpenDriver(L"WfpPend", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
    {
        WSACleanup();
        return;
    }
    ok_eq_int(KmtSendToDriver(IOCTL_WFPPEND_SETUP), ERROR_SUCCESS);

    ZeroMemory(&Server, sizeof(Server));
    Server.sin_family = AF_INET;
    Server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Server.sin_port = htons(WFPPEND_SERVER_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Server, sizeof(Server)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());

    /* FwpsPendClassify0 completed later with PERMIT: the connect waits for it, then succeeds */
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_PERMIT, &Elapsed);
    ok_eq_int(Result, 0);
    ok(Elapsed >= 250, "connect returned after %lu ms, before the completion\n", Elapsed);
    CheckMode(WFPPEND_MODE_CLASSIFY_PERMIT);

    /* Completed later with BLOCK: the connect fails */
    Result = TryConnect(Listener, WFPPEND_MODE_CLASSIFY_BLOCK, &Elapsed);
    ok(Result != 0, "connect succeeded although the pended verdict was BLOCK\n");
    CheckMode(WFPPEND_MODE_CLASSIFY_BLOCK);

    /* FwpsPendOperation0 + FwpsCompleteOperation0: the engine reauthorizes, the callout permits */
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_OPERATION_REAUTH);

    /* Inbound: the SYN is absorbed, the completion is applied when it is retransmitted */
    Result = TryConnect(Listener, WFPPEND_MODE_INBOUND_OPERATION, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_INBOUND_OPERATION);

    /* M1: a completed PERMIT is arbitrated with the other filters */
    TestPermitDoesNotOverrideBlocks(Listener);

    /* Completed before the engine saw the pend: the verdict is kept for it */
    Result = TryConnect(Listener, WFPPEND_MODE_COMPLETE_AT_ONCE, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_COMPLETE_AT_ONCE);

    /* Pending after classifyFn returned is refused; the connection stays open meanwhile, so the
       handle is not cancelled with its endpoint first */
    Result = TryConnectHold(Listener, WFPPEND_MODE_PEND_LATE, 1000, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_PEND_LATE);

    /* A second callout of the same classification can acquire a handle */
    Result = TryConnect(Listener, WFPPEND_MODE_ACQUIRE_TWICE, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_ACQUIRE_TWICE);

    /* A callout that pends at every reauthorization: the connect fails after the bounded repends */
    Result = TryConnect(Listener, WFPPEND_MODE_REPEND_ALWAYS, &Elapsed);
    ok(Result != 0, "connect succeeded although every classification pended\n");
    CheckMode(WFPPEND_MODE_REPEND_ALWAYS);

    /* Inbound FwpsPendClassify0 completed with PERMIT: applied to the retransmitted SYN */
    Result = TryConnect(Listener, WFPPEND_MODE_INBOUND_CLASSIFY, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_INBOUND_CLASSIFY);

    TestCancelDuringReauthorization();
    TestDatagramCannotPend();
    /* Last of the cases with the callout registered: on an engine that leaks contexts it fills the table */
    TestReleaseAfterPend(Listener);

    /* Bad handles are refused, not dereferenced */
    Result = TryConnect(Listener, WFPPEND_MODE_CANNOT_PEND, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_CANNOT_PEND);

    /* Never completed, and the socket is closed while the connect waits: the waiting connect
       is cancelled (the thread is not stuck until the callout completes), and a late completion
       of the stale context changes nothing */
    SetMode(WFPPEND_MODE_NEVER);
    Job.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Thread = CreateThread(NULL, 0, ConnectThread, &Job, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread != NULL)
    {
        ok_eq_int(WaitForSingleObject(Thread, 1000), WAIT_TIMEOUT);
        Stale = CheckMode(WFPPEND_MODE_NEVER);
        ok(Stale != 0, "no pended handle\n");
        closesocket(Job.Socket);
        ok_eq_int(WaitForSingleObject(Thread, 5000), WAIT_OBJECT_0);
        ok(Job.Result != 0, "connect succeeded although its socket was closed while it waited\n");
        CloseHandle(Thread);
        Length = 0;
        Error = KmtSendBufferToDriver(IOCTL_WFPPEND_LATE, &Stale, sizeof(Stale), &Length);
        ok_eq_int(Error, ERROR_SUCCESS);
    }
    else
    {
        closesocket(Job.Socket);
    }

    /* Never completed, and the callout is unregistered: the connect fails closed, and a late
       completion of the stale context changes nothing */
    SetMode(WFPPEND_MODE_NEVER);
    Job.Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Thread = CreateThread(NULL, 0, ConnectThread, &Job, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (Thread != NULL)
    {
        ok_eq_int(WaitForSingleObject(Thread, 1000), WAIT_TIMEOUT);
        Stale = CheckMode(WFPPEND_MODE_NEVER);
        ok(Stale != 0, "no pended handle\n");
        ok_eq_int(KmtSendToDriver(IOCTL_WFPPEND_UNREGISTER), ERROR_SUCCESS);
        ok_eq_int(WaitForSingleObject(Thread, 5000), WAIT_OBJECT_0);
        ok(Job.Result != 0, "connect succeeded although the pended context was never completed\n");
        CloseHandle(Thread);
        Length = 0;
        Error = KmtSendBufferToDriver(IOCTL_WFPPEND_LATE, &Stale, sizeof(Stale), &Length);
        ok_eq_int(Error, ERROR_SUCCESS);
    }
    closesocket(Job.Socket);

    /* With the callout gone the filter permits (FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED):
       nothing of the cancelled context was left behind */
    Result = TryConnect(Listener, WFPPEND_MODE_NONE, &Elapsed);
    ok_eq_int(Result, 0);

    closesocket(Listener);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPPEND_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
