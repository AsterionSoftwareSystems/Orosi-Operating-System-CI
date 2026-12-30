/*
 * PROJECT:     LiberNT IP Helper API
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NETIO unicast address and route configuration APIs
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif193@gmail.com>
 */

#include "iphlpapi_private.h"
#include <netioapi.h>
#include <netiodef.h>
#include <tcpioctl.h>
#include <tcpip_undoc.h>
#include <wine/nsi.h>

/* iphlpapi_main.c */
DWORD iphlpapi_set_ip_interface_mtu(USHORT Family, NET_LUID Luid, ULONG Mtu);

WINE_DEFAULT_DEBUG_CHANNEL(iphlpapi);

#define IPHLP_UNCHANGED_BOOLEAN 0xFF

VOID WINAPI InitializeUnicastIpAddressEntry(PMIB_UNICASTIPADDRESS_ROW Row)
{
    TRACE("(%p)\n", Row);

    memset(Row, 0, sizeof(*Row));
    Row->PrefixOrigin = IpPrefixOriginUnchanged;
    Row->SuffixOrigin = IpSuffixOriginUnchanged;
    Row->ValidLifetime = 0xFFFFFFFF;
    Row->PreferredLifetime = 0xFFFFFFFF;
    Row->OnLinkPrefixLength = 0xFF;
}

VOID WINAPI InitializeIpForwardEntry(PMIB_IPFORWARD_ROW2 Row)
{
    TRACE("(%p)\n", Row);

    memset(Row, 0, sizeof(*Row));
    Row->SitePrefixLength = 0xFF;
    Row->ValidLifetime = 0xFFFFFFFF;
    Row->PreferredLifetime = 0xFFFFFFFF;
    Row->Metric = 0xFFFFFFFF;
    Row->Protocol = (NL_ROUTE_PROTOCOL)-1;
    Row->Loopback = IPHLP_UNCHANGED_BOOLEAN;
    Row->AutoconfigureAddress = IPHLP_UNCHANGED_BOOLEAN;
    Row->Publish = IPHLP_UNCHANGED_BOOLEAN;
    Row->Immortal = IPHLP_UNCHANGED_BOOLEAN;
}

static DWORD resolve_interface(const NET_LUID *Luid, NET_IFINDEX Index, NET_IFINDEX *Result)
{
    NET_LUID Found;

    if (Luid->Value)
    {
        if (ConvertInterfaceLuidToIndex(Luid, Result) != NO_ERROR || !*Result)
            return ERROR_FILE_NOT_FOUND;
        return NO_ERROR;
    }
    if (!Index || ConvertInterfaceIndexToLuid(Index, &Found) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;
    *Result = Index;
    return NO_ERROR;
}

static NTSTATUS ip6_ioctl(ULONG Code, PVOID Input, ULONG InputLength)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Ip6");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE File;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* Every code sent here changes the stack: the handle needs write access */
    Status = NtOpenFile(&File, FILE_WRITE_DATA | SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, Code, Input, InputLength, NULL, 0);
    NtClose(File);
    return Status;
}

static DWORD ip4_interface_set(IP4_INTERFACE_INFO *Info)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Ip");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE File;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&File, FILE_WRITE_DATA | SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);
    Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, IOCTL_IP_SET_INTERFACE, Info, sizeof(*Info), NULL, 0);
    NtClose(File);
    if (Status == STATUS_NOT_FOUND)
        return ERROR_FILE_NOT_FOUND;
    if (Status == STATUS_INVALID_PARAMETER)
        return ERROR_INVALID_PARAMETER;
    return RtlNtStatusToDosError(Status);
}

static DWORD ip6_status_to_error(NTSTATUS Status, DWORD NotFound)
{
    switch (Status)
    {
    case STATUS_SUCCESS:
        return NO_ERROR;
    case STATUS_OBJECT_NAME_COLLISION:
        return ERROR_OBJECT_ALREADY_EXISTS;
    case STATUS_NOT_FOUND:
        return NotFound;
    case STATUS_INVALID_PARAMETER:
        return ERROR_INVALID_PARAMETER;
    case STATUS_INSUFFICIENT_RESOURCES:
        return ERROR_NOT_ENOUGH_MEMORY;
    default:
        return RtlNtStatusToDosError(Status);
    }
}

static BOOL ipv6_prefix_is_masked(const IN6_ADDR *Prefix, UINT8 Length)
{
    UINT i;

    for (i = 0; i < 16; i++)
    {
        UINT8 Mask = Length >= (i + 1) * 8 ? 0xFF : Length <= i * 8 ? 0 : (UINT8)(0xFF << (8 - (Length - i * 8)));

        if (Prefix->u.Byte[i] & ~Mask)
            return FALSE;
    }
    return TRUE;
}

static DWORD validate_unicast(const MIB_UNICASTIPADDRESS_ROW *Row, NET_IFINDEX *Index, BOOL Create)
{
    const IN6_ADDR *Address = &Row->Address.Ipv6.sin6_addr;
    DWORD Error;

    if (!Row)
        return ERROR_INVALID_PARAMETER;
    if (Row->Address.si_family != AF_INET && Row->Address.si_family != AF_INET6)
        return ERROR_INVALID_PARAMETER;

    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, Index);
    if (Error)
        return Error;

    if (!Create)
        return NO_ERROR;
    if (Row->ValidLifetime < Row->PreferredLifetime)
        return ERROR_INVALID_PARAMETER;
    if (Row->Address.si_family == AF_INET6)
    {
        if (IN6_IS_ADDR_MULTICAST(Address) || IN6_IS_ADDR_UNSPECIFIED(Address) || IN6_IS_ADDR_LOOPBACK(Address))
            return ERROR_INVALID_PARAMETER;
        if (Row->OnLinkPrefixLength != 0xFF && Row->OnLinkPrefixLength > 128)
            return ERROR_INVALID_PARAMETER;
    }
    else if (Row->OnLinkPrefixLength != 0xFF && Row->OnLinkPrefixLength > 32)
    {
        return ERROR_INVALID_PARAMETER;
    }
    return NO_ERROR;
}

static void fill_address_set(IP6_ADDRESS_SET *Set, ULONG Operation, NET_IFINDEX Index, const MIB_UNICASTIPADDRESS_ROW *Row)
{
    memset(Set, 0, sizeof(*Set));
    Set->Operation = Operation;
    Set->Index = Index;
    memcpy(Set->Address, &Row->Address.Ipv6.sin6_addr, sizeof(Set->Address));
    Set->PrefixLength = Row->OnLinkPrefixLength == 0xFF ? 128 : Row->OnLinkPrefixLength;
    Set->ValidLifetime = Row->ValidLifetime;
    Set->PreferredLifetime = Row->PreferredLifetime;
    Set->PrefixOrigin = Row->PrefixOrigin == IpPrefixOriginUnchanged ? IpPrefixOriginManual : Row->PrefixOrigin;
    Set->SuffixOrigin = Row->SuffixOrigin == IpSuffixOriginUnchanged ? IpSuffixOriginManual : Row->SuffixOrigin;
    Set->SkipAsSource = Row->SkipAsSource;
}

static IPMask ipv4_mask(UINT8 Length)
{
    if (Length == 0xFF)
        Length = 32;
    return Length ? htonl(0xFFFFFFFFu << (32 - Length)) : 0;
}

