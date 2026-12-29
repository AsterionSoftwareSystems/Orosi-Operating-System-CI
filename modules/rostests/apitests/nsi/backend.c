/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NSI rows come from the network store whatever the environment says
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <apitest.h>
#include <winsock2.h>
#include <winternl.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <netiodef.h>
#include <wine/nsi.h>
#include <stdio.h>

/* Windows has one source for these tables, \Device\Nsi. A process started with
   LIBERNT_NSI_BACKEND=1 (or any other value) must see the same interfaces, interface
   GUIDs and addresses as its parent. */

#define SIGNATURE_MAX 32768

static void Append(char *Buffer, size_t *Used, const char *Format, ...)
{
    va_list Args;
    int Written;

    if (*Used >= SIGNATURE_MAX - 1) return;
    va_start(Args, Format);
    Written = _vsnprintf(Buffer + *Used, SIGNATURE_MAX - 1 - *Used, Format, Args);
    va_end(Args);
    if (Written < 0) *Used = SIGNATURE_MAX - 1;
    else *Used += Written;
    Buffer[*Used] = 0;
}

static void AppendGuid(char *Buffer, size_t *Used, const GUID *Guid)
{
    Append(Buffer, Used, "{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", Guid->Data1, Guid->Data2, Guid->Data3,
           Guid->Data4[0], Guid->Data4[1], Guid->Data4[2], Guid->Data4[3], Guid->Data4[4], Guid->Data4[5],
           Guid->Data4[6], Guid->Data4[7]);
}

static void AppendSockaddr(char *Buffer, size_t *Used, const SOCKADDR_INET *Address)
{
    int j;

    if (Address->si_family == AF_INET)
        Append(Buffer, Used, "4:%08lx:%u", Address->Ipv4.sin_addr.S_un.S_addr, ntohs(Address->Ipv4.sin_port));
    else
    {
        Append(Buffer, Used, "6:");
        for (j = 0; j < 16; j++) Append(Buffer, Used, "%02x", Address->Ipv6.sin6_addr.u.Byte[j]);
        Append(Buffer, Used, ":%u", ntohs(Address->Ipv6.sin6_port));
    }
}

/* Interface state, IP interface parameters, IPv4 routes and TCP listeners with their owners. */
static BOOL AppendMore(char *Buffer, size_t *Used)
{
    NET_LUID *IfKeys = NULL;
    struct nsi_ndis_ifinfo_dynamic *IfDynamic = NULL;
    struct nsi_ip_interface_key *IpKeys = NULL;
    struct nsi_ip_interface_rw *IpRw = NULL;
    struct nsi_ipv4_forward_key *Routes = NULL;
    struct nsi_tcp_conn_key *TcpKeys = NULL;
    struct nsi_tcp_conn_static *TcpStatic = NULL;
    const NPI_MODULEID *Ip[2] = { &NPI_MS_IPV4_MODULEID, &NPI_MS_IPV6_MODULEID };
    DWORD Count, i, f, Error;

    Error = NsiAllocateAndGetTable(1, &NPI_MS_NDIS_MODULEID, NSI_NDIS_IFINFO_TABLE, (void **)&IfKeys, sizeof(*IfKeys),
                                   NULL, 0, (void **)&IfDynamic, sizeof(*IfDynamic), NULL, 0, &Count, 0);
    if (Error) { Append(Buffer, Used, "ifinfo dynamic error %lu\n", Error); return FALSE; }
    for (i = 0; i < Count; i++)
        Append(Buffer, Used, "ifd %I64x oper %u media %u mtu %u speed %I64u\n", IfKeys[i].Value, IfDynamic[i].oper_status,
               IfDynamic[i].media_conn_state, IfDynamic[i].mtu, IfDynamic[i].xmit_speed);
    NsiFreeTable(IfKeys, NULL, IfDynamic, NULL);

    for (f = 0; f < 2; f++)
    {
        Error = NsiAllocateAndGetTable(1, Ip[f], NSI_IP_INTERFACE_TABLE, (void **)&IpKeys, sizeof(*IpKeys),
                                       (void **)&IpRw, sizeof(*IpRw), NULL, 0, NULL, 0, &Count, 0);
        if (Error) { Append(Buffer, Used, "ip%u interface error %lu\n", f ? 6 : 4, Error); return FALSE; }
        for (i = 0; i < Count; i++)
            Append(Buffer, Used, "ip%u %I64x metric %lu mtu %lu dad %lu\n", f ? 6 : 4, IpKeys[i].luid.Value,
                   IpRw[i].metric, IpRw[i].mtu, IpRw[i].dad_transmits);
        NsiFreeTable(IpKeys, IpRw, NULL, NULL);
        IpKeys = NULL;
        IpRw = NULL;
    }

    Error = NsiAllocateAndGetTable(1, &NPI_MS_IPV4_MODULEID, NSI_IP_FORWARD_TABLE, (void **)&Routes, sizeof(*Routes),
                                   NULL, 0, NULL, 0, NULL, 0, &Count, 0);
    if (Error) { Append(Buffer, Used, "ipv4 forward error %lu\n", Error); return FALSE; }
    for (i = 0; i < Count; i++)
        Append(Buffer, Used, "r4 %08lx/%u %I64x via %08lx\n", Routes[i].prefix.S_un.S_addr, Routes[i].prefix_len,
               Routes[i].luid.Value, Routes[i].next_hop.S_un.S_addr);
    NsiFreeTable(Routes, NULL, NULL, NULL);

    Error = NsiAllocateAndGetTable(1, &NPI_MS_TCP_MODULEID, NSI_TCP_LISTEN_TABLE, (void **)&TcpKeys, sizeof(*TcpKeys),
                                   NULL, 0, NULL, 0, (void **)&TcpStatic, sizeof(*TcpStatic), &Count, 0);
    if (Error) { Append(Buffer, Used, "tcp listen error %lu\n", Error); return FALSE; }
    for (i = 0; i < Count; i++)
    {
        Append(Buffer, Used, "listen ");
        AppendSockaddr(Buffer, Used, &TcpKeys[i].local);
        Append(Buffer, Used, " pid %u created %s\n", TcpStatic[i].pid, TcpStatic[i].create_time ? "yes" : "no");
    }
    NsiFreeTable(TcpKeys, NULL, NULL, TcpStatic);
    return TRUE;
}

