/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform pended classification test, user-mode part
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <fwpmu.h>
#include <drivers/wfp/wfpioctl.h>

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

/* Mode On, an operation pended twice: the first classification has a BLOCK K, the first
   reauthorization a firewall policy BLOCK P, both keeping the right, and a PERMIT X between them
   permits in the second reauthorization. Whichever BLOCK is carried, X must not lift both. */
static
VOID
TestStandingBlockModeOn(
    _In_ SOCKET Listener)
{
    DWORD Elapsed, Length = sizeof(ULONG);
    ULONG FirewallSubLayer = 1;
    int Result;

    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPPEND_ENFORCE, &FirewallSubLayer, sizeof(ULONG), &Length),
              ERROR_SUCCESS);

    /* Mode On by itself lets this connection through */
    SetBlock(WFPPEND_BLOCK_NONE);
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_OPERATION_REAUTH);

    /* K above the policy sublayer, X below K: P, which X cannot lift, is carried */
    SetBlock(WFPPEND_STANDING_ABOVE_POLICY);
    Result = TryConnect(Listener, WFPPEND_MODE_STANDING_TWICE, &Elapsed);
    ok(Result != 0, "mode On: a PERMIT lifted a BLOCK carried in place of a policy BLOCK above it\n");
    CheckMode(WFPPEND_MODE_STANDING_TWICE);

    /* Both BLOCKs in the classification that pended, P after K: P is carried */
    SetBlock(WFPPEND_STANDING_ABOVE_POLICY);
    Result = TryConnect(Listener, WFPPEND_MODE_STANDING_ONCE, &Elapsed);
    ok(Result != 0, "mode On: a PERMIT lifted the first of two BLOCKs carried from one classification\n");
    CheckMode(WFPPEND_MODE_STANDING_ONCE);

    /* K below the policy sublayer, X above K: K, which X cannot lift, is carried. Only where the
       firewall service added the policy sublayer above K's: this test adds it below. */
    if (FirewallSubLayer != 0)
    {
        SetBlock(WFPPEND_STANDING_BELOW_POLICY);
        Result = TryConnect(Listener, WFPPEND_MODE_STANDING_TWICE, &Elapsed);
        ok(Result != 0, "mode On: a PERMIT lifted a policy BLOCK carried in place of a BLOCK below it\n");
        CheckMode(WFPPEND_MODE_STANDING_TWICE);
    }
    else
    {
        skip(FALSE, "no firewall policy sublayer above the high one\n");
    }

    SetBlock(WFPPEND_BLOCK_NONE);
    ok_eq_int(KmtSendUlongToDriver(IOCTL_WFPPEND_ENFORCE, 0), ERROR_SUCCESS);
}

/* A reauthorization's PERMIT is one callout's verdict, not the classification's: a BLOCK in a
   lower sublayer still applies, and so does a BLOCK of a higher sublayer decided before the
   callout ran */
static
VOID
TestPermitDoesNotOverrideBlocks(
    _In_ SOCKET Listener)
{
    DWORD Elapsed;
    int Result;

    SetBlock(WFPPEND_BLOCK_LOWER);
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok(Result != 0, "a reauthorization's PERMIT overrode a BLOCK of a lower sublayer\n");
    CheckMode(WFPPEND_MODE_OPERATION_REAUTH);

    SetBlock(WFPPEND_BLOCK_HIGHER);
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_GIVEN_UP, &Elapsed);
    ok(Result != 0, "a reauthorization's PERMIT overrode a BLOCK of a higher sublayer\n");
    /* Long enough for the given-up completion to have been tried */
    Sleep(1000);
    CheckMode(WFPPEND_MODE_OPERATION_GIVEN_UP);

    /* A BLOCK the pending callout may override is not lost when the operation is then
       reauthorized and the filter that gave it does not match a reauthorization: it still blocks,
       unless the callout permits explicitly, as it could have without pending */
    SetBlock(WFPPEND_PEND_HIGHER_INITIAL);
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

    /* A BLOCK below a pended operation that matches first classifications only does not decide:
       the reauthorization does not match it, and its callout permits (as on Windows 11 26100) */
    SetBlock(WFPPEND_BLOCK_LOWER_INITIAL);
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_OPERATION_REAUTH);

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

    SetBlock(WFPPEND_BLOCK_NONE);
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
}