DWORD WINAPI CreateUnicastIpAddressEntry(const MIB_UNICASTIPADDRESS_ROW *Row)
{
    IP6_ADDRESS_SET Set;
    NET_IFINDEX Index;
    ULONG Context, Instance;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_unicast(Row, &Index, TRUE);
    if (Error)
        return Error;

    if (Row->Address.si_family == AF_INET)
    {
        Error = AddIPAddress(Row->Address.Ipv4.sin_addr.s_addr, ipv4_mask(Row->OnLinkPrefixLength),
                             Index, &Context, &Instance);
        if (Error != NO_ERROR)
            return Error;

        /* AddIPAddress takes no lifetime or origin at all, so a caller that
         * asked for them is answered here. A row left as
         * InitializeUnicastIpAddressEntry made it asks for nothing, and is not
         * worth a second trip into the store. */
        if (Row->PreferredLifetime != 0xFFFFFFFF || Row->ValidLifetime != 0xFFFFFFFF ||
            Row->PrefixOrigin != IpPrefixOriginUnchanged || Row->SuffixOrigin != IpSuffixOriginUnchanged)
        {
            DWORD SetError = SetUnicastIpAddressEntry(Row);

            if (SetError != NO_ERROR)
            {
                /* The address exists but does not hold what was asked for.
                 * Leaving it would hand back a success for a row the caller
                 * never requested, so take it away again and report why. */
                DeleteUnicastIpAddressEntry(Row);
                return SetError;
            }
        }

        return NO_ERROR;
    }

    fill_address_set(&Set, Ip6SetAdd, Index, Row);
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ADDRESS, &Set, sizeof(Set)), ERROR_FILE_NOT_FOUND);
}

DWORD WINAPI SetUnicastIpAddressEntry(const MIB_UNICASTIPADDRESS_ROW *Row)
{
    MIB_UNICASTIPADDRESS_ROW Current;
    IP6_ADDRESS_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_unicast(Row, &Index, FALSE);
    if (Error)
        return Error;

    Current = *Row;
    Current.InterfaceLuid.Value = 0;
    Current.InterfaceIndex = Index;
    if (GetUnicastIpAddressEntry(&Current) != NO_ERROR)
        return ERROR_INVALID_PARAMETER;
    if (Row->ValidLifetime < Row->PreferredLifetime)
        return ERROR_INVALID_PARAMETER;

    if (Row->Address.si_family == AF_INET)
    {
        struct nsi_ipv4_unicast_key Key;
        struct nsi_ip_unicast_rw Rw;

        memset( &Key, 0, sizeof(Key) );
        Key.luid = Current.InterfaceLuid;
        Key.addr = Row->Address.Ipv4.sin_addr;

        /* The whole read-write section goes back, with the caller's changes
         * overlaid on what the row holds now, because the store applies only
         * what differs. The section's fields with no public name are sent as
         * zero rather than read back first: the store compares them against
         * what it holds and ignores them, so nothing here can disturb them.
         * If it ever starts acting on them, they have to be copied from the
         * current row instead. */
        memset( &Rw, 0, sizeof(Rw) );
        Rw.preferred_lifetime = Row->PreferredLifetime;
        Rw.valid_lifetime = Row->ValidLifetime;
        Rw.prefix_origin = Row->PrefixOrigin == IpPrefixOriginUnchanged ?
                           Current.PrefixOrigin : Row->PrefixOrigin;
        Rw.suffix_origin = Row->SuffixOrigin == IpSuffixOriginUnchanged ?
                           Current.SuffixOrigin : Row->SuffixOrigin;
        Rw.on_link_prefix = Row->OnLinkPrefixLength == 0xFF ?
                            Current.OnLinkPrefixLength : Row->OnLinkPrefixLength;

        return NsiSetAllParameters( 1, 0 /* NsiSetDefault */, &NPI_MS_IPV4_MODULEID,
                                    NSI_IP_UNICAST_TABLE, &Key, sizeof(Key),
                                    &Rw, sizeof(Rw) );
    }

    fill_address_set(&Set, Ip6SetUpdate, Index, Row);
    if (Row->OnLinkPrefixLength == 0xFF)
        Set.PrefixLength = Current.OnLinkPrefixLength;
    if (Row->PrefixOrigin == IpPrefixOriginUnchanged)
        Set.PrefixOrigin = Current.PrefixOrigin;
    if (Row->SuffixOrigin == IpSuffixOriginUnchanged)
        Set.SuffixOrigin = Current.SuffixOrigin;
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ADDRESS, &Set, sizeof(Set)), ERROR_INVALID_PARAMETER);
}

DWORD WINAPI DeleteUnicastIpAddressEntry(const MIB_UNICASTIPADDRESS_ROW *Row)
{
    IP6_ADDRESS_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_unicast(Row, &Index, FALSE);
    if (Error)
        return Error;

    if (Row->Address.si_family == AF_INET)
    {
        Error = DeleteIPAddress(Row->Address.Ipv4.sin_addr.s_addr);
        return Error == ERROR_NOT_FOUND ? ERROR_INVALID_PARAMETER : Error;
    }

    fill_address_set(&Set, Ip6SetDelete, Index, Row);
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ADDRESS, &Set, sizeof(Set)), ERROR_INVALID_PARAMETER);
}

static DWORD validate_forward(const MIB_IPFORWARD_ROW2 *Row, NET_IFINDEX *Index)
{
    ADDRESS_FAMILY Family;
    DWORD Error;

    if (!Row)
        return ERROR_INVALID_PARAMETER;
    Family = Row->DestinationPrefix.Prefix.si_family;
    if (Family != AF_INET && Family != AF_INET6)
        return ERROR_INVALID_PARAMETER;
    if (Row->NextHop.si_family && Row->NextHop.si_family != Family)
        return ERROR_INVALID_PARAMETER;
    if (Row->DestinationPrefix.PrefixLength > (Family == AF_INET6 ? 128 : 32))
        return ERROR_INVALID_PARAMETER;
    if (Family == AF_INET6 && !ipv6_prefix_is_masked(&Row->DestinationPrefix.Prefix.Ipv6.sin6_addr,
                                                     Row->DestinationPrefix.PrefixLength))
        return ERROR_INVALID_PARAMETER;
    if (Family == AF_INET && Row->DestinationPrefix.PrefixLength < 32 &&
        (ntohl(Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr) &
         (Row->DestinationPrefix.PrefixLength ? 0xFFFFFFFFu >> Row->DestinationPrefix.PrefixLength : 0xFFFFFFFFu)))
        return ERROR_INVALID_PARAMETER;

    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, Index);
    return Error;
}

static void fill_route_set(IP6_ROUTE_SET *Set, ULONG Operation, NET_IFINDEX Index, const MIB_IPFORWARD_ROW2 *Row)
{
    memset(Set, 0, sizeof(*Set));
    Set->Operation = Operation;
    Set->Index = Index;
    memcpy(Set->Prefix, &Row->DestinationPrefix.Prefix.Ipv6.sin6_addr, sizeof(Set->Prefix));
    Set->PrefixLength = Row->DestinationPrefix.PrefixLength;
    if (Row->NextHop.si_family == AF_INET6)
        memcpy(Set->NextHop, &Row->NextHop.Ipv6.sin6_addr, sizeof(Set->NextHop));
    Set->Metric = Row->Metric == 0xFFFFFFFF ? 256 : Row->Metric;
    Set->Protocol = Row->Protocol == (NL_ROUTE_PROTOCOL)-1 ? MIB_IPPROTO_NETMGMT : Row->Protocol;
    Set->ValidLifetime = Row->ValidLifetime;
    Set->PreferredLifetime = Row->PreferredLifetime;
    Set->Publish = Row->Publish == IPHLP_UNCHANGED_BOOLEAN ? FALSE : Row->Publish;
}

