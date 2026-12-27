/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform endpoint identity test, second process
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <winsock2.h>

#include "wfp_ident.h"

/* Shares the TCP port the test process opened and connects from it; with "connect", connects to
   the user filter port instead. Reports by exit code. */
int
wmain(int argc, WCHAR **argv)
{
    struct sockaddr_in Address;
    WSADATA WsaData;
    SOCKET Socket;
    BOOL Reuse = TRUE;
    int Result = 0;

    if (WSAStartup(MAKEWORD(2, 2), &WsaData) != 0)
    {
        return 1;
    }
    ZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (argc > 1 && wcscmp(argv[1], L"connect") == 0)
    {
        Address.sin_port = htons(WFPIDENT_USER_TCP_PORT);
        Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        Result = connect(Socket, (struct sockaddr *)&Address, sizeof(Address)) == 0 ? 0 : 3;
        closesocket(Socket);
        WSACleanup();
        return Result;
    }
    Address.sin_port = htons(WFPIDENT_SHARED_PORT);
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    setsockopt(Socket, SOL_SOCKET, SO_REUSEADDR, (char *)&Reuse, sizeof(Reuse));
    if (bind(Socket, (struct sockaddr *)&Address, sizeof(Address)) != 0)
    {
        Result = 2;
    }
    else
    {
        Address.sin_port = htons(WFPIDENT_SHARED_SERVER_PORT);
        if (connect(Socket, (struct sockaddr *)&Address, sizeof(Address)) != 0)
        {
            Result = 3;
        }
    }
    closesocket(Socket);
    WSACleanup();
    return Result;
}
