/*
 * PROJECT:     LiberNT Network Store Interface
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Registry-held interface fields added to rows from \\Device\\Nsi
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "winsock2.h"
#include "winternl.h"
#include "ws2ipdef.h"
#include "iphlpapi.h"
#include "netioapi.h"
#include "iptypes.h"
#include "netiodef.h"
#include "ipifcons.h"
#include "wine/nsi.h"
#include "wine/debug.h"

#include <stdio.h>
#include <time.h>

#include "nsi_overlay.h"

static BOOL module_equal(const NPI_MODULEID *left, const NPI_MODULEID *right)
{
    if (left->Type != right->Type) return FALSE;
    if (left->Type == MIT_GUID) return !memcmp(&left->Guid, &right->Guid, sizeof(left->Guid));
    if (left->Type == MIT_IF_LUID) return !memcmp(&left->IfLuid, &right->IfLuid, sizeof(left->IfLuid));
    return FALSE;
}

static void init_counted_string_w(IF_COUNTED_STRING *string, const WCHAR *source)
{
    size_t length = wcslen(source);

    if (length >= ARRAY_SIZE(string->String)) length = ARRAY_SIZE(string->String) - 1;
    memset(string, 0, sizeof(*string));
    memcpy(string->String, source, length * sizeof(WCHAR));
    string->Length = (USHORT)(length * sizeof(WCHAR));
}

static void guid_text(const GUID *guid, WCHAR *text, size_t count)
{
    _snwprintf(text, count, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", guid->Data1, guid->Data2,
               guid->Data3, guid->Data4[0], guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4],
               guid->Data4[5], guid->Data4[6], guid->Data4[7]);
    text[count - 1] = 0;
}

static BOOL interface_alias(const GUID *guid, WCHAR *alias, DWORD size)
{
    WCHAR id[40], path[MAX_PATH];

    guid_text(guid, id, ARRAY_SIZE(id));
    _snwprintf(path, ARRAY_SIZE(path),
               L"SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}\\%s\\Connection", id);
    path[ARRAY_SIZE(path) - 1] = 0;
    return !RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Name", RRF_RT_REG_SZ, NULL, alias, &size) && alias[0];
}

static BOOL interface_description(const GUID *guid, WCHAR *description, DWORD size)
{
    WCHAR id[40], name[64], instance[40];
    DWORD index, length, instance_size;
    BOOL found = FALSE;
    HKEY key;

    guid_text(guid, id, ARRAY_SIZE(id));
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E972-E325-11CE-BFC1-08002BE10318}",
                      0, KEY_READ, &key))
        return FALSE;
    for (index = 0, length = ARRAY_SIZE(name); !RegEnumKeyExW(key, index, name, &length, NULL, NULL, NULL, NULL);
         index++, length = ARRAY_SIZE(name))
    {
        instance_size = sizeof(instance);
        if (!RegGetValueW(key, name, L"NetCfgInstanceId", RRF_RT_REG_SZ, NULL, instance, &instance_size) &&
            !_wcsicmp(instance, id))
        {
            found = !RegGetValueW(key, name, L"DriverDesc", RRF_RT_REG_SZ, NULL, description, &size) && description[0];
            break;
        }
    }
    RegCloseKey(key);
    return found;
}

/* The adapter GUID of an interface, read from the store without the overlay. */
static BOOL interface_guid_from_luid(const NET_LUID *luid, GUID *guid)
{
    struct nsi_get_all_parameters_ex get;
    struct nsi_ndis_ifinfo_static stat;

    memset(&get, 0, sizeof(get));
    get.module = &NPI_MS_NDIS_MODULEID;
    get.table = NSI_NDIS_IFINFO_TABLE;
    get.key = luid;
    get.key_size = sizeof(*luid);
    get.static_data = &stat;
    get.static_size = sizeof(stat);
    if (nsi_device_get_all_parameters(&get)) return FALSE;
    *guid = stat.if_guid;
    return TRUE;
}

static BOOL read_ipv4_value(HKEY key, const WCHAR *name, DWORD address)
{
    WCHAR text[16];
    DWORD size = sizeof(text);
    const WCHAR *end;
    IN_ADDR value;

    return !RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, text, &size) &&
           !RtlIpv4StringToAddressW(text, TRUE, &end, &value) && value.S_un.S_addr == address;
}