static BOOL forward_matches(const MIB_IPFORWARD_ROW2 *Entry, NET_IFINDEX Index, const MIB_IPFORWARD_ROW2 *Row)
{
    ADDRESS_FAMILY Family = Row->DestinationPrefix.Prefix.si_family;

    if (Entry->InterfaceIndex != Index || Entry->DestinationPrefix.PrefixLength != Row->DestinationPrefix.PrefixLength)
        return FALSE;
    if (Family == AF_INET6)
    {
        static const IN6_ADDR Any;
        const IN6_ADDR *NextHop = Row->NextHop.si_family == AF_INET6 ? &Row->NextHop.Ipv6.sin6_addr : &Any;

        return !memcmp(&Entry->DestinationPrefix.Prefix.Ipv6.sin6_addr, &Row->DestinationPrefix.Prefix.Ipv6.sin6_addr, sizeof(IN6_ADDR)) &&
               !memcmp(&Entry->NextHop.Ipv6.sin6_addr, NextHop, sizeof(IN6_ADDR));
    }
    return Entry->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr == Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr &&
           Entry->NextHop.Ipv4.sin_addr.s_addr == (Row->NextHop.si_family == AF_INET ? Row->NextHop.Ipv4.sin_addr.s_addr : 0);
}

DWORD WINAPI GetIpForwardEntry2(PMIB_IPFORWARD_ROW2 Row)
{
    PMIB_IPFORWARD_TABLE2 Table;
    NET_IFINDEX Index;
    DWORD Error;
    ULONG i;

    TRACE("(%p)\n", Row);

    Error = validate_forward(Row, &Index);
    if (Error)
        return Error;
    Error = GetIpForwardTable2(Row->DestinationPrefix.Prefix.si_family, &Table);
    if (Error)
        return Error;
    Error = ERROR_NOT_FOUND;
    for (i = 0; i < Table->NumEntries; i++)
    {
        if (forward_matches(&Table->Table[i], Index, Row))
        {
            *Row = Table->Table[i];
            Error = NO_ERROR;
            break;
        }
    }
    FreeMibTable(Table);
    return Error;
}

/* An IPv4 route write through NSI, with the actions Windows uses: 1 creates (and fails with
   ERROR_OBJECT_ALREADY_EXISTS on an existing route), 0 changes, 3 deletes with no read-write
   section. Destination and NextHop in network byte order; a Metric of 0xFFFFFFFF on a change
   leaves the metric alone. */
static DWORD ip4_forward_write(DWORD Action, NET_IFINDEX Index, ULONG Destination, UINT8 PrefixLength,
                               ULONG NextHop, ULONG Metric, ULONG ValidLifetime)
{
    struct nsi_ipv4_forward_key Key;
    struct nsi_ip_forward_rw Rw;
    NET_LUID Luid;

    if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;
    memset(&Key, 0, sizeof(Key));
    Key.prefix.S_un.S_addr = Destination;
    Key.prefix_len = PrefixLength;
    Key.luid = Key.luid2 = Luid;
    Key.next_hop.S_un.S_addr = NextHop;
    if (Action == 3)
        return NsiSetAllParameters(1, 3, &NPI_MS_IPV4_MODULEID, NSI_IP_FORWARD_TABLE, &Key, sizeof(Key), NULL, 0);
    memset(&Rw, 0, sizeof(Rw));
    Rw.valid_lifetime = Rw.preferred_lifetime = ValidLifetime;
    Rw.metric = Metric;
    Rw.protocol = MIB_IPPROTO_NETMGMT;
    return NsiSetAllParameters(1, Action, &NPI_MS_IPV4_MODULEID, NSI_IP_FORWARD_TABLE, &Key, sizeof(Key), &Rw, sizeof(Rw));
}

static ULONG ip4_forward_next_hop(const MIB_IPFORWARD_ROW2 *Row)
{
    return Row->NextHop.si_family == AF_INET ? Row->NextHop.Ipv4.sin_addr.s_addr : 0;
}

/* The legacy MIB_IPFORWARDROW calls (iphlpapi_main.c): the same NSI writes, with the prefix length
   taken from a contiguous mask. dwForwardMetric1 counts the interface metric too: as on Windows 11
   26100, the route metric written is dwForwardMetric1 minus the interface metric. */
DWORD iphlpapi_ip4_route_write(DWORD Action, const MIB_IPFORWARDROW *Route)
{
    MIB_IPINTERFACE_ROW Interface;
    ULONG Mask, Inverse, Metric;
    UINT8 Length;

    if (!Route)
        return ERROR_INVALID_PARAMETER;
    Mask = ntohl(Route->dwForwardMask);
    Inverse = ~Mask;
    if (Inverse & (Inverse + 1))
        return ERROR_INVALID_PARAMETER;
    for (Length = 0; Length < 32 && (Mask & (0x80000000u >> Length)); Length++);
    if (ntohl(Route->dwForwardDest) & ~Mask)
        return ERROR_INVALID_PARAMETER;
    Metric = Route->dwForwardMetric1;
    if (Action != 3)
    {
        InitializeIpInterfaceEntry(&Interface);
        Interface.Family = AF_INET;
        Interface.InterfaceIndex = Route->dwForwardIfIndex;
        if (GetIpInterfaceEntry(&Interface) == NO_ERROR)
            Metric = Metric > Interface.Metric ? Metric - Interface.Metric : 0;
    }
    return ip4_forward_write(Action, Route->dwForwardIfIndex, Route->dwForwardDest, Length, Route->dwForwardNextHop,
                             Metric, 0xFFFFFFFF);
}

DWORD WINAPI CreateIpForwardEntry2(const MIB_IPFORWARD_ROW2 *Row)
{
    IP6_ROUTE_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_forward(Row, &Index);
    if (Error)
        return Error;

    if (Row->DestinationPrefix.Prefix.si_family == AF_INET)
        return ip4_forward_write(1, Index, Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr,
                                 Row->DestinationPrefix.PrefixLength, ip4_forward_next_hop(Row),
                                 Row->Metric == 0xFFFFFFFF ? 256 : Row->Metric, Row->ValidLifetime);

    fill_route_set(&Set, Ip6SetAdd, Index, Row);
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ROUTE, &Set, sizeof(Set)), ERROR_FILE_NOT_FOUND);
}

DWORD WINAPI SetIpForwardEntry2(const MIB_IPFORWARD_ROW2 *Row)
{
    MIB_IPFORWARD_ROW2 Current;
    IP6_ROUTE_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_forward(Row, &Index);
    if (Error)
        return Error;

    if (Row->DestinationPrefix.Prefix.si_family == AF_INET)
        return ip4_forward_write(0, Index, Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr,
                                 Row->DestinationPrefix.PrefixLength, ip4_forward_next_hop(Row), Row->Metric,
                                 Row->ValidLifetime);

    Current = *Row;
    Error = GetIpForwardEntry2(&Current);
    if (Error)
        return Error;
    fill_route_set(&Set, Ip6SetUpdate, Index, Row);
    if (Row->Metric == 0xFFFFFFFF)
        Set.Metric = Current.Metric;
    if (Row->Publish == IPHLP_UNCHANGED_BOOLEAN)
        Set.Publish = Current.Publish;
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ROUTE, &Set, sizeof(Set)), ERROR_NOT_FOUND);
}

DWORD WINAPI DeleteIpForwardEntry2(const MIB_IPFORWARD_ROW2 *Row)
{
    IP6_ROUTE_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = validate_forward(Row, &Index);
    if (Error)
        return Error;

    if (Row->DestinationPrefix.Prefix.si_family == AF_INET)
        return ip4_forward_write(3, Index, Row->DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr,
                                 Row->DestinationPrefix.PrefixLength, ip4_forward_next_hop(Row), 0, 0);

    fill_route_set(&Set, Ip6SetDelete, Index, Row);
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_ROUTE, &Set, sizeof(Set)), ERROR_NOT_FOUND);
}

