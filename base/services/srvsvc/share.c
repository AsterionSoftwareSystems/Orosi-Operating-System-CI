/*
 * PROJECT:     Orosi Server Service
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Share database: NetrShareEnum/GetInfo/Add/SetInfo/Del
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Shares live where Windows keeps them: one REG_MULTI_SZ per share under
 * LanmanServer\Shares ("ShareName=", "Path=", "Type=", "Remark=", "Permissions=",
 * "MaxUses=", "CSCFlags=") and the share's security descriptor as REG_BINARY
 * under Shares\Security. IPC$ exists whenever the service runs. The
 * administrative disk shares belong to an SMB server, which Orosi does not have yet.
 */

#include "precomp.h"

#include <stdlib.h>
#include <wchar.h>
#include <lmerr.h>

NTSYSAPI BOOLEAN NTAPI RtlValidRelativeSecurityDescriptor(PSECURITY_DESCRIPTOR, ULONG, SECURITY_INFORMATION);

WINE_DEFAULT_DEBUG_CHANNEL(srvsvc);

#define STYPE_DISKTREE  0
#define STYPE_PRINTQ    1
#define STYPE_DEVICE    2
#define STYPE_IPC       3
#define STYPE_MASK      0x000000FF
#define STYPE_TEMPORARY 0x40000000
#define STYPE_SPECIAL   0x80000000

#define SHARE_NETNAME_PARMNUM 1
#define SHARE_TYPE_PARMNUM    3
#define SHARE_REMARK_PARMNUM  4
#define SHARE_MAX_USES_PARMNUM 6
#define SHARE_PATH_PARMNUM    8

#define SHARES_KEY L"SYSTEM\\CurrentControlSet\\Services\\LanmanServer\\Shares"
#define SECURITY_KEY SHARES_KEY L"\\Security"

#ifndef MAX_PREFERRED_LENGTH
#define MAX_PREFERRED_LENGTH ((DWORD)-1)
#endif
#define NNLEN 80
#define MAXCOMMENTSZ 256
#ifndef CSC_MASK
#define CSC_MASK 0x30 /* the offline-settings bits of SHARE_INFO_1005 (lmshare.h on Windows) */
#endif

struct share
{
    WCHAR *name;
    WCHAR *path;
    WCHAR *remark;
    DWORD type;
    DWORD permissions;
    DWORD max_uses;
    DWORD csc_flags; /* offline settings (SHARE_INFO_1005), stored as CSCFlags= like Windows */
    BYTE *sd;
    DWORD sd_size;
};

static CRITICAL_SECTION share_cs;
static CRITICAL_SECTION_DEBUG share_cs_debug =
{
    0, 0, &share_cs,
    { &share_cs_debug.ProcessLocksList, &share_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": share_cs") }
};
static CRITICAL_SECTION share_cs = { &share_cs_debug, -1, 0, 0, 0, 0 };

static WCHAR *heap_strdup( const WCHAR *str )
{
    WCHAR *ret;
    if (!str) str = L"";
    if ((ret = malloc( (wcslen( str ) + 1) * sizeof(WCHAR) ))) wcscpy( ret, str );
    return ret;
}

static WCHAR *rpc_strdup( const WCHAR *str )
{
    WCHAR *ret;
    if (!str) return NULL;
    if ((ret = midl_user_allocate( (wcslen( str ) + 1) * sizeof(WCHAR) ))) wcscpy( ret, str );
    return ret;
}

static void free_share( struct share *share )
{
    free( share->name );
    free( share->path );
    free( share->remark );
    free( share->sd );
    memset( share, 0, sizeof(*share) );
}

static void free_shares( struct share *shares, DWORD count )
{
    DWORD i;
    for (i = 0; i < count; i++) free_share( &shares[i] );
    free( shares );
}

/* "Key=value" lines of a share value */
static const WCHAR *field( const WCHAR *multi, const WCHAR *key )
{
    size_t len = wcslen( key );
    for (; *multi; multi += wcslen( multi ) + 1)
        if (!_wcsnicmp( multi, key, len ) && multi[len] == '=') return multi + len + 1;
    return NULL;
}

static DWORD field_dword( const WCHAR *multi, const WCHAR *key, DWORD def )
{
    const WCHAR *value = field( multi, key );
    return value ? wcstoul( value, NULL, 10 ) : def;
}

