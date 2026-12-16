/*
 * PROJECT:     Orosi Color Management System
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Per-device profile associations, per-user profile use, rendering intent and calibration state
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "winreg.h"
#include "icm.h"
#include "wine/debug.h"

#include "mscms_priv.h"

WINE_DEFAULT_DEBUG_CHANNEL(mscms);

#define ICM_KEY L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ICM"

static HKEY scope_root( WCS_PROFILE_MANAGEMENT_SCOPE scope )
{
    return scope == WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
}

static BOOL valid_scope( WCS_PROFILE_MANAGEMENT_SCOPE scope )
{
    if (scope == WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE || scope == WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER)
        return TRUE;
    SetLastError( ERROR_INVALID_PARAMETER );
    return FALSE;
}

/* ICM\ProfileAssociations\<device>, with the backslashes of the device id turned into '#' */
static LONG open_device_key( HKEY root, PCWSTR device, BOOL create, HKEY *key )
{
    static const WCHAR prefix[] = ICM_KEY L"\\ProfileAssociations\\";
    WCHAR path[MAX_PATH];
    size_t len = ARRAY_SIZE(prefix) - 1, i;

    *key = NULL;
    if (!device || !device[0] || lstrlenW( device ) >= (int)(ARRAY_SIZE(path) - len))
        return ERROR_INVALID_PARAMETER;
    lstrcpyW( path, prefix );
    lstrcpyW( path + len, device );
    for (i = len; path[i]; i++) if (path[i] == '\\') path[i] = '#';

    if (create)
        return RegCreateKeyExW( root, path, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, key, NULL );
    return RegOpenKeyExW( root, path, 0, KEY_QUERY_VALUE, key );
}

static PCWSTR file_part( PCWSTR path )
{
    PCWSTR p = wcsrchr( path, '\\' );
    return p ? p + 1 : path;
}

/* The device's profile list as a malloc'ed MULTI_SZ, or NULL when it has none */
WCHAR *mscms_device_profiles( WCS_PROFILE_MANAGEMENT_SCOPE scope, PCWSTR device )
{
    DWORD type, size = 0;
    WCHAR *list = NULL;
    HKEY key;

    if (open_device_key( scope_root( scope ), device, FALSE, &key )) return NULL;
    if (!RegQueryValueExW( key, L"ICMProfile", NULL, &type, NULL, &size ) && type == REG_MULTI_SZ && size &&
        (list = calloc( 1, size + 2 * sizeof(WCHAR) )) &&
        RegQueryValueExW( key, L"ICMProfile", NULL, &type, (BYTE *)list, &size ))
    {
        free( list );
        list = NULL;
    }
    RegCloseKey( key );
    if (list && !list[0])
    {
        free( list );
        list = NULL;
    }
    return list;
}

/* Adds or removes one file name; a new association goes to the end of the list */
BOOL mscms_edit_device_profiles( WCS_PROFILE_MANAGEMENT_SCOPE scope, PCWSTR device, PCWSTR profile, BOOL add )
{
    PCWSTR file = file_part( profile );
    WCHAR *old = mscms_device_profiles( scope, device ), *list, *out;
    size_t total = 0;
    BOOL found = FALSE;
    LONG err;
    HKEY key;

    for (WCHAR *p = old; p && *p; p += lstrlenW( p ) + 1)
    {
        total += lstrlenW( p ) + 1;
        if (!_wcsicmp( p, file )) found = TRUE;
    }
    if (found == add)
    {
        free( old );
        return TRUE;
    }
    if (!(list = calloc( total + lstrlenW( file ) + 2, sizeof(WCHAR) )))
    {
        free( old );
        SetLastError( ERROR_OUTOFMEMORY );
        return FALSE;
    }
    out = list;
    for (WCHAR *p = old; p && *p; p += lstrlenW( p ) + 1)
    {
        if (!add && !_wcsicmp( p, file )) continue;
        lstrcpyW( out, p );
        out += lstrlenW( p ) + 1;
    }
    if (add)
    {
        lstrcpyW( out, file );
        out += lstrlenW( file ) + 1;
    }
    *out++ = 0;
    free( old );

    if (!(err = open_device_key( scope_root( scope ), device, TRUE, &key )))
    {
        err = RegSetValueExW( key, L"ICMProfile", 0, REG_MULTI_SZ, (BYTE *)list, (DWORD)((out - list) * sizeof(WCHAR)) );
        RegCloseKey( key );
    }
    free( list );
    SetLastError( err );
    return !err;
}