#define IPHLP_UNCHANGED_ULONG 0xFFFFFFFF

static BOOL interface_value_changed(ULONG Requested, ULONG Current, BOOL ZeroUnchanged)
{
    if (Requested == IPHLP_UNCHANGED_ULONG || (ZeroUnchanged && !Requested))
        return FALSE;
    return Requested != Current;
}

static BOOL interface_flag_changed(BOOLEAN Requested, BOOLEAN Current)
{
    return Requested != IPHLP_UNCHANGED_BOOLEAN && !Requested != !Current;
}

static BOOLEAN interface_flag(BOOLEAN Requested, BOOLEAN Current)
{
    return Requested == IPHLP_UNCHANGED_BOOLEAN ? Current : !!Requested;
}

static ULONG interface_value(ULONG Requested, ULONG Current, BOOL ZeroUnchanged)
{
    return interface_value_changed(Requested, Current, ZeroUnchanged) ? Requested : Current;
}

static void interface_zones(const MIB_IPINTERFACE_ROW *Row, const MIB_IPINTERFACE_ROW *Current, ULONG *Zones)
{
    UINT Level;

    for (Level = 0; Level < ScopeLevelCount; Level++)
    {
        ULONG Zone = Row->ZoneIndices[Level] == IPHLP_UNCHANGED_ULONG ? Current->ZoneIndices[Level] : Row->ZoneIndices[Level];

        Zones[Level] = Zone == Current->ZoneIndices[Level] ? 0 : Zone;
    }
}

DWORD WINAPI SetIpInterfaceEntry(PMIB_IPINTERFACE_ROW Row)
{
    MIB_IPINTERFACE_ROW Current;
    BOOLEAN Automatic, Advertising, Managed, Other;
    NET_IFINDEX Index;
    NET_LUID Luid;
    ULONG Metric, Mtu;
    DWORD Error;

    TRACE("(%p)\n", Row);

    if (!Row || (Row->Family != AF_INET && Row->Family != AF_INET6))
        return ERROR_INVALID_PARAMETER;
    if (!Row->InterfaceLuid.Value && !Row->InterfaceIndex)
        return ERROR_INVALID_PARAMETER;
    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, &Index);
    if (Error)
        return Error;

    InitializeIpInterfaceEntry(&Current);
    Current.Family = Row->Family;
    Current.InterfaceIndex = Index;
    Error = GetIpInterfaceEntry(&Current);
    if (Error)
        return Error == ERROR_NOT_FOUND ? ERROR_FILE_NOT_FOUND : Error;

    if (Row->Family == AF_INET && Row->SitePrefixLength && Row->SitePrefixLength != IPHLP_UNCHANGED_ULONG)
        return ERROR_INVALID_PARAMETER;
    if (Row->RouterDiscoveryBehavior != RouterDiscoveryUnchanged &&
        (ULONG)Row->RouterDiscoveryBehavior > RouterDiscoveryDhcp)
        return ERROR_INVALID_PARAMETER;
    if (interface_flag_changed(Row->UseNeighborUnreachabilityDetection, Current.UseNeighborUnreachabilityDetection) ||
        interface_value_changed(Row->LinkLocalAddressBehavior, Current.LinkLocalAddressBehavior, FALSE))
        return ERROR_INVALID_PARAMETER;
    if (Row->NlMtu && Row->NlMtu != IPHLP_UNCHANGED_ULONG && Row->NlMtu < (Row->Family == AF_INET6 ? 1280u : 576u))
        return ERROR_INVALID_PARAMETER;

    Advertising = interface_flag(Row->AdvertisingEnabled, Current.AdvertisingEnabled);
    Managed = interface_flag(Row->ManagedAddressConfigurationSupported, Current.ManagedAddressConfigurationSupported);
    Other = interface_flag(Row->OtherStatefulConfigurationSupported, Current.OtherStatefulConfigurationSupported);
    if (Row->Family == AF_INET && Advertising)
        return ERROR_INVALID_PARAMETER;
    if ((Managed != Current.ManagedAddressConfigurationSupported || Other != Current.OtherStatefulConfigurationSupported) &&
        (Row->Family == AF_INET || (!Advertising && !Current.AdvertisingEnabled)))
        return ERROR_INVALID_PARAMETER;

    /* NlMtu goes through NSI below; the interface setters leave it alone (0) */
    Mtu = interface_value(Row->NlMtu, Current.NlMtu, TRUE);

    Automatic = interface_flag(Row->UseAutomaticMetric, Current.UseAutomaticMetric);
    if (Automatic)
        Metric = 0;
    else if (Row->Metric == IPHLP_UNCHANGED_ULONG ||
             (Row->UseAutomaticMetric == IPHLP_UNCHANGED_BOOLEAN && Current.UseAutomaticMetric))
        Metric = Current.Metric;
    else
        Metric = Row->Metric;

    if (Row->Family == AF_INET)
    {
        IP4_INTERFACE_INFO Set;

        memset(&Set, 0, sizeof(Set));
        Set.Index = Index;
        Set.UseAutomaticMetric = Automatic;
        Set.Metric = Metric;
        Set.Mtu = 0;
        Set.RetransmitTime = interface_value(Row->RetransmitTime, Current.RetransmitTime, TRUE);
        Set.BaseReachableTime = interface_value(Row->BaseReachableTime, Current.BaseReachableTime, TRUE);
        Set.DadTransmits = interface_value(Row->DadTransmits, Current.DadTransmits, FALSE);
        Set.RouterDiscoveryBehavior = interface_value(Row->RouterDiscoveryBehavior, Current.RouterDiscoveryBehavior, FALSE);
        Set.PathMtuDiscoveryTimeout = interface_value(Row->PathMtuDiscoveryTimeout, Current.PathMtuDiscoveryTimeout, TRUE);
        Set.LinkLocalAddressTimeout = interface_value(Row->LinkLocalAddressTimeout, Current.LinkLocalAddressTimeout, FALSE);
        Set.SitePrefixLength = Row->SitePrefixLength == IPHLP_UNCHANGED_ULONG ? Current.SitePrefixLength : 0;
        interface_zones(Row, &Current, Set.ZoneIndices);
        Set.Forwarding = interface_flag(Row->ForwardingEnabled, Current.ForwardingEnabled);
        Set.WeakHostSend = interface_flag(Row->WeakHostSend, Current.WeakHostSend);
        Set.WeakHostReceive = interface_flag(Row->WeakHostReceive, Current.WeakHostReceive);
        Set.DisableDefaultRoutes = interface_flag(Row->DisableDefaultRoutes, Current.DisableDefaultRoutes);
        Set.AdvertiseDefaultRoute = interface_flag(Row->AdvertiseDefaultRoute, Current.AdvertiseDefaultRoute);
        Error = ip4_interface_set(&Set);
    }
    else
    {
        IP6_INTERFACE_SET Set;

        memset(&Set, 0, sizeof(Set));
        Set.Index = Index;
        Set.UseAutomaticMetric = Automatic;
        Set.Metric = Metric;
        Set.Mtu = 0;
        Set.RouterDiscoveryBehavior = interface_value(Row->RouterDiscoveryBehavior, Current.RouterDiscoveryBehavior, FALSE);
        Set.RouterDiscovery = Set.RouterDiscoveryBehavior != RouterDiscoveryDisabled;
        Set.DadTransmits = interface_value(Row->DadTransmits, Current.DadTransmits, FALSE);
        Set.BaseReachableTime = interface_value(Row->BaseReachableTime, Current.BaseReachableTime, TRUE);
        Set.RetransmitTime = interface_value(Row->RetransmitTime, Current.RetransmitTime, TRUE);
        Set.SitePrefixLength = interface_value(Row->SitePrefixLength, Current.SitePrefixLength, FALSE);
        Set.PathMtuDiscoveryTimeout = interface_value(Row->PathMtuDiscoveryTimeout, Current.PathMtuDiscoveryTimeout, TRUE);
        Set.LinkLocalAddressTimeout = interface_value(Row->LinkLocalAddressTimeout, Current.LinkLocalAddressTimeout, FALSE);
        interface_zones(Row, &Current, Set.ZoneIndices);
        Set.Forwarding = interface_flag(Row->ForwardingEnabled, Current.ForwardingEnabled);
        Set.WeakHostSend = interface_flag(Row->WeakHostSend, Current.WeakHostSend);
        Set.WeakHostReceive = interface_flag(Row->WeakHostReceive, Current.WeakHostReceive);
        Set.Advertising = Advertising;
        Set.AdvertiseDefaultRoute = interface_flag(Row->AdvertiseDefaultRoute, Current.AdvertiseDefaultRoute);
        Set.DisableDefaultRoutes = interface_flag(Row->DisableDefaultRoutes, Current.DisableDefaultRoutes);
        Set.ManagedAddressConfiguration = Managed;
        Set.OtherStatefulConfiguration = Other;
        if (Set.SitePrefixLength > 128)
            return ERROR_INVALID_PARAMETER;
        Error = ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_INTERFACE, &Set, sizeof(Set)), ERROR_FILE_NOT_FOUND);
    }
    if (Error == NO_ERROR && Mtu != Current.NlMtu)
    {
        Error = ConvertInterfaceIndexToLuid(Index, &Luid);
        if (Error == NO_ERROR)
            Error = iphlpapi_set_ip_interface_mtu(Row->Family, Luid, Mtu);
    }
    if (Error == NO_ERROR)
        ConvertInterfaceIndexToLuid(Index, &Row->InterfaceLuid);
    return Error;
}