static BOOL load_share( HKEY key, HKEY security, const WCHAR *name, struct share *share )
{
    DWORD size = 0, type;
    WCHAR *multi;

    memset( share, 0, sizeof(*share) );
    if (RegQueryValueExW( key, name, NULL, &type, NULL, &size ) || type != REG_MULTI_SZ) return FALSE;
    if (!(multi = calloc( 1, size + 2 * sizeof(WCHAR) ))) return FALSE;
    if (RegQueryValueExW( key, name, NULL, NULL, (BYTE *)multi, &size ))
    {
        free( multi );
        return FALSE;
    }
    share->name = heap_strdup( name );
    share->path = heap_strdup( field( multi, L"Path" ) );
    share->remark = heap_strdup( field( multi, L"Remark" ) );
    share->type = field_dword( multi, L"Type", STYPE_DISKTREE );
    share->permissions = field_dword( multi, L"Permissions", 0 );
    share->max_uses = field_dword( multi, L"MaxUses", (DWORD)-1 );
    share->csc_flags = field_dword( multi, L"CSCFlags", 0 );
    free( multi );

    if (security && !RegQueryValueExW( security, name, NULL, &type, NULL, &share->sd_size ) && type == REG_BINARY &&
        share->sd_size && (share->sd = malloc( share->sd_size )) &&
        RegQueryValueExW( security, name, NULL, NULL, share->sd, &share->sd_size ))
    {
        free( share->sd );
        share->sd = NULL;
        share->sd_size = 0;
    }
    if (!share->name || !share->path || !share->remark)
    {
        free_share( share );
        return FALSE;
    }
    return TRUE;
}

static int compare_shares( const void *a, const void *b )
{
    return _wcsicmp( ((const struct share *)a)->name, ((const struct share *)b)->name );
}

/* One of the built-in shares: a drive share (C$), IPC$ or ADMIN$ */
static BOOL add_special( struct share *share, const WCHAR *name, const WCHAR *path, const WCHAR *remark, DWORD type )
{
    share->name = heap_strdup( name );
    share->path = heap_strdup( path );
    share->remark = heap_strdup( remark );
    share->type = type | STYPE_SPECIAL;
    share->max_uses = (DWORD)-1;
    return share->name && share->path && share->remark;
}

/* The built-in shares in the order Windows lists them, then every stored share in name order; caller holds share_cs */
static DWORD load_shares( struct share **out, DWORD *count )
{
    WCHAR name[NNLEN + 2];
    struct share *shares, *bigger;
    DWORD capacity = 48, index, len, special, drives, letter;
    WCHAR dname[4], dpath[4], windir[MAX_PATH];
    HKEY key = NULL, security = NULL;

    *out = NULL;
    *count = 0;
    if (!(shares = calloc( capacity, sizeof(*shares) ))) return ERROR_NOT_ENOUGH_MEMORY;

    drives = GetLogicalDrives();
    for (letter = 0; letter < 26; letter++)
    {
        if (!(drives & (1u << letter))) continue;
        dname[0] = dpath[0] = L'A' + letter;
        dname[1] = L'$';
        dname[2] = 0;
        dpath[1] = L':';
        dpath[2] = L'\\';
        dpath[3] = 0;
        if (GetDriveTypeW( dpath ) != DRIVE_FIXED) continue;
        add_special( &shares[(*count)++], dname, dpath, L"Default share", STYPE_DISKTREE );
    }
    add_special( &shares[(*count)++], L"IPC$", L"", L"Remote IPC", STYPE_IPC );
    if (!GetWindowsDirectoryW( windir, ARRAYSIZE(windir) )) windir[0] = 0;
    add_special( &shares[(*count)++], L"ADMIN$", windir, L"Remote Admin", STYPE_DISKTREE );
    special = *count;

    if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, SHARES_KEY, 0, KEY_READ, &key ))
    {
        RegOpenKeyExW( HKEY_LOCAL_MACHINE, SECURITY_KEY, 0, KEY_READ, &security );
        for (index = 0; ; index++)
        {
            len = ARRAYSIZE(name);
            if (RegEnumValueW( key, index, name, &len, NULL, NULL, NULL, NULL ) == ERROR_NO_MORE_ITEMS) break;
            if (!_wcsicmp( name, L"IPC$" ) || !_wcsicmp( name, L"ADMIN$" ) || (name[1] == L'$' && !name[2])) continue;
            if (*count == capacity)
            {
                if (!(bigger = realloc( shares, capacity * 2 * sizeof(*shares) ))) break;
                shares = bigger;
                memset( shares + capacity, 0, capacity * sizeof(*shares) );
                capacity *= 2;
            }
            if (load_share( key, security, name, &shares[*count] )) (*count)++;
        }
        if (security) RegCloseKey( security );
        RegCloseKey( key );
    }
    qsort( shares + special, *count - special, sizeof(*shares), compare_shares );
    *out = shares;
    return ERROR_SUCCESS;
}

