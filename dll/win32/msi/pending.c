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
    BOOL deletion_planned;
    BOOL move_planned;
};

struct operations
{
    const WCHAR *name;
    WCHAR *data;    /* pairs of strings, without the terminator of the list */
    DWORD len;
};

static const WCHAR session_managerW[] = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager";

/* source and dest are full paths, dest NULL = a planned deletion */
static BOOL is_operation( const WCHAR *from, const WCHAR *to, const WCHAR *source, const WCHAR *dest )
{
    if (wcsncmp( from, L"\\??\\", 4 ) || wcsicmp( from + 4, source )) return FALSE;
    if (!dest) return !*to;
    if (*to == '!') to++;
    return !wcsncmp( to, L"\\??\\", 4 ) && !wcsicmp( to + 4, dest );
}

/* finds the newest matching pair that starts before limit */
static BOOL find_operation( const struct operations *list, DWORD limit, const WCHAR *source, const WCHAR *dest,
                            DWORD *start, DWORD *end )
{
    DWORD pos = 0, first, second;
    BOOL found = FALSE;

    while (pos < list->len && pos < limit)
    {
        first = pos;
        second = first + wcslen( list->data + first ) + 1;
        if (second >= list->len) break;
        pos = second + wcslen( list->data + second ) + 1;
        if (pos > list->len) break;
        if (is_operation( list->data + first, list->data + second, source, dest ))
        {
            *start = first;
            *end = pos;
            found = TRUE;
        }
    }
    return found;
}

static void cut_operation( struct operations *list, DWORD start, DWORD end )
{
    memmove( list->data + start, list->data + end, (list->len - end) * sizeof(WCHAR) );
    list->len -= end - start;
}

/* a missing value is an empty list, everything else that cannot be read is an error */
static BOOL read_operations( HKEY key, struct operations *list )
{
    DWORD type, size = 0;
    LONG r;

    for (;;)
    {
        r = RegQueryValueExW( key, list->name, NULL, &type, NULL, &size );
        if (r == ERROR_FILE_NOT_FOUND) return TRUE;
        if (r || type != REG_MULTI_SZ) return FALSE;
        if (!(list->data = malloc( size + 2 * sizeof(WCHAR) ))) return FALSE;
        r = RegQueryValueExW( key, list->name, NULL, &type, (BYTE *)list->data, &size );
        if (!r && type == REG_MULTI_SZ) break;
        free( list->data );
        list->data = NULL;
        if (r != ERROR_MORE_DATA && r != ERROR_FILE_NOT_FOUND) return FALSE;
    }
    list->len = size / sizeof(WCHAR);
    list->data[list->len] = list->data[list->len + 1] = 0;
    if (list->len && !list->data[list->len - 1]) list->len--;
    return TRUE;
}

static BOOL write_operations( HKEY key, struct operations *list )
{
    LONG r;

    if (list->len)
    {
        list->data[list->len] = 0;
        r = RegSetValueExW( key, list->name, 0, REG_MULTI_SZ, (BYTE *)list->data, (list->len + 1) * sizeof(WCHAR) );
    }
    else r = RegDeleteValueW( key, list->name );
    if (r) WARN( "failed to write %s (%ld)\n", debugstr_w(list->name), r );
    return !r;
}

/* TRUE if nothing of the swap is planned any more; otherwise its file has to stay */
static BOOL remove_plan( struct planned_swap *swap )
{
    /* the order in which MoveFileExW looks for a list */
    struct operations lists[2] = { { L"PendingFileRenameOperations2" }, { L"PendingFileRenameOperations" } };
    DWORD move_list, del_list, move_start = ~0u, move_end = 0, start, end;
    BOOL ret = FALSE;
    HKEY key;

    if (!swap->deletion_planned) return TRUE;
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, session_managerW, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key )) return FALSE;
    if (!read_operations( key, &lists[0] ) || !read_operations( key, &lists[1] )) goto done;

    for (move_list = 0; swap->move_planned && move_list < 2; move_list++)
        if (find_operation( &lists[move_list], ~0u, swap->tmpfile, swap->target, &move_start, &move_end )) break;
    if (swap->move_planned && move_list == 2) goto done;

    /* a later deletion of the same file belongs to somebody else */
    del_list = swap->move_planned ? move_list : 0;
    if (!find_operation( &lists[del_list], move_start, swap->target, NULL, &start, &end ))
    {
        del_list = !del_list;
        if (!find_operation( &lists[del_list], ~0u, swap->target, NULL, &start, &end )) goto done;
    }

    if (swap->move_planned && move_list == del_list) cut_operation( &lists[move_list], move_start, move_end );
    cut_operation( &lists[del_list], start, end );
    /* the deletion goes first: without it, the move does nothing */
    ret = write_operations( key, &lists[del_list] );
    if (ret && swap->move_planned && move_list != del_list)
    {
        cut_operation( &lists[move_list], move_start, move_end );
        ret = write_operations( key, &lists[move_list] );
    }

done:
    free( lists[0].data );
    free( lists[1].data );
    RegCloseKey( key );
    return ret;
}

static void free_swap( struct planned_swap *swap )
{
    list_remove( &swap->entry );
    free( swap->target );
    free( swap->tmpfile );
    free( swap );
}

static void cancel_swap( MSIPACKAGE *package, struct planned_swap *swap )
{
    if (!remove_plan( swap ))
    {
        WARN( "the swap of %s stays planned\n", debugstr_w(swap->target) );
        if (swap->move_planned) return;
    }
    msi_set_file_attributes( package, swap->tmpfile, FILE_ATTRIBUTE_NORMAL );
    if (!msi_delete_file( package, swap->tmpfile ))
        WARN( "failed to delete %s (%lu)\n", debugstr_w(swap->tmpfile), GetLastError() );
}

/* MoveFileExW stores full paths */
static WCHAR *get_full_path( const WCHAR *path )
{
    DWORD len = GetFullPathNameW( path, 0, NULL, NULL ), ret;
    WCHAR *full;

    if (!len || !(full = malloc( len * sizeof(WCHAR) ))) return NULL;
    ret = GetFullPathNameW( path, len, full, NULL );
    if (ret && ret < len) return full;
    free( full );
    return NULL;
}

BOOL msi_plan_swap( MSIPACKAGE *package, const WCHAR *target, const WCHAR *tmpfile )
{
    struct planned_swap *swap;
    DWORD err;

    if (!(swap = calloc( 1, sizeof(*swap) ))) goto no_memory;
    list_add_tail( &package->planned_swaps, &swap->entry );
    if (!(swap->target = get_full_path( target )) || !(swap->tmpfile = get_full_path( tmpfile )))
    {
        free_swap( swap );
        goto no_memory;
    }

    swap->deletion_planned = msi_move_file( package, target, NULL, MOVEFILE_DELAY_UNTIL_REBOOT );
    if (swap->deletion_planned)
        swap->move_planned = msi_move_file( package, tmpfile, target, MOVEFILE_DELAY_UNTIL_REBOOT );
    if (swap->move_planned)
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