/* A pended operation's context is freed once it completes: more connections than the table has
   slots all get through */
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
        Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_MANY, &Elapsed);
        if (Result != 0)
        {
            break;
        }
    }
    ok(Result == 0, "connect %lu failed (%d) after the completion of each pended operation\n", Index, Result);
    CheckMode(WFPPEND_MODE_OPERATION_MANY);
}

/* No classify context for a datagram either: the callout permits, and the datagram is delivered */
static
VOID
TestDatagramNoContext(VOID)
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

/* The engine device, for the pend controls of test images */
static HANDLE Engine = INVALID_HANDLE_VALUE;

#ifdef WFP_TEST_HOOKS
static ULONG UsedAtStart;

static
ULONG
PendUsed(VOID)
{
    ULONG Used = MAXULONG;
    DWORD Bytes = 0;

    if (!DeviceIoControl(Engine, IOCTL_WFP_TEST_PEND_USED, NULL, 0, &Used, sizeof(Used), &Bytes, NULL))
    {
        ok(0, "pend used: error %lu\n", GetLastError());
        return MAXULONG;
    }
    return Used;
}
#endif

/* Every pend context of a finished case is given back. A completed one may still be on its way
   out (a callout completing from a work item): wait a little for it. */
static
VOID
CheckPendUsed(
    _In_ PCSTR After)
{
#ifdef WFP_TEST_HOOKS
    ULONG Used = PendUsed(), Tries;

    for (Tries = 0; Tries < 50 && Used != UsedAtStart; Tries++)
    {
        Sleep(20);
        Used = PendUsed();
    }
    ok(Used == UsedAtStart, "%lu pend contexts in use after %s, %lu before the cases\n", Used, After,
       UsedAtStart);
#else
    UNREFERENCED_PARAMETER(After);
#endif
}

/* The endpoint closes between the return of a callout that pended the operation and the engine
   reading that it did: the pend is gone, but the operation still pended, so the connect fails
   closed. Read as not pended, the BLOCK the callout returned with the pend would keep the right,
   and the PERMIT below it would let the connect through. */