static struct share *find_share( struct share *shares, DWORD count, const WCHAR *name )
{
    DWORD i;
    for (i = 0; i < count; i++) if (!_wcsicmp( shares[i].name, name )) return &shares[i];
    return NULL;
}

static DWORD save_share( const struct share *share )
{
    WCHAR *multi, *p;
    size_t len;
    HKEY key, security;
    DWORD ret;

    len = wcslen( share->name ) + wcslen( share->path ) + wcslen( share->remark ) + 160;
    if (!(multi = calloc( len, sizeof(WCHAR) ))) return ERROR_NOT_ENOUGH_MEMORY;
    p = multi;
    p += _snwprintf( p, len - (p - multi), L"CSCFlags=%lu", share->csc_flags ) + 1;
    p += _snwprintf( p, len - (p - multi), L"MaxUses=%lu", share->max_uses ) + 1;
    p += _snwprintf( p, len - (p - multi), L"Path=%s", share->path ) + 1;
    p += _snwprintf( p, len - (p - multi), L"Permissions=%lu", share->permissions ) + 1;
    p += _snwprintf( p, len - (p - multi), L"Remark=%s", share->remark ) + 1;
    p += _snwprintf( p, len - (p - multi), L"ShareName=%s", share->name ) + 1;
    p += _snwprintf( p, len - (p - multi), L"Type=%lu", share->type ) + 1;
    *p++ = 0;

    ret = RegCreateKeyExW( HKEY_LOCAL_MACHINE, SHARES_KEY, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL );
    if (!ret)
    {
        ret = RegSetValueExW( key, share->name, 0, REG_MULTI_SZ, (BYTE *)multi, (DWORD)((p - multi) * sizeof(WCHAR)) );
        RegCloseKey( key );
    }
    if (!ret && !RegCreateKeyExW( HKEY_LOCAL_MACHINE, SECURITY_KEY, 0, NULL, 0, KEY_WRITE, NULL, &security, NULL ))
    {
        if (share->sd) RegSetValueExW( security, share->name, 0, REG_BINARY, share->sd, share->sd_size );
        else RegDeleteValueW( security, share->name );
        RegCloseKey( security );
    }
    free( multi );
    return ret;
}

static DWORD delete_share( const WCHAR *name )
{
    HKEY key;
    DWORD ret;

    if ((ret = RegOpenKeyExW( HKEY_LOCAL_MACHINE, SHARES_KEY, 0, KEY_WRITE, &key ))) return NERR_NetNameNotFound;
    ret = RegDeleteValueW( key, name );
    RegCloseKey( key );
    if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, SECURITY_KEY, 0, KEY_WRITE, &key ))
    {
        RegDeleteValueW( key, name );
        RegCloseKey( key );
    }
    return ret ? NERR_NetNameNotFound : NERR_Success;
}

/* A self-relative security descriptor from a client, validated within the size the client gave:
 * nothing it points to (owner, group, ACLs) may lie past that size */
static BOOL valid_client_sd( const void *sd, DWORD size )
{
    return sd && size >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) &&
           RtlValidRelativeSecurityDescriptor( (PSECURITY_DESCRIPTOR)sd, size, 0 );
}

/* Levels 2 and 502 and every change need an administrator, as on Windows */
static BOOL caller_is_admin( void )
{
    SID_IDENTIFIER_AUTHORITY nt = { SECURITY_NT_AUTHORITY };
    PSID admins = NULL;
    BOOL member = FALSE;

    if (RpcImpersonateClient( NULL ) != RPC_S_OK) return FALSE;
    if (AllocateAndInitializeSid( &nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &admins ))
    {
        if (!CheckTokenMembership( NULL, admins, &member )) member = FALSE;
        FreeSid( admins );
    }
    RpcRevertToSelf();
    return member;
}

static BOOL valid_name( const WCHAR *name )
{
    size_t len;
    if (!name || !(len = wcslen( name )) || len > NNLEN) return FALSE;
    return !wcspbrk( name, L"\\/[]:|<>+=;,?*\"" );
}

/* Size an entry takes in the caller's buffer, for PreferedMaximumLength */
static DWORD entry_size( const struct share *share, DWORD level )
{
    DWORD size = (DWORD)((wcslen( share->name ) + 1) * sizeof(WCHAR));
    switch (level)
    {
    case 0: return sizeof(SHARE_INFO_0) + size;
    case 1: return sizeof(SHARE_INFO_1) + size + (DWORD)((wcslen( share->remark ) + 1) * sizeof(WCHAR));
    case 501: return sizeof(SHARE_INFO_501) + size + (DWORD)((wcslen( share->remark ) + 1) * sizeof(WCHAR));
    default:
        return sizeof(SHARE_INFO_502_I) + size + share->sd_size +
               (DWORD)((wcslen( share->remark ) + wcslen( share->path ) + 2) * sizeof(WCHAR));
    }
}

