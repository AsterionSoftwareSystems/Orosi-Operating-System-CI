/*
 * PROJECT:     LiberNT NetIO driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel-mode IP Helper entry points
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <ntifs.h>
#include <netiodef.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#define IPHLPAPI_DLL_LINKAGE
#include <netioapi.h>
#include <tdiinfo.h>
#include <tcpioctl.h>
#include <tcpip_undoc.h>

#define NETIO_IPHLP_TAG 'hIeN'

C_ASSERT(sizeof(MIB_IPFORWARD_ROW2) == 0x68);
C_ASSERT(FIELD_OFFSET(MIB_IPFORWARD_ROW2, SitePrefixLength) == 0x48);
C_ASSERT(FIELD_OFFSET(MIB_IPFORWARD_ROW2, ValidLifetime) == 0x4C);
C_ASSERT(FIELD_OFFSET(MIB_IPFORWARD_ROW2, Loopback) == 0x5C);
C_ASSERT(sizeof(MIB_UNICASTIPADDRESS_ROW) == 0x50);
C_ASSERT(FIELD_OFFSET(MIB_UNICASTIPADDRESS_ROW, PrefixOrigin) == 0x2C);
C_ASSERT(FIELD_OFFSET(MIB_UNICASTIPADDRESS_ROW, OnLinkPrefixLength) == 0x3C);
C_ASSERT(sizeof(MIB_IPINTERFACE_ROW) == 0xA8);
C_ASSERT(FIELD_OFFSET(MIB_IPINTERFACE_ROW, BaseReachableTime) == 0x3C);
C_ASSERT(FIELD_OFFSET(MIB_IPINTERFACE_ROW, NlMtu) == 0x98);

VOID
NTAPI
InitializeIpForwardEntry(
    _Out_ PMIB_IPFORWARD_ROW2 Row)
{
    RtlZeroMemory(Row, sizeof(*Row));
    Row->SitePrefixLength = 0xFF;
    Row->ValidLifetime = 0xFFFFFFFF;
    Row->PreferredLifetime = 0xFFFFFFFF;
    Row->Metric = 0xFFFFFFFF;
    Row->Protocol = (NL_ROUTE_PROTOCOL)0xFFFFFFFF;
    Row->Loopback = (BOOLEAN)0xFF;
    Row->AutoconfigureAddress = (BOOLEAN)0xFF;
    Row->Publish = (BOOLEAN)0xFF;
    Row->Immortal = (BOOLEAN)0xFF;
}

VOID
NTAPI
InitializeUnicastIpAddressEntry(
    _Out_ PMIB_UNICASTIPADDRESS_ROW Row)
{
    RtlZeroMemory(Row, sizeof(*Row));
    Row->PrefixOrigin = IpPrefixOriginUnchanged;
    Row->SuffixOrigin = IpSuffixOriginUnchanged;
    Row->ValidLifetime = 0xFFFFFFFF;
    Row->PreferredLifetime = 0xFFFFFFFF;
    Row->OnLinkPrefixLength = 0xFF;
}

VOID
NTAPI
InitializeIpInterfaceEntry(
    _Inout_ PMIB_IPINTERFACE_ROW Row)
{
    RtlFillMemory(Row, sizeof(*Row), 0xFF);
    Row->Family = AF_UNSPEC;
    Row->InterfaceLuid.Value = 0;
    Row->InterfaceIndex = 0;
    Row->BaseReachableTime = 0;
    Row->RetransmitTime = 0;
    Row->PathMtuDiscoveryTimeout = 0;
    Row->NlMtu = 0;
}

VOID
NTAPI
FreeMibTable(
    _In_ PVOID Memory)
{
    if (Memory != NULL)
        ExFreePoolWithTag(Memory, NETIO_IPHLP_TAG);
}

NTSTATUS
NTAPI
SetIpInterfaceEntry(
    _Inout_ PMIB_IPINTERFACE_ROW Row)
{
    if (Row == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
CreateUnicastIpAddressEntry(
    _In_ CONST MIB_UNICASTIPADDRESS_ROW *Row)
{
    if (Row == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
DeleteUnicastIpAddressEntry(
    _In_ CONST MIB_UNICASTIPADDRESS_ROW *Row)
{
    if (Row == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

static
BOOLEAN
NetioPrefixContains4(
    _In_ ULONG Prefix,
    _In_ ULONG PrefixLength,
    _In_ ULONG Address)
{
    ULONG Mask;

    if (PrefixLength > 32)
        return FALSE;
    Mask = PrefixLength ? RtlUlongByteSwap(0xFFFFFFFFUL << (32 - PrefixLength)) : 0;
    return (Address & Mask) == (Prefix & Mask);
}

/* Pick the source address for a route: the address the caller pinned, otherwise
 * an address on the route's interface that is neither invalid nor a duplicate,
 * preferring one that is not tentative or deprecated and then one whose
 * on-link prefix holds the destination. */
