/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform endpoint identity test, user-mode part
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>

#include "wfp_ident.h"

static const PCSTR CaseNames[WFPIDENT_CASES] = { "tcp connect", "tcp accept", "udp connect", "udp accept", "shared connect",
                                                 "tcp established" };

#define WFPIDENT_CHILD_IMAGE L"wfpident_child.exe"

/* Every ALE classification names this process, by id and by its lowercased image path */
static
VOID
CheckRecord(
    _In_ ULONG Case,
    _In_ const WFPIDENT_RECORD *Entry,
    _In_ DWORD ExpectedPid,
    _In_ PCWSTR ExpectedTail)
{
    SIZE_T Have, Want = wcslen(ExpectedTail);

    trace("%s: hits %ld irql %lu pid %lu/%I64u path %lu '%ls' appid %lu/%lu\n", CaseNames[Case],
          Entry->Hits, Entry->Irql, Entry->HavePid, Entry->Pid, Entry->HavePath, Entry->PathTail,
          Entry->HaveAppId, Entry->AppIdMatchesPath);
    ok(Entry->Hits >= 1, "%s: not classified\n", CaseNames[Case]);
    ok(Entry->HavePid, "%s: no process id\n", CaseNames[Case]);
    ok(Entry->Pid == ExpectedPid, "%s: process id %I64u, expected %lu\n",
       CaseNames[Case], Entry->Pid, ExpectedPid);
    ok(Entry->HavePath, "%s: no process path\n", CaseNames[Case]);
    Have = wcslen(Entry->PathTail);
    ok(Have >= Want && wcscmp(Entry->PathTail + Have - Want, ExpectedTail) == 0,
       "%s: path ends '%ls', expected '%ls'\n", CaseNames[Case], Entry->PathTail, ExpectedTail);
    ok(Entry->HaveAppId, "%s: no ALE_APP_ID\n", CaseNames[Case]);
    ok(Entry->AppIdMatchesPath, "%s: ALE_APP_ID differs from the process path\n", CaseNames[Case]);
}

