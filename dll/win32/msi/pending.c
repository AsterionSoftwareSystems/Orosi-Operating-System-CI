/*
 * PROJECT:     Orosi Windows Installer
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Swaps of files in use, planned for the next restart
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "msi.h"
#include "msipriv.h"
#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

struct planned_swap
{
    struct list entry;
    WCHAR *target;
    WCHAR *tmpfile;
};

static const WCHAR session_managerW[] = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager";
static const WCHAR pendingW[] = L"PendingFileRenameOperations";

/* source and dest are Win32 paths, dest NULL = a planned deletion */
static BOOL is_operation( const WCHAR *from, const WCHAR *to, const WCHAR *source, const WCHAR *dest )
{
    if (wcsncmp( from, L"\\??\\", 4 ) || wcsicmp( from + 4, source )) return FALSE;
    if (!dest) return !*to;
    if (*to == '!') to++;
    return !wcsncmp( to, L"\\??\\", 4 ) && !wcsicmp( to + 4, dest );
}

/* removes the newest matching pair; *len counts characters without the final terminator of the list */
static BOOL remove_operation( WCHAR *list, DWORD *len, const WCHAR *source, const WCHAR *dest )
{
    DWORD pos = 0, start, second, found = ~0u, found_end = 0;

    while (pos < *len)
    {
        start = pos;
        second = start + wcslen( list + start ) + 1;
        if (second >= *len) break;
        pos = second + wcslen( list + second ) + 1;
        if (is_operation( list + start, list + second, source, dest ))
        {
            found = start;
            found_end = pos;
        }
    }
    if (found == ~0u || found_end > *len) return FALSE;
    memmove( list + found, list + found_end, (*len - found_end) * sizeof(WCHAR) );
    *len -= found_end - found;
    return TRUE;
}

static WCHAR *read_operations( HKEY key, DWORD *len )
{
    WCHAR *list;
    DWORD type, size = 0;
    LONG r;

    while (!(r = RegQueryValueExW( key, pendingW, NULL, &type, NULL, &size )) && type == REG_MULTI_SZ && size)
    {
        if (!(list = malloc( size + 2 * sizeof(WCHAR) ))) return NULL;
        r = RegQueryValueExW( key, pendingW, NULL, &type, (BYTE *)list, &size );
        if (!r && type == REG_MULTI_SZ)
        {
            *len = size / sizeof(WCHAR);
            list[*len] = list[*len + 1] = 0;
            if (*len && !list[*len - 1]) --*len;
            return list;
        }
        free( list );
        if (r != ERROR_MORE_DATA) break;
    }
    return NULL;
}

static void free_swap( struct planned_swap *swap )
{
    list_remove( &swap->entry );
    free( swap->target );
    free( swap->tmpfile );
    free( swap );
}

static BOOL cancel_swap( MSIPACKAGE *package, struct planned_swap *swap )
{
    BOOL changed, ret = TRUE;
    WCHAR *list;
    DWORD len;
    HKEY key;
    LONG r;

    if ((r = RegOpenKeyExW( HKEY_LOCAL_MACHINE, session_managerW, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key )))
    {
        WARN( "failed to open the planned operations (%ld)\n", r );
        return FALSE;
    }
    if ((list = read_operations( key, &len )))
    {
        changed = remove_operation( list, &len, swap->tmpfile, swap->target );
        changed |= remove_operation( list, &len, swap->target, NULL );
        if (changed)
        {
            list[len] = 0;
            if (len) r = RegSetValueExW( key, pendingW, 0, REG_MULTI_SZ, (BYTE *)list, (len + 1) * sizeof(WCHAR) );
            else r = RegDeleteValueW( key, pendingW );
            if (r)
            {
                WARN( "failed to cancel the swap of %s (%ld)\n", debugstr_w(swap->target), r );
                ret = FALSE;
            }
        }
        free( list );
    }
    RegCloseKey( key );

    /* a swap that is still planned needs its file */
    if (ret && !msi_delete_file( package, swap->tmpfile ))
        WARN( "failed to delete %s (%lu)\n", debugstr_w(swap->tmpfile), GetLastError() );
    return ret;
}

BOOL msi_plan_swap( MSIPACKAGE *package, const WCHAR *target, const WCHAR *tmpfile )
{
    struct planned_swap *swap;
    DWORD err;

    if (!(swap = calloc( 1, sizeof(*swap) ))) goto no_memory;
    list_add_tail( &package->planned_swaps, &swap->entry );
    if (!(swap->target = wcsdup( target )) || !(swap->tmpfile = wcsdup( tmpfile )))
    {
        free_swap( swap );
        goto no_memory;
    }

    if (msi_move_file( package, target, NULL, MOVEFILE_DELAY_UNTIL_REBOOT ) &&
        msi_move_file( package, tmpfile, target, MOVEFILE_DELAY_UNTIL_REBOOT ))
    {
        package->need_reboot_at_end = 1;
        return TRUE;
    }

    err = GetLastError();
    cancel_swap( package, swap );
    free_swap( swap );
    SetLastError( err );
    return FALSE;

no_memory:
    SetLastError( ERROR_OUTOFMEMORY );
    return FALSE;
}

void msi_cancel_swaps( MSIPACKAGE *package )
{
    struct planned_swap *swap, *next;

    LIST_FOR_EACH_ENTRY_SAFE_REV( swap, next, &package->planned_swaps, struct planned_swap, entry )
    {
        cancel_swap( package, swap );
        free_swap( swap );
    }
}

void msi_forget_swaps( MSIPACKAGE *package )
{
    struct planned_swap *swap, *next;

    LIST_FOR_EACH_ENTRY_SAFE( swap, next, &package->planned_swaps, struct planned_swap, entry )
        free_swap( swap );
}