static
VOID
TestCancelAfterCallout(
    _In_ SOCKET Listener)
{
#ifdef WFP_TEST_HOOKS
    ULONG Armed = 1;
    DWORD Bytes = 0, Elapsed;
    int Result;

    SetBlock(WFPPEND_PERMIT_LOWER);
    /* Without the cancel, the pend completes and the reauthorization permits */
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
    CheckPendUsed("a pend above a PERMIT");
    ok(DeviceIoControl(Engine, IOCTL_WFP_TEST_CANCEL_AFTER_CALLOUT, &Armed, sizeof(Armed), NULL, 0, &Bytes, NULL),
       "arming the cancel failed: %lu\n", GetLastError());
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok(Result != 0, "connect succeeded although its endpoint was cancelled after the callout pended\n");
    SetBlock(WFPPEND_BLOCK_NONE);
    Armed = 0;
    ok(DeviceIoControl(Engine, IOCTL_WFP_TEST_CANCEL_AFTER_CALLOUT, &Armed, sizeof(Armed), NULL, 0, &Bytes, NULL),
       "disarming the cancel failed: %lu\n", GetLastError());
    CheckPendUsed("a cancel after the callout");
#else
    ULONG Armed = 0, Used;
    DWORD Bytes = 0;

    UNREFERENCED_PARAMETER(Listener);
    /* Not a test image: the controls are rejected */
    ok(!DeviceIoControl(Engine, IOCTL_WFP_TEST_PEND_USED, NULL, 0, &Used, sizeof(Used), &Bytes, NULL),
       "pend used succeeded on an image without test controls\n");
    ok_eq_ulong(GetLastError(), (DWORD)ERROR_INVALID_FUNCTION);
    ok(!DeviceIoControl(Engine, IOCTL_WFP_TEST_CANCEL_AFTER_CALLOUT, &Armed, sizeof(Armed), NULL, 0, &Bytes, NULL),
       "cancel after callout succeeded on an image without test controls\n");
    ok_eq_ulong(GetLastError(), (DWORD)ERROR_INVALID_FUNCTION);
#endif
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
    Engine = CreateFileW(WFP_ENGINE_WIN32_NAME, FILE_READ_DATA | FILE_WRITE_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Engine != INVALID_HANDLE_VALUE, "opening the engine failed: %lu\n", GetLastError());
#ifdef WFP_TEST_HOOKS
    UsedAtStart = PendUsed();
#endif

    ZeroMemory(&Server, sizeof(Server));
    Server.sin_family = AF_INET;
    Server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Server.sin_port = htons(WFPPEND_SERVER_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Server, sizeof(Server)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());

    /* No classify context at the connect layer, so no classify handle to pend with: the
       callout permits at once */
    Result = TryConnect(Listener, WFPPEND_MODE_ACQUIRE_CONNECT, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_ACQUIRE_CONNECT);

    /* FwpsPendOperation0 + FwpsCompleteOperation0: the engine reauthorizes, the callout permits */
    Result = TryConnect(Listener, WFPPEND_MODE_OPERATION_REAUTH, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_OPERATION_REAUTH);
    CheckPendUsed("a completed operation");

    /* Completed before the callout returned: the connection still waits for nothing more */
    Result = TryConnect(Listener, WFPPEND_MODE_COMPLETE_AT_ONCE, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_COMPLETE_AT_ONCE);
    CheckPendUsed("an operation completed at once");

    /* Inbound: the SYN is absorbed, the completion is applied when it is retransmitted */
    Result = TryConnect(Listener, WFPPEND_MODE_INBOUND_OPERATION, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_INBOUND_OPERATION);
    CheckPendUsed("an inbound operation");

    /* A PERMIT after a pended operation is arbitrated with the other filters */
    TestPermitDoesNotOverrideBlocks(Listener);
    TestStandingBlockModeOn(Listener);
    CheckPendUsed("the standing BLOCK cases");

    /* Nor does a second callout of the same classification get a context */
    Result = TryConnect(Listener, WFPPEND_MODE_ACQUIRE_TWICE, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_ACQUIRE_TWICE);

    /* A callout that pends at every reauthorization: the connect fails after the bounded repends */
    Result = TryConnect(Listener, WFPPEND_MODE_REPEND_ALWAYS, &Elapsed);
    ok(Result != 0, "connect succeeded although every classification pended\n");
    CheckMode(WFPPEND_MODE_REPEND_ALWAYS);
    CheckPendUsed("the bounded repends");

    /* Nor does the receive accept layer give a context */
    Result = TryConnect(Listener, WFPPEND_MODE_ACQUIRE_ACCEPT, &Elapsed);
    ok_eq_int(Result, 0);
    CheckMode(WFPPEND_MODE_ACQUIRE_ACCEPT);

    TestCancelDuringReauthorization();
    CheckPendUsed("a cancel during the reauthorization");
    TestCancelAfterCallout(Listener);
    TestDatagramNoContext();
    /* Last of the cases with the callout registered: on an engine that leaks contexts it fills the table */
    TestReleaseAfterPend(Listener);
    CheckPendUsed("many pended operations");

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
        CheckPendUsed("a wait cancelled by the close");
    }
    else
    {
        closesocket(Job.Socket);
    }

    /* Unregistered before completing: the connect waits for the late completion (Windows 11
       26100), then the filter permits (FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED) */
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
        ok_eq_int(WaitForSingleObject(Thread, 1000), WAIT_TIMEOUT);
        Length = 0;
        Error = KmtSendBufferToDriver(IOCTL_WFPPEND_LATE, &Stale, sizeof(Stale), &Length);
        ok_eq_int(Error, ERROR_SUCCESS);
        ok_eq_int(WaitForSingleObject(Thread, 5000), WAIT_OBJECT_0);
        ok(Job.Result == 0, "connect failed after the late completion (error %d)\n", Job.Error);
        CloseHandle(Thread);
    }
    closesocket(Job.Socket);

    /* With the callout gone the filter permits (FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED):
       nothing of the completed context was left behind */
    Result = TryConnect(Listener, WFPPEND_MODE_NONE, &Elapsed);
    ok_eq_int(Result, 0);
    CheckPendUsed("a late completion after the unregistration");

    if (Engine != INVALID_HANDLE_VALUE)
    {
        CloseHandle(Engine);
    }
    closesocket(Listener);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPPEND_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