static DWORD fill_neighbor_set(IP6_NEIGHBOR_SET *Set, ULONG Operation, const MIB_IPNET_ROW2 *Row, NET_IFINDEX *Index)
{
    DWORD Error;

    if (!Row || (Row->Address.si_family != AF_INET && Row->Address.si_family != AF_INET6))
        return ERROR_INVALID_PARAMETER;
    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, Index);
    if (Error)
        return Error;
    if (Row->Address.si_family == AF_INET6 &&
        (IN6_IS_ADDR_UNSPECIFIED(&Row->Address.Ipv6.sin6_addr) || IN6_IS_ADDR_LOOPBACK(&Row->Address.Ipv6.sin6_addr)))
        return ERROR_INVALID_PARAMETER;

    memset(Set, 0, sizeof(*Set));
    Set->Operation = Operation;
    Set->Index = *Index;
    memcpy(Set->Address, &Row->Address.Ipv6.sin6_addr, sizeof(Set->Address));
    Set->PhysicalAddressLength = min(Row->PhysicalAddressLength, sizeof(Set->PhysicalAddress));
    memcpy(Set->PhysicalAddress, Row->PhysicalAddress, Set->PhysicalAddressLength);
    Set->Permanent = TRUE;
    return NO_ERROR;
}

/* Creates (1), changes (0) or deletes (3) the IPv4 neighbour entry for Address through NSI, as
   Windows does; tcpip makes created and changed entries permanent. */
static DWORD ip4_neighbour_write(DWORD Action, NET_IFINDEX Index, ULONG Address, const UCHAR *PhysicalAddress,
                                 ULONG PhysicalAddressLength)
{
    struct nsi_ipv4_neighbour_key Key;
    struct nsi_ip_neighbour_rw Rw;
    NET_LUID Luid;

    if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;
    memset(&Key, 0, sizeof(Key));
    Key.luid = Key.luid2 = Luid;
    Key.addr.S_un.S_addr = Address;
    if (Action == 3)
        return NsiSetAllParameters(1, 3, &NPI_MS_IPV4_MODULEID, NSI_IP_NEIGHBOUR_TABLE, &Key, sizeof(Key), NULL, 0);
    memset(&Rw, 0, sizeof(Rw));
    memcpy(Rw.phys_addr, PhysicalAddress, min(PhysicalAddressLength, sizeof(Rw.phys_addr)));
    return NsiSetAllParameters(1, Action, &NPI_MS_IPV4_MODULEID, NSI_IP_NEIGHBOUR_TABLE, &Key, sizeof(Key), &Rw, sizeof(Rw));
}

/* The legacy MIB_IPNETROW calls (iphlpapi_main.c), with the semantics Windows 11 26100 shows:
   - CreateIpNetEntry (Action 1) adds a permanent entry or replaces a dynamic one; on an entry
     that is already permanent it succeeds and leaves it as it is.
   - SetIpNetEntry with a static type (Action 0) changes an existing entry and fails with
     ERROR_NOT_FOUND on a missing one. With a dynamic type it leaves an existing entry alone and
     tries a delete of a missing one, succeeding either way. Other types are invalid.
   - DeleteIpNetEntry (Action 3) deletes the entry. */
DWORD iphlpapi_ip4_neighbour_write(DWORD Action, const MIB_IPNETROW *Row)
{
    MIB_IPNET_ROW2 Existing;
    DWORD Error;

    if (!Row)
        return ERROR_INVALID_PARAMETER;
    if (Action == 3)
        return ip4_neighbour_write(3, Row->dwIndex, Row->dwAddr, NULL, 0);
    if (Row->dwType != MIB_IPNET_TYPE_STATIC && Row->dwType != MIB_IPNET_TYPE_DYNAMIC)
        return ERROR_INVALID_PARAMETER;
    if (Row->dwPhysAddrLen == 0 || Row->dwPhysAddrLen > MAXLEN_PHYSADDR)
        return ERROR_INVALID_PARAMETER;
    if (Action == 1)
    {
        Error = ip4_neighbour_write(1, Row->dwIndex, Row->dwAddr, Row->bPhysAddr, Row->dwPhysAddrLen);
        return Error == ERROR_OBJECT_ALREADY_EXISTS ? NO_ERROR : Error;
    }
    if (Row->dwType == MIB_IPNET_TYPE_STATIC)
        return ip4_neighbour_write(0, Row->dwIndex, Row->dwAddr, Row->bPhysAddr, Row->dwPhysAddrLen);

    memset(&Existing, 0, sizeof(Existing));
    Existing.InterfaceIndex = Row->dwIndex;
    Existing.Address.Ipv4.sin_family = AF_INET;
    Existing.Address.Ipv4.sin_addr.s_addr = Row->dwAddr;
    if (GetIpNetEntry2(&Existing) == NO_ERROR)
        return NO_ERROR;
    Error = ip4_neighbour_write(3, Row->dwIndex, Row->dwAddr, NULL, 0);
    /* Only an interface that does not exist fails */
    return Error == ERROR_FILE_NOT_FOUND ? Error : NO_ERROR;
}