static
const MIB_UNICASTIPADDRESS_ROW *
NetioSource4(
    _In_ const MIB_UNICASTIPADDRESS_TABLE *Addresses,
    _In_ NET_IFINDEX InterfaceIndex,
    _In_ ULONG Source,
    _In_ ULONG Destination)
{
    const MIB_UNICASTIPADDRESS_ROW *Best = NULL;
    ULONG i, Score, BestScore = 0;

    for (i = 0; i < Addresses->NumEntries; i++)
    {
        const MIB_UNICASTIPADDRESS_ROW *Row = &Addresses->Table[i];
        ULONG Address = Row->Address.Ipv4.sin_addr.s_addr;

        if (Row->InterfaceIndex != InterfaceIndex || Address == 0)
            continue;
        if (Source != 0)
        {
            if (Address == Source)
                return Row;
            continue;
        }
        /* An address that failed duplicate detection, or is no longer valid,
         * is not a source at all; tentative and deprecated are only less
         * preferred than a preferred one. */
        if (Row->DadState == IpDadStateInvalid || Row->DadState == IpDadStateDuplicate)
            continue;
        Score = 1;
        if (Row->DadState == IpDadStatePreferred)
            Score += 2;
        if (NetioPrefixContains4(Address, Row->OnLinkPrefixLength, Destination))
            Score += 1;
        if (Score > BestScore)
        {
            Best = Row;
            BestScore = Score;
        }
    }
    return Best;
}

/* Longest prefix, then lowest route metric, over the routes whose interface has
 * a usable source address. Both tables come from the NSI store. */
static
NTSTATUS
NetioGetBestRoute4(
    _In_ NET_IFINDEX InterfaceIndex,
    _In_opt_ CONST SOCKADDR_INET *SourceAddress,
    _In_ CONST SOCKADDR_INET *DestinationAddress,
    _Out_ PMIB_IPFORWARD_ROW2 BestRoute,
    _Out_ SOCKADDR_INET *BestSourceAddress)
{
    PMIB_IPFORWARD_TABLE2 Routes = NULL;
    PMIB_UNICASTIPADDRESS_TABLE Addresses = NULL;
    const MIB_IPFORWARD_ROW2 *Best = NULL;
    const MIB_UNICASTIPADDRESS_ROW *BestSource = NULL, *Candidate;
    ULONG Destination = DestinationAddress->Ipv4.sin_addr.s_addr;
    ULONG Source = 0, i;
    NTSTATUS Status;

    if (SourceAddress != NULL && SourceAddress->si_family == AF_INET)
        Source = SourceAddress->Ipv4.sin_addr.s_addr;

    Status = GetIpForwardTable2(AF_INET, &Routes);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = GetUnicastIpAddressTable(AF_INET, &Addresses);
    if (!NT_SUCCESS(Status))
        goto Done;

    for (i = 0; i < Routes->NumEntries; i++)
    {
        const MIB_IPFORWARD_ROW2 *Row = &Routes->Table[i];
        UCHAR Prefix = Row->DestinationPrefix.PrefixLength;

        if (Row->DestinationPrefix.Prefix.si_family != AF_INET ||
            !NetioPrefixContains4(Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr, Prefix, Destination))
        {
            continue;
        }
        if (InterfaceIndex != 0 && Row->InterfaceIndex != InterfaceIndex)
            continue;
        if (Best != NULL &&
            (Prefix < Best->DestinationPrefix.PrefixLength ||
             (Prefix == Best->DestinationPrefix.PrefixLength && Row->Metric >= Best->Metric)))
        {
            continue;
        }
        Candidate = NetioSource4(Addresses, Row->InterfaceIndex, Source, Destination);
        if (Candidate == NULL)
            continue;
        Best = Row;
        BestSource = Candidate;
    }

    if (Best == NULL)
    {
        Status = STATUS_NOT_FOUND;
        goto Done;
    }

    *BestRoute = *Best;
    RtlZeroMemory(BestSourceAddress, sizeof(*BestSourceAddress));
    BestSourceAddress->si_family = AF_INET;
    BestSourceAddress->Ipv4.sin_addr.s_addr = BestSource->Address.Ipv4.sin_addr.s_addr;
    Status = STATUS_SUCCESS;

Done:
    if (Addresses != NULL)
        FreeMibTable(Addresses);
    FreeMibTable(Routes);
    return Status;
}