static BOOL query_dword( HKEY root, PCWSTR subkey, PCWSTR name, DWORD *value )
{
    DWORD type, size = sizeof(*value);
    HKEY key;
    LONG err;

    if (RegOpenKeyExW( root, subkey, 0, KEY_QUERY_VALUE, &key )) return FALSE;
    err = RegQueryValueExW( key, name, NULL, &type, (BYTE *)value, &size );
    RegCloseKey( key );
    return !err && type == REG_DWORD;
}

static BOOL set_dword( HKEY root, PCWSTR subkey, PCWSTR name, DWORD value )
{
    HKEY key;
    LONG err;

    if (!(err = RegCreateKeyExW( root, subkey, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL )))
    {
        err = RegSetValueExW( key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value) );
        RegCloseKey( key );
    }
    SetLastError( err );
    return !err;
}

/* The scope whose associations apply to this device for the current user */
WCS_PROFILE_MANAGEMENT_SCOPE mscms_effective_scope( PCWSTR device )
{
    BOOL per_user = FALSE;

    WcsGetUsePerUserProfiles( device, 0, &per_user );
    return per_user ? WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER : WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE;
}

BOOL mscms_device_has_profile( WCS_PROFILE_MANAGEMENT_SCOPE scope, PCWSTR device, PCWSTR file )
{
    WCHAR *list = mscms_device_profiles( scope, device );
    BOOL found = FALSE;

    for (WCHAR *p = list; p && *p && !found; p += lstrlenW( p ) + 1)
        found = !_wcsicmp( p, file_part( file ) );
    free( list );
    return found;
}

/******************************************************************************
 * WcsGetUsePerUserProfiles               [MSCMS.@]
 */
BOOL WINAPI WcsGetUsePerUserProfiles( const WCHAR *device, DWORD class, BOOL *use_per_user )
{
    DWORD value = 0, type, size = sizeof(value);
    HKEY key;

    TRACE( "%s %#lx %p\n", debugstr_w(device), class, use_per_user );

    if (!device || !use_per_user)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (!open_device_key( HKEY_CURRENT_USER, device, FALSE, &key ))
    {
        if (RegQueryValueExW( key, L"UsePerUserProfiles", NULL, &type, (BYTE *)&value, &size ) || type != REG_DWORD)
            value = 0;
        RegCloseKey( key );
    }
    *use_per_user = value != 0;
    return TRUE;
}

/******************************************************************************
 * WcsSetUsePerUserProfiles               [MSCMS.@]
 */
BOOL WINAPI WcsSetUsePerUserProfiles( const WCHAR *device, DWORD class, BOOL use_per_user )
{
    DWORD value = use_per_user ? 1 : 0;
    HKEY key;
    LONG err;

    TRACE( "%s %#lx %d\n", debugstr_w(device), class, use_per_user );

    if (!device)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (!(err = open_device_key( HKEY_CURRENT_USER, device, TRUE, &key )))
    {
        err = RegSetValueExW( key, L"UsePerUserProfiles", 0, REG_DWORD, (const BYTE *)&value, sizeof(value) );
        RegCloseKey( key );
    }
    SetLastError( err );
    return !err;
}

/******************************************************************************
 * WcsGetDefaultRenderingIntent           [MSCMS.@]
 *
 * A user without a choice of their own gets the system one; the system default is perceptual.
 */
