/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for SetTcpEntry
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <iphlpapi.h>

START_TEST(SetTcpEntry)
{
    SOCKET Listener, Client, Server;
    SOCKADDR_IN Address, Local, Remote;
    MIB_TCPROW Row;
    int Length, Result;
    DWORD Error, Timeout = 5000;
    WSADATA Data;
    char Byte = 'x';

    Error = SetTcpEntry(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "SetTcpEntry(NULL): %lu\n", Error);

    ok(WSAStartup(MAKEWORD(2, 2), &Data) == 0, "WSAStartup failed\n");
    Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    ok(Listener != INVALID_SOCKET && Client != INVALID_SOCKET, "socket failed: %d\n", WSAGetLastError());
    memset(&Address, 0, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    Length = sizeof(Address);
    ok(bind(Listener, (SOCKADDR *)&Address, sizeof(Address)) == 0 && listen(Listener, 1) == 0 &&
       getsockname(Listener, (SOCKADDR *)&Address, &Length) == 0, "listen failed: %d\n", WSAGetLastError());
    ok(connect(Client, (SOCKADDR *)&Address, sizeof(Address)) == 0, "connect failed: %d\n", WSAGetLastError());
    Server = accept(Listener, NULL, NULL);
    ok(Server != INVALID_SOCKET, "accept failed: %d\n", WSAGetLastError());
    if (Server == INVALID_SOCKET)
        goto Cleanup;
    setsockopt(Server, SOL_SOCKET, SO_RCVTIMEO, (char *)&Timeout, sizeof(Timeout));

    /* The client side of the connection */
    Length = sizeof(Local);
    getsockname(Client, (SOCKADDR *)&Local, &Length);
    Length = sizeof(Remote);
    getpeername(Client, (SOCKADDR *)&Remote, &Length);
    memset(&Row, 0, sizeof(Row));
    Row.dwLocalAddr = Local.sin_addr.s_addr;
    Row.dwLocalPort = Local.sin_port;
    Row.dwRemoteAddr = Remote.sin_addr.s_addr;
    Row.dwRemotePort = Remote.sin_port;

    /* Windows 11 26100: only MIB_TCP_STATE_DELETE_TCB is a write */
    Row.dwState = MIB_TCP_STATE_LISTEN;
    Error = SetTcpEntry(&Row);
    ok(Error == ERROR_INVALID_PARAMETER, "SetTcpEntry(LISTEN): %lu\n", Error);
    Row.dwState = MIB_TCP_STATE_ESTAB;
    Error = SetTcpEntry(&Row);
    ok(Error == ERROR_INVALID_PARAMETER, "SetTcpEntry(ESTAB): %lu\n", Error);

    /* DELETE_TCB resets the connection: its peer sees WSAECONNRESET */
    Row.dwState = MIB_TCP_STATE_DELETE_TCB;
    Error = SetTcpEntry(&Row);
    ok(Error == NO_ERROR, "SetTcpEntry(DELETE_TCB): %lu\n", Error);
    Result = recv(Server, &Byte, 1, 0);
    ok(Result == SOCKET_ERROR && WSAGetLastError() == WSAECONNRESET, "peer recv after the reset: %d, error %d\n",
       Result, WSAGetLastError());
    Result = send(Client, &Byte, 1, 0);
    ok(Result == SOCKET_ERROR, "send after the reset succeeded\n");
    trace("send after the reset: error %d\n", WSAGetLastError());

    closesocket(Server);
Cleanup:
    closesocket(Client);
    closesocket(Listener);
    WSACleanup();
}