static
NTSTATUS
NetioGetBestRoute6(
    _In_ NET_IFINDEX InterfaceIndex,
    _In_opt_ CONST SOCKADDR_INET *SourceAddress,
    _In_ CONST SOCKADDR_INET *DestinationAddress,
    _Out_ PMIB_IPFORWARD_ROW2 BestRoute,
    _Out_ SOCKADDR_INET *BestSourceAddress)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Ip6");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Io;
    IP6_BEST_ROUTE Query;
    NTSTATUS Status;
    HANDLE Ip6;

    RtlZeroMemory(&Query, sizeof(Query));
    RtlCopyMemory(Query.Destination, &DestinationAddress->Ipv6.sin6_addr, sizeof(Query.Destination));
    Query.ScopeId = DestinationAddress->Ipv6.sin6_scope_id;
    Query.InterfaceIndex = InterfaceIndex;
    if (SourceAddress != NULL && SourceAddress->si_family == AF_INET6)
        RtlCopyMemory(Query.Source, &SourceAddress->Ipv6.sin6_addr, sizeof(Query.Source));

    InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwCreateFile(&Ip6, GENERIC_READ | SYNCHRONIZE, &Attributes, &Io, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwDeviceIoControlFile(Ip6, NULL, NULL, NULL, &Io, IOCTL_IP6_GET_BEST_ROUTE,
                                   &Query, sizeof(Query), &Query, sizeof(Query));
    ZwClose(Ip6);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeIpForwardEntry(BestRoute);
    BestRoute->InterfaceIndex = Query.InterfaceIndex;
    BestRoute->InterfaceLuid.Info.NetLuidIndex = Query.InterfaceIndex;
    BestRoute->DestinationPrefix.Prefix.si_family = AF_INET6;
    RtlCopyMemory(&BestRoute->DestinationPrefix.Prefix.Ipv6.sin6_addr, Query.Prefix, sizeof(Query.Prefix));
    BestRoute->DestinationPrefix.PrefixLength = (UINT8)Query.PrefixLength;
    BestRoute->NextHop.si_family = AF_INET6;
    RtlCopyMemory(&BestRoute->NextHop.Ipv6.sin6_addr, Query.NextHop, sizeof(Query.NextHop));
    BestRoute->Metric = Query.Metric;
    BestRoute->Protocol = (NL_ROUTE_PROTOCOL)Query.Protocol;
    BestRoute->Origin = (NL_ROUTE_ORIGIN)Query.Origin;
    BestRoute->Loopback = FALSE;
    BestRoute->AutoconfigureAddress = FALSE;
    BestRoute->Publish = FALSE;
    BestRoute->Immortal = FALSE;

    RtlZeroMemory(BestSourceAddress, sizeof(*BestSourceAddress));
    BestSourceAddress->Ipv6.sin6_family = AF_INET6;
    RtlCopyMemory(&BestSourceAddress->Ipv6.sin6_addr, Query.Source, sizeof(Query.Source));
    if (IN6_IS_ADDR_LINKLOCAL(&BestSourceAddress->Ipv6.sin6_addr))
        BestSourceAddress->Ipv6.sin6_scope_id = Query.InterfaceIndex;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
GetBestRoute2(
    _In_opt_ PNET_LUID InterfaceLuid,
    _In_ NET_IFINDEX InterfaceIndex,
    _In_opt_ CONST SOCKADDR_INET *SourceAddress,
    _In_ CONST SOCKADDR_INET *DestinationAddress,
    _In_ ULONG AddressSortOptions,
    _Out_ PMIB_IPFORWARD_ROW2 BestRoute,
    _Out_ SOCKADDR_INET *BestSourceAddress)
{
    UNREFERENCED_PARAMETER(AddressSortOptions);

    if (DestinationAddress == NULL || BestRoute == NULL || BestSourceAddress == NULL)
        return STATUS_INVALID_PARAMETER;
    if ((DestinationAddress->si_family != AF_INET && DestinationAddress->si_family != AF_INET6) ||
        (SourceAddress != NULL && SourceAddress->si_family != AF_UNSPEC &&
         SourceAddress->si_family != DestinationAddress->si_family))
    {
        return STATUS_NOT_SUPPORTED;
    }
    if (InterfaceLuid != NULL && InterfaceIndex == 0)
        InterfaceIndex = (NET_IFINDEX)InterfaceLuid->Info.NetLuidIndex;
    if (DestinationAddress->si_family == AF_INET6)
        return NetioGetBestRoute6(InterfaceIndex, SourceAddress, DestinationAddress, BestRoute, BestSourceAddress);
    return NetioGetBestRoute4(InterfaceIndex, SourceAddress, DestinationAddress, BestRoute, BestSourceAddress);
}

NTSTATUS
NTAPI
CreateIpForwardEntry2(
    _In_ CONST MIB_IPFORWARD_ROW2 *Row)
{
    if (Row == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
DeleteIpForwardEntry2(
    _In_ CONST MIB_IPFORWARD_ROW2 *Row)
{
    if (Row == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

/* ConvertInterface* live in nsiconv.c */

NTSTATUS
NTAPI
SetInterfaceDnsSettings(
    _In_ GUID Interface,
    _In_ CONST VOID *Settings)
{
    UNREFERENCED_PARAMETER(Interface);

    if (Settings == NULL)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}