static BOOL fill_0( SHARE_INFO_0 *info, const struct share *share )
{
    return !!(info->shi0_netname = rpc_strdup( share->name ));
}

static BOOL fill_1( SHARE_INFO_1 *info, const struct share *share )
{
    info->shi1_type = share->type;
    return (info->shi1_netname = rpc_strdup( share->name )) && (info->shi1_remark = rpc_strdup( share->remark ));
}

static BOOL fill_2( SHARE_INFO_2 *info, const struct share *share )
{
    info->shi2_type = share->type;
    info->shi2_permissions = share->permissions;
    info->shi2_max_uses = share->max_uses;
    info->shi2_current_uses = 0;
    info->shi2_passwd = NULL;
    return (info->shi2_netname = rpc_strdup( share->name )) && (info->shi2_remark = rpc_strdup( share->remark )) &&
           (info->shi2_path = rpc_strdup( share->path ));
}

static BOOL fill_501( SHARE_INFO_501 *info, const struct share *share )
{
    info->shi501_type = share->type;
    info->shi501_flags = share->csc_flags;
    return (info->shi501_netname = rpc_strdup( share->name )) && (info->shi501_remark = rpc_strdup( share->remark ));
}

static BOOL fill_502( SHARE_INFO_502_I *info, const struct share *share )
{
    info->shi502_type = share->type;
    info->shi502_permissions = share->permissions;
    info->shi502_max_uses = share->max_uses;
    info->shi502_current_uses = 0;
    info->shi502_passwd = NULL;
    info->shi502_reserved = 0;
    info->shi502_security_descriptor = NULL;
    if (share->sd && (info->shi502_security_descriptor = midl_user_allocate( share->sd_size )))
    {
        memcpy( info->shi502_security_descriptor, share->sd, share->sd_size );
        info->shi502_reserved = share->sd_size;
    }
    return (info->shi502_netname = rpc_strdup( share->name )) && (info->shi502_remark = rpc_strdup( share->remark )) &&
           (info->shi502_path = rpc_strdup( share->path ));
}

static DWORD entry_struct_size( DWORD level )
{
    switch (level)
    {
    case 0: return sizeof(SHARE_INFO_0);
    case 1: return sizeof(SHARE_INFO_1);
    case 2: return sizeof(SHARE_INFO_2);
    case 501: return sizeof(SHARE_INFO_501);
    case 502: return sizeof(SHARE_INFO_502_I);
    }
    return 0;
}

static BOOL fill_entry( void *buffer, DWORD level, DWORD i, const struct share *share )
{
    switch (level)
    {
    case 0: return fill_0( (SHARE_INFO_0 *)buffer + i, share );
    case 1: return fill_1( (SHARE_INFO_1 *)buffer + i, share );
    case 2: return fill_2( (SHARE_INFO_2 *)buffer + i, share );
    case 501: return fill_501( (SHARE_INFO_501 *)buffer + i, share );
    case 502: return fill_502( (SHARE_INFO_502_I *)buffer + i, share );
    }
    return FALSE;
}

