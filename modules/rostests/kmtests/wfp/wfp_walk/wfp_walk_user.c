/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform: which callouts a pended classification reaches (probe).
 *              Prints, for a pended operation and for a pended classify, every classifyFn call in
 *              order with its sublayer, layer and flags. Verdicts are not asserted: this records
 *              what the system does, to compare with Windows.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>

#include "wfp_walk.h"

static
PCSTR
WhichName(
    _In_ ULONG Which)
{
    switch (Which)
    {
        case WFPWALK_HIGH: return "high";
        case WFPWALK_MID: return "mid";
        case WFPWALK_LOW: return "low";
        case WFPWALK_COMPLETION: return "(completed)";
        case WFPWALK_CONTEXT: return "redirect";
        default: return "?";
    }
}

static
PCSTR
ResultName(
    _In_ ULONG Result)
{
    switch (Result)
    {
        case WFPWALK_RESULT_PENDED: return "pended";
        case WFPWALK_RESULT_LOWER_PEND: return "pend again";
        case WFPWALK_RESULT_REDIRECT: return "redirect probe acted (flags: its action)";
        case WFPWALK_RESULT_BIND: return "bind";
        case WFPWALK_RESULT_RIGHTS: return "rights on entry (flags)";
        case WFPWALK_RESULT_WRITABLE: return "writable layer data (flags 1: applied)";
        case WFPWALK_RESULT_STATE: return "redirect state (flags; status 1: records given)";
        case WFPWALK_RESULT_HARD_BLOCK: return "hard block filter added";
        case WFPWALK_RESULT_PORT: return "port (flags)";
        case WFPWALK_RESULT_STATE_OTHER: return "redirect state for another handle (flags; status bit 0: context, bit 1: the applied one)";
        case 0: return "-";
        case 0x1001: return "BLOCK";
        case 0x1002: return "PERMIT";
        default: return "?";
    }
}

/* WFPWALK_CASE_REDIRECT_WRITE: where the redirected connection goes */
static SOCKET RedirectListener = INVALID_SOCKET;
/* WFPWALK_CASE_WRITE_OTHER*: the second process, listening on WFPWALK_OTHER_PORT */
static ULONG ChildPid;