static BOOL BuildSignature(char *Buffer)
{
    NET_LUID *IfKeys = NULL;
    struct nsi_ndis_ifinfo_static *IfStatic = NULL;
    struct nsi_ipv4_unicast_key *V4Keys = NULL;
    struct nsi_ipv6_unicast_key *V6Keys = NULL;
    DWORD Count, i, j, Error;
    size_t Used = 0;

    Buffer[0] = 0;
    Error = NsiAllocateAndGetTable(1, &NPI_MS_NDIS_MODULEID, NSI_NDIS_IFINFO_TABLE, (void **)&IfKeys, sizeof(*IfKeys),
                                   NULL, 0, NULL, 0, (void **)&IfStatic, sizeof(*IfStatic), &Count, 0);
    if (Error)
    {
        Append(Buffer, &Used, "ifinfo error %lu\n", Error);
        return FALSE;
    }
    for (i = 0; i < Count; i++)
    {
        Append(Buffer, &Used, "if %I64x type %u guid ", IfKeys[i].Value, IfStatic[i].type);
        AppendGuid(Buffer, &Used, &IfStatic[i].if_guid);
        Append(Buffer, &Used, "\n");
    }
    NsiFreeTable(IfKeys, NULL, NULL, IfStatic);

    Error = NsiAllocateAndGetTable(1, &NPI_MS_IPV4_MODULEID, NSI_IP_UNICAST_TABLE, (void **)&V4Keys, sizeof(*V4Keys),
                                   NULL, 0, NULL, 0, NULL, 0, &Count, 0);
    if (Error)
    {
        Append(Buffer, &Used, "ipv4 unicast error %lu\n", Error);
        return FALSE;
    }
    for (i = 0; i < Count; i++)
        Append(Buffer, &Used, "u4 %I64x %08lx\n", V4Keys[i].luid.Value, V4Keys[i].addr.S_un.S_addr);
    NsiFreeTable(V4Keys, NULL, NULL, NULL);

    Error = NsiAllocateAndGetTable(1, &NPI_MS_IPV6_MODULEID, NSI_IP_UNICAST_TABLE, (void **)&V6Keys, sizeof(*V6Keys),
                                   NULL, 0, NULL, 0, NULL, 0, &Count, 0);
    if (Error)
    {
        Append(Buffer, &Used, "ipv6 unicast error %lu\n", Error);
        return FALSE;
    }
    for (i = 0; i < Count; i++)
    {
        Append(Buffer, &Used, "u6 %I64x ", V6Keys[i].luid.Value);
        for (j = 0; j < 16; j++) Append(Buffer, &Used, "%02x", V6Keys[i].addr.u.Byte[j]);
        Append(Buffer, &Used, "\n");
    }
    NsiFreeTable(V6Keys, NULL, NULL, NULL);
    if (!AppendMore(Buffer, &Used)) return FALSE;
    return Used < SIGNATURE_MAX - 1;
}

