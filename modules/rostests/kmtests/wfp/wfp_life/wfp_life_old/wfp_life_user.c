/*
 * PROJECT:     LiberNT user-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What a connectionless endpoint's classification state costs over time
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include "wfp_life.h"

static
VOID
SendTo(
    _In_ SOCKET Sender,
    _In_ ULONG Address,
    _In_ ULONG Count,
    _In_ ULONG GapMs)
{
    struct sockaddr_in Remote;
    ULONG Index;

    ZeroMemory(&Remote, sizeof(Remote));
    Remote.sin_family = AF_INET;
    Remote.sin_port = htons(WFPLIFE_PORT);
    Remote.sin_addr.s_addr = htonl(Address);

    for (Index = 0; Index < Count; Index++)
    {
        (VOID)sendto(Sender, "life", 4, 0, (struct sockaddr *)&Remote, sizeof(Remote));
        if (GapMs != 0)
        {
            Sleep(GapMs);
        }
    }
}

START_TEST(WfpLife)
{
    WSADATA WsaData;
    SOCKET Receiver;
    SOCKET Sender;
    struct sockaddr_in Local;
    BOOL Broadcast = TRUE;

    ok_eq_int(WSAStartup(MAKEWORD(2, 2), &WsaData), 0);

    KmtLoadDriver(L"wfplife", FALSE);
    KmtOpenDriver();
    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_SETUP), ERROR_SUCCESS);

    Receiver = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    Sender = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ok(Receiver != INVALID_SOCKET && Sender != INVALID_SOCKET, "sockets %Iu %Iu\n",
       Receiver, Sender);

    ZeroMemory(&Local, sizeof(Local));
    Local.sin_family = AF_INET;
    Local.sin_port = htons(WFPLIFE_PORT);
    Local.sin_addr.s_addr = htonl(0x7f000001);
    ok_eq_int(bind(Receiver, (struct sockaddr *)&Local, sizeof(Local)), 0);

    /* A burst: one endpoint, one peer, datagrams close together. What the stack classifies here
       says whether an authorisation is taken once and kept, or taken for every datagram. */
    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_ARM), ERROR_SUCCESS);
    SendTo(Sender, 0x7f000001, WFPLIFE_BURST, 200);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_BURST), ERROR_SUCCESS);

    /* The same endpoint and the same peer after a silence longer than any short lifetime: a state
       entry that has expired shows up as a fresh authorisation here, and one that has not does
       not. */
    Sleep(WFPLIFE_IDLE_MS);
    SendTo(Sender, 0x7f000001, 1, 0);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_IDLE), ERROR_SUCCESS);

    /* Two multicast groups and the broadcast address from the same endpoint, which is where the
       multicast and broadcast lifetime, and the multicast state option, apply. */
    (VOID)setsockopt(Sender, SOL_SOCKET, SO_BROADCAST, (const char *)&Broadcast,
                     sizeof(Broadcast));
    SendTo(Sender, 0xefff0001, 2, 100);
    SendTo(Sender, 0xefff0002, 2, 100);
    SendTo(Sender, 0xffffffff, 2, 100);
    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_GROUPS), ERROR_SUCCESS);

    ok_eq_int(KmtSendToDriver(IOCTL_WFPLIFE_TEARDOWN), ERROR_SUCCESS);
    closesocket(Sender);
    closesocket(Receiver);
    KmtCloseDriver();
    KmtUnloadDriver();
    WSACleanup();
}
