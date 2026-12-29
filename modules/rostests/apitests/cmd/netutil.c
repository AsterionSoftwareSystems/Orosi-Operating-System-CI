/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for netstat.exe, arp.exe and route.exe: argument checks, a static ARP entry and a persistent route
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winsock2.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <stdio.h>
#include <string.h>

#define PERSISTENT_KEY "SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\PersistentRoutes"

typedef struct _TOOL_RUN
{
    char Text[65536];
    DWORD ExitCode;
} TOOL_RUN;

static TOOL_RUN s_Run;

static BOOL RunTool(const char *Tool, const char *Args)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hRead, hWrite;
    char CommandLine[1024];
    DWORD Size = 0, Read, Waited;

    memset(&s_Run, 0, sizeof(s_Run));
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    _snprintf(CommandLine, sizeof(CommandLine) - 1, "%s.exe %s", Tool, Args);
    CommandLine[sizeof(CommandLine) - 1] = 0;
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, DETACHED_PROCESS, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return FALSE;
    }
    CloseHandle(hWrite);
    for (Waited = 0;;)
    {
        char Discard[4096];
        DWORD Room = (DWORD)(sizeof(s_Run.Text) - 1 - Size), Available = 0;
        BOOL Exited;

        if (PeekNamedPipe(hRead, NULL, 0, NULL, &Available, NULL) && Available)
        {
            if (Room != 0)
            {
                if (!ReadFile(hRead, s_Run.Text + Size, min(Room, Available), &Read, NULL))
                    break;
                Size += Read;
            }
            else if (!ReadFile(hRead, Discard, min((DWORD)sizeof(Discard), Available), &Read, NULL))
                break;
            continue;
        }
        Exited = WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0;
        if (Exited && (!PeekNamedPipe(hRead, NULL, 0, NULL, &Available, NULL) || !Available))
            break;
        if (!Exited && (Waited += 50) >= 30000)
        {
            ok(0, "%s did not exit within 30 s; output so far: %.300s\n", CommandLine, s_Run.Text);
            TerminateProcess(pi.hProcess, 0xDEAD);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    CloseHandle(hRead);
    GetExitCodeProcess(pi.hProcess, &s_Run.ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    s_Run.Text[Size] = 0;

    ok(s_Run.ExitCode < 0xC0000000, "%s crashed with 0x%08lx\n", CommandLine, s_Run.ExitCode);
    return TRUE;
}

static BOOL Has(const char *Needle)
{
    return strstr(s_Run.Text, Needle) != NULL;
}

static void Expect(const char *Tool, const char *Args, DWORD ExitCode)
{
    if (!RunTool(Tool, Args))
        return;
    ok(s_Run.ExitCode == ExitCode, "%s %s: exit %lu, expected %lu; output %.400s\n",
       Tool, Args, s_Run.ExitCode, ExitCode, s_Run.Text);
}

static void FormatIp(DWORD Address, char *Text, size_t Size)
{
    const BYTE *b = (const BYTE *)&Address;
    _snprintf(Text, Size - 1, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    Text[Size - 1] = 0;
}

/* The default gateway and the address and mask of the interface that reaches it */
static BOOL GetDefaultRoute(DWORD *Gateway, DWORD *IfAddr, DWORD *IfMask)
{
    BYTE ForwardBuffer[16384], AddrBuffer[8192];
    PMIB_IPFORWARDTABLE Forward = (PMIB_IPFORWARDTABLE)ForwardBuffer;
    PMIB_IPADDRTABLE Addrs = (PMIB_IPADDRTABLE)AddrBuffer;
    ULONG Size;
    DWORD i, IfIndex = 0;
    BOOL Found = FALSE;

    Size = sizeof(ForwardBuffer);
    if (GetIpForwardTable(Forward, &Size, TRUE) != NO_ERROR)
        return FALSE;
    for (i = 0; i < Forward->dwNumEntries; i++)
    {
        if (Forward->table[i].dwForwardDest == 0 && Forward->table[i].dwForwardMask == 0 &&
            Forward->table[i].dwForwardNextHop != 0)
        {
            *Gateway = Forward->table[i].dwForwardNextHop;
            IfIndex = Forward->table[i].dwForwardIfIndex;
            Found = TRUE;
            break;
        }
    }
    if (!Found)
        return FALSE;

    Size = sizeof(AddrBuffer);
    if (GetIpAddrTable(Addrs, &Size, FALSE) != NO_ERROR)
        return FALSE;
    for (i = 0; i < Addrs->dwNumEntries; i++)
    {
        if (Addrs->table[i].dwIndex == IfIndex && Addrs->table[i].dwAddr != 0)
        {
            *IfAddr = Addrs->table[i].dwAddr;
            *IfMask = Addrs->table[i].dwMask;
            return TRUE;
        }
    }
    return FALSE;
}

/* The line of s_Run.Text that holds Needle, copied into Line, or FALSE */
static BOOL FindLine(const char *Needle, char *Line, size_t Size)
{
    const char *Start = strstr(s_Run.Text, Needle), *End;

    if (!Start)
        return FALSE;
    while (Start > s_Run.Text && Start[-1] != '\n')
        Start--;
    End = strchr(Start, '\n');
    if (!End)
        End = Start + strlen(Start);
    _snprintf(Line, Size - 1, "%.*s", (int)(End - Start), Start);
    Line[Size - 1] = 0;
    return TRUE;
}

/* netstat -q lists a TCP socket that is bound but neither listens nor connects; -a does not */
static void TestNetstatBound(void)
{
    WSADATA Data;
    SOCKET Socket;
    struct sockaddr_in Address = { 0 };
    int Length = sizeof(Address);
    char Endpoint[64], Pid[32], Line[512];

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
    {
        skip("WSAStartup failed\n");
        return;
    }
    Socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (Socket == INVALID_SOCKET ||
        bind(Socket, (struct sockaddr *)&Address, sizeof(Address)) != 0 ||
        getsockname(Socket, (struct sockaddr *)&Address, &Length) != 0)
    {
        skip("Cannot bind a TCP socket: %d\n", WSAGetLastError());
        if (Socket != INVALID_SOCKET)
            closesocket(Socket);
        WSACleanup();
        return;
    }
    sprintf(Endpoint, "127.0.0.1:%u ", ntohs(Address.sin_port));
    sprintf(Pid, " %lu", GetCurrentProcessId());

    Expect("netstat", "-anq", 0);
    ok(FindLine(Endpoint, Line, sizeof(Line)) && strstr(Line, "BOUND"),
       "netstat -anq does not list %sas BOUND: %.600s\n", Endpoint, s_Run.Text);
    Expect("netstat", "-anqo", 0);
    ok(FindLine(Endpoint, Line, sizeof(Line)) && strstr(Line, Pid),
       "netstat -anqo: no process id%s on the line of %s: %.600s\n", Pid, Endpoint, s_Run.Text);
    Expect("netstat", "-anq -p tcp", 0);
    ok(FindLine(Endpoint, Line, sizeof(Line)) && strstr(Line, "BOUND"),
       "netstat -anq -p tcp does not list %s: %.600s\n", Endpoint, s_Run.Text);
    Expect("netstat", "-an", 0);
    ok(!Has(Endpoint), "netstat -an lists the bound-only %s: %.600s\n", Endpoint, s_Run.Text);

    closesocket(Socket);
    Expect("netstat", "-anq", 0);
    ok(!Has(Endpoint), "netstat -anq still lists %safter closesocket: %.600s\n", Endpoint, s_Run.Text);
    WSACleanup();
}

static void TestNetstat(void)
{
    Expect("netstat", "-an", 0);
    ok(Has("Proto"), "netstat -an printed no table header: %.400s\n", s_Run.Text);
    Expect("netstat", "-ano", 0);
    Expect("netstat", "-s -p tcp", 0);
    Expect("netstat", "-e", 0);
    Expect("netstat", "-p", 0);
    ok(Has("Proto"), "netstat -p printed no table header: %.400s\n", s_Run.Text);
    Expect("netstat", "-p bogus", 1);
    Expect("netstat", "-s -p", 0);
    ok(Has("TCP Statistics") && Has("UDP Statistics") && Has("Proto"),
       "netstat -s -p: expected all statistics and the table header: %.400s\n", s_Run.Text);
    TestNetstatBound();
}

static void TestArp(DWORD IfAddr, DWORD IfMask)
{
    char Probe[16], Iface[16], Args[128];
    DWORD Address = (IfAddr & IfMask) | (htonl(200) & ~IfMask);

    FormatIp(Address, Probe, sizeof(Probe));
    FormatIp(IfAddr, Iface, sizeof(Iface));

    Expect("arp", "-a", 0);
    Expect("arp", "-s 300.1.1.1 00-11-22-33-44-55", 1);
    _snprintf(Args, sizeof(Args) - 1, "-s %s 00-11-22-33-44-5", Probe);
    Expect("arp", Args, 0);
    _snprintf(Args, sizeof(Args) - 1, "-s %s 00:11:22:33:44:55", Probe);
    Expect("arp", Args, 1);
    _snprintf(Args, sizeof(Args) - 1, "-s %s 0011-22-33-44-55-", Probe);
    Expect("arp", Args, 1);
    Expect("arp", "-d 10.0.0.1x", 1);
    Expect("arp", "-a -N 300.1.1.1", 1);
    Expect("arp", "-a -N", 1);

    _snprintf(Args, sizeof(Args) - 1, "-s %s 00-11-22-33-44-55 %s", Probe, Iface);
    Expect("arp", Args, 0);
    _snprintf(Args, sizeof(Args) - 1, "-a -N %s", Iface);
    Expect("arp", Args, 0);
    ok(Has(Iface), "interface %s not in the header: %.400s\n", Iface, s_Run.Text);

    _snprintf(Args, sizeof(Args) - 1, "-a %s", Probe);
    Expect("arp", Args, 0);
    ok(Has("00-11-22-33-44-55"), "arp -s stored no entry for %s: %.400s\n", Probe, s_Run.Text);
    if (!Has("00-11-22-33-44-55"))
        return;

    _snprintf(Args, sizeof(Args) - 1, "-a -N %s", Iface);
    Expect("arp", Args, 0);
    ok(Has("00-11-22-33-44-55"), "-N %s does not list the entry: %.400s\n", Iface, s_Run.Text);

    _snprintf(Args, sizeof(Args) - 1, "-d %s", Probe);
    Expect("arp", Args, 0);
    _snprintf(Args, sizeof(Args) - 1, "-a %s", Probe);
    RunTool("arp", Args);
    ok(!Has("00-11-22-33-44-55"), "entry %s still listed after -d: %.400s\n", Probe, s_Run.Text);

    _snprintf(Args, sizeof(Args) - 1, "-d %s", Probe);
    Expect("arp", Args, 0);
    ok(Has("The specified entry was not found."), "second -d: %.400s\n", s_Run.Text);

    /* -d * flushes the cache of every interface, static entries included */
    _snprintf(Args, sizeof(Args) - 1, "-s %s 00-11-22-33-44-55", Probe);
    Expect("arp", Args, 0);
    Expect("arp", "-d *", 0);
    ok(!Has("failed"), "-d *: %.400s\n", s_Run.Text);
    _snprintf(Args, sizeof(Args) - 1, "-a %s", Probe);
    RunTool("arp", Args);
    ok(!Has("00-11-22-33-44-55"), "entry %s still listed after -d *: %.400s\n", Probe, s_Run.Text);
}

static BOOL PersistentValueExists(const char *Name)
{
    HKEY hKey;
    LONG Error;

    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, PERSISTENT_KEY, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExA(hKey, Name, NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return Error == ERROR_SUCCESS;
}

static void TestRoute(DWORD Gateway)
{
    char Gw[16], Args[160], Value[96];

    FormatIp(Gateway, Gw, sizeof(Gw));

    Expect("route", "print", 0);
    ok(Has("IPv6 Route Table"), "route print stopped before the IPv6 table: %.400s\n", s_Run.Text);

    /* Windows: a bad address or a failed addition reports the error and exits with 0 */
    Expect("route", "add 10.251.0.0 mask 255.255.0.0 bogus", 0);
    ok(Has("The route addition failed:"), "bogus gateway: %.400s\n", s_Run.Text);
    Expect("route", "add 10.251.0.0 mask 255.255.0.0", 1);
    Expect("route", "add 10.251.0.0x mask 255.255.0.0 10.0.0.1", 0);
    ok(Has("The route addition failed:"), "bad destination: %.400s\n", s_Run.Text);
    _snprintf(Args, sizeof(Args) - 1, "add 10.251.0.0 mask 255.255.0.0 %s metric abc", Gw);
    Expect("route", Args, 1);
    ok(Has("route: bad metric value abc"), "bad metric: %.400s\n", s_Run.Text);
    _snprintf(Args, sizeof(Args) - 1, "add 10.251.1.0 mask 255.255.0.0 %s", Gw);
    Expect("route", Args, 0);
    ok(Has("The route addition failed:"), "destination outside the mask: %.400s\n", s_Run.Text);
    _snprintf(Args, sizeof(Args) - 1, "add 10.251.0.0 mask 255.255.0.0 %s if 1x", Gw);
    Expect("route", Args, 0);
    RunTool("route", "delete 10.251.0.0");

    _snprintf(Args, sizeof(Args) - 1, "-p add 10.251.0.0 mask 255.255.0.0 %s", Gw);
    Expect("route", Args, 0);
    ok(Has(" OK!"), "route -p add printed no OK: %.400s\n", s_Run.Text);
    _snprintf(Value, sizeof(Value) - 1, "10.251.0.0,255.255.0.0,%s,1", Gw);
    ok(PersistentValueExists(Value), "persistent value %s missing\n", Value);
    Expect("route", "print -4 10.251.*", 0);
    ok(Has("10.251.0.0"), "route -p add made no active route: %.600s\n", s_Run.Text);

    Expect("route", "delete 10.251.0.0", 0);
    ok(Has(" OK!"), "route delete printed no OK: %.400s\n", s_Run.Text);
    ok(!PersistentValueExists(Value), "persistent value %s left after delete\n", Value);
    Expect("route", "print -4 10.251.*", 0);
    ok(!Has("10.251.0.0"), "route still listed after delete: %.600s\n", s_Run.Text);

    Expect("route", "delete 10.251.0.0", 0);
    ok(Has("The route deletion failed:"), "second delete: %.400s\n", s_Run.Text);
}

/* Windows' route.exe stores the metric given on the command line as the route metric,
 * and route print shows it plus the interface metric (metric 7 on an interface of 25 shows 32) */
static void TestRouteMetric(DWORD Gateway)
{
    char Gw[16], Args[160], Line[256];
    PMIB_IPFORWARD_TABLE2 Table = NULL;
    MIB_IPINTERFACE_ROW If;
    ULONG RouteMetric = 0, IfIndex = 0, i, Shown;
    BOOL Found = FALSE;
    const char *Last;

    FormatIp(Gateway, Gw, sizeof(Gw));
    RunTool("route", "delete 10.252.0.0");
    _snprintf(Args, sizeof(Args) - 1, "add 10.252.0.0 mask 255.255.0.0 %s metric 7", Gw);
    Args[sizeof(Args) - 1] = 0;
    Expect("route", Args, 0);
    ok(Has(" OK!"), "route add metric 7 printed no OK: %.400s\n", s_Run.Text);

    ok(GetIpForwardTable2(AF_INET, &Table) == NO_ERROR, "GetIpForwardTable2 failed\n");
    for (i = 0; Table && i < Table->NumEntries; i++)
    {
        if (Table->Table[i].DestinationPrefix.PrefixLength == 16 &&
            Table->Table[i].DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr == htonl(0x0afc0000))
        {
            Found = TRUE;
            RouteMetric = Table->Table[i].Metric;
            IfIndex = Table->Table[i].InterfaceIndex;
            break;
        }
    }
    if (Table)
        FreeMibTable(Table);
    ok(Found, "route add metric 7 made no 10.252.0.0/16 route\n");
    if (!Found)
        return;
    ok(RouteMetric == 7, "route metric is %lu, expected 7\n", RouteMetric);

    InitializeIpInterfaceEntry(&If);
    If.Family = AF_INET;
    If.InterfaceIndex = IfIndex;
    ok(GetIpInterfaceEntry(&If) == NO_ERROR, "GetIpInterfaceEntry(%lu) failed\n", IfIndex);

    Expect("route", "print -4 10.252.*", 0);
    ok(FindLine("10.252.0.0", Line, sizeof(Line)), "route print does not list 10.252.0.0: %.600s\n", s_Run.Text);
    while (strlen(Line) && (Line[strlen(Line) - 1] == '\r' || Line[strlen(Line) - 1] == ' '))
        Line[strlen(Line) - 1] = 0;
    Last = strrchr(Line, ' ');
    Shown = Last ? strtoul(Last + 1, NULL, 10) : 0;
    ok(Shown == 7 + If.Metric, "route print shows metric %lu, expected 7 + interface metric %lu: %s\n",
       Shown, If.Metric, Line);

    Expect("route", "delete 10.252.0.0", 0);
}

/* Best-effort removal of what an earlier, interrupted run may have left on a reused disk */
static void Cleanup(DWORD IfAddr, DWORD IfMask)
{
    char Probe[16], Args[64];

    FormatIp((IfAddr & IfMask) | (htonl(200) & ~IfMask), Probe, sizeof(Probe));
    _snprintf(Args, sizeof(Args) - 1, "-d %s", Probe);
    Args[sizeof(Args) - 1] = 0;
    RunTool("arp", Args);
    RunTool("route", "delete 10.251.0.0");
    RunTool("route", "delete 10.252.0.0");
}

START_TEST(netutil)
{
    DWORD Gateway = 0, IfAddr = 0, IfMask = 0;

    TestNetstat();

    if (!GetDefaultRoute(&Gateway, &IfAddr, &IfMask))
    {
        skip("No default route with an IPv4 interface; arp and route add tests skipped\n");
        return;
    }
    Cleanup(IfAddr, IfMask);
    TestArp(IfAddr, IfMask);
    TestRoute(Gateway);
    TestRouteMetric(Gateway);
    Cleanup(IfAddr, IfMask);
}
