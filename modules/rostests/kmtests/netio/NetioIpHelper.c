/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel-mode IP Helper of netio.sys: tables and change notifications
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The tables are checked against each other (a route names an interface that
 * GetIfEntry2 knows, the loopback address sits on the loopback interface) and
 * the route notifications against a real route that the test adds to and then
 * removes from tcpip through its TDI set-information request.
 */

#include <kmt_test.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#include <netioapi.h>
#include <tdiinfo.h>
#include <tcpioctl.h>
#include <tcpip_undoc.h>

#define TEST_TAG 'tHpI'
#define TEST_ROUTE_DEST 0x4D0200C0 /* 192.0.2.77, network order */

typedef struct _TEST_ROUTE
{
    ULONG Dest, Index, Metric1, Metric2, Metric3, Metric4, NextHop, Type, Proto, Age, Mask, Metric5, Info;
} TEST_ROUTE;

static PMIB_IF_ROW2 FindIf(PMIB_IF_TABLE2 Table, NET_IFINDEX Index)
{
    ULONG i;
    for (i = 0; i < Table->NumEntries; i++)
        if (Table->Table[i].InterfaceIndex == Index)
            return &Table->Table[i];
    return NULL;
}

static VOID TestGetIfEntry2(VOID)
{
    PMIB_IF_TABLE2 Table = NULL;
    MIB_IF_ROW2 Row;
    NTSTATUS Status;
    ULONG i, Loopbacks = 0;

    ok_eq_hex(GetIfEntry2(NULL), STATUS_INVALID_PARAMETER);
    RtlZeroMemory(&Row, sizeof(Row));
    ok_eq_hex(GetIfEntry2(&Row), STATUS_INVALID_PARAMETER);
    ok_eq_hex(GetIfTable2(NULL), STATUS_INVALID_PARAMETER);

    Status = GetIfTable2(&Table);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ok(Table->NumEntries >= 1, "%lu interfaces\n", Table->NumEntries);
    for (i = 0; i < Table->NumEntries; i++)
    {
        PMIB_IF_ROW2 Entry = &Table->Table[i];

        ok(Entry->InterfaceLuid.Value != 0, "row %lu has no LUID\n", i);
        ok(Entry->InterfaceIndex != 0, "row %lu has no index\n", i);
        if (Entry->Type == IF_TYPE_SOFTWARE_LOOPBACK)
            Loopbacks++;

        RtlZeroMemory(&Row, sizeof(Row));
        Row.InterfaceLuid = Entry->InterfaceLuid;
        ok_eq_hex(GetIfEntry2(&Row), STATUS_SUCCESS);
        ok_eq_ulong(Row.InterfaceIndex, Entry->InterfaceIndex);
        ok_eq_ulong(Row.Type, Entry->Type);
        ok_eq_ulong(Row.Mtu, Entry->Mtu);
        ok(RtlEqualMemory(&Row.InterfaceGuid, &Entry->InterfaceGuid, sizeof(GUID)), "GUID differs for %lu\n", i);
        ok(wcscmp(Row.Alias, Entry->Alias) == 0, "alias %ls != %ls\n", Row.Alias, Entry->Alias);

        /* By index alone: the LUID is filled in */
        RtlZeroMemory(&Row, sizeof(Row));
        Row.InterfaceIndex = Entry->InterfaceIndex;
        ok_eq_hex(GetIfEntry2(&Row), STATUS_SUCCESS);
        ok_eq_ulonglong(Row.InterfaceLuid.Value, Entry->InterfaceLuid.Value);
    }
    ok_eq_ulong(Loopbacks, 1);

    RtlZeroMemory(&Row, sizeof(Row));
    Row.InterfaceLuid.Info.IfType = IF_TYPE_ETHERNET_CSMACD;
    Row.InterfaceLuid.Info.NetLuidIndex = 0xFFFFF0;
    ok(!NT_SUCCESS(GetIfEntry2(&Row)), "an unknown LUID was found\n");
    RtlZeroMemory(&Row, sizeof(Row));
    Row.InterfaceIndex = 0x7FFFFFF0;
    ok_eq_hex(GetIfEntry2(&Row), STATUS_NOT_FOUND);
    FreeMibTable(Table);
}