BOOL WINAPI WcsGetDefaultRenderingIntent( WCS_PROFILE_MANAGEMENT_SCOPE scope, PDWORD intent )
{
    TRACE( "%d %p\n", scope, intent );

    if (!valid_scope( scope )) return FALSE;
    if (!intent)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (scope == WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER &&
        query_dword( HKEY_CURRENT_USER, ICM_KEY, L"DefaultRenderingIntent", intent ) && *intent <= INTENT_ABSOLUTE_COLORIMETRIC)
        return TRUE;
    if (query_dword( HKEY_LOCAL_MACHINE, ICM_KEY, L"DefaultRenderingIntent", intent ) && *intent <= INTENT_ABSOLUTE_COLORIMETRIC)
        return TRUE;
    *intent = INTENT_PERCEPTUAL;
    return TRUE;
}

/******************************************************************************
 * WcsSetDefaultRenderingIntent           [MSCMS.@]
 *
 * (DWORD)-1 removes the scope's own choice.
 */
BOOL WINAPI WcsSetDefaultRenderingIntent( WCS_PROFILE_MANAGEMENT_SCOPE scope, DWORD intent )
{
    TRACE( "%d %lu\n", scope, intent );

    if (!valid_scope( scope )) return FALSE;
    if (intent == (DWORD)-1)
    {
        HKEY key;
        LONG err = RegOpenKeyExW( scope_root( scope ), ICM_KEY, 0, KEY_SET_VALUE, &key );

        if (!err)
        {
            err = RegDeleteValueW( key, L"DefaultRenderingIntent" );
            RegCloseKey( key );
        }
        if (err == ERROR_FILE_NOT_FOUND) err = ERROR_SUCCESS;
        SetLastError( err );
        return !err;
    }
    if (intent > INTENT_ABSOLUTE_COLORIMETRIC)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    return set_dword( scope_root( scope ), ICM_KEY, L"DefaultRenderingIntent", intent );
}

/******************************************************************************
 * WcsGetCalibrationManagementState       [MSCMS.@]
 */
BOOL WINAPI WcsGetCalibrationManagementState( BOOL *is_enabled )
{
    DWORD value;

    TRACE( "%p\n", is_enabled );

    if (!is_enabled)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    if (!query_dword( HKEY_LOCAL_MACHINE, ICM_KEY L"\\Calibration", L"CalibrationManagementEnabled", &value ))
        value = 1;
    *is_enabled = value != 0;
    return TRUE;
}

/******************************************************************************
 * WcsSetCalibrationManagementState       [MSCMS.@]
 */
BOOL WINAPI WcsSetCalibrationManagementState( BOOL enabled )
{
    TRACE( "%d\n", enabled );

    return set_dword( HKEY_LOCAL_MACHINE, ICM_KEY L"\\Calibration", L"CalibrationManagementEnabled", enabled ? 1 : 0 );
}

/******************************************************************************
 * WcsEnumColorProfilesSize               [MSCMS.@]
 */
BOOL WINAPI WcsEnumColorProfilesSize( WCS_PROFILE_MANAGEMENT_SCOPE scope, ENUMTYPEW *record, DWORD *size )
{
    DWORD count;

    TRACE( "%d %p %p\n", scope, record, size );

    if (!valid_scope( scope )) return FALSE;
    if (!size)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    *size = 0;
    mscms_enum_profiles( scope, record, NULL, size, &count );
    if (!*size)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    return TRUE;
}

/******************************************************************************
 * WcsEnumColorProfiles                   [MSCMS.@]
 */
BOOL WINAPI WcsEnumColorProfiles( WCS_PROFILE_MANAGEMENT_SCOPE scope, ENUMTYPEW *record, BYTE *buffer,
                                  DWORD size, DWORD *count )
{
    TRACE( "%d %p %p %lu %p\n", scope, record, buffer, size, count );

    if (!valid_scope( scope )) return FALSE;
    if (!buffer)
    {
        SetLastError( ERROR_INVALID_PARAMETER );
        return FALSE;
    }
    return mscms_enum_profiles( scope, record, buffer, &size, count );
}