/* Empties the IPv4 neighbour table of one interface through NSI (action 4, keyed by the LUID) */
static DWORD ip4_neighbour_flush(NET_IFINDEX Index)
{
    NET_LUID Luid;

    if (ConvertInterfaceIndexToLuid(Index, &Luid) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;
    return NsiSetAllParameters(1, 4, &NPI_MS_IPV4_MODULEID, NSI_IP_NEIGHBOUR_TABLE, &Luid, sizeof(Luid), NULL, 0);
}

/* SetTcpEntry (iphlpapi_main.c), as on Windows 11 26100: only MIB_TCP_STATE_DELETE_TCB is
   accepted, and it becomes NSI action 2 on the TCP connection table, keyed by the local and
   remote addresses; a failed write (Windows 11 shows this for a caller without the privilege)
   comes back as ERROR_MR_MID_NOT_FOUND. */
DWORD iphlpapi_tcp_reset(const MIB_TCPROW *Row)
{
    struct nsi_tcp_conn_key Key;

    if (!Row || Row->dwState != MIB_TCP_STATE_DELETE_TCB)
        return ERROR_INVALID_PARAMETER;
    memset(&Key, 0, sizeof(Key));
    Key.local.Ipv4.sin_family = AF_INET;
    Key.local.Ipv4.sin_addr.s_addr = Row->dwLocalAddr;
    Key.local.Ipv4.sin_port = (USHORT)Row->dwLocalPort;
    Key.remote.Ipv4.sin_family = AF_INET;
    Key.remote.Ipv4.sin_addr.s_addr = Row->dwRemoteAddr;
    Key.remote.Ipv4.sin_port = (USHORT)Row->dwRemotePort;
    if (NsiSetAllParameters(1, 2, &NPI_MS_TCP_MODULEID, NSI_TCP_CONNECTION_TABLE, &Key, sizeof(Key), NULL, 0))
        return ERROR_MR_MID_NOT_FOUND;
    return NO_ERROR;
}

/* FlushIpNetTable (iphlpapi_main.c): permanent entries go too, as on Windows 11 */
DWORD iphlpapi_ip4_neighbour_flush(DWORD Index)
{
    return ip4_neighbour_flush(Index);
}

static BOOL neighbor_exists(const MIB_IPNET_ROW2 *Row, NET_IFINDEX Index)
{
    MIB_IPNET_ROW2 Existing = *Row;

    Existing.InterfaceLuid.Value = 0;
    Existing.InterfaceIndex = Index;
    return GetIpNetEntry2(&Existing) == NO_ERROR;
}

DWORD WINAPI CreateIpNetEntry2(const MIB_IPNET_ROW2 *Row)
{
    IP6_NEIGHBOR_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = fill_neighbor_set(&Set, Ip6SetAdd, Row, &Index);
    if (Error)
        return Error;
    if (Row->Address.si_family == AF_INET)
        return ip4_neighbour_write(1, Index, Row->Address.Ipv4.sin_addr.s_addr, Row->PhysicalAddress,
                                   Row->PhysicalAddressLength);
    if (IN6_IS_ADDR_MULTICAST(&Row->Address.Ipv6.sin6_addr))
        return NO_ERROR;
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_NEIGHBOR, &Set, sizeof(Set)), ERROR_FILE_NOT_FOUND);
}

DWORD WINAPI SetIpNetEntry2(PMIB_IPNET_ROW2 Row)
{
    IP6_NEIGHBOR_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = fill_neighbor_set(&Set, Ip6SetUpdate, Row, &Index);
    if (Error)
        return Error;
    if (Row->Address.si_family == AF_INET)
        return ip4_neighbour_write(0, Index, Row->Address.Ipv4.sin_addr.s_addr, Row->PhysicalAddress,
                                   Row->PhysicalAddressLength);
    if (IN6_IS_ADDR_MULTICAST(&Row->Address.Ipv6.sin6_addr))
        return neighbor_exists(Row, Index) ? NO_ERROR : ERROR_NOT_FOUND;
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_NEIGHBOR, &Set, sizeof(Set)), ERROR_NOT_FOUND);
}

DWORD WINAPI DeleteIpNetEntry2(const MIB_IPNET_ROW2 *Row)
{
    IP6_NEIGHBOR_SET Set;
    NET_IFINDEX Index;
    DWORD Error;

    TRACE("(%p)\n", Row);

    Error = fill_neighbor_set(&Set, Ip6SetDelete, Row, &Index);
    if (Error)
        return Error;
    if (Row->Address.si_family == AF_INET)
        return ip4_neighbour_write(3, Index, Row->Address.Ipv4.sin_addr.s_addr, NULL, 0);
    return ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_NEIGHBOR, &Set, sizeof(Set)), ERROR_NOT_FOUND);
}

DWORD WINAPI FlushIpNetTable2(ADDRESS_FAMILY Family, NET_IFINDEX InterfaceIndex)
{
    IP6_NEIGHBOR_SET Set;
    NET_LUID Luid;
    DWORD Error;

    TRACE("(%u %lu)\n", Family, InterfaceIndex);

    if (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6)
        return ERROR_INVALID_PARAMETER;
    if (InterfaceIndex && ConvertInterfaceIndexToLuid(InterfaceIndex, &Luid) != NO_ERROR)
        return ERROR_FILE_NOT_FOUND;

    if (Family != AF_INET6 && InterfaceIndex)
    {
        Error = ip4_neighbour_flush(InterfaceIndex);
        if (Error)
            return Error;
    }
    else if (Family != AF_INET6)
    {
        PMIB_IPNETTABLE Table = NULL;
        ULONG Size = 0, i, j;

        if (GetIpNetTable(NULL, &Size, FALSE) == ERROR_INSUFFICIENT_BUFFER && (Table = HeapAlloc(GetProcessHeap(), 0, Size)))
        {
            if (GetIpNetTable(Table, &Size, FALSE) == NO_ERROR)
            {
                for (i = 0; i < Table->dwNumEntries; i++)
                {
                    NET_IFINDEX Index = Table->table[i].dwIndex;

                    if (InterfaceIndex && Index != InterfaceIndex)
                        continue;
                    for (j = 0; j < i && Table->table[j].dwIndex != Index; j++);
                    if (j == i)
                        ip4_neighbour_flush(Index);
                }
            }
            HeapFree(GetProcessHeap(), 0, Table);
        }
    }
    if (Family == AF_INET)
        return NO_ERROR;

    memset(&Set, 0, sizeof(Set));
    Set.Operation = Ip6SetFlush;
    Set.Index = InterfaceIndex;
    Error = ip6_status_to_error(ip6_ioctl(IOCTL_IP6_SET_NEIGHBOR, &Set, sizeof(Set)), ERROR_FILE_NOT_FOUND);
    return Error;
}

static BOOL ip4_interface_info(NET_IFINDEX Index, IP4_INTERFACE_INFO *Info)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Ip");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE File;

    memset(Info, 0, sizeof(*Info));
    Info->Index = Index;
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenFile(&File, SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_SYNCHRONOUS_IO_NONALERT)))
        return FALSE;
    Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, IOCTL_IP_QUERY_INTERFACE, Info, sizeof(*Info),
                                   Info, sizeof(*Info));
    NtClose(File);
    return NT_SUCCESS(Status);
}

static BOOL ip6_interface_row(NET_IFINDEX Index, IP6_INTERFACE_ROW *Row)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Ip6");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    IP6_TABLE_HEADER *Header;
    const IP6_INTERFACE_ROW *Rows;
    ULONG Size = sizeof(IP6_TABLE_HEADER) + 32 * sizeof(IP6_INTERFACE_ROW), i;
    BOOL Found = FALSE;
    HANDLE File;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenFile(&File, SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               FILE_SYNCHRONOUS_IO_NONALERT)))
        return FALSE;
    Header = HeapAlloc(GetProcessHeap(), 0, Size);
    if (Header)
    {
        *(ULONG *)Header = Ip6TableInterfaces;
        if (NT_SUCCESS(NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, IOCTL_IP6_QUERY_TABLE, Header, sizeof(ULONG),
                                             Header, Size)))
        {
            Rows = (const IP6_INTERFACE_ROW *)(Header + 1);
            for (i = 0; i < Header->Count && !Found; i++)
            {
                if (Rows[i].Index != Index)
                    continue;
                *Row = Rows[i];
                Found = TRUE;
            }
        }
        HeapFree(GetProcessHeap(), 0, Header);
    }
    NtClose(File);
    return Found;
}

