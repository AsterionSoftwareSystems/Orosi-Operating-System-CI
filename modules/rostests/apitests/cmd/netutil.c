/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for netstat.exe, arp.exe and route.exe: argument checks, a static ARP entry and a persistent route
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winsock2.h>
#include <iphlpapi.h>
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
    Expect("netstat", "-q", 1);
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

/* Best-effort removal of what an earlier, interrupted run may have left on a reused disk */
static void Cleanup(DWORD IfAddr, DWORD IfMask)
{
    char Probe[16], Args[64];

    FormatIp((IfAddr & IfMask) | (htonl(200) & ~IfMask), Probe, sizeof(Probe));
    _snprintf(Args, sizeof(Args) - 1, "-d %s", Probe);
    Args[sizeof(Args) - 1] = 0;
    RunTool("arp", Args);
    RunTool("route", "delete 10.251.0.0");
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
    Cleanup(IfAddr, IfMask);
}