static BOOL RunChild(const char *Override, char *Output, DWORD *Exit)
{
    char Command[MAX_PATH + 64], Module[MAX_PATH];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOA Si;
    PROCESS_INFORMATION Pi;
    HANDLE Read, Write;
    DWORD Got, Total = 0;
    BOOL Ok;

    if (!GetModuleFileNameA(NULL, Module, sizeof(Module))) return FALSE;
    _snprintf(Command, sizeof(Command), "\"%s\" backend_dump", Module);
    Command[sizeof(Command) - 1] = 0;
    if (!CreatePipe(&Read, &Write, &Sa, 0)) return FALSE;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    memset(&Si, 0, sizeof(Si));
    Si.cb = sizeof(Si);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = Write;
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    SetEnvironmentVariableA("NSI_APITEST_DUMP", "1");
    SetEnvironmentVariableA("LIBERNT_NSI_BACKEND", Override);
    Ok = CreateProcessA(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Si, &Pi);
    SetEnvironmentVariableA("NSI_APITEST_DUMP", NULL);
    SetEnvironmentVariableA("LIBERNT_NSI_BACKEND", NULL);
    CloseHandle(Write);
    if (!Ok)
    {
        CloseHandle(Read);
        return FALSE;
    }
    while (Total < SIGNATURE_MAX - 1 && ReadFile(Read, Output + Total, SIGNATURE_MAX - 1 - Total, &Got, NULL) && Got)
        Total += Got;
    Output[Total] = 0;
    CloseHandle(Read);
    ok(WaitForSingleObject(Pi.hProcess, 60000) == WAIT_OBJECT_0, "child did not end\n");
    GetExitCodeProcess(Pi.hProcess, Exit);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return TRUE;
}

/* The child's stdout is "BEGIN\n<signature>END\n". */
static const char *ChildSignature(char *Output)
{
    char *Begin = strstr(Output, "BEGIN\n"), *End;

    if (!Begin) return NULL;
    Begin += 6;
    if (!(End = strstr(Begin, "END\n"))) return NULL;
    *End = 0;
    return Begin;
}

static void CompareLines(const char *Override, const char *Parent, const char *Child)
{
    const char *p = Parent, *c = Child;
    int Line = 1;

    while (*p || *c)
    {
        const char *pe = strchr(p, '\n'), *ce = strchr(c, '\n');
        size_t pl = pe ? (size_t)(pe - p) : strlen(p), cl = ce ? (size_t)(ce - c) : strlen(c);

        if (pl != cl || memcmp(p, c, pl))
        {
            ok(0, "LIBERNT_NSI_BACKEND=%s: line %d differs: parent '%.*s', child '%.*s'\n", Override, Line,
               (int)pl, p, (int)cl, c);
            return;
        }
        p += pl + (pe ? 1 : 0);
        c += cl + (ce ? 1 : 0);
        Line++;
    }
}

START_TEST(backend)
{
    static const char *Overrides[] = { "1", "0", "2" };
    char *Parent, *Output;
    const char *Child;
    DWORD Exit, i;

    Parent = HeapAlloc(GetProcessHeap(), 0, SIGNATURE_MAX);
    Output = HeapAlloc(GetProcessHeap(), 0, SIGNATURE_MAX);
    if (!Parent || !Output)
    {
        skip("out of memory\n");
        return;
    }
    ok(BuildSignature(Parent), "parent signature: %s\n", Parent);
    ok(strstr(Parent, "if ") != NULL, "no interfaces in the parent\n");
    for (i = 0; i < ARRAY_SIZE(Overrides); i++)
    {
        if (!RunChild(Overrides[i], Output, &Exit))
        {
            ok(0, "could not start the child: %lu\n", GetLastError());
            continue;
        }
        ok(Exit == 0, "LIBERNT_NSI_BACKEND=%s: child exit %lu\n", Overrides[i], Exit);
        Child = ChildSignature(Output);
        ok(Child != NULL, "LIBERNT_NSI_BACKEND=%s: no signature in '%.200s'\n", Overrides[i], Output);
        if (Child) CompareLines(Overrides[i], Parent, Child);
    }
    HeapFree(GetProcessHeap(), 0, Output);
    HeapFree(GetProcessHeap(), 0, Parent);
}

START_TEST(backend_dump)
{
    char *Signature;
    DWORD Written;
    BOOL Ok;

    if (!GetEnvironmentVariableA("NSI_APITEST_DUMP", NULL, 0))
    {
        skip("only run by the backend test\n");
        return;
    }
    Signature = HeapAlloc(GetProcessHeap(), 0, SIGNATURE_MAX);
    if (!Signature) ExitProcess(2);
    Ok = BuildSignature(Signature);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "BEGIN\n", 6, &Written, NULL);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Signature, (DWORD)strlen(Signature), &Written, NULL);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "END\n", 4, &Written, NULL);
    HeapFree(GetProcessHeap(), 0, Signature);
    ExitProcess(Ok ? 0 : 1);
}