VOID ip_interface_extras(ADDRESS_FAMILY Family, MIB_IPINTERFACE_ROW *Row)
{
    IP6_INTERFACE_ROW Row6;
    IP4_INTERFACE_INFO Info4;

    Row->UseAutomaticMetric = TRUE;
    Row->UseNeighborUnreachabilityDetection = TRUE;
    Row->ManagedAddressConfigurationSupported = Family == AF_INET;
    Row->OtherStatefulConfigurationSupported = Family == AF_INET;
    Row->ForwardingEnabled = FALSE;
    Row->WeakHostSend = FALSE;
    Row->WeakHostReceive = FALSE;
    Row->AdvertisingEnabled = FALSE;
    Row->AdvertiseDefaultRoute = FALSE;
    Row->DisableDefaultRoutes = FALSE;
    if (Family == AF_INET6 && ip6_interface_row(Row->InterfaceIndex, &Row6))
    {
        Row->UseAutomaticMetric = Row6.UseAutomaticMetric;
        Row->ManagedAddressConfigurationSupported = Row6.ManagedAddressConfiguration;
        Row->OtherStatefulConfigurationSupported = Row6.OtherStatefulConfiguration;
        Row->ForwardingEnabled = Row6.Forwarding;
        Row->WeakHostSend = Row6.WeakHostSend;
        Row->WeakHostReceive = Row6.WeakHostReceive;
        Row->AdvertisingEnabled = Row6.Advertising;
        Row->AdvertiseDefaultRoute = Row6.AdvertiseDefaultRoute;
        Row->DisableDefaultRoutes = Row6.DisableDefaultRoutes;
    }
    else if (Family == AF_INET && ip4_interface_info(Row->InterfaceIndex, &Info4))
    {
        Row->UseAutomaticMetric = Info4.UseAutomaticMetric;
        Row->ManagedAddressConfigurationSupported = TRUE;
        Row->OtherStatefulConfigurationSupported = TRUE;
        Row->ForwardingEnabled = Info4.Forwarding;
        Row->WeakHostSend = Info4.WeakHostSend;
        Row->WeakHostReceive = Info4.WeakHostReceive;
        Row->AdvertisingEnabled = FALSE;
        Row->AdvertiseDefaultRoute = Info4.AdvertiseDefaultRoute;
        Row->DisableDefaultRoutes = Info4.DisableDefaultRoutes;
    }
}

static NTSTATUS path_device_ioctl(ADDRESS_FAMILY Family, ULONG Code, PVOID Output, ULONG OutputLength)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE File;

    RtlInitUnicodeString(&Name, Family == AF_INET6 ? L"\\Device\\Ip6" : L"\\Device\\Ip");
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    /* Flushing the paths changes the stack and needs write access; a query does not */
    Status = NtOpenFile(&File, (Code == IOCTL_IP_FLUSH_PATHS ? FILE_WRITE_DATA : 0) | SYNCHRONIZE,
                        &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtDeviceIoControlFile(File, NULL, NULL, NULL, &Iosb, Code, NULL, 0, Output, OutputLength);
    NtClose(File);
    return Status;
}

static DWORD path_query(ADDRESS_FAMILY Family, IP_PATH_TABLE **Result)
{
    ULONG Capacity = 64, Size;
    IP_PATH_TABLE *Table;
    NTSTATUS Status;

    for (;;)
    {
        Size = FIELD_OFFSET(IP_PATH_TABLE, Rows) + Capacity * sizeof(IP_PATH_ROW);
        Table = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
        if (!Table)
            return ERROR_NOT_ENOUGH_MEMORY;
        Status = path_device_ioctl(Family, IOCTL_IP_QUERY_PATHS, Table, Size);
        if (Status != STATUS_BUFFER_OVERFLOW)
            break;
        Capacity = Table->NumEntries + 16;
        HeapFree(GetProcessHeap(), 0, Table);
    }
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Table);
        return RtlNtStatusToDosError(Status);
    }
    *Result = Table;
    return NO_ERROR;
}

static VOID path_address(ADDRESS_FAMILY Family, const UCHAR *Address, SOCKADDR_INET *Result)
{
    memset(Result, 0, sizeof(*Result));
    Result->si_family = Family;
    if (Family == AF_INET6)
        memcpy(&Result->Ipv6.sin6_addr, Address, sizeof(IN6_ADDR));
    else
        memcpy(&Result->Ipv4.sin_addr, Address, sizeof(IN_ADDR));
}

static VOID path_row(ADDRESS_FAMILY Family, const IP_PATH_ROW *Path, MIB_IPPATH_ROW *Row)
{
    memset(Row, 0, sizeof(*Row));
    path_address(Family, Path->Source, &Row->Source);
    path_address(Family, Path->Destination, &Row->Destination);
    path_address(Family, Path->NextHop, &Row->CurrentNextHop);
    Row->InterfaceIndex = Path->Index;
    ConvertInterfaceIndexToLuid(Path->Index, &Row->InterfaceLuid);
    Row->PathMtu = Path->PathMtu;
    Row->RttMean = 3000;
    Row->RttDeviation = 0;
    Row->LastReachable = Path->LastReachable;
    Row->IsReachable = Path->IsReachable;
    Row->LinkTransmitSpeed = Path->LinkSpeed;
    Row->LinkReceiveSpeed = Path->LinkSpeed;
}