/* The write cases: the row of the client's connection in the TCP table */
static
VOID
TraceTcpRow(
    _In_ SOCKET Client,
    _In_ PCSTR Name)
{
    struct sockaddr_in Local;
    int LocalLength = sizeof(Local);
    PMIB_TCPTABLE_OWNER_PID Table;
    DWORD Size = 0, Index;

    if (getsockname(Client, (struct sockaddr *)&Local, &LocalLength) != 0)
    {
        return;
    }
    GetExtendedTcpTable(NULL, &Size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
    Table = HeapAlloc(GetProcessHeap(), 0, Size + 1024);
    if (Table == NULL)
    {
        return;
    }
    Size += 1024;
    if (GetExtendedTcpTable(Table, &Size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) == NO_ERROR)
    {
        for (Index = 0; Index < Table->dwNumEntries; Index++)
        {
            if ((USHORT)Table->table[Index].dwLocalPort == Local.sin_port &&
                Table->table[Index].dwOwningPid == GetCurrentProcessId())
            {
                trace("WfpWalk %s: the TCP table shows the client's connection to port %u (state %lu)\n", Name,
                      ntohs((USHORT)Table->table[Index].dwRemotePort), Table->table[Index].dwState);
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Table);
}

/* The write cases: accept every connection that reached a listener of this process and say what
   arrived on it. Stale: before the case, connections left from an earlier one. */
static
USHORT
AcceptAll(
    _In_ SOCKET Listener,
    _In_ PCSTR Name,
    _In_ BOOLEAN Stale,
    _In_ char Mark)
{
    SOCKET Listeners[2];
    ULONG Index, Round;
    USHORT Landed = 0;

    Listeners[0] = Listener;
    Listeners[1] = RedirectListener;
    for (Round = 0; Round < 4; Round++)
    {
        fd_set Set;
        struct timeval Wait = { 0, Stale ? 0 : 300000 };
        BOOLEAN Any = FALSE;

        FD_ZERO(&Set);
        for (Index = 0; Index < 2; Index++)
        {
            if (Listeners[Index] != INVALID_SOCKET)
            {
                FD_SET(Listeners[Index], &Set);
            }
        }
        if (select(0, &Set, NULL, NULL, &Wait) < 1)
        {
            break;
        }
        for (Index = 0; Index < 2; Index++)
        {
            SOCKET Accepted;
            fd_set Readable;
            struct timeval ByteWait = { 0, 300000 };
            char Byte = 0;

            if (Listeners[Index] == INVALID_SOCKET || !FD_ISSET(Listeners[Index], &Set))
            {
                continue;
            }
            Accepted = accept(Listeners[Index], NULL, NULL);
            if (Accepted == INVALID_SOCKET)
            {
                continue;
            }
            Any = TRUE;
            FD_ZERO(&Readable);
            FD_SET(Accepted, &Readable);
            if (select(0, &Readable, NULL, NULL, &ByteWait) != 1 || recv(Accepted, &Byte, 1, 0) != 1)
            {
                Byte = 0;
            }
            trace("WfpWalk %s: %s connection accepted on port %u, first byte %d\n", Name,
                  Stale ? "a stale" : "a", Index == 0 ? WFPWALK_SERVER_PORT : WFPWALK_REDIRECT_PORT, Byte);
            if (!Stale && Mark != 0 && Byte == Mark)
            {
                Landed = Index == 0 ? WFPWALK_SERVER_PORT : WFPWALK_REDIRECT_PORT;
            }
            closesocket(Accepted);
        }
        if (!Any)
        {
            break;
        }
    }
    return Landed;
}

static
VOID
RunCase(
    _In_ SOCKET Listener,
    _In_ const struct sockaddr_in *Server,
    _In_ ULONG Case,
    _In_ PCSTR Name);

/* Starts wfpwalk_child.exe, next to kmtest.exe, and waits until it listens */
static
BOOLEAN
StartChild(
    _Out_ PPROCESS_INFORMATION Process)
{
    WCHAR Image[MAX_PATH], Command[MAX_PATH + 16];
    STARTUPINFOW Startup;
    HANDLE Ready;
    PWCHAR Name;
    DWORD Length;
    BOOLEAN Started = FALSE;

    ZeroMemory(Process, sizeof(*Process));
    Length = GetModuleFileNameW(NULL, Image, MAX_PATH);
    Name = (Length != 0 && Length < MAX_PATH) ? wcsrchr(Image, L'\\') : NULL;
    if (Name == NULL)
    {
        ok(0, "GetModuleFileNameW failed: %lu\n", GetLastError());
        return FALSE;
    }
    Name[1] = UNICODE_NULL;
    _snwprintf(Command, RTL_NUMBER_OF(Command) - 1, L"\"%lswfpwalk_child.exe\"", Image);
    Command[RTL_NUMBER_OF(Command) - 1] = UNICODE_NULL;
    Ready = CreateEventW(NULL, TRUE, FALSE, WFPWALK_CHILD_READY);
    ok(Ready != NULL, "CreateEventW failed: %lu\n", GetLastError());
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (Ready != NULL && CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, Process))
    {
        Started = TRUE;
        ok_eq_ulong(WaitForSingleObject(Ready, 5000), WAIT_OBJECT_0);
    }
    else
    {
        ok(0, "CreateProcessW(%ls) failed: %lu\n", Command, GetLastError());
    }
    if (Ready != NULL)
    {
        CloseHandle(Ready);
    }
    return Started;
}

/* WFPWALK_CASE_WRITE_OTHER*: a redirect to another process, as that process's id */
static
VOID
RunOtherCase(
    _In_ SOCKET Listener,
    _In_ const struct sockaddr_in *Server,
    _In_ ULONG Case,
    _In_ PCSTR Name)
{
    PROCESS_INFORMATION Process;
    DWORD ExitCode = MAXDWORD;

    if (!StartChild(&Process))
    {
        return;
    }
    ChildPid = Process.dwProcessId;
    trace("WfpWalk %s: the second process is %lu, listening on port %u\n", Name, ChildPid, WFPWALK_OTHER_PORT);
    RunCase(Listener, Server, Case, Name);
    ChildPid = 0;
    /* It accepts for 5 s: exit code 0 if it accepted a connection, 2 if none came */
    WaitForSingleObject(Process.hProcess, 8000);
    GetExitCodeProcess(Process.hProcess, &ExitCode);
    trace("WfpWalk %s: the second process %s (exit code %lu)\n", Name,
          ExitCode == 0 ? "accepted the connection" : "accepted nothing", ExitCode);
    /* The process the connection was redirected to accepts it; the other one sees nothing */
    ok(ExitCode == (Case == WFPWALK_CASE_WRITE_OTHER ? 0 : 2), "%s: the second process exit code %lu\n", Name,
       ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
}

static
VOID
RunCase(
    _In_ SOCKET Listener,
    _In_ const struct sockaddr_in *Server,
    _In_ ULONG Case,
    _In_ PCSTR Name)
{
    WFPWALK_TRACE Trace;
    DWORD Length = sizeof(Trace);
    SOCKET Client, Accepted;
    fd_set Set;
    struct timeval Timeout = { 0, 500000 };
    DWORD Start, Elapsed;
    int Result, Error;
    ULONG Index;
    BOOLEAN SawAcquire = FALSE, SawAccept = FALSE, FromChild = FALSE;
    USHORT Landed = 0;
    ULONG CaseData[2];
    int BindResult = 0;
    DWORD BindElapsed = 0;

    CaseData[0] = Case;
    CaseData[1] = ChildPid;
    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPWALK_CASE, CaseData, sizeof(CaseData), &Length), ERROR_SUCCESS);
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Client != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    if (Case == WFPWALK_CASE_BIND_BLOCK || Case == WFPWALK_CASE_BIND_PEND)
    {
        struct sockaddr_in Local;
        DWORD BindStart = GetTickCount();

        RtlZeroMemory(&Local, sizeof(Local));
        Local.sin_family = AF_INET;
        Local.sin_port = htons(Case == WFPWALK_CASE_BIND_PEND ? WFPWALK_BIND_PEND_PORT : WFPWALK_BIND_PORT);
        Result = bind(Client, (const struct sockaddr *)&Local, sizeof(Local));
        BindElapsed = GetTickCount() - BindStart;
        BindResult = Result ? WSAGetLastError() : 0;
        trace("WfpWalk %s: bind %s (error %d) after %lu ms\n", Name, Result == 0 ? "succeeded" : "failed",
              BindResult, BindElapsed);
    }
    if (WFPWALK_IS_WRITE_CASE(Case))
    {
        AcceptAll(Listener, Name, TRUE, 0);
    }
    Start = GetTickCount();
    Result = connect(Client, (const struct sockaddr *)Server, sizeof(*Server));
    Error = Result ? WSAGetLastError() : 0;
    Elapsed = GetTickCount() - Start;

    if (WFPWALK_IS_WRITE_CASE(Case))
    {
        struct sockaddr_in Peer;
        int PeerLength = sizeof(Peer);

        RtlZeroMemory(&Peer, sizeof(Peer));
        getpeername(Client, (struct sockaddr *)&Peer, &PeerLength);
        trace("WfpWalk %s: the client's peer is port %u\n", Name, ntohs(Peer.sin_port));
        if (Result == 0 && (Case == WFPWALK_CASE_WRITE_OTHER || Case == WFPWALK_CASE_WRITE_OTHER_PARENT))
        {
            fd_set Readable;
            struct timeval Wait = { 1, 0 };
            char Byte = 0;

            /* The second process sends 'c' on the connection it accepts */
            FD_ZERO(&Readable);
            FD_SET(Client, &Readable);
            if (select(0, &Readable, NULL, NULL, &Wait) == 1 && recv(Client, &Byte, 1, 0) == 1)
            {
                trace("WfpWalk %s: the client received '%c'\n", Name, Byte);
                FromChild = Byte == 'c';
            }
            else
            {
                trace("WfpWalk %s: the client received nothing from the second process\n", Name);
            }
        }
        if (Result == 0)
        {
            /* Marks the connection wherever it is accepted */
            char Mark = (char)('A' + Case);

            trace("WfpWalk %s: the client sends byte %d\n", Name, Mark);
            send(Client, &Mark, 1, 0);
            TraceTcpRow(Client, Name);
        }
    }
    FD_ZERO(&Set);
    FD_SET(Listener, &Set);
    if (WFPWALK_IS_WRITE_CASE(Case))
    {
        /* Every connection that reached this process, with the byte the client sent */
        if (Result == 0)
        {
            Landed = AcceptAll(Listener, Name, FALSE, (char)('A' + Case));
        }
    }
    else if (Result == 0 && select(0, &Set, NULL, NULL, &Timeout) >= 1)
    {
        SOCKET Ready = FD_ISSET(Listener, &Set) ? Listener : RedirectListener;

        if (WFPWALK_IS_WRITE_CASE(Case))
        {
            trace("WfpWalk %s: accepted on port %u\n", Name,
                  Ready == Listener ? WFPWALK_SERVER_PORT : WFPWALK_REDIRECT_PORT);
        }
        Accepted = accept(Ready, NULL, NULL);
        if (Accepted != INVALID_SOCKET)
        {
            closesocket(Accepted);
        }
    }
    closesocket(Client);
    /* Anything the worker still does is recorded too */
    Sleep(Case == WFPWALK_CASE_TWO_PENDS ? 2500 :
          (Case == WFPWALK_CASE_UNREGISTER_MID || Case == WFPWALK_CASE_UNREGISTER_HIGH) ? 6500 : 500);

    Length = sizeof(Trace);
    RtlZeroMemory(&Trace, sizeof(Trace));
    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPWALK_TRACE, &Trace, 0, &Length), ERROR_SUCCESS);
    trace("WfpWalk %s: connect %s (error %d) after %lu ms, %lu calls\n",
          Name, Result == 0 ? "succeeded" : "failed", Error, Elapsed, Trace.Count);
    for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
    {
        /* No classify context at the TCP ALE auth layers, and none to take a handle from (as on
           Windows 11 26100) */
        if (Trace.Events[Index].Result == WFPWALK_RESULT_ACQUIRE && Trace.Events[Index].Which == WFPWALK_HIGH)
        {
            SawAcquire = TRUE;
            ok(Trace.Events[Index].Flags == 0, "%s: a classify context at layer %lu\n", Name,
               Trace.Events[Index].LayerId);
            ok(Trace.Events[Index].Status == STATUS_FWP_NULL_POINTER, "%s: acquire status 0x%08lx, expected 0x%08lx\n",
               Name, (ULONG)Trace.Events[Index].Status, (ULONG)STATUS_FWP_NULL_POINTER);
        }
        if (Trace.Events[Index].Result == WFPWALK_RESULT_CONTEXT &&
            Trace.Events[Index].LayerId == WFPWALK_LAYER_TCP_RECV_ACCEPT)
        {
            SawAccept = TRUE;
            ok(Trace.Events[Index].Flags == 0, "%s: a classify context at layer %lu\n", Name,
               Trace.Events[Index].LayerId);
        }
        if (Trace.Events[Index].Result == WFPWALK_RESULT_ACQUIRE)
        {
            trace("WfpWalk %s: #%lu acquire classify handle, layer %lu context %s -> status 0x%08lx\n",
                  Name, Index, Trace.Events[Index].LayerId, Trace.Events[Index].Flags ? "set" : "NULL",
                  (ULONG)Trace.Events[Index].Status);
            continue;
        }
        if (Trace.Events[Index].Result == WFPWALK_RESULT_CONTEXT)
        {
            trace("WfpWalk %s: #%lu context probe, layer %lu context %s\n",
                  Name, Index, Trace.Events[Index].LayerId, Trace.Events[Index].Flags ? "set" : "NULL");
            continue;
        }
        trace("WfpWalk %s: #%lu %-11s layer %lu flags 0x%08lx reauthorize %s -> %s status 0x%08lx\n",
              Name, Index, WhichName(Trace.Events[Index].Which), Trace.Events[Index].LayerId,
              Trace.Events[Index].Flags,
              Trace.Events[Index].Reauthorize ? "yes" : "no",
              ResultName(Trace.Events[Index].Result), (ULONG)Trace.Events[Index].Status);
    }
    ok(Trace.Count != 0, "%s: no callout was called\n", Name);
    /* An apply with a target process, whichever it names and whatever the write right, sends the
       connection to the remote the callout wrote, and ALE_AUTH_CONNECT is classified once, for
       that remote only (as on Windows 11 26100). There the connection carries redirect records:
       the redirecting handle reads REDIRECTED_BY_SELF (1) with the applied redirect context, any
       other handle REDIRECTED_BY_OTHER (2). ALE_AUTH_RECV_ACCEPT gets no records. All of this
       also holds when the callout pended the connect redirect classify and redirects from a
       worker before it completes the classify. */
    if (Case == WFPWALK_CASE_WRITE_PID || Case == WFPWALK_CASE_WRITE_OTHER ||
        Case == WFPWALK_CASE_WRITE_OTHER_PARENT || Case == WFPWALK_CASE_WRITE_NO_RIGHT ||
        Case == WFPWALK_CASE_WRITE_PID_CONTEXT || Case == WFPWALK_CASE_WRITE_PENDED)
    {
        ULONG Target = Case == WFPWALK_CASE_WRITE_OTHER ? WFPWALK_OTHER_PORT : WFPWALK_REDIRECT_PORT;
        ULONG ForTarget = 0, ForOriginal = 0;
        ULONG SelfState = MAXULONG, SelfRecords = 0, OtherState = MAXULONG, Contexts = MAXULONG;
        ULONG AcceptRecords = 0;

        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].LayerId == WFPWALK_LAYER_TCP_RECV_ACCEPT &&
                Trace.Events[Index].Result == WFPWALK_RESULT_STATE && Trace.Events[Index].Status != 0)
            {
                AcceptRecords++;
            }
            if (Trace.Events[Index].LayerId != WFPWALK_LAYER_CONNECT)
            {
                continue;
            }
            if (Trace.Events[Index].Result == WFPWALK_RESULT_STATE)
            {
                SelfState = Trace.Events[Index].Flags;
                SelfRecords = Trace.Events[Index].Status;
            }
            if (Trace.Events[Index].Result == WFPWALK_RESULT_STATE_OTHER)
            {
                OtherState = Trace.Events[Index].Flags;
                Contexts = Trace.Events[Index].Status;
            }
            if (Trace.Events[Index].Result == WFPWALK_RESULT_PORT && Trace.Events[Index].Flags == Target)
            {
                ForTarget++;
            }
            if (Trace.Events[Index].Which == WFPWALK_HIGH || Trace.Events[Index].Which == WFPWALK_MID ||
                Trace.Events[Index].Which == WFPWALK_LOW)
            {
                ForOriginal++;
            }
        }
        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        ok(ForTarget == 1, "%s: classified %lu times at layer %lu for port %lu, expected once\n", Name,
           ForTarget, (ULONG)WFPWALK_LAYER_CONNECT, Target);
        ok(ForOriginal == 0, "%s: %lu calls at layer %lu for the original port\n", Name, ForOriginal,
           (ULONG)WFPWALK_LAYER_CONNECT);
        ok(SelfRecords == 1, "%s: no redirect records at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_CONNECT);
        ok(SelfState == 1, "%s: redirect state %lu for the redirecting handle, expected 1\n", Name, SelfState);
        ok(OtherState == 2, "%s: redirect state %lu for another handle, expected 2\n", Name, OtherState);
        ok(Contexts == (Case == WFPWALK_CASE_WRITE_PID_CONTEXT ? 3UL : 0UL),
           "%s: redirect context flags 0x%lx at layer %lu\n", Name, Contexts, (ULONG)WFPWALK_LAYER_CONNECT);
        ok(AcceptRecords == 0, "%s: redirect records at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_TCP_RECV_ACCEPT);
        if (Case == WFPWALK_CASE_WRITE_OTHER)
        {
            ok(FromChild, "%s: the client received nothing from the second process\n", Name);
        }
        else
        {
            ok(Landed == WFPWALK_REDIRECT_PORT, "%s: the connection was accepted on port %u, expected %u\n",
               Name, Landed, WFPWALK_REDIRECT_PORT);
        }
    }
    /* Applying the writable connect request without a target process fails the connect at
       once, before ALE_AUTH_CONNECT, whatever was changed (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_REDIRECT_WRITE || Case == WFPWALK_CASE_WRITE_SAME ||
        Case == WFPWALK_CASE_WRITE_NO_HANDLE || Case == WFPWALK_CASE_WRITE_CONTEXT)
    {
        BOOLEAN Applied = FALSE, Authorized = FALSE;

        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].Result == WFPWALK_RESULT_WRITABLE)
            {
                Applied = Trace.Events[Index].Flags == 1 && Trace.Events[Index].Status == STATUS_SUCCESS;
            }
            if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT)
            {
                Authorized = TRUE;
            }
        }
        ok(Applied, "%s: the writable connect request was not acquired and applied\n", Name);
        ok(Result != 0 && Error == WSAEACCES, "%s: connect %s (error %d), expected WSAEACCES\n", Name,
           Result == 0 ? "succeeded" : "failed", Error);
        ok(!Authorized, "%s: classified at layer %lu after the apply\n", Name, (ULONG)WFPWALK_LAYER_CONNECT);
    }
    /* The checks above had something to check */
    if (Case == WFPWALK_CASE_CLASSIFY)
    {
        ok(SawAcquire, "%s: the high callout did not try to acquire a classify handle\n", Name);
    }
    /* A redirected connection is accepted on the other port, which has no probe */
    if (Server->sin_addr.s_addr == htonl(INADDR_LOOPBACK) && !WFPWALK_IS_WRITE_CASE(Case))
    {
        ok(SawAccept, "%s: no call at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_TCP_RECV_ACCEPT);
    }

    /* A callout below a pended operation may pend it as well; the connection then waits for
       every completion and is reauthorized once, after the last (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_LOWER || Case == WFPWALK_CASE_TWO_PENDS)
    {
        ULONG Completions = 0, Reauthorizations = 0;
        BOOLEAN PendedAgain = FALSE, Early = FALSE;

        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].Result == WFPWALK_RESULT_LOWER_PEND)
            {
                PendedAgain = (Trace.Events[Index].Status == STATUS_SUCCESS);
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION)
            {
                Completions++;
            }
            else if (Trace.Events[Index].Reauthorize && Trace.Events[Index].Which == WFPWALK_HIGH)
            {
                Reauthorizations++;
                Early |= (Completions < 2);
            }
        }
        ok(PendedAgain, "%s: mid could not pend the operation again\n", Name);
        ok(Reauthorizations == 1, "%s: reauthorized %lu times, expected once\n", Name, Reauthorizations);
        if (Case == WFPWALK_CASE_TWO_PENDS)
        {
            ok(Completions == 2, "%s: %lu completions, expected 2\n", Name, Completions);
            ok(!Early, "%s: reauthorized before the second completion\n", Name);
            ok(Elapsed >= 1400, "%s: connected after %lu ms, before the second completion\n", Name, Elapsed);
        }
    }

    /* Unregistering a callout does not end its pend, whether it pended the operation first or
       added its pend: the connection waits for the late completion, then is reauthorized once
       without that callout (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_UNREGISTER_MID || Case == WFPWALK_CASE_UNREGISTER_HIGH)
    {
        ULONG Reauthorizations = 0, Gone = Case == WFPWALK_CASE_UNREGISTER_MID ? WFPWALK_MID : WFPWALK_HIGH;
        BOOLEAN Unregistered = FALSE, Late = FALSE, Early = FALSE, GoneAgain = FALSE;

        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        ok(Elapsed >= 5000, "%s: connected after %lu ms, before the late completion\n", Name, Elapsed);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].Which == WFPWALK_COMPLETION && Trace.Events[Index].Flags == 2)
            {
                Unregistered = TRUE;
                ok(Trace.Events[Index].Status == STATUS_SUCCESS, "%s: unregister status 0x%08lx\n", Name,
                   (ULONG)Trace.Events[Index].Status);
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION && Trace.Events[Index].Flags == 3)
            {
                Late = TRUE;
            }
            else if (Trace.Events[Index].Reauthorize)
            {
                Reauthorizations += (Trace.Events[Index].Which == WFPWALK_LOW);
                Early |= !Late;
                GoneAgain |= (Trace.Events[Index].Which == Gone);
            }
        }
        ok(Unregistered && Late, "%s: the callout was %s and its pend %s\n", Name,
           Unregistered ? "unregistered" : "not unregistered", Late ? "completed late" : "not completed late");
        ok(Reauthorizations == 1, "%s: reauthorized %lu times, expected once\n", Name, Reauthorizations);
        ok(!Early, "%s: reauthorized before the late completion\n", Name);
        ok(!GoneAgain, "%s: the unregistered callout was called again\n", Name);
    }

    /* ALE_CONNECT_REDIRECT_V4 is classified before ALE_AUTH_CONNECT, with a classify context. A
       BLOCK there does not fail the connect; a classify pended there holds the connect until it
       is completed, and a BLOCK completion does not fail it either. ALE_AUTH_CONNECT decides, after
       the redirect classify ended (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_REDIRECT_BLOCK || Case == WFPWALK_CASE_REDIRECT_PEND ||
        Case == WFPWALK_CASE_REDIRECT_PEND_BLOCK)
    {
        ULONG Auth = 0;
        BOOLEAN Context = FALSE, Redirect = FALSE, Completed = FALSE, Early = FALSE;

        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT_REDIRECT &&
                Trace.Events[Index].Result == WFPWALK_RESULT_CONTEXT)
            {
                Context |= (Trace.Events[Index].Flags != 0);
            }
            else if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT_REDIRECT &&
                     Trace.Events[Index].Result == WFPWALK_RESULT_REDIRECT)
            {
                Redirect = TRUE;
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION)
            {
                Completed = TRUE;
            }
            else if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT &&
                     (Trace.Events[Index].Which == WFPWALK_HIGH || Trace.Events[Index].Which == WFPWALK_MID ||
                      Trace.Events[Index].Which == WFPWALK_LOW))
            {
                Auth++;
                Early |= !Redirect || (Case != WFPWALK_CASE_REDIRECT_BLOCK && !Completed);
            }
        }
        ok(Context, "%s: no classify context at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_CONNECT_REDIRECT);
        ok(Redirect, "%s: the connect redirect callout was not called\n", Name);
        ok(Auth == 3, "%s: %lu calls at layer %lu, expected 3\n", Name, Auth, (ULONG)WFPWALK_LAYER_CONNECT);
        ok(!Early, "%s: authorized before the connect redirect classify ended\n", Name);
        if (Case != WFPWALK_CASE_REDIRECT_BLOCK)
        {
            ok(Completed, "%s: the pended redirect classify was not completed\n", Name);
            ok(Elapsed >= 250, "%s: connected after %lu ms, before the completion\n", Name, Elapsed);
        }
    }

    /* ALE_BIND_REDIRECT_V4 is classified for an explicit bind, with a classify context, before
       ALE_RESOURCE_ASSIGNMENT_V4. A BLOCK there fails neither the bind nor the connect; a classify
       pended there holds the bind until it is completed, and resource assignment follows the
       completion (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_BIND_BLOCK || Case == WFPWALK_CASE_BIND_PEND)
    {
        ULONG Bind = MAXULONG, Assign = MAXULONG, Completion = MAXULONG, Auth = 0;
        BOOLEAN Context = FALSE;

        ok(BindResult == 0, "%s: bind failed (error %d)\n", Name, BindResult);
        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].LayerId == WFPWALK_LAYER_BIND_REDIRECT &&
                Trace.Events[Index].Result == WFPWALK_RESULT_CONTEXT && Bind == MAXULONG)
            {
                Bind = Index;
                Context = (Trace.Events[Index].Flags != 0);
            }
            else if (Trace.Events[Index].LayerId == WFPWALK_LAYER_RESOURCE_ASSIGNMENT &&
                     Trace.Events[Index].Result == WFPWALK_RESULT_CONTEXT && Assign == MAXULONG)
            {
                Assign = Index;
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION && Completion == MAXULONG)
            {
                Completion = Index;
            }
            else if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT &&
                     (Trace.Events[Index].Which == WFPWALK_HIGH || Trace.Events[Index].Which == WFPWALK_MID ||
                      Trace.Events[Index].Which == WFPWALK_LOW))
            {
                Auth++;
            }
        }
        ok(Bind != MAXULONG, "%s: no call at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_BIND_REDIRECT);
        ok(Context, "%s: no classify context at layer %lu\n", Name, (ULONG)WFPWALK_LAYER_BIND_REDIRECT);
        ok(Assign != MAXULONG && Bind < Assign, "%s: layer %lu (call %lu) not before layer %lu (call %lu)\n",
           Name, (ULONG)WFPWALK_LAYER_BIND_REDIRECT, Bind, (ULONG)WFPWALK_LAYER_RESOURCE_ASSIGNMENT, Assign);
        ok(Auth == 3, "%s: %lu calls at layer %lu, expected 3\n", Name, Auth, (ULONG)WFPWALK_LAYER_CONNECT);
        if (Case == WFPWALK_CASE_BIND_PEND)
        {
            ok(BindElapsed >= 250, "%s: bound after %lu ms, before the completion\n", Name, BindElapsed);
            ok(Completion != MAXULONG && Completion < Assign, "%s: resource assignment (call %lu) before the "
               "completion (call %lu)\n", Name, Assign, Completion);
        }
    }

    /* Below a BLOCK that cleared the action right in a higher sublayer at ALE_CONNECT_REDIRECT_V4,
       a callout gets no write right but may still pend the classify, and the connect waits for
       the completion, then succeeds (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_REDIRECT_HARD_BLOCK)
    {
        ULONG Completion = MAXULONG, FirstAuth = MAXULONG;
        BOOLEAN Added = FALSE, Rights = FALSE;

        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        ok(Elapsed >= 250, "%s: connected after %lu ms, before the completion\n", Name, Elapsed);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].Result == WFPWALK_RESULT_HARD_BLOCK)
            {
                Added = (Trace.Events[Index].Status == STATUS_SUCCESS);
            }
            else if (Trace.Events[Index].Result == WFPWALK_RESULT_RIGHTS)
            {
                Rights = TRUE;
                ok(Trace.Events[Index].Flags == 0, "%s: rights 0x%lx on entry, expected 0\n", Name,
                   Trace.Events[Index].Flags);
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION && Completion == MAXULONG)
            {
                Completion = Index;
            }
            else if (Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT && FirstAuth == MAXULONG &&
                     Trace.Events[Index].Which == WFPWALK_HIGH)
            {
                FirstAuth = Index;
            }
        }
        ok(Added, "%s: the hard block filter was not added\n", Name);
        ok(Rights, "%s: the connect redirect callout was not called\n", Name);
        ok(Completion != MAXULONG && FirstAuth != MAXULONG && Completion < FirstAuth,
           "%s: authorized (call %lu) before the completion (call %lu)\n", Name, FirstAuth, Completion);
    }

    /* A pended operation does not end the classification: the sublayers below the pending
       callout are still called, once, before the completion (as on Windows 11 26100) */
    if (Case == WFPWALK_CASE_OPERATION)
    {
        ULONG Mid = 0, Low = 0;
        BOOLEAN Completed = FALSE, HighPended = FALSE;

        ok(Result == 0, "%s: connect failed (error %d)\n", Name, Error);
        for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
        {
            if (Trace.Events[Index].Which == WFPWALK_HIGH && Trace.Events[Index].Result == WFPWALK_RESULT_PENDED)
            {
                HighPended = TRUE;
            }
            else if (Trace.Events[Index].Which == WFPWALK_COMPLETION)
            {
                Completed = TRUE;
            }
            else if (!Completed && !Trace.Events[Index].Reauthorize)
            {
                Mid += Trace.Events[Index].Which == WFPWALK_MID;
                Low += Trace.Events[Index].Which == WFPWALK_LOW;
            }
        }
        ok(HighPended && Completed, "%s: the operation was %s and %s\n", Name,
           HighPended ? "pended" : "not pended", Completed ? "completed" : "not completed");
        ok(Mid == 1 && Low == 1, "%s: below the pended operation mid was called %lu and low %lu times before "
           "the completion, expected 1 each\n", Name, Mid, Low);
    }
}

/* The context probes since the last trace: the bind and the listen of the server socket, or a datagram.
   Both layers given must be among them */
static
VOID
PrintContextTrace(
    _In_ PCSTR Name,
    _In_ ULONG First,
    _In_ ULONG Second)
{
    WFPWALK_TRACE Trace;
    DWORD Length = sizeof(Trace);
    ULONG Index;
    BOOLEAN SawFirst = FALSE, SawSecond = FALSE;

    RtlZeroMemory(&Trace, sizeof(Trace));
    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPWALK_TRACE, &Trace, 0, &Length), ERROR_SUCCESS);
    trace("WfpWalk %s: %lu calls\n", Name, Trace.Count);
    for (Index = 0; Index < Trace.Count && Index < WFPWALK_MAX_EVENTS; Index++)
    {
        trace("WfpWalk %s: #%lu layer %lu context %s%s status 0x%08lx\n", Name, Index, Trace.Events[Index].LayerId,
              Trace.Events[Index].Flags ? "set" : "NULL",
              Trace.Events[Index].Result == WFPWALK_RESULT_ACQUIRE ? ", acquire" : "",
              (ULONG)Trace.Events[Index].Status);
        /* None at the ALE auth and assignment layers, for TCP or UDP (as on Windows 11 26100) */
        if (Trace.Events[Index].LayerId == WFPWALK_LAYER_RESOURCE_ASSIGNMENT ||
            Trace.Events[Index].LayerId == WFPWALK_LAYER_LISTEN ||
            Trace.Events[Index].LayerId == WFPWALK_LAYER_TCP_RECV_ACCEPT ||
            Trace.Events[Index].LayerId == WFPWALK_LAYER_CONNECT)
        {
            ok(Trace.Events[Index].Flags == 0, "%s: a classify context at layer %lu\n", Name,
               Trace.Events[Index].LayerId);
        }
        SawFirst |= (Trace.Events[Index].LayerId == First);
        SawSecond |= (Trace.Events[Index].LayerId == Second);
    }
    ok(SawFirst, "%s: no call at layer %lu\n", Name, First);
    ok(SawSecond, "%s: no call at layer %lu\n", Name, Second);
}

