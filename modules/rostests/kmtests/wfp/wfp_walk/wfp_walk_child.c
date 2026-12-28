/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform walk test: the second process of the redirect cases
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <winsock2.h>

#include "wfp_walk.h"

/* Listens on WFPWALK_OTHER_PORT, sets WFPWALK_CHILD_READY, and accepts one connection for 5 s,
   on which it sends 'c'. Exit code 0 if it accepted one, 2 if none came, 1 on a setup failure. */
int
wmain(int argc, WCHAR **argv)
{
    struct sockaddr_in Address;
    struct timeval Timeout = { 5, 0 };
    WSADATA WsaData;
    SOCKET Listener, Accepted;
    HANDLE Ready;
    fd_set Set;
    int Result = 2;

    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);
    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        return 1;
    }
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Address.sin_port = htons(WFPWALK_OTHER_PORT);
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (Listener == INVALID_SOCKET || bind(Listener, (struct sockaddr *)&Address, sizeof(Address)) != 0 ||
        listen(Listener, 4) != 0)
    {
        WSACleanup();
        return 1;
    }
    Ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, WFPWALK_CHILD_READY);
    if (Ready != NULL)
    {
        SetEvent(Ready);
        CloseHandle(Ready);
    }
    FD_ZERO(&Set);
    FD_SET(Listener, &Set);
    if (select(0, &Set, NULL, NULL, &Timeout) == 1)
    {
        Accepted = accept(Listener, NULL, NULL);
        if (Accepted != INVALID_SOCKET)
        {
            send(Accepted, "c", 1, 0);
            Sleep(1500);
            closesocket(Accepted);
            Result = 0;
        }
    }
    closesocket(Listener);
    WSACleanup();
    return Result;
}
