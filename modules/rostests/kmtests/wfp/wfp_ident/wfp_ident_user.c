/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform endpoint identity test, user-mode part
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>

#include "wfp_ident.h"

static const PCSTR CaseNames[WFPIDENT_CASES] = { "tcp connect", "tcp accept", "udp connect", "udp accept" };

/* Every ALE classification names this process, by id and by its lowercased image path */
static
VOID
CheckRecord(
    _In_ ULONG Case,
    _In_ const WFPIDENT_RECORD *Entry,
    _In_ PCWSTR ExpectedTail)
{
    SIZE_T Have, Want = wcslen(ExpectedTail);

    trace("%s: hits %ld irql %lu pid %lu/%I64u path %lu '%ls' appid %lu/%lu\n", CaseNames[Case],
          Entry->Hits, Entry->Irql, Entry->HavePid, Entry->Pid, Entry->HavePath, Entry->PathTail,
          Entry->HaveAppId, Entry->AppIdMatchesPath);
    ok(Entry->Hits >= 1, "%s: not classified\n", CaseNames[Case]);
    ok(Entry->HavePid, "%s: no process id\n", CaseNames[Case]);
    ok(Entry->Pid == GetCurrentProcessId(), "%s: process id %I64u, expected %lu\n",
       CaseNames[Case], Entry->Pid, GetCurrentProcessId());
    ok(Entry->HavePath, "%s: no process path\n", CaseNames[Case]);
    Have = wcslen(Entry->PathTail);
    ok(Have >= Want && wcscmp(Entry->PathTail + Have - Want, ExpectedTail) == 0,
       "%s: path ends '%ls', expected '%ls'\n", CaseNames[Case], Entry->PathTail, ExpectedTail);
    ok(Entry->HaveAppId, "%s: no ALE_APP_ID\n", CaseNames[Case]);
    ok(Entry->AppIdMatchesPath, "%s: ALE_APP_ID differs from the process path\n", CaseNames[Case]);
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

    /* The expected tail of the app id: "\<image name>", lowercased */
    Length = GetModuleFileNameW(NULL, Image, MAX_PATH);
    ok(Length != 0 && Length < MAX_PATH, "GetModuleFileNameW failed: %lu\n", GetLastError());
    Name = wcsrchr(Image, L'\\');
    lstrcpynW(Tail, Name != NULL ? Name : Image, MAX_PATH);
    _wcslwr(Tail);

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
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(connect(Client, (struct sockaddr *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    Accepted = accept(Listener, NULL, NULL);
    ok(Accepted != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    closesocket(Accepted);
    closesocket(Client);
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

    Length = sizeof(Records);
    ZeroMemory(Records, sizeof(Records));
    Error = KmtSendBufferToDriver(IOCTL_WFPIDENT_QUERY, Records, 0, &Length);
    ok_eq_int(Error, ERROR_SUCCESS);
    ok_eq_ulong(Length, (ULONG)sizeof(Records));
    if (Error == ERROR_SUCCESS)
    {
        for (Case = 0; Case < WFPIDENT_CASES; Case++)
        {
            CheckRecord(Case, &Records[Case], Tail);
        }
    }

    ok_eq_int(KmtSendToDriver(IOCTL_WFPIDENT_TEARDOWN), ERROR_SUCCESS);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