static
LONG
SetUserFilter(
    _In_ ULONG Case)
{
    ULONG Buffer = Case;
    DWORD Length = sizeof(Buffer);
    DWORD Error;

    Error = KmtSendBufferToDriver(IOCTL_WFPIDENT_USER, &Buffer, sizeof(Buffer), &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    return Error == ERROR_SUCCESS ? (LONG)Buffer : (LONG)0xC0000001;
}

static
BOOLEAN
TcpConnects(VOID)
{
    struct sockaddr_in Address;
    SOCKET Listener, Client, Accepted;
    BOOLEAN Connected;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPIDENT_USER_TCP_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Connected = connect(Client, (struct sockaddr *)&Address, sizeof(Address)) == 0;
    if (Connected)
    {
        Accepted = accept(Listener, NULL, NULL);
        ok(Accepted != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
        closesocket(Accepted);
    }
    closesocket(Client);
    closesocket(Listener);
    return Connected;
}

static
BOOLEAN
UdpDelivered(VOID)
{
    struct sockaddr_in Address;
    SOCKET Receiver, Sender;
    DWORD Timeout = 1000;
    char Byte = 'u';
    BOOLEAN Delivered;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPIDENT_USER_UDP_PORT);
    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(bind(Receiver, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    setsockopt(Receiver, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(sendto(Sender, &Byte, 1, 0, (struct sockaddr *)&Address, sizeof(Address)) == 1,
       "sendto failed: %d\n", WSAGetLastError());
    Byte = 0;
    Delivered = recv(Receiver, &Byte, 1, 0) == 1 && Byte == 0x75;
    closesocket(Sender);
    closesocket(Receiver);
    return Delivered;
}

/* A second process sharing a TCP port is classified as itself, not as the port's first owner */
static
DWORD
TestSharedPort(
    _In_ PCWSTR Directory)
{
    struct sockaddr_in Address;
    SOCKET Listener, Owner, Accepted;
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    WCHAR Child[MAX_PATH + 32];
    BOOL Reuse = TRUE;
    DWORD ExitCode = (DWORD)-1, ChildPid = 0;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPIDENT_SHARED_SERVER_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());

    /* Process A owns the shared local port */
    Address.sin_port = htons(WFPIDENT_SHARED_PORT);
    Owner = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    setsockopt(Owner, SOL_SOCKET, SO_REUSEADDR, (char *)&Reuse, sizeof(Reuse));
    ok(bind(Owner, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());

    /* Process B, next to kmtest.exe */
    _snwprintf(Child, sizeof(Child) / sizeof(WCHAR) - 1, L"%ls%ls", Directory, WFPIDENT_CHILD_IMAGE);
    Child[sizeof(Child) / sizeof(WCHAR) - 1] = UNICODE_NULL;
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (CreateProcessW(Child, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ChildPid = Process.dwProcessId;
        ok_eq_ulong(WaitForSingleObject(Process.hProcess, 15000), WAIT_OBJECT_0);
        GetExitCodeProcess(Process.hProcess, &ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    else
    {
        ok(FALSE, "CreateProcessW(%ls) failed: %lu\n", Child, GetLastError());
    }
    ok_eq_ulong(ExitCode, 0UL);

    if (ExitCode == 0)
    {
        Accepted = accept(Listener, NULL, NULL);
        ok(Accepted != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
        closesocket(Accepted);
    }
    closesocket(Owner);
    closesocket(Listener);
    return ChildPid;
}

/* Filters scoped to a user with an ALE_USER_ID security descriptor */
static
BOOLEAN
LowIntegrityConnects(
    _In_ PCWSTR Directory)
{
    static SID_IDENTIFIER_AUTHORITY LabelAuthority = SECURITY_MANDATORY_LABEL_AUTHORITY;
    struct sockaddr_in Address;
    TOKEN_MANDATORY_LABEL Label;
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    WCHAR Command[MAX_PATH + 48];
    HANDLE Token = NULL, Low = NULL;
    PSID LowSid = NULL;
    SOCKET Listener;
    DWORD ExitCode = (DWORD)-1;

    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPIDENT_USER_TCP_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());

    ok(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token),
       "OpenProcessToken failed: %lu\n", GetLastError());
    ok(DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Low),
       "DuplicateTokenEx failed: %lu\n", GetLastError());
    ok(AllocateAndInitializeSid(&LabelAuthority, 1, SECURITY_MANDATORY_LOW_RID, 0, 0, 0, 0, 0, 0, 0, &LowSid),
       "AllocateAndInitializeSid failed: %lu\n", GetLastError());
    Label.Label.Attributes = SE_GROUP_INTEGRITY;
    Label.Label.Sid = LowSid;
    ok(Low != NULL && SetTokenInformation(Low, TokenIntegrityLevel, &Label, sizeof(Label) + GetLengthSid(LowSid)),
       "SetTokenInformation failed: %lu\n", GetLastError());

    _snwprintf(Command, sizeof(Command) / sizeof(WCHAR) - 1, L"\"%ls%ls\" connect", Directory, WFPIDENT_CHILD_IMAGE);
    Command[sizeof(Command) / sizeof(WCHAR) - 1] = UNICODE_NULL;
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (Low != NULL && CreateProcessAsUserW(Low, NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok_eq_ulong(WaitForSingleObject(Process.hProcess, 15000), WAIT_OBJECT_0);
        GetExitCodeProcess(Process.hProcess, &ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    else
    {
        ok(FALSE, "CreateProcessAsUserW(%ls) failed: %lu\n", Command, GetLastError());
    }
    /* 0 connected, 3 refused; anything else is the child failing for another reason */
    ok(ExitCode == 0 || ExitCode == 3, "low integrity child exit code %lu\n", ExitCode);
    if (LowSid != NULL)
    {
        FreeSid(LowSid);
    }
    if (Low != NULL)
    {
        CloseHandle(Low);
    }
    if (Token != NULL)
    {
        CloseHandle(Token);
    }
    closesocket(Listener);
    return ExitCode == 0;
}

static
VOID
TestUserConditions(
    _In_ PCWSTR Directory)
{
    ULONG Index, Connected;
    LONG Status;

    ok(TcpConnects(), "connect without a user filter failed\n");
    ok(UdpDelivered(), "datagram without a user filter not delivered\n");

    Status = SetUserFilter(WFPIDENT_USER_TCP_EVERYONE);
    ok_eq_hex(Status, 0L);
    ok(!TcpConnects(), "connect not blocked for a user Everyone matches\n");

    Status = SetUserFilter(WFPIDENT_USER_TCP_STRANGER);
    ok_eq_hex(Status, 0L);
    ok(TcpConnects(), "connect blocked by a descriptor that does not name this user\n");

    Status = SetUserFilter(WFPIDENT_USER_TCP_DENY_FIRST);
    ok_eq_hex(Status, 0L);
    ok(TcpConnects(), "a deny entry before the grant did not win\n");

    Status = SetUserFilter(WFPIDENT_USER_TCP_NOT_STRANGER);
    ok_eq_hex(Status, 0L);
    ok(!TcpConnects(), "NOT_EQUAL a descriptor that does not name this user did not match\n");

    /* Inbound datagrams are classified as the user of the receiving socket */
    Status = SetUserFilter(WFPIDENT_USER_UDP_EVERYONE);
    ok_eq_hex(Status, 0L);
    ok(!UdpDelivered(), "datagram not blocked for a user Everyone matches\n");

    /* Not supplied by the stack: such a condition does not match, and is no classify failure */
    Status = SetUserFilter(WFPIDENT_USER_REMOTE_USER);
    ok_eq_hex(Status, 0L);
    ok(TcpConnects(), "a descriptor condition on a field with no value blocked\n");
    Status = SetUserFilter(WFPIDENT_USER_REMOTE_AND_BLOCK);
    ok_eq_hex(Status, 0L);
    ok(!TcpConnects(), "a BLOCK was cancelled by a descriptor condition on a field with no value\n");
    /* More user filters than one classification collects at once, none of them naming this
       user: they are decided by the access check, and the filters after them still count */
    Status = SetUserFilter(WFPIDENT_USER_WINDOW);
    ok_eq_hex(Status, 0L);
    ok(TcpConnects(), "connect blocked by user filters that do not name this user\n");
    Status = SetUserFilter(WFPIDENT_USER_WINDOW_AND_BLOCK);
    ok_eq_hex(Status, 0L);
    ok(!TcpConnects(), "a BLOCK after more user filters than one classification collects was not applied\n");
    /* The same filters granting Everyone, for a connection whose identity could not be captured
       (authorized by the driver): every one fails its access check, and the BLOCK after them
       still decides, in either mode */
    ok_eq_hex(SetUserFilter(WFPIDENT_USER_FAILED_WINDOW), 0L);
    /* The BLOCK after the window keeps moving before it and back, while connections are tried:
       a classification that collects in rounds must not miss both places */
    ok_eq_hex(SetUserFilter(WFPIDENT_USER_WINDOW_SWAP), 0L);
    for (Index = 0, Connected = 0; Index < WFPIDENT_SWAP_CONNECTS; Index++)
    {
        Connected += TcpConnects() ? 1 : 0;
    }
    ok(Connected == 0, "%lu of %u connections got past a BLOCK that was always in place\n", Connected,
       WFPIDENT_SWAP_CONNECTS);
    Status = SetUserFilter(WFPIDENT_USER_SD_ON_PORT);
    ok(Status < 0, "a descriptor condition on a port was added: 0x%lx\n", Status);

    /* A process at low integrity is the same user: a filter for that user covers it */
    Status = SetUserFilter(WFPIDENT_USER_TCP_EVERYONE);
    ok_eq_hex(Status, 0L);
    ok(!LowIntegrityConnects(Directory), "connect not blocked for a low integrity process of a user Everyone matches\n");

    Status = SetUserFilter(WFPIDENT_USER_INVALID_SD);
    ok(Status < 0, "a filter with an invalid descriptor was added: 0x%lx\n", Status);
    ok_eq_hex(SetUserFilter(WFPIDENT_USER_SD_SHAPES), 0L);
    Status = SetUserFilter(WFPIDENT_USER_RANGE_MATCH);
    ok(Status < 0, "a descriptor condition with an ordering match was added: 0x%lx\n", Status);

    ok_eq_hex(SetUserFilter(WFPIDENT_USER_NONE), 0L);
    ok(TcpConnects(), "connect after removing the user filter failed\n");
    ok(UdpDelivered(), "datagram after removing the user filter not delivered\n");
}

/* The mode switch is decided by who opened the engine handle, not by the thread that
   sends it. This test runs as a non-system user. */
static
VOID
TestHandleIdentity(VOID)
{
    WFPIDENT_HANDLE_RESULT Result;
    DWORD Length = sizeof(Result);
    DWORD Error;

    Error = KmtSendBufferToDriver(IOCTL_WFPIDENT_HANDLE, &Result, 0, &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
    {
        return;
    }
    ok_eq_hex(Result.UserOpenedSystemSends, (LONG)STATUS_ACCESS_DENIED);
    ok_eq_hex(Result.SystemOpenedUserSends, (LONG)STATUS_SUCCESS);
}

START_TEST(WfpIdent)
{
    WFPIDENT_RECORD Records[WFPIDENT_CASES];
    WCHAR Image[MAX_PATH], Tail[MAX_PATH];
    struct sockaddr_in Address;
    SOCKET Listener, Client, Accepted, Receiver, Sender;
    WSADATA WsaData;
    DWORD Error, Length;
    PWCHAR Name;
    char Byte = 'x';
    ULONG Case;
    WCHAR Directory[MAX_PATH], ChildTail[] = L"\\" WFPIDENT_CHILD_IMAGE;
    DWORD ChildPid;
    ULONG Index;

    /* The expected tail of the app id: "\<image name>", lowercased */
    Length = GetModuleFileNameW(NULL, Image, MAX_PATH);
    ok(Length != 0 && Length < MAX_PATH, "GetModuleFileNameW failed: %lu\n", GetLastError());
    Name = wcsrchr(Image, L'\\');
    lstrcpynW(Tail, Name != NULL ? Name : Image, MAX_PATH);
    _wcslwr(Tail);
    lstrcpynW(Directory, Image, Name != NULL ? (int)(Name - Image) + 2 : 1);

    Error = WSAStartup(MAKEWORD(2, 2), &WsaData);
    ok_eq_int(Error, 0);
    if (Error)
    {
        return;
    }

    Error = KmtLoadAndOpenDriver(L"WfpIdent", TRUE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
    {
        WSACleanup();
        return;
    }
    ok_eq_int(KmtSendToDriver(IOCTL_WFPIDENT_SETUP), ERROR_SUCCESS);

    /* TCP: connect, and the inbound connection is classified as the listening process */
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPIDENT_TCP_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    ok(listen(Listener, 4) == 0, "listen failed: %d\n", WSAGetLastError());
    /* Several accepts: the endpoint of each accept after the first is opened ahead of time,
       not by this process' accept call */
    for (Index = 0; Index < WFPIDENT_ACCEPTS; Index++)
    {
        Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok(connect(Client, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
        Accepted = accept(Listener, NULL, NULL);
        ok(Accepted != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
        closesocket(Accepted);
        closesocket(Client);
    }
    closesocket(Listener);

    /* UDP: the first datagram of a flow, in each direction */
    Address.sin_port = htons(WFPIDENT_UDP_PORT);
    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(bind(Receiver, (struct sockaddr *)&Address, sizeof(Address)) == 0, "bind failed: %d\n", WSAGetLastError());
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(sendto(Sender, &Byte, 1, 0, (struct sockaddr *)&Address, sizeof(Address)) == 1,
       "sendto failed: %d\n", WSAGetLastError());
    Byte = 0;
    ok(recv(Receiver, &Byte, 1, 0) == 1, "recv failed: %d\n", WSAGetLastError());
    ok_eq_int(Byte, 'x');
    closesocket(Sender);
    closesocket(Receiver);

    ChildPid = TestSharedPort(Directory);

    Length = sizeof(Records);
    ZeroMemory(Records, sizeof(Records));
    Error = KmtSendBufferToDriver(IOCTL_WFPIDENT_QUERY, Records, 0, &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    ok_eq_ulong(Length, (ULONG)sizeof(Records));
    if (Error == ERROR_SUCCESS)
    {
        for (Case = 0; Case < WFPIDENT_SHARED_CONNECT; Case++)
        {
            CheckRecord(Case, &Records[Case], GetCurrentProcessId(), Tail);
        }
        ok(ChildPid != 0 && ChildPid != GetCurrentProcessId(), "child process id %lu\n", ChildPid);
        CheckRecord(WFPIDENT_SHARED_CONNECT, &Records[WFPIDENT_SHARED_CONNECT], ChildPid, ChildTail);
        /* Every accepted connection is the listener's, the last one included */
        CheckRecord(WFPIDENT_TCP_ESTABLISHED, &Records[WFPIDENT_TCP_ESTABLISHED], GetCurrentProcessId(), Tail);
        ok(Records[WFPIDENT_TCP_ESTABLISHED].Hits >= WFPIDENT_ACCEPTS, "%ld established, expected %d\n",
           Records[WFPIDENT_TCP_ESTABLISHED].Hits, WFPIDENT_ACCEPTS);
        ok_eq_long(Records[WFPIDENT_TCP_ESTABLISHED].OtherPid, 0L);
    }

    TestUserConditions(Directory);
    TestHandleIdentity();

    ok_eq_int(KmtSendToDriver(IOCTL_WFPIDENT_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