static VOID TestGetIpInterfaceEntry(VOID)
{
    PMIB_IPINTERFACE_TABLE Table = NULL, Table6 = NULL, TableAll = NULL;
    PMIB_IF_TABLE2 Ifs = NULL;
    MIB_IPINTERFACE_ROW Row;
    ULONG i;

    ok_eq_hex(GetIpInterfaceEntry(NULL), STATUS_INVALID_PARAMETER);
    InitializeIpInterfaceEntry(&Row);
    ok_eq_hex(GetIpInterfaceEntry(&Row), STATUS_INVALID_PARAMETER); /* AF_UNSPEC */
    Row.Family = AF_INET;
    ok_eq_hex(GetIpInterfaceEntry(&Row), STATUS_INVALID_PARAMETER); /* no LUID, no index */
    ok_eq_hex(GetIpInterfaceTable(AF_INET, NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(GetIpInterfaceTable(1234, &Table), STATUS_INVALID_PARAMETER);

    ok_eq_hex(GetIpInterfaceTable(AF_INET, &Table), STATUS_SUCCESS);
    ok_eq_hex(GetIfTable2(&Ifs), STATUS_SUCCESS);
    if (Table == NULL || Ifs == NULL)
        goto Done;
    ok(Table->NumEntries >= 1, "%lu IPv4 interfaces\n", Table->NumEntries);
    for (i = 0; i < Table->NumEntries; i++)
    {
        PMIB_IPINTERFACE_ROW Entry = &Table->Table[i];

        ok_eq_uint(Entry->Family, AF_INET);
        ok(FindIf(Ifs, Entry->InterfaceIndex) != NULL, "IPv4 interface %lu is not in the interface table\n",
           Entry->InterfaceIndex);
        InitializeIpInterfaceEntry(&Row);
        Row.Family = AF_INET;
        Row.InterfaceLuid = Entry->InterfaceLuid;
        ok_eq_hex(GetIpInterfaceEntry(&Row), STATUS_SUCCESS);
        ok_eq_ulong(Row.InterfaceIndex, Entry->InterfaceIndex);
        ok_eq_ulong(Row.NlMtu, Entry->NlMtu);
        ok_eq_ulong(Row.Metric, Entry->Metric);
        ok_eq_uint(Row.Connected, Entry->Connected);

        InitializeIpInterfaceEntry(&Row);
        Row.Family = AF_INET;
        Row.InterfaceIndex = Entry->InterfaceIndex;
        ok_eq_hex(GetIpInterfaceEntry(&Row), STATUS_SUCCESS);
        ok_eq_ulonglong(Row.InterfaceLuid.Value, Entry->InterfaceLuid.Value);
    }
    if (NT_SUCCESS(GetIpInterfaceTable(AF_INET6, &Table6)) && NT_SUCCESS(GetIpInterfaceTable(AF_UNSPEC, &TableAll)))
    {
        ok_eq_ulong(TableAll->NumEntries, Table->NumEntries + Table6->NumEntries);
        for (i = 0; i < Table6->NumEntries; i++)
            ok_eq_uint(Table6->Table[i].Family, AF_INET6);
    }
Done:
    if (Table) FreeMibTable(Table);
    if (Table6) FreeMibTable(Table6);
    if (TableAll) FreeMibTable(TableAll);
    if (Ifs) FreeMibTable(Ifs);
}

static VOID TestUnicastIpAddress(VOID)
{
    PMIB_UNICASTIPADDRESS_TABLE Table = NULL;
    PMIB_IF_TABLE2 Ifs = NULL;
    MIB_UNICASTIPADDRESS_ROW Row;
    ULONG i, Loopback = 0;

    ok_eq_hex(GetUnicastIpAddressTable(AF_INET, NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(GetUnicastIpAddressEntry(NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(GetUnicastIpAddressTable(AF_INET, &Table), STATUS_SUCCESS);
    ok_eq_hex(GetIfTable2(&Ifs), STATUS_SUCCESS);
    if (Table == NULL || Ifs == NULL)
        goto Done;
    for (i = 0; i < Table->NumEntries; i++)
    {
        PMIB_UNICASTIPADDRESS_ROW Entry = &Table->Table[i];
        PMIB_IF_ROW2 If = FindIf(Ifs, Entry->InterfaceIndex);

        ok_eq_uint(Entry->Address.si_family, AF_INET);
        ok(If != NULL, "address on unknown interface %lu\n", Entry->InterfaceIndex);
        if (If != NULL)
            ok_eq_ulonglong(If->InterfaceLuid.Value, Entry->InterfaceLuid.Value);
        if (Entry->Address.Ipv4.sin_addr.s_addr == RtlUlongByteSwap(0x7F000001))
        {
            Loopback++;
            ok(If != NULL && If->Type == IF_TYPE_SOFTWARE_LOOPBACK, "127.0.0.1 is not on the loopback interface\n");
        }
        InitializeUnicastIpAddressEntry(&Row);
        Row.Address = Entry->Address;
        Row.InterfaceLuid = Entry->InterfaceLuid;
        ok_eq_hex(GetUnicastIpAddressEntry(&Row), STATUS_SUCCESS);
        ok_eq_ulong(Row.InterfaceIndex, Entry->InterfaceIndex);
        ok_eq_uint(Row.OnLinkPrefixLength, Entry->OnLinkPrefixLength);
    }
    ok_eq_ulong(Loopback, 1);

    InitializeUnicastIpAddressEntry(&Row);
    Row.Address.Ipv4.sin_family = AF_INET;
    Row.Address.Ipv4.sin_addr.s_addr = TEST_ROUTE_DEST;
    Row.InterfaceIndex = Table->NumEntries ? Table->Table[0].InterfaceIndex : 1;
    ok_eq_hex(GetUnicastIpAddressEntry(&Row), STATUS_NOT_FOUND);
Done:
    if (Table) FreeMibTable(Table);
    if (Ifs) FreeMibTable(Ifs);
}

static VOID TestGetIpForwardTable2(VOID)
{
    PMIB_IPFORWARD_TABLE2 Table4 = NULL, Table6 = NULL, TableAll = NULL;
    PMIB_IF_TABLE2 Ifs = NULL;
    ULONG i;

    ok_eq_hex(GetIpForwardTable2(AF_INET, NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(GetIpForwardTable2(1234, &Table4), STATUS_INVALID_PARAMETER);
    ok_eq_pointer(Table4, NULL);
    ok_eq_hex(GetIpForwardTable2(AF_INET, &Table4), STATUS_SUCCESS);
    ok_eq_hex(GetIfTable2(&Ifs), STATUS_SUCCESS);
    if (Table4 == NULL || Ifs == NULL)
        goto Done;
    ok(Table4->NumEntries >= 1, "%lu IPv4 routes\n", Table4->NumEntries);
    for (i = 0; i < Table4->NumEntries; i++)
    {
        PMIB_IPFORWARD_ROW2 Route = &Table4->Table[i];
        PMIB_IF_ROW2 If = FindIf(Ifs, Route->InterfaceIndex);

        ok_eq_uint(Route->DestinationPrefix.Prefix.si_family, AF_INET);
        ok_eq_uint(Route->NextHop.si_family, AF_INET);
        ok(Route->DestinationPrefix.PrefixLength <= 32, "prefix length %u\n", Route->DestinationPrefix.PrefixLength);
        ok(If != NULL, "route on unknown interface %lu\n", Route->InterfaceIndex);
        if (If != NULL)
            ok_eq_ulonglong(If->InterfaceLuid.Value, Route->InterfaceLuid.Value);
    }
    if (NT_SUCCESS(GetIpForwardTable2(AF_INET6, &Table6)))
    {
        for (i = 0; i < Table6->NumEntries; i++)
        {
            ok_eq_uint(Table6->Table[i].DestinationPrefix.Prefix.si_family, AF_INET6);
            ok(Table6->Table[i].DestinationPrefix.PrefixLength <= 128, "prefix length\n");
        }
        ok_eq_hex(GetIpForwardTable2(AF_UNSPEC, &TableAll), STATUS_SUCCESS);
        if (TableAll != NULL)
            ok_eq_ulong(TableAll->NumEntries, Table4->NumEntries + Table6->NumEntries);
    }
Done:
    if (Table4) FreeMibTable(Table4);
    if (Table6) FreeMibTable(Table6);
    if (TableAll) FreeMibTable(TableAll);
    if (Ifs) FreeMibTable(Ifs);
}

/* ---- notifications ---- */

typedef struct _TEST_NOTIFY
{
    KEVENT Event;
    volatile LONG Initial, Add, Delete, Parameter, Other, Calls, WrongIrql, NullRow;
    MIB_IPFORWARD_ROW2 Added, Deleted;
} TEST_NOTIFY, *PTEST_NOTIFY;

static BOOLEAN IsTestRoute(const MIB_IPFORWARD_ROW2 *Row)
{
    return Row != NULL && Row->DestinationPrefix.Prefix.si_family == AF_INET &&
           Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr == TEST_ROUTE_DEST &&
           Row->DestinationPrefix.PrefixLength == 32;
}

static VOID NTAPI RouteCallback(PVOID Context, PMIB_IPFORWARD_ROW2 Row, MIB_NOTIFICATION_TYPE Type)
{
    PTEST_NOTIFY Test = Context;

    InterlockedIncrement(&Test->Calls);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        InterlockedIncrement(&Test->WrongIrql);
    switch (Type)
    {
        case MibInitialNotification:
            InterlockedIncrement(&Test->Initial);
            if (Row != NULL)
                InterlockedIncrement(&Test->Other);
            break;
        case MibAddInstance:
            if (Row == NULL) { InterlockedIncrement(&Test->NullRow); break; }
            if (IsTestRoute(Row)) { Test->Added = *Row; InterlockedIncrement(&Test->Add); }
            break;
        case MibDeleteInstance:
            if (Row == NULL) { InterlockedIncrement(&Test->NullRow); break; }
            if (IsTestRoute(Row)) { Test->Deleted = *Row; InterlockedIncrement(&Test->Delete); }
            break;
        case MibParameterNotification:
            if (Row == NULL) InterlockedIncrement(&Test->NullRow);
            InterlockedIncrement(&Test->Parameter);
            break;
        default:
            InterlockedIncrement(&Test->Other);
            break;
    }
    KeSetEvent(&Test->Event, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI InterfaceCallback(PVOID Context, PMIB_IPINTERFACE_ROW Row, MIB_NOTIFICATION_TYPE Type)
{
    PTEST_NOTIFY Test = Context;

    InterlockedIncrement(&Test->Calls);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        InterlockedIncrement(&Test->WrongIrql);
    if (Type == MibInitialNotification)
        InterlockedIncrement(&Test->Initial);
    else if (Row == NULL)
        InterlockedIncrement(&Test->NullRow);
    KeSetEvent(&Test->Event, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI UnicastCallback(PVOID Context, PMIB_UNICASTIPADDRESS_ROW Row, MIB_NOTIFICATION_TYPE Type)
{
    InterfaceCallback(Context, (PMIB_IPINTERFACE_ROW)Row, Type);
}

static BOOLEAN WaitFor(PTEST_NOTIFY Test, volatile LONG *Counter, LONG Value, ULONG Milliseconds)
{
    LARGE_INTEGER Timeout;
    ULONG Waited;

    Timeout.QuadPart = -100LL * 10000;
    for (Waited = 0; *Counter < Value && Waited < Milliseconds; Waited += 100)
    {
        KeWaitForSingleObject(&Test->Event, Executive, KernelMode, FALSE, &Timeout);
        KeClearEvent(&Test->Event);
    }
    return *Counter >= Value;
}

/* Adds or removes 192.0.2.77/32 on the first IPv4 interface that is not the loopback */
static NTSTATUS SetTestRoute(BOOLEAN Add, PULONG IfIndex)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Tcp");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    HANDLE Tcp;
    TDIEntityID *Entities;
    IPAddrEntry *Addresses;
    TCP_REQUEST_QUERY_INFORMATION_EX Query;
    PTCP_REQUEST_SET_INFORMATION_EX Set;
    TEST_ROUTE *Route;
    ULONG EntityCount, AddressCount, i, k;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&Tcp, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &Attributes, &Io, NULL, 0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Entities = ExAllocatePoolWithTag(PagedPool, 256 * sizeof(TDIEntityID), TEST_TAG);
    Addresses = ExAllocatePoolWithTag(PagedPool, 64 * sizeof(IPAddrEntry), TEST_TAG);
    Set = ExAllocatePoolWithTag(PagedPool, sizeof(*Set) + sizeof(TEST_ROUTE), TEST_TAG);
    Status = STATUS_NOT_FOUND;
    if (Entities == NULL || Addresses == NULL || Set == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    RtlZeroMemory(&Query, sizeof(Query));
    Query.ID.toi_entity.tei_entity = GENERIC_ENTITY;
    Query.ID.toi_class = INFO_CLASS_GENERIC;
    Query.ID.toi_type = INFO_TYPE_PROVIDER;
    Query.ID.toi_id = ENTITY_LIST_ID;
    if (!NT_SUCCESS(ZwDeviceIoControlFile(Tcp, NULL, NULL, NULL, &Io, IOCTL_TCP_QUERY_INFORMATION_EX, &Query,
                                          sizeof(Query), Entities, 256 * sizeof(TDIEntityID))))
        goto Done;
    EntityCount = (ULONG)Io.Information / sizeof(TDIEntityID);
    for (i = 0; i < EntityCount; i++)
    {
        if (Entities[i].tei_entity != CL_NL_ENTITY)
            continue;
        RtlZeroMemory(&Query, sizeof(Query));
        Query.ID.toi_entity = Entities[i];
        Query.ID.toi_class = INFO_CLASS_PROTOCOL;
        Query.ID.toi_type = INFO_TYPE_PROVIDER;
        Query.ID.toi_id = IP_MIB_ADDRTABLE_ENTRY_ID;
        if (!NT_SUCCESS(ZwDeviceIoControlFile(Tcp, NULL, NULL, NULL, &Io, IOCTL_TCP_QUERY_INFORMATION_EX, &Query,
                                              sizeof(Query), Addresses, 64 * sizeof(IPAddrEntry))))
            continue;
        AddressCount = (ULONG)Io.Information / sizeof(IPAddrEntry);
        for (k = 0; k < AddressCount; k++)
            if (Addresses[k].iae_addr != 0 && (Addresses[k].iae_addr & 0xFF) != 127)
                break;
        if (k == AddressCount)
            continue;

        RtlZeroMemory(Set, sizeof(*Set) + sizeof(TEST_ROUTE));
        Set->ID.toi_entity = Entities[i];
        Set->ID.toi_class = INFO_CLASS_PROTOCOL;
        Set->ID.toi_type = INFO_TYPE_PROVIDER;
        Set->ID.toi_id = IP_MIB_ARPTABLE_ENTRY_ID;
        Set->BufferSize = sizeof(TEST_ROUTE);
        Route = (TEST_ROUTE *)Set->Buffer;
        Route->Dest = TEST_ROUTE_DEST;
        Route->Mask = 0xFFFFFFFF;
        Route->NextHop = Addresses[k].iae_addr;
        Route->Index = Addresses[k].iae_index;
        Route->Metric1 = 1;
        Route->Type = Add ? 3 : 2;
        Route->Proto = 3; /* netmgmt */
        *IfIndex = Addresses[k].iae_index;
        Status = ZwDeviceIoControlFile(Tcp, NULL, NULL, NULL, &Io, IOCTL_TCP_SET_INFORMATION_EX, Set,
                                       sizeof(*Set) + sizeof(TEST_ROUTE), NULL, 0);
        break;
    }
Done:
    if (Entities) ExFreePoolWithTag(Entities, TEST_TAG);
    if (Addresses) ExFreePoolWithTag(Addresses, TEST_TAG);
    if (Set) ExFreePoolWithTag(Set, TEST_TAG);
    ZwClose(Tcp);
    return Status;
}

static VOID TestNotifyRouteChange2(VOID)
{
    PTEST_NOTIFY Test;
    HANDLE Handle = (HANDLE)(ULONG_PTR)0x1234, Handle6 = NULL;
    ULONG IfIndex = 0;
    NTSTATUS Status;
    LONG Calls;

    ok_eq_hex(NotifyRouteChange2(AF_INET, NULL, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    ok_eq_hex(NotifyRouteChange2(AF_INET, RouteCallback, NULL, FALSE, NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(NotifyRouteChange2(1234, RouteCallback, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    ok_eq_hex(CancelMibChangeNotify2(NULL), STATUS_INVALID_PARAMETER);

    Test = ExAllocatePoolZero(NonPagedPool, sizeof(*Test), TEST_TAG);
    if (!Test)
        return;
    KeInitializeEvent(&Test->Event, NotificationEvent, FALSE);

    Status = NotifyRouteChange2(AF_INET, RouteCallback, Test, TRUE, &Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Done;
    ok(Handle != NULL, "no handle\n");
    ok(WaitFor(Test, &Test->Initial, 1, 5000), "no initial notification\n");
    ok_eq_long(Test->Initial, 1);
    ok_eq_long(Test->Other, 0);

    /* Without the initial notification nothing comes until a change */
    Status = NotifyRouteChange2(AF_INET6, RouteCallback, Test, FALSE, &Handle6);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Status = SetTestRoute(TRUE, &IfIndex);
    if (Status == STATUS_NOT_FOUND)
    {
        skip(FALSE, "no IPv4 interface besides the loopback\n");
    }
    else
    {
        ok_eq_hex(Status, STATUS_SUCCESS);
        ok(WaitFor(Test, &Test->Add, 1, 5000), "no add notification for 192.0.2.77/32\n");
        ok_eq_long(Test->Add, 1);
        if (Test->Add)
        {
            ok_eq_ulong(Test->Added.InterfaceIndex, IfIndex);
            ok_eq_ulong(Test->Added.Metric >= 1, 1);
        }
        ok_eq_hex(SetTestRoute(FALSE, &IfIndex), STATUS_SUCCESS);
        ok(WaitFor(Test, &Test->Delete, 1, 5000), "no delete notification for 192.0.2.77/32\n");
        ok_eq_long(Test->Delete, 1);
        if (Test->Delete)
            ok_eq_ulong(Test->Deleted.InterfaceIndex, IfIndex);
    }
    ok_eq_long(Test->NullRow, 0);
    ok_eq_long(Test->WrongIrql, 0);

    ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_SUCCESS);
    if (Handle6 != NULL)
        ok_eq_hex(CancelMibChangeNotify2(Handle6), STATUS_SUCCESS);
    ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_INVALID_HANDLE);

    /* After the cancel returns no callback runs: a change now is not reported */
    Calls = Test->Calls;
    if (NT_SUCCESS(SetTestRoute(TRUE, &IfIndex)))
    {
        LARGE_INTEGER Delay;
        Delay.QuadPart = -1000LL * 10000;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        SetTestRoute(FALSE, &IfIndex);
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        ok_eq_long(Test->Calls, Calls);
    }
Done:
    ExFreePoolWithTag(Test, TEST_TAG);
}

static VOID TestNotifyIpInterfaceChange(VOID)
{
    PTEST_NOTIFY Test;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    ok_eq_hex(NotifyIpInterfaceChange(AF_UNSPEC, NULL, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    ok_eq_hex(NotifyIpInterfaceChange(AF_UNSPEC, InterfaceCallback, NULL, FALSE, NULL), STATUS_INVALID_PARAMETER);
    ok_eq_hex(NotifyIpInterfaceChange(1234, InterfaceCallback, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    Test = ExAllocatePoolZero(NonPagedPool, sizeof(*Test), TEST_TAG);
    if (!Test)
        return;
    KeInitializeEvent(&Test->Event, NotificationEvent, FALSE);
    Status = NotifyIpInterfaceChange(AF_UNSPEC, InterfaceCallback, Test, TRUE, &Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok(WaitFor(Test, &Test->Initial, 1, 5000), "no initial notification\n");
        ok_eq_long(Test->Initial, 1);
        ok_eq_long(Test->WrongIrql, 0);
        ok_eq_long(Test->NullRow, 0);
        ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_SUCCESS);
        ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_INVALID_HANDLE);
    }
    /* Cancel right after registering, while the initial notification may still be queued */
    RtlZeroMemory((PVOID)&Test->Initial, sizeof(LONG));
    Status = NotifyIpInterfaceChange(AF_INET, InterfaceCallback, Test, TRUE, &Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        LONG Calls;
        LARGE_INTEGER Delay;

        ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_SUCCESS);
        Calls = Test->Calls;
        Delay.QuadPart = -500LL * 10000;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        ok_eq_long(Test->Calls, Calls);
    }
    ExFreePoolWithTag(Test, TEST_TAG);
}

static VOID TestNotifyUnicastIpAddressChange(VOID)
{
    PTEST_NOTIFY Test;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    ok_eq_hex(NotifyUnicastIpAddressChange(AF_INET, NULL, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    ok_eq_hex(NotifyUnicastIpAddressChange(1234, UnicastCallback, NULL, FALSE, &Handle), STATUS_INVALID_PARAMETER);
    Test = ExAllocatePoolZero(NonPagedPool, sizeof(*Test), TEST_TAG);
    if (!Test)
        return;
    KeInitializeEvent(&Test->Event, NotificationEvent, FALSE);
    Status = NotifyUnicastIpAddressChange(AF_INET, UnicastCallback, Test, TRUE, &Handle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok(WaitFor(Test, &Test->Initial, 1, 5000), "no initial notification\n");
        ok_eq_long(Test->Initial, 1);
        ok_eq_long(Test->WrongIrql, 0);
        ok_eq_hex(CancelMibChangeNotify2(Handle), STATUS_SUCCESS);
    }
    ExFreePoolWithTag(Test, TEST_TAG);
}

static VOID TestSetIpInterfaceEntry(VOID)
{
    PMIB_IPINTERFACE_TABLE Table = NULL;
    MIB_IPINTERFACE_ROW Row, Saved, Back;
    KIRQL OldIrql;
    ULONG Want;

    ok_eq_hex(SetIpInterfaceEntry(NULL), STATUS_INVALID_PARAMETER);

    InitializeIpInterfaceEntry(&Row);
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_INVALID_PARAMETER); /* AF_UNSPEC */

    Row.Family = AF_INET;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_INVALID_PARAMETER); /* no LUID, no index */

    /* An interface nothing can be holding: the store has to say so rather
     * than write somebody else's row. */
    InitializeIpInterfaceEntry(&Row);
    Row.Family = AF_INET;
    Row.InterfaceLuid.Value = 0xFEEDFACEULL;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_NOT_FOUND);

    ok_eq_hex(GetIpInterfaceTable(AF_INET, &Table), STATUS_SUCCESS);
    if (Table == NULL || Table->NumEntries == 0)
    {
        skip(Table != NULL, "no IPv4 interface to write to\n");
        goto Done;
    }

    /* Everything below writes to this one interface and puts it back. */
    InitializeIpInterfaceEntry(&Saved);
    Saved.Family = AF_INET;
    Saved.InterfaceLuid = Table->Table[0].InterfaceLuid;
    ok_eq_hex(GetIpInterfaceEntry(&Saved), STATUS_SUCCESS);
    trace("writing to interface %lu, metric %lu, MTU %lu\n",
          Saved.InterfaceIndex, Saved.Metric, Saved.NlMtu);

    /* Automatic metric has no room in the row the store keeps: a metric
     * written here is always an override, so asking for automatic has to be
     * refused rather than written as an override of whatever was in the row. */
    Row = Saved;
    Row.UseAutomaticMetric = TRUE;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_NOT_SUPPORTED);

    /* ...but the 0xFF that InitializeIpInterfaceEntry leaves there is not a
     * request for it, or no row built that way could ever be written. */
    InitializeIpInterfaceEntry(&Row);
    Row.Family = AF_INET;
    Row.InterfaceLuid = Saved.InterfaceLuid;
    ok(Row.UseAutomaticMetric != FALSE, "InitializeIpInterfaceEntry left UseAutomaticMetric clear\n");
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_SUCCESS);

    /* The interfaces carry 64 whatever the family, so a row read back has to
     * be writable again; only past what the store takes is it refused. */
    ok(Saved.SitePrefixLength <= 128, "site prefix length %lu\n", Saved.SitePrefixLength);
    Row = Saved;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_SUCCESS);
    Row = Saved;
    Row.SitePrefixLength = 129;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_INVALID_PARAMETER);

    /* The store is only reachable at PASSIVE_LEVEL. */
    Row = Saved;
    KeRaiseIrql(DISPATCH_LEVEL, &OldIrql);
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_INVALID_DEVICE_STATE);
    KeLowerIrql(OldIrql);

    /* A write of exactly what is there now changes nothing and succeeds. */
    Row = Saved;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_SUCCESS);
    ok_eq_ulong(Row.Metric, Saved.Metric);
    ok_eq_ulong(Row.NlMtu, Saved.NlMtu);
    ok_eq_ulong(Row.InterfaceIndex, Saved.InterfaceIndex);

    /* The real round trip: change the metric, read it back from the store
     * through the other call, then put it back. */
    Want = Saved.Metric + 7;
    Row = Saved;
    Row.Metric = Want;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_SUCCESS);
    ok_eq_ulong(Row.Metric, Want); /* the row comes back as the store now reads */

    InitializeIpInterfaceEntry(&Back);
    Back.Family = AF_INET;
    Back.InterfaceLuid = Saved.InterfaceLuid;
    ok_eq_hex(GetIpInterfaceEntry(&Back), STATUS_SUCCESS);
    ok_eq_ulong(Back.Metric, Want);
    /* What this call cannot write has to be left alone. */
    ok_eq_ulong(Back.NlMtu, Saved.NlMtu);
    ok_eq_uint(Back.Connected, Saved.Connected);
    ok_eq_ulong(Back.InterfaceIndex, Saved.InterfaceIndex);

    /* A row straight from InitializeIpInterfaceEntry with one field filled in
     * changes that field and leaves the rest of the interface alone. It also
     * names the interface by index, which has to find the same row. */
    InitializeIpInterfaceEntry(&Row);
    Row.Family = AF_INET;
    Row.InterfaceIndex = Saved.InterfaceIndex;
    Row.Metric = Saved.Metric;
    ok_eq_hex(SetIpInterfaceEntry(&Row), STATUS_SUCCESS);
    ok_eq_ulonglong(Row.InterfaceLuid.Value, Saved.InterfaceLuid.Value);
    ok_eq_ulong(Row.Metric, Saved.Metric);
    ok_eq_ulong(Row.NlMtu, Saved.NlMtu);
    ok_eq_ulong(Row.DadTransmits, Saved.DadTransmits);
    ok_eq_ulong(Row.BaseReachableTime, Saved.BaseReachableTime);
    ok_eq_ulong(Row.RetransmitTime, Saved.RetransmitTime);
    ok_eq_ulong(Row.SitePrefixLength, Saved.SitePrefixLength);
    ok_eq_uint(Row.LinkLocalAddressBehavior, Saved.LinkLocalAddressBehavior);

    InitializeIpInterfaceEntry(&Back);
    Back.Family = AF_INET;
    Back.InterfaceLuid = Saved.InterfaceLuid;
    ok_eq_hex(GetIpInterfaceEntry(&Back), STATUS_SUCCESS);
    ok_eq_ulong(Back.Metric, Saved.Metric); /* restored */
    ok_eq_ulong(Back.NlMtu, Saved.NlMtu);

Done:
    if (Table) FreeMibTable(Table);
}

START_TEST(NetioGetIfEntry2) { TestGetIfEntry2(); }
START_TEST(NetioGetIpInterfaceEntry) { TestGetIpInterfaceEntry(); }
START_TEST(NetioUnicastIpAddress) { TestUnicastIpAddress(); }
START_TEST(NetioGetIpForwardTable2) { TestGetIpForwardTable2(); }
START_TEST(NetioNotifyRouteChange2) { TestNotifyRouteChange2(); }
START_TEST(NetioNotifyIpInterfaceChange) { TestNotifyIpInterfaceChange(); }
START_TEST(NetioNotifyUnicastIpAddressChange) { TestNotifyUnicastIpAddressChange(); }
START_TEST(NetioSetIpInterfaceEntry) { TestSetIpInterfaceEntry(); }
