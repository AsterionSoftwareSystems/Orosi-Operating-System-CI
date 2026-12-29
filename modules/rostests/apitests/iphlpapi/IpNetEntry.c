/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for CreateIpNetEntry, SetIpNetEntry, DeleteIpNetEntry and FlushIpNetTable
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <winsock2.h>
#include <iphlpapi.h>

static const BYTE TestMac[6] = { 0x02, 0x00, 0x5e, 0x10, 0x20, 0x30 };

/* Returns the type of the entry for Address on IfIndex, or 0 when there is none */
static DWORD FindEntry(DWORD IfIndex, DWORD Address, BOOL *MacMatches)
{
    PMIB_IPNETTABLE Table;
    ULONG Size = 0;
    DWORD i, Type = 0;

    *MacMatches = FALSE;
    if (GetIpNetTable(NULL, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    Table = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Table)
        return 0;
    if (GetIpNetTable(Table, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Table->dwNumEntries; i++)
        {
            if (Table->table[i].dwIndex != IfIndex || Table->table[i].dwAddr != Address)
                continue;
            Type = Table->table[i].dwType;
            *MacMatches = Table->table[i].dwPhysAddrLen == sizeof(TestMac) &&
                          !memcmp(Table->table[i].bPhysAddr, TestMac, sizeof(TestMac));
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Table);
    return Type;
}

static BOOL GetTestInterface(DWORD *IfIndex, DWORD *IfAddr, DWORD *IfMask)
{
    PMIB_IPADDRTABLE Addrs;
    ULONG Size = 0;
    DWORD i;
    BOOL Found = FALSE;

    if (GetBestInterface(inet_addr("8.8.8.8"), IfIndex) != NO_ERROR)
        return FALSE;
    if (GetIpAddrTable(NULL, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER)
        return FALSE;
    Addrs = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Addrs)
        return FALSE;
    if (GetIpAddrTable(Addrs, &Size, FALSE) == NO_ERROR)
    {
        for (i = 0; i < Addrs->dwNumEntries; i++)
        {
            if (Addrs->table[i].dwIndex == *IfIndex && Addrs->table[i].dwAddr != 0)
            {
                *IfAddr = Addrs->table[i].dwAddr;
                *IfMask = Addrs->table[i].dwMask;
                Found = TRUE;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Addrs);
    return Found;
}

START_TEST(IpNetEntry)
{
    MIB_IPNETROW Row;
    DWORD IfIndex, IfAddr, IfMask, Error, Type;
    BOOL MacMatches;

    Error = CreateIpNetEntry(NULL);
    ok(Error == ERROR_INVALID_PARAMETER, "CreateIpNetEntry(NULL): %lu\n", Error);

    if (!GetTestInterface(&IfIndex, &IfAddr, &IfMask))
    {
        skip("No IPv4 interface with a default route\n");
        return;
    }

    ZeroMemory(&Row, sizeof(Row));
    Row.dwIndex = IfIndex;
    Row.dwPhysAddrLen = sizeof(TestMac);
    memcpy(Row.bPhysAddr, TestMac, sizeof(TestMac));
    Row.dwAddr = (IfAddr & IfMask) | (htonl(201) & ~IfMask);
    Row.dwType = MIB_IPNET_TYPE_STATIC;

    /* Start from a clean cache entry; it does not exist normally. On Windows 11 a deleted entry
       can stay listed as MIB_IPNET_TYPE_INVALID, so "gone" means neither static nor dynamic. */
    DeleteIpNetEntry(&Row);

    Error = CreateIpNetEntry(&Row);
    if (Error == ERROR_ACCESS_DENIED || Error == ERROR_NETWORK_ACCESS_DENIED)
    {
        skip("Changing the ARP cache needs an elevated caller (error %lu)\n", Error);
        return;
    }
    ok(Error == NO_ERROR, "CreateIpNetEntry: %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type == MIB_IPNET_TYPE_STATIC, "created entry: type %lu\n", Type);
    ok(MacMatches, "created entry: wrong physical address\n");

    /* A static SetIpNetEntry changes the entry; Windows 11 keeps it static */
    Row.bPhysAddr[5] ^= 0x0f;
    Error = SetIpNetEntry(&Row);
    ok(Error == NO_ERROR, "SetIpNetEntry(static): %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type == MIB_IPNET_TYPE_STATIC, "changed entry: type %lu\n", Type);
    ok(!MacMatches, "changed entry: physical address not changed\n");
    Row.bPhysAddr[5] ^= 0x0f;

    /* A dynamic SetIpNetEntry leaves an existing static entry alone */
    Row.dwType = MIB_IPNET_TYPE_DYNAMIC;
    Error = SetIpNetEntry(&Row);
    ok(Error == NO_ERROR, "SetIpNetEntry(dynamic): %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type == MIB_IPNET_TYPE_STATIC, "entry after SetIpNetEntry(dynamic): type %lu\n", Type);

    /* An invalid type is not accepted by SetIpNetEntry */
    Row.dwType = MIB_IPNET_TYPE_INVALID;
    Error = SetIpNetEntry(&Row);
    ok(Error == ERROR_INVALID_PARAMETER, "SetIpNetEntry(invalid): %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type == MIB_IPNET_TYPE_STATIC, "entry after SetIpNetEntry(invalid): type %lu\n", Type);

    Row.dwType = MIB_IPNET_TYPE_STATIC;
    Error = DeleteIpNetEntry(&Row);
    ok(Error == NO_ERROR, "DeleteIpNetEntry: %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type != MIB_IPNET_TYPE_STATIC && Type != MIB_IPNET_TYPE_DYNAMIC, "deleted entry still listed with type %lu\n", Type);

    /* FlushIpNetTable removes static entries of that interface too */
    Error = CreateIpNetEntry(&Row);
    ok(Error == NO_ERROR, "CreateIpNetEntry again: %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type == MIB_IPNET_TYPE_STATIC, "created entry again: type %lu\n", Type);
    Error = FlushIpNetTable(IfIndex);
    ok(Error == NO_ERROR, "FlushIpNetTable: %lu\n", Error);
    Type = FindEntry(IfIndex, Row.dwAddr, &MacMatches);
    ok(Type != MIB_IPNET_TYPE_STATIC && Type != MIB_IPNET_TYPE_DYNAMIC, "entry still listed after FlushIpNetTable, type %lu\n", Type);
}