/* DHCP and autoconfiguration leases are kept by dhcpcsvc in the Tcpip interface key. */
static void ipv4_unicast_origin(const NET_LUID *luid, DWORD address, struct nsi_ip_unicast_rw *rw)
{
    WCHAR id[40], path[MAX_PATH];
    DWORD enabled = 0, expiry = 0, size;
    HKEY key;
    GUID guid;
    time_t now;

    /* The lifetimes are deliberately left as the provider reported them. This
     * overlay exists for what the provider cannot see, which is the DHCP state
     * in the registry below; the address's own lifetimes are the one thing it
     * does know, and overwriting them here reported every address as never
     * expiring however long a lifetime it had been given. */
    rw->prefix_origin = IpPrefixOriginManual;
    rw->suffix_origin = IpSuffixOriginManual;

    if (luid->Info.IfType == IF_TYPE_SOFTWARE_LOOPBACK)
    {
        rw->prefix_origin = IpPrefixOriginWellKnown;
        rw->suffix_origin = IpSuffixOriginWellKnown;
        return;
    }
    if (!interface_guid_from_luid(luid, &guid)) return;
    guid_text(&guid, id, ARRAY_SIZE(id));
    _snwprintf(path, ARRAY_SIZE(path), L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces\\%s", id);
    path[ARRAY_SIZE(path) - 1] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key)) return;

    size = sizeof(enabled);
    if (!RegGetValueW(key, NULL, L"EnableDHCP", RRF_RT_REG_DWORD, NULL, &enabled, &size) && enabled)
    {
        if (read_ipv4_value(key, L"IPAutoconfigurationAddress", address))
        {
            rw->prefix_origin = IpPrefixOriginWellKnown;
            rw->suffix_origin = IpSuffixOriginLinkLayerAddress;
        }
        else if (read_ipv4_value(key, L"DhcpIPAddress", address))
        {
            rw->prefix_origin = IpPrefixOriginDhcp;
            rw->suffix_origin = IpSuffixOriginDhcp;
            size = sizeof(expiry);
            if (!RegGetValueW(key, NULL, L"LeaseTerminatesTime", RRF_RT_REG_DWORD, NULL, &expiry, &size))
            {
                now = time(NULL);
                rw->valid_lifetime = rw->preferred_lifetime = (time_t)expiry > now ? (UINT)((time_t)expiry - now) : 0;
            }
        }
    }
    RegCloseKey(key);
}

void nsi_overlay_rows(const NPI_MODULEID *module, UINT table, const void *key_data, void *rw_data, void *static_data, UINT count)
{
    struct nsi_ndis_ifinfo_rw *rw = rw_data;
    struct nsi_ndis_ifinfo_static *stat = static_data;
    WCHAR text[IF_MAX_STRING_SIZE + 1];
    UINT i;

    if (module_equal(module, &NPI_MS_IPV4_MODULEID) && table == NSI_IP_UNICAST_TABLE)
    {
        const struct nsi_ipv4_unicast_key *keys = key_data;
        struct nsi_ip_unicast_rw *unicast = rw_data;

        if (!keys || !unicast) return;
        for (i = 0; i < count; i++)
            ipv4_unicast_origin(&keys[i].luid, keys[i].addr.S_un.S_addr, &unicast[i]);
        return;
    }
    if (!module_equal(module, &NPI_MS_NDIS_MODULEID) || table != NSI_NDIS_IFINFO_TABLE || (!rw && !stat)) return;
    for (i = 0; i < count; i++)
    {
        const GUID *guid = rw ? &rw[i].network_guid : &stat[i].if_guid;

        if (rw && interface_alias(guid, text, sizeof(text))) init_counted_string_w(&rw[i].alias, text);
        if (stat && interface_description(guid, text, sizeof(text))) init_counted_string_w(&stat[i].descr, text);
    }
}

BOOL nsi_overlay_parameter_needs_overlay(const struct nsi_get_parameter_ex *params)
{
    if (module_equal(params->module, &NPI_MS_IPV4_MODULEID))
        return params->table == NSI_IP_UNICAST_TABLE && params->param_type == NSI_PARAM_TYPE_RW;
    return module_equal(params->module, &NPI_MS_NDIS_MODULEID) && params->table == NSI_NDIS_IFINFO_TABLE &&
           (params->param_type == NSI_PARAM_TYPE_RW || params->param_type == NSI_PARAM_TYPE_STATIC);
}

/* Only the tables nsi_overlay_parameter_needs_overlay accepts reach this point. */
static UINT overlay_block_size(const struct nsi_get_parameter_ex *params, UINT *key_size)
{
    if (module_equal(params->module, &NPI_MS_IPV4_MODULEID) && params->table == NSI_IP_UNICAST_TABLE &&
        params->param_type == NSI_PARAM_TYPE_RW)
    {
        *key_size = sizeof(struct nsi_ipv4_unicast_key);
        return sizeof(struct nsi_ip_unicast_rw);
    }
    if (module_equal(params->module, &NPI_MS_NDIS_MODULEID) && params->table == NSI_NDIS_IFINFO_TABLE)
    {
        *key_size = sizeof(NET_LUID);
        if (params->param_type == NSI_PARAM_TYPE_RW) return sizeof(struct nsi_ndis_ifinfo_rw);
        if (params->param_type == NSI_PARAM_TYPE_STATIC) return sizeof(struct nsi_ndis_ifinfo_static);
    }
    return 0;
}

DWORD nsi_overlay_get_parameter(struct nsi_get_parameter_ex *params)
{
    struct nsi_get_all_parameters_ex get;
    BYTE *block;
    UINT size, key_size = 0;
    DWORD error;

    if (!params || !params->module) return ERROR_INVALID_PARAMETER;
    size = overlay_block_size(params, &key_size);
    if (!size || params->key_size != key_size || !params->key) return ERROR_INVALID_PARAMETER;
    if (!params->data || params->data_offset > size || params->data_size > size - params->data_offset) return ERROR_INVALID_PARAMETER;
    if (!(block = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size))) return ERROR_OUTOFMEMORY;
    memset(&get, 0, sizeof(get));
    get.module = params->module;
    get.table = params->table;
    get.first_arg = params->first_arg;
    get.key = params->key;
    get.key_size = params->key_size;
    if (params->param_type == NSI_PARAM_TYPE_RW)
    {
        get.rw_data = block;
        get.rw_size = size;
    }
    else
    {
        get.static_data = block;
        get.static_size = size;
    }
    error = NsiGetAllParametersEx(&get);
    if (!error) memcpy(params->data, block + params->data_offset, params->data_size);
    HeapFree(GetProcessHeap(), 0, block);
    return error;
}