static
VOID
SendDatagram(VOID)
{
    struct sockaddr_in Target;
    SOCKET Receiver, Sender;
    DWORD Length = 0;
    ULONG Case = 0;
    char Byte = 1;

    ok_eq_int(KmtSendBufferToDriver(IOCTL_WFPWALK_CASE, &Case, sizeof(Case), &Length), ERROR_SUCCESS);
    RtlZeroMemory(&Target, sizeof(Target));
    Target.sin_family = AF_INET;
    Target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Target.sin_port = htons(WFPWALK_UDP_PORT);
    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(bind(Receiver, (struct sockaddr *)&Target, sizeof(Target)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(sendto(Sender, &Byte, 1, 0, (struct sockaddr *)&Target, sizeof(Target)) == 1,
       "sendto failed: %d\n", WSAGetLastError());
    Sleep(500);
    PrintContextTrace("udp", WFPWALK_LAYER_CONNECT, WFPWALK_LAYER_TCP_RECV_ACCEPT);
    closesocket(Sender);
    closesocket(Receiver);
}

START_TEST(WfpWalk)
{
    struct sockaddr_in Server, Remote;
    CHAR RemoteName[32];
    WSADATA WsaData;
    SOCKET Listener;
    DWORD Error;

    Error = WSAStartup(MAKEWORD(2, 2), &WsaData);
    ok_eq_int(Error, 0);
    if (Error)
    {
        return;
    }
    Error = KmtLoadAndOpenDriver(L"WfpWalk", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
    {
        WSACleanup();
        return;
    }
    ok_eq_int(KmtSendToDriver(IOCTL_WFPWALK_SETUP), ERROR_SUCCESS);

    RtlZeroMemory(&Server, sizeof(Server));
    Server.sin_family = AF_INET;
    Server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Server.sin_port = htons(WFPWALK_SERVER_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Server, sizeof(Server)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());
    PrintContextTrace("server", WFPWALK_LAYER_RESOURCE_ASSIGNMENT, WFPWALK_LAYER_LISTEN);

    /* Questions 1 and 2: does the walk go on past a pended operation, and what do the callouts
       below see on the reauthorization after FwpsCompleteOperation0 */
    RunCase(Listener, &Server, WFPWALK_CASE_OPERATION, "operation");
    /* Question 3: after a pended classify completed with PERMIT, which callouts are called
       again, and with which flags */
    RunCase(Listener, &Server, WFPWALK_CASE_CLASSIFY, "classify");
    /* Question 4: below a pended operation, can a callout pend it again, and does a BLOCK it
       returns on the first classification only still decide the connection */
    RunCase(Listener, &Server, WFPWALK_CASE_LOWER, "lower");
    /* Question 6: with two pends of one operation, does the connect wait for both completions,
       and how many reauthorizations follow (a completion line with flags 0x1 is the second one) */
    RunCase(Listener, &Server, WFPWALK_CASE_TWO_PENDS, "two pends");
    /* Question 5: the contexts a datagram is classified with, sent and received */
    SendDatagram();

    /* The same, to another host given by WFPWALK_REMOTE (an IPv4 address listening on
       WFPWALK_SERVER_PORT): a connection that is not loopback */
    if (GetEnvironmentVariableA("WFPWALK_REMOTE", RemoteName, sizeof(RemoteName)) != 0)
    {
        Remote = Server;
        Remote.sin_addr.s_addr = inet_addr(RemoteName);
        trace("WfpWalk remote: %s\n", RemoteName);
        RunCase(Listener, &Remote, WFPWALK_CASE_OPERATION, "remote operation");
        RunCase(Listener, &Remote, WFPWALK_CASE_CLASSIFY, "remote classify");
    }

    /* Question 9: the redirect layers. Does a BLOCK at connect redirect fail the connect, and is
       ALE_AUTH_CONNECT still called? Does the connect wait for a classify pended there, and what
       follows its PERMIT or BLOCK completion? Does a BLOCK at bind redirect fail the bind or the
       connect? */
    RunCase(Listener, &Server, WFPWALK_CASE_REDIRECT_BLOCK, "redirect block");
    RunCase(Listener, &Server, WFPWALK_CASE_REDIRECT_PEND, "redirect pend");
    RunCase(Listener, &Server, WFPWALK_CASE_REDIRECT_PEND_BLOCK, "redirect pend block");
    RunCase(Listener, &Server, WFPWALK_CASE_BIND_BLOCK, "bind block");
    RunCase(Listener, &Server, WFPWALK_CASE_BIND_PEND, "bind pend");

    /* Question 10: a redirect. Can the callout at connect redirect change the remote port, where
       does the connection go, does ALE_AUTH_CONNECT see the new port, and what redirect state do
       the later classifications report for this driver's redirect handle? Under a hard BLOCK in
       a higher sublayer at connect redirect, which rights does the callout get, can it pend,
       and is the connect held? */
    {
        struct sockaddr_in Second = Server;

        Second.sin_port = htons(WFPWALK_REDIRECT_PORT);
        RedirectListener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(bind(RedirectListener, (struct sockaddr *)&Second, sizeof(Second)) == 0, "bind failed: %d\n",
           WSAGetLastError());
        ok(listen(RedirectListener, 4) == 0, "listen failed: %d\n", WSAGetLastError());
        RunCase(Listener, &Server, WFPWALK_CASE_REDIRECT_WRITE, "redirect write");
        /* Question 11: which part of the written request makes the connect fail: the same
           request unchanged, the port alone, then with the target process, then with a context */
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_SAME, "write same");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_NO_HANDLE, "write no handle");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_PID, "write pid");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_CONTEXT, "write context");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_NO_RIGHT, "write no right");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_PID_CONTEXT, "write pid context");
        RunCase(Listener, &Server, WFPWALK_CASE_WRITE_PENDED, "write pended");
        /* Question 12: with another process as the target: is the connect redirected to it, and
           does Windows check that the target owns the new port? */
        RunOtherCase(Listener, &Server, WFPWALK_CASE_WRITE_OTHER, "write other");
        RunOtherCase(Listener, &Server, WFPWALK_CASE_WRITE_OTHER_PARENT, "write other parent port");
        closesocket(RedirectListener);
        RedirectListener = INVALID_SOCKET;
    }
    RunCase(Listener, &Server, WFPWALK_CASE_REDIRECT_HARD_BLOCK, "redirect hard block");

    /* Last, mid's callout is gone afterwards: the callout that pended the operation again is
       unregistered without completing (completion lines: flags 0x2 = unregistered, with its
       status; 0x3 = the worker completes mid's pend 5 s later) */
    RunCase(Listener, &Server, WFPWALK_CASE_UNREGISTER_MID, "unregister mid");
    /* Last, high's callout is gone afterwards: the callout that pended the operation is
       unregistered without completing */
    RunCase(Listener, &Server, WFPWALK_CASE_UNREGISTER_HIGH, "unregister high");

    closesocket(Listener);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPWALK_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