/* Shared by NetrShareEnum and NetrShareEnumSticky: sticky lists only the persisted, non-special shares */
static NET_API_STATUS enum_shares(
    LPSHARE_ENUM_STRUCT InfoStruct,
    DWORD PreferedMaximumLength,
    DWORD *TotalEntries,
    DWORD *ResumeHandle,
    BOOL sticky)
{
    struct share *shares;
    DWORD count, start, end, used = 0, i, ret, level;
    DWORD *entries_read;
    void **buffer;

    if (!InfoStruct || !TotalEntries) return ERROR_INVALID_PARAMETER;
    level = InfoStruct->Level;
    switch (level)
    {
    case 0:
        if (!InfoStruct->ShareInfo.Level0) return ERROR_INVALID_PARAMETER;
        entries_read = &InfoStruct->ShareInfo.Level0->EntriesRead;
        buffer = (void **)&InfoStruct->ShareInfo.Level0->Buffer;
        break;
    case 1:
        if (!InfoStruct->ShareInfo.Level1) return ERROR_INVALID_PARAMETER;
        entries_read = &InfoStruct->ShareInfo.Level1->EntriesRead;
        buffer = (void **)&InfoStruct->ShareInfo.Level1->Buffer;
        break;
    case 2:
        if (!InfoStruct->ShareInfo.Level2) return ERROR_INVALID_PARAMETER;
        entries_read = &InfoStruct->ShareInfo.Level2->EntriesRead;
        buffer = (void **)&InfoStruct->ShareInfo.Level2->Buffer;
        break;
    case 501:
        if (!InfoStruct->ShareInfo.Level501) return ERROR_INVALID_PARAMETER;
        entries_read = &InfoStruct->ShareInfo.Level501->EntriesRead;
        buffer = (void **)&InfoStruct->ShareInfo.Level501->Buffer;
        break;
    case 502:
        if (!InfoStruct->ShareInfo.Level502) return ERROR_INVALID_PARAMETER;
        entries_read = &InfoStruct->ShareInfo.Level502->EntriesRead;
        buffer = (void **)&InfoStruct->ShareInfo.Level502->Buffer;
        break;
    default:
        return ERROR_INVALID_LEVEL;
    }
    if ((level == 2 || level == 502) && !caller_is_admin()) return ERROR_ACCESS_DENIED;

    EnterCriticalSection( &share_cs );
    ret = load_shares( &shares, &count );
    LeaveCriticalSection( &share_cs );
    if (ret) return ret;

    if (sticky)
    {
        DWORD kept = 0;
        for (i = 0; i < count; i++)
        {
            if (shares[i].type & (STYPE_SPECIAL | STYPE_TEMPORARY)) free_share( &shares[i] );
            else shares[kept++] = shares[i];
        }
        for (i = kept; i < count; i++) memset( &shares[i], 0, sizeof(shares[i]) );
        count = kept;
    }

    start = ResumeHandle ? *ResumeHandle : 0;
    *entries_read = 0;
    *buffer = NULL;
    *TotalEntries = count;
    if (start >= count)
    {
        free_shares( shares, count );
        return NERR_Success;
    }
    /* at least one entry, then as many as fit in the preferred length */
    for (end = start; end < count; end++)
    {
        used += entry_size( &shares[end], level );
        if (end > start && PreferedMaximumLength != MAX_PREFERRED_LENGTH && used > PreferedMaximumLength) break;
    }

    if (!(*buffer = midl_user_allocate( (end - start) * entry_struct_size( level ) )))
    {
        free_shares( shares, count );
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    for (i = start; i < end; i++)
    {
        if (!fill_entry( *buffer, level, i - start, &shares[i] ))
        {
            *entries_read = i - start + 1;
            free_shares( shares, count );
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    }
    *entries_read = end - start;
    free_shares( shares, count );
    if (ResumeHandle) *ResumeHandle = end < count ? end : 0;
    return end < count ? ERROR_MORE_DATA : NERR_Success;
}

/* Function 15 */
NET_API_STATUS
__stdcall
NetrShareEnum(
    SRVSVC_HANDLE ServerName,
    LPSHARE_ENUM_STRUCT InfoStruct,
    DWORD PreferedMaximumLength,
    DWORD *TotalEntries,
    DWORD *ResumeHandle)
{
    TRACE("NetrShareEnum(%s %p %lu %p %p)\n", debugstr_w(ServerName), InfoStruct, PreferedMaximumLength,
          TotalEntries, ResumeHandle);
    return enum_shares( InfoStruct, PreferedMaximumLength, TotalEntries, ResumeHandle, FALSE );
}

/* Function 36 */
NET_API_STATUS
__stdcall
NetrShareEnumSticky(
    SRVSVC_HANDLE ServerName,
    LPSHARE_ENUM_STRUCT InfoStruct,
    DWORD PreferedMaximumLength,
    DWORD *TotalEntries,
    DWORD *ResumeHandle)
{
    TRACE("NetrShareEnumSticky(%s %p %lu %p %p)\n", debugstr_w(ServerName), InfoStruct, PreferedMaximumLength,
          TotalEntries, ResumeHandle);
    return enum_shares( InfoStruct, PreferedMaximumLength, TotalEntries, ResumeHandle, TRUE );
}

/* Function 16 */
NET_API_STATUS
__stdcall
NetrShareGetInfo(
    SRVSVC_HANDLE ServerName,
    WCHAR *NetName,
    DWORD Level,
    LPSHARE_INFO InfoStruct)
{
    struct share *shares, *share;
    DWORD count, ret;
    BOOL ok = FALSE;

    TRACE("NetrShareGetInfo(%s %s %lu %p)\n", debugstr_w(ServerName), debugstr_w(NetName), Level, InfoStruct);

    if (!NetName || !InfoStruct) return ERROR_INVALID_PARAMETER;
    if (Level != 0 && Level != 1 && Level != 2 && Level != 501 && Level != 502 && Level != 1005)
        return ERROR_INVALID_LEVEL;
    if ((Level == 2 || Level == 502) && !caller_is_admin()) return ERROR_ACCESS_DENIED;

    EnterCriticalSection( &share_cs );
    ret = load_shares( &shares, &count );
    LeaveCriticalSection( &share_cs );
    if (ret) return ret;
    if (!(share = find_share( shares, count, NetName )))
    {
        free_shares( shares, count );
        return NERR_NetNameNotFound;
    }

    switch (Level)
    {
    case 0:
        if ((InfoStruct->ShareInfo0 = midl_user_allocate( sizeof(SHARE_INFO_0) )))
            ok = fill_0( InfoStruct->ShareInfo0, share );
        break;
    case 1:
        if ((InfoStruct->ShareInfo1 = midl_user_allocate( sizeof(SHARE_INFO_1) )))
            ok = fill_1( InfoStruct->ShareInfo1, share );
        break;
    case 2:
        if ((InfoStruct->ShareInfo2 = midl_user_allocate( sizeof(SHARE_INFO_2) )))
            ok = fill_2( InfoStruct->ShareInfo2, share );
        break;
    case 501:
        if ((InfoStruct->ShareInfo501 = midl_user_allocate( sizeof(SHARE_INFO_501) )))
            ok = fill_501( InfoStruct->ShareInfo501, share );
        break;
    case 502:
        if ((InfoStruct->ShareInfo502 = midl_user_allocate( sizeof(SHARE_INFO_502_I) )))
            ok = fill_502( InfoStruct->ShareInfo502, share );
        break;
    case 1005:
        if ((InfoStruct->ShareInfo1005 = midl_user_allocate( sizeof(SHARE_INFO_1005) )))
        {
            InfoStruct->ShareInfo1005->shi1005_flags = share->csc_flags;
            ok = TRUE;
        }
        break;
    }
    free_shares( shares, count );
    return ok ? NERR_Success : ERROR_NOT_ENOUGH_MEMORY;
}

/* Fills a share from level 2 or 502 data and checks it; *parm_err names the bad field */
static DWORD share_from_info( DWORD level, LPSHARE_INFO info, struct share *share, DWORD *parm_err )
{
    const WCHAR *name, *path, *remark;
    DWORD type, attrs;

    if (level == 2 && info->ShareInfo2)
    {
        name = info->ShareInfo2->shi2_netname;
        path = info->ShareInfo2->shi2_path;
        remark = info->ShareInfo2->shi2_remark;
        type = info->ShareInfo2->shi2_type;
        share->permissions = info->ShareInfo2->shi2_permissions;
        share->max_uses = info->ShareInfo2->shi2_max_uses;
    }
    else if (level == 502 && info->ShareInfo502)
    {
        name = info->ShareInfo502->shi502_netname;
        path = info->ShareInfo502->shi502_path;
        remark = info->ShareInfo502->shi502_remark;
        type = info->ShareInfo502->shi502_type;
        share->permissions = info->ShareInfo502->shi502_permissions;
        share->max_uses = info->ShareInfo502->shi502_max_uses;
        if (info->ShareInfo502->shi502_security_descriptor && info->ShareInfo502->shi502_reserved)
        {
            if (!valid_client_sd( info->ShareInfo502->shi502_security_descriptor, info->ShareInfo502->shi502_reserved ))
                return ERROR_INVALID_SECURITY_DESCR;
            share->sd_size = info->ShareInfo502->shi502_reserved;
            if (!(share->sd = malloc( share->sd_size ))) return ERROR_NOT_ENOUGH_MEMORY;
            memcpy( share->sd, info->ShareInfo502->shi502_security_descriptor, share->sd_size );
        }
    }
    else return ERROR_INVALID_LEVEL;

    if (!valid_name( name ))
    {
        if (parm_err) *parm_err = SHARE_NETNAME_PARMNUM;
        return ERROR_INVALID_NAME;
    }
    if (remark && wcslen( remark ) > MAXCOMMENTSZ)
    {
        if (parm_err) *parm_err = SHARE_REMARK_PARMNUM;
        return ERROR_INVALID_PARAMETER;
    }
    /* only disk shares can be stored until a print or device server exists */
    if ((type & STYPE_MASK) != STYPE_DISKTREE || (type & ~(STYPE_MASK | STYPE_TEMPORARY | STYPE_SPECIAL)))
    {
        if (parm_err) *parm_err = SHARE_TYPE_PARMNUM;
        return ERROR_INVALID_PARAMETER;
    }
    if (!path || !path[0] || (attrs = GetFileAttributesW( path )) == INVALID_FILE_ATTRIBUTES ||
        !(attrs & FILE_ATTRIBUTE_DIRECTORY))
    {
        DWORD error = GetLastError();

        if (parm_err) *parm_err = SHARE_PATH_PARMNUM;
        /* Windows reports a missing directory as the Win32 error itself */
        return (path && path[0] && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) ? error : NERR_UnknownDevDir;
    }

    share->type = type;
    share->name = heap_strdup( name );
    share->path = heap_strdup( path );
    share->remark = heap_strdup( remark );
    return (share->name && share->path && share->remark) ? NERR_Success : ERROR_NOT_ENOUGH_MEMORY;
}

/* Function 14 */
NET_API_STATUS
__stdcall
NetrShareAdd(
    SRVSVC_HANDLE ServerName,
    DWORD Level,
    LPSHARE_INFO InfoStruct,
    DWORD *ParmErr)
{
    struct share *shares, share = {0};
    DWORD count, ret;

    TRACE("NetrShareAdd(%s %lu %p %p)\n", debugstr_w(ServerName), Level, InfoStruct, ParmErr);

    if (!InfoStruct) return ERROR_INVALID_PARAMETER;
    if (Level != 2 && Level != 502) return ERROR_INVALID_LEVEL;
    if (!caller_is_admin()) return ERROR_ACCESS_DENIED;
    if ((ret = share_from_info( Level, InfoStruct, &share, ParmErr )))
    {
        free_share( &share );
        return ret;
    }

    EnterCriticalSection( &share_cs );
    if (!(ret = load_shares( &shares, &count )))
    {
        if (find_share( shares, count, share.name )) ret = NERR_DuplicateShare;
        else ret = save_share( &share );
        free_shares( shares, count );
    }
    LeaveCriticalSection( &share_cs );
    free_share( &share );
    return ret;
}

/* Function 17 */
NET_API_STATUS
__stdcall
NetrShareSetInfo(
    SRVSVC_HANDLE ServerName,
    WCHAR *NetName,
    DWORD Level,
    LPSHARE_INFO ShareInfo,
    DWORD *ParmErr)
{
    struct share *shares, *share, update = {0};
    DWORD count, ret;

    TRACE("NetrShareSetInfo(%s %s %lu %p %p)\n", debugstr_w(ServerName), debugstr_w(NetName), Level, ShareInfo,
          ParmErr);

    if (!NetName || !ShareInfo) return ERROR_INVALID_PARAMETER;
    if (Level != 2 && Level != 502 && Level != 1004 && Level != 1005 && Level != 1006 && Level != 1501) return ERROR_INVALID_LEVEL;
    if (!caller_is_admin()) return ERROR_ACCESS_DENIED;

    EnterCriticalSection( &share_cs );
    if ((ret = load_shares( &shares, &count )))
    {
        LeaveCriticalSection( &share_cs );
        return ret;
    }
    if (!(share = find_share( shares, count, NetName ))) ret = NERR_NetNameNotFound;
    /* IPC$ is the service's own share, not a stored one */
    else if (share->type & STYPE_SPECIAL) ret = ERROR_ACCESS_DENIED;
    else switch (Level)
    {
    case 1004:
        if (!ShareInfo->ShareInfo1004) { ret = ERROR_INVALID_PARAMETER; break; }
        if (ShareInfo->ShareInfo1004->shi1004_remark &&
            wcslen( ShareInfo->ShareInfo1004->shi1004_remark ) > MAXCOMMENTSZ)
        {
            if (ParmErr) *ParmErr = SHARE_REMARK_PARMNUM;
            ret = ERROR_INVALID_PARAMETER;
            break;
        }
        free( share->remark );
        share->remark = heap_strdup( ShareInfo->ShareInfo1004->shi1004_remark );
        ret = share->remark ? save_share( share ) : ERROR_NOT_ENOUGH_MEMORY;
        break;
    case 1005:
        /* offline settings (the CSC_CACHE_* value in CSC_MASK) and the other SHI1005 flags */
        if (!ShareInfo->ShareInfo1005 || (ShareInfo->ShareInfo1005->shi1005_flags & ~(CSC_MASK | 0x00007F00)))
        {
            ret = ERROR_INVALID_PARAMETER;
            break;
        }
        share->csc_flags = ShareInfo->ShareInfo1005->shi1005_flags;
        ret = save_share( share );
        break;
    case 1006:
        if (!ShareInfo->ShareInfo1006) { ret = ERROR_INVALID_PARAMETER; break; }
        share->max_uses = ShareInfo->ShareInfo1006->shi1006_max_uses;
        ret = save_share( share );
        break;
    case 1501:
        if (!ShareInfo->ShareInfo1501 ||
            !valid_client_sd( ShareInfo->ShareInfo1501->shi1501_security_descriptor,
                              ShareInfo->ShareInfo1501->shi1501_reserved ))
        {
            ret = ERROR_INVALID_SECURITY_DESCR;
            break;
        }
        free( share->sd );
        share->sd_size = ShareInfo->ShareInfo1501->shi1501_reserved;
        if ((share->sd = malloc( share->sd_size )))
        {
            memcpy( share->sd, ShareInfo->ShareInfo1501->shi1501_security_descriptor, share->sd_size );
            ret = save_share( share );
        }
        else ret = ERROR_NOT_ENOUGH_MEMORY;
        break;
    default:
        /* the name cannot change through SetInfo */
        if (!(ret = share_from_info( Level, ShareInfo, &update, ParmErr )))
        {
            if (_wcsicmp( update.name, share->name ))
            {
                if (ParmErr) *ParmErr = SHARE_NETNAME_PARMNUM;
                ret = ERROR_INVALID_PARAMETER;
            }
            else
            {
                update.csc_flags = share->csc_flags; /* levels 2 and 502 do not carry the offline settings */
                if (!update.sd && share->sd)
                {
                    update.sd = share->sd;
                    update.sd_size = share->sd_size;
                    share->sd = NULL;
                }
                ret = save_share( &update );
            }
        }
        free_share( &update );
        break;
    }
    free_shares( shares, count );
    LeaveCriticalSection( &share_cs );
    return ret;
}

/* Function 18 */
NET_API_STATUS
__stdcall
NetrShareDel(
    SRVSVC_HANDLE ServerName,
    WCHAR *NetName,
    DWORD Reserved)
{
    struct share *shares, *share;
    DWORD count, ret;

    TRACE("NetrShareDel(%s %s %lu)\n", debugstr_w(ServerName), debugstr_w(NetName), Reserved);

    if (!NetName) return ERROR_INVALID_PARAMETER;
    if (!caller_is_admin()) return ERROR_ACCESS_DENIED;

    EnterCriticalSection( &share_cs );
    if (!(ret = load_shares( &shares, &count )))
    {
        if (!(share = find_share( shares, count, NetName ))) ret = NERR_NetNameNotFound;
        else if (share->type & STYPE_SPECIAL) ret = ERROR_ACCESS_DENIED;
        else ret = delete_share( share->name );
        free_shares( shares, count );
    }
    LeaveCriticalSection( &share_cs );
    return ret;
}


/* Function 19. Every stored share is persistent, so removing a sticky share is removing the share. */
NET_API_STATUS
__stdcall
NetrShareDelSticky(
    SRVSVC_HANDLE ServerName,
    WCHAR *NetName,
    DWORD Reserved)
{
    TRACE("NetrShareDelSticky(%s %s %lu)\n", debugstr_w(ServerName), debugstr_w(NetName), Reserved);
    return NetrShareDel( ServerName, NetName, Reserved );
}

/* Function 20: the type of the share that exports Device, which is a path or a drive */
NET_API_STATUS
__stdcall
NetrShareCheck(
    SRVSVC_HANDLE ServerName,
    WCHAR *Device,
    DWORD *Type)
{
    struct share *shares;
    DWORD count, i, ret;
    size_t len;

    TRACE("NetrShareCheck(%s %s %p)\n", debugstr_w(ServerName), debugstr_w(Device), Type);

    if (!Device || !*Device || !Type) return ERROR_INVALID_PARAMETER;
    len = wcslen( Device );
    while (len > 3 && Device[len - 1] == L'\\') len--;

    EnterCriticalSection( &share_cs );
    ret = load_shares( &shares, &count );
    LeaveCriticalSection( &share_cs );
    if (ret) return ret;

    ret = NERR_DeviceNotShared;
    for (i = 0; i < count; i++)
    {
        size_t plen = wcslen( shares[i].path );
        while (plen > 3 && shares[i].path[plen - 1] == L'\\') plen--;
        if (shares[i].type & STYPE_SPECIAL || !plen || plen != len || _wcsnicmp( shares[i].path, Device, len )) continue;
        *Type = shares[i].type & STYPE_MASK;
        ret = NERR_Success;
        break;
    }
    free_shares( shares, count );
    return ret;
}