DWORD WINAPI GetIpPathTable(ADDRESS_FAMILY Family, PMIB_IPPATH_TABLE *Table)
{
    static const ADDRESS_FAMILY Families[] = { AF_INET, AF_INET6 };
    IP_PATH_TABLE *Paths[ARRAYSIZE(Families)] = { NULL };
    MIB_IPPATH_TABLE *Result;
    ULONG Count = 0, i, j;
    DWORD Error = NO_ERROR;

    TRACE("(%u %p)\n", Family, Table);

    if (!Table || (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    for (i = 0; i < ARRAYSIZE(Families) && !Error; i++)
    {
        if (Family != AF_UNSPEC && Family != Families[i])
            continue;
        Error = path_query(Families[i], &Paths[i]);
        if (!Error)
            Count += Paths[i]->NumEntries;
    }
    if (!Error)
    {
        Result = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(MIB_IPPATH_TABLE, Table[Count]));
        if (Result)
        {
            for (i = 0; i < ARRAYSIZE(Families); i++)
            {
                for (j = 0; Paths[i] && j < Paths[i]->NumEntries; j++)
                    path_row(Families[i], &Paths[i]->Rows[j], &Result->Table[Result->NumEntries++]);
            }
            *Table = Result;
        }
        else
            Error = ERROR_NOT_ENOUGH_MEMORY;
    }
    for (i = 0; i < ARRAYSIZE(Families); i++)
        HeapFree(GetProcessHeap(), 0, Paths[i]);
    return Error;
}

DWORD WINAPI GetIpPathEntry(PMIB_IPPATH_ROW Row)
{
    ADDRESS_FAMILY Family;
    IP_PATH_TABLE *Paths;
    NET_IFINDEX Index;
    DWORD Error;
    ULONG i;

    TRACE("(%p)\n", Row);

    if (!Row)
        return ERROR_INVALID_PARAMETER;
    Family = Row->Destination.si_family;
    if ((Family != AF_INET && Family != AF_INET6) || (!Row->InterfaceLuid.Value && !Row->InterfaceIndex))
        return ERROR_INVALID_PARAMETER;
    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, &Index);
    if (Error)
        return Error;
    if (Row->Source.si_family != AF_UNSPEC)
        return ERROR_NOT_FOUND;
    Error = path_query(Family, &Paths);
    if (Error)
        return Error;
    Error = ERROR_NOT_FOUND;
    for (i = 0; i < Paths->NumEntries; i++)
    {
        const IP_PATH_ROW *Path = &Paths->Rows[i];
        BOOL Same = Family == AF_INET6 ?
                    !memcmp(Path->Destination, &Row->Destination.Ipv6.sin6_addr, sizeof(IN6_ADDR)) :
                    !memcmp(Path->Destination, &Row->Destination.Ipv4.sin_addr, sizeof(IN_ADDR));

        if (Path->Index == Index && Same)
        {
            path_row(Family, Path, Row);
            Error = NO_ERROR;
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Paths);
    return Error;
}

static DWORD group_query(ADDRESS_FAMILY Family, IP_GROUP_TABLE **Result)
{
    ULONG Capacity = 32, Size;
    IP_GROUP_TABLE *Table;
    NTSTATUS Status;

    for (;;)
    {
        Size = FIELD_OFFSET(IP_GROUP_TABLE, Rows) + Capacity * sizeof(IP_GROUP_ROW);
        Table = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
        if (!Table)
            return ERROR_NOT_ENOUGH_MEMORY;
        Status = path_device_ioctl(Family, IOCTL_IP_QUERY_GROUPS, Table, Size);
        if (Status != STATUS_BUFFER_OVERFLOW)
            break;
        Capacity = Table->NumEntries + 16;
        HeapFree(GetProcessHeap(), 0, Table);
    }
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Table);
        return RtlNtStatusToDosError(Status);
    }
    *Result = Table;
    return NO_ERROR;
}

static ULONG group_scope_level(ADDRESS_FAMILY Family, const UCHAR *Group)
{
    if (Family == AF_INET6)
        return Group[1] & 0x0F;
    if (Group[0] == 224 && Group[1] == 0 && Group[2] == 0)
        return ScopeLevelLink;
    if (Group[0] == 239 && Group[1] == 255)
        return ScopeLevelSite;
    if (Group[0] == 239 && (Group[1] & 0xFC) == 192)
        return ScopeLevelOrganization;
    return ScopeLevelGlobal;
}

/* The zone of an interface-local or link-local group is the interface
 * itself; a wider scope takes the interface's zone for that level. */
static ULONG group_zone(ADDRESS_FAMILY Family, NET_IFINDEX Index, ULONG Level)
{
    MIB_IPINTERFACE_ROW Interface;

    if (Level <= ScopeLevelLink)
        return Index;
    memset(&Interface, 0, sizeof(Interface));
    Interface.Family = Family;
    Interface.InterfaceIndex = Index;
    if (Level < ScopeLevelCount && GetIpInterfaceEntry(&Interface) == NO_ERROR && Interface.ZoneIndices[Level])
        return Interface.ZoneIndices[Level];
    return Level >= ScopeLevelGlobal ? 0 : 1;
}

static VOID group_row(ADDRESS_FAMILY Family, const IP_GROUP_ROW *Group, MIB_MULTICASTIPADDRESS_ROW *Row)
{
    memset(Row, 0, sizeof(*Row));
    path_address(Family, Group->Group, &Row->Address);
    Row->InterfaceIndex = Group->Index;
    ConvertInterfaceIndexToLuid(Group->Index, &Row->InterfaceLuid);
    Row->ScopeId.Value = group_zone(Family, Group->Index, group_scope_level(Family, Group->Group));
    if (Family == AF_INET6)
        Row->Address.Ipv6.sin6_scope_id = Row->ScopeId.Value;
}

DWORD WINAPI GetMulticastIpAddressTable(ADDRESS_FAMILY Family, PMIB_MULTICASTIPADDRESS_TABLE *Table)
{
    static const ADDRESS_FAMILY Families[] = { AF_INET, AF_INET6 };
    IP_GROUP_TABLE *Groups[ARRAYSIZE(Families)] = { NULL };
    MIB_MULTICASTIPADDRESS_TABLE *Result;
    ULONG Count = 0, i, j;
    DWORD Error = NO_ERROR;

    TRACE("(%u %p)\n", Family, Table);

    if (!Table || (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6))
        return ERROR_INVALID_PARAMETER;

    for (i = 0; i < ARRAYSIZE(Families) && !Error; i++)
    {
        if (Family != AF_UNSPEC && Family != Families[i])
            continue;
        Error = group_query(Families[i], &Groups[i]);
        if (!Error)
            Count += Groups[i]->NumEntries;
    }
    if (!Error)
    {
        Result = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(MIB_MULTICASTIPADDRESS_TABLE, Table[Count]));
        if (Result)
        {
            for (i = 0; i < ARRAYSIZE(Families); i++)
            {
                for (j = 0; Groups[i] && j < Groups[i]->NumEntries; j++)
                    group_row(Families[i], &Groups[i]->Rows[j], &Result->Table[Result->NumEntries++]);
            }
            *Table = Result;
        }
        else
            Error = ERROR_NOT_ENOUGH_MEMORY;
    }
    for (i = 0; i < ARRAYSIZE(Families); i++)
        HeapFree(GetProcessHeap(), 0, Groups[i]);
    return Error;
}

DWORD WINAPI GetMulticastIpAddressEntry(PMIB_MULTICASTIPADDRESS_ROW Row)
{
    ADDRESS_FAMILY Family;
    IP_GROUP_TABLE *Groups;
    NET_IFINDEX Index;
    DWORD Error;
    ULONG i;

    TRACE("(%p)\n", Row);

    if (!Row)
        return ERROR_INVALID_PARAMETER;
    Family = Row->Address.si_family;
    if (Family != AF_INET && Family != AF_INET6)
        return ERROR_INVALID_PARAMETER;
    Error = resolve_interface(&Row->InterfaceLuid, Row->InterfaceIndex, &Index);
    if (Error)
        return Error;
    Error = group_query(Family, &Groups);
    if (Error)
        return Error;
    Error = ERROR_NOT_FOUND;
    for (i = 0; i < Groups->NumEntries; i++)
    {
        const IP_GROUP_ROW *Group = &Groups->Rows[i];
        BOOL Same = Family == AF_INET6 ?
                    !memcmp(Group->Group, &Row->Address.Ipv6.sin6_addr, sizeof(IN6_ADDR)) :
                    !memcmp(Group->Group, &Row->Address.Ipv4.sin_addr, sizeof(IN_ADDR));

        if (Group->Index == Index && Same)
        {
            group_row(Family, Group, Row);
            Error = NO_ERROR;
            break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Groups);
    return Error;
}

DWORD WINAPI FlushIpPathTable(ADDRESS_FAMILY Family)
{
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("(%u)\n", Family);

    if (Family != AF_UNSPEC && Family != AF_INET && Family != AF_INET6)
        return ERROR_INVALID_PARAMETER;
    if (Family != AF_INET6)
        Status = path_device_ioctl(AF_INET, IOCTL_IP_FLUSH_PATHS, NULL, 0);
    if (NT_SUCCESS(Status) && Family != AF_INET)
        Status = path_device_ioctl(AF_INET6, IOCTL_IP_FLUSH_PATHS, NULL, 0);
    return NT_SUCCESS(Status) ? NO_ERROR : RtlNtStatusToDosError(Status);
}
