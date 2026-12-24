/*
 * PROJECT:     Orosi Windows Installer
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Brings a product back that a failed upgrade has removed
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winerror.h"
#include "winreg.h"
#include "sddl.h"
#include "wine/debug.h"
#include "msi.h"
#include "msidefs.h"
#include "msipriv.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(msi);

#define STATE_FILE L"state"
#define PRODUCT_FILE L"product.msi"
#define FOLDER_NAME_LENGTH 8

enum record_kind
{
    RECORD_PROPERTY = 1,    /* name, value */
    RECORD_COMPONENT,       /* component */
    RECORD_FILE,            /* target, name of the copy or nothing, security descriptor */
    RECORD_KEY,             /* key, struct key_place */
    RECORD_VALUE            /* key, name, struct key_place + type + data; no type: there was no value */
};

enum key_root
{
    ROOT_INSTALL_PROPERTIES = 1,
    ROOT_PRODUCT,
    ROOT_UNINSTALL
};

struct key_place
{
    DWORD root;             /* enum key_root or the low part of a predefined key */
    DWORD view;
};

struct record
{
    DWORD kind;
    DWORD size[3];
};

struct removed_product
{
    struct list entry;
    WCHAR name[FOLDER_NAME_LENGTH + 1];
};

struct saver
{
    MSIPACKAGE *package;
    WCHAR *folder;
    HANDLE file;
    UINT copies;
    BOOL failed;
};

static WCHAR *join( const WCHAR *a, const WCHAR *b, const WCHAR *c )
{
    SIZE_T len = lstrlenW( a ) + lstrlenW( b ) + lstrlenW( c ) + 1;
    WCHAR *ret = malloc( len * sizeof(WCHAR) );

    if (!ret) return NULL;
    lstrcpyW( ret, a );
    lstrcatW( ret, b );
    lstrcatW( ret, c );
    return ret;
}

static WCHAR *folder_path( const WCHAR *name )
{
    WCHAR windir[MAX_PATH];

    if (!GetWindowsDirectoryW( windir, ARRAY_SIZE(windir) )) return NULL;
    return join( windir, L"\\Installer\\", name );
}

static BOOL is_folder_name( const WCHAR *name )
{
    return lstrlenW( name ) == FOLDER_NAME_LENGTH && wcsspn( name, L"0123456789abcdef" ) == FOLDER_NAME_LENGTH;
}

/* The name comes from the command line, so only a folder that an administrator made counts. */
static BOOL is_trusted_folder( const WCHAR *path )
{
    ULONG_PTR buffer[(sizeof(SECURITY_DESCRIPTOR) + SECURITY_MAX_SID_SIZE) / sizeof(ULONG_PTR) + 1];
    DWORD attrs = GetFileAttributesW( path ), size;
    BOOL defaulted;
    PSID owner;

    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return FALSE;
    if (!GetFileSecurityW( path, OWNER_SECURITY_INFORMATION, buffer, sizeof(buffer), &size )) return FALSE;
    if (!GetSecurityDescriptorOwner( buffer, &owner, &defaulted ) || !owner) return FALSE;
    return IsWellKnownSid( owner, WinBuiltinAdministratorsSid ) || IsWellKnownSid( owner, WinLocalSystemSid );
}

static WCHAR *get_state_folder( MSIPACKAGE *package )
{
    WCHAR *name = msi_dup_property( package->db, L"MSIRESTOREDIR" ), *path = NULL;

    if (name && is_folder_name( name ) && (path = folder_path( name )) && !is_trusted_folder( path ))
    {
        free( path );
        path = NULL;
    }
    free( name );
    return path;
}

static BOOL is_removal( MSIPACKAGE *package )
{
    WCHAR *remove = msi_dup_property( package->db, L"REMOVE" );
    BOOL ret = remove != NULL;

    free( remove );
    return ret;
}

/* The folder is flat. */
static void delete_folder( const WCHAR *path )
{
    WCHAR *pattern = join( path, L"\\*", L"" ), *file;
    WIN32_FIND_DATAW data;
    HANDLE find;

    if (!pattern) return;
    find = FindFirstFileW( pattern, &data );
    free( pattern );
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            if (!(file = join( path, L"\\", data.cFileName ))) continue;
            SetFileAttributesW( file, FILE_ATTRIBUTE_NORMAL );
            DeleteFileW( file );
            free( file );
        } while (FindNextFileW( find, &data ));
        FindClose( find );
    }
    if (!RemoveDirectoryW( path )) WARN( "failed to remove %s (%lu)\n", debugstr_w(path), GetLastError() );
}

/* Saving */

static void write_record( struct saver *saver, enum record_kind kind, const void *a, DWORD size_a,
                          const void *b, DWORD size_b, const void *c, DWORD size_c )
{
    const void *data[3] = { a, b, c };
    struct record record = { kind, { size_a, size_b, size_c } };
    static const BYTE padding[8];
    DWORD i, pad, written;

    if (saver->failed) return;
    saver->failed = !WriteFile( saver->file, &record, sizeof(record), &written, NULL ) || written != sizeof(record);
    for (i = 0; i < 3 && !saver->failed; i++)
    {
        if (!record.size[i]) continue;
        pad = -record.size[i] & 7;
        saver->failed = !WriteFile( saver->file, data[i], record.size[i], &written, NULL ) ||
                        written != record.size[i] ||
                        (pad && (!WriteFile( saver->file, padding, pad, &written, NULL ) || written != pad));
    }
}

static DWORD string_size( const WCHAR *str )
{
    return str ? (lstrlenW( str ) + 1) * sizeof(WCHAR) : 0;
}

static void save_property( struct saver *saver, const WCHAR *name, const WCHAR *value )
{
    if (value)
        write_record( saver, RECORD_PROPERTY, name, string_size( name ), value, string_size( value ), NULL, 0 );
}

static void save_features( struct saver *saver, const WCHAR *property, INSTALLSTATE state )
{
    MSIFEATURE *feature;
    SIZE_T len = 1;
    WCHAR *list;

    LIST_FOR_EACH_ENTRY( feature, &saver->package->features, MSIFEATURE, entry )
        len += lstrlenW( feature->Feature ) + 1;
    if (!(list = malloc( len * sizeof(WCHAR) )))
    {
        saver->failed = TRUE;
        return;
    }
    list[0] = 0;
    LIST_FOR_EACH_ENTRY( feature, &saver->package->features, MSIFEATURE, entry )
    {
        if (feature->Installed != state || feature->ActionRequest != INSTALLSTATE_ABSENT) continue;
        if (list[0]) lstrcatW( list, L"," );
        lstrcatW( list, feature->Feature );
    }
    if (list[0]) save_property( saver, property, list );
    free( list );
}

static BYTE *get_file_security( MSIPACKAGE *package, const WCHAR *path, DWORD *size )
{
    const SECURITY_INFORMATION info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    BYTE *sd = NULL;

    *size = 0;
    msi_disable_fs_redirection( package );
    GetFileSecurityW( path, info, NULL, 0, size );
    if (*size && (sd = malloc( *size )) && !GetFileSecurityW( path, info, sd, *size, size ))
    {
        free( sd );
        sd = NULL;
    }
    msi_revert_fs_redirection( package );
    if (!sd) *size = 0;
    return sd;
}

static void save_file( struct saver *saver, MSIFILE *file )
{
    WCHAR name[16], *copy;
    BYTE *sd;
    DWORD size;

    if (msi_get_file_attributes( saver->package, file->TargetPath ) == INVALID_FILE_ATTRIBUTES)
    {
        write_record( saver, RECORD_FILE, file->TargetPath, string_size( file->TargetPath ), NULL, 0, NULL, 0 );
        return;
    }
    swprintf( name, ARRAY_SIZE(name), L"f%x", saver->copies++ );
    if (!(copy = join( saver->folder, L"\\", name )) ||
        !msi_copy_file( saver->package, file->TargetPath, copy, TRUE ))
    {
        WARN( "failed to save %s (%lu)\n", debugstr_w(file->TargetPath), GetLastError() );
        saver->failed = TRUE;
        free( copy );
        return;
    }
    free( copy );
    sd = get_file_security( saver->package, file->TargetPath, &size );
    write_record( saver, RECORD_FILE, file->TargetPath, string_size( file->TargetPath ), name, string_size( name ), sd, size );
    free( sd );
}

static void save_value( struct saver *saver, const struct key_place *place, const WCHAR *path, HKEY key, const WCHAR *name )
{
    struct key_place *data;
    DWORD size = 0, type;
    LONG res;

    res = RegQueryValueExW( key, name, NULL, &type, NULL, &size );
    if (res)
    {
        if (res != ERROR_FILE_NOT_FOUND) saver->failed = TRUE;
        else write_record( saver, RECORD_VALUE, path, string_size( path ), name, string_size( name ), place, sizeof(*place) );
        return;
    }
    if (!(data = malloc( sizeof(*data) + sizeof(DWORD) + size )) ||
        RegQueryValueExW( key, name, NULL, &type, (BYTE *)(data + 1) + sizeof(DWORD), &size ))
        saver->failed = TRUE;
    else
    {
        *data = *place;
        *(DWORD *)(data + 1) = type;
        write_record( saver, RECORD_VALUE, path, string_size( path ), name, string_size( name ),
                      data, sizeof(*data) + sizeof(DWORD) + size );
    }
    free( data );
}

static void save_tree( struct saver *saver, const struct key_place *place, const WCHAR *path, HKEY key )
{
    WCHAR *name, *child;
    DWORD i, len, max_value = 0, max_key = 0;
    HKEY subkey;

    write_record( saver, RECORD_KEY, path, string_size( path ), place, sizeof(*place), NULL, 0 );
    if (RegQueryInfoKeyW( key, NULL, NULL, NULL, NULL, &max_key, NULL, NULL, &max_value, NULL, NULL, NULL ) ||
        !(name = malloc( (max( max_key, max_value ) + 1) * sizeof(WCHAR) )))
    {
        saver->failed = TRUE;
        return;
    }
    for (i = 0; !saver->failed; i++)
    {
        len = max_value + 1;
        if (RegEnumValueW( key, i, name, &len, NULL, NULL, NULL, NULL )) break;
        save_value( saver, place, path, key, name );
    }
    for (i = 0; !saver->failed; i++)
    {
        len = max_key + 1;
        if (RegEnumKeyExW( key, i, name, &len, NULL, NULL, NULL, NULL )) break;
        if (!(child = path[0] ? join( path, L"\\", name ) : wcsdup( name )) ||
            RegOpenKeyExW( key, name, 0, KEY_READ | place->view, &subkey ))
            saver->failed = TRUE;
        else
        {
            save_tree( saver, place, child, subkey );
            RegCloseKey( subkey );
        }
        free( child );
    }
    free( name );
}

static UINT save_registry_row( MSIRECORD *row, void *param )
{
    struct saver *saver = param;
    MSIPACKAGE *package = saver->package;
    const WCHAR *name = MSI_RecordGetString( row, 4 );
    WCHAR *path = NULL, *value = NULL;
    struct key_place place;
    BOOL whole_key = FALSE;
    MSICOMPONENT *comp;
    HKEY root, key;
    LONG res;

    comp = msi_get_loaded_component( package, MSI_RecordGetString( row, 6 ) );
    if (!comp || msi_get_component_action( package, comp ) != INSTALLSTATE_ABSENT) return ERROR_SUCCESS;

    if (MSI_RecordIsNull( row, 5 ) && name && name[0] && !name[1])
    {
        if (name[0] == '+') return ERROR_SUCCESS;
        whole_key = name[0] == '-' || name[0] == '*';
    }
    if (!msi_get_root_key( package, MSI_RecordGetInteger( row, 2 ), &root )) return ERROR_SUCCESS;

    deformat_string( package, MSI_RecordGetString( row, 3 ), &path );
    if (!path) return ERROR_SUCCESS;
    if (!whole_key) deformat_string( package, name, &value );

    place.root = (DWORD)(ULONG_PTR)root;
    place.view = msi_get_registry_view( comp );
    res = RegOpenKeyExW( root, path, 0, KEY_READ | place.view, &key );
    if (!res)
    {
        if (whole_key) save_tree( saver, &place, path, key );
        else save_value( saver, &place, path, key, value );
        RegCloseKey( key );
    }
    else if (res != ERROR_FILE_NOT_FOUND) saver->failed = TRUE;
    else if (!whole_key)
        write_record( saver, RECORD_VALUE, path, string_size( path ), value, string_size( value ), &place, sizeof(place) );
    free( path );
    free( value );
    return ERROR_SUCCESS;
}

static UINT open_product_root( MSIPACKAGE *package, DWORD root, BOOL create, HKEY *key )
{
    switch (root)
    {
    case ROOT_INSTALL_PROPERTIES:
        return MSIREG_OpenInstallProps( package->ProductCode, package->Context, NULL, key, create );
    case ROOT_PRODUCT:
        return MSIREG_OpenProductKey( package->ProductCode, NULL, package->Context, key, create );
    case ROOT_UNINSTALL:
        return MSIREG_OpenUninstallKey( package->ProductCode, package->platform, key, create );
    }
    return ERROR_INVALID_PARAMETER;
}

static void save_registry( struct saver *saver )
{
    struct key_place place = { 0, 0 };
    MSIQUERY *view;
    HKEY key;

    if (!MSI_DatabaseOpenViewW( saver->package->db, L"SELECT * FROM `Registry`", &view ))
    {
        if (MSI_IterateRecords( view, NULL, save_registry_row, saver )) saver->failed = TRUE;
        msiobj_release( &view->hdr );
    }
    for (place.root = ROOT_INSTALL_PROPERTIES; place.root <= ROOT_UNINSTALL; place.root++)
    {
        if (open_product_root( saver->package, place.root, FALSE, &key )) continue;
        save_tree( saver, &place, L"", key );
        RegCloseKey( key );
    }
}

static void save_packages( struct saver *saver )
{
    WCHAR name[16], *copy, *list = NULL, *longer;
    MSIPATCHINFO *patch;
    UINT count = 0;

    if (!(copy = join( saver->folder, L"\\", PRODUCT_FILE )) || !CopyFileW( saver->package->localfile, copy, TRUE ))
        saver->failed = TRUE;
    free( copy );

    LIST_FOR_EACH_ENTRY( patch, &saver->package->patches, MSIPATCHINFO, entry )
    {
        if (saver->failed) break;
        if (!patch->localfile) continue;
        swprintf( name, ARRAY_SIZE(name), L"p%x", count++ );
        if (!(copy = join( saver->folder, L"\\", name )) || !CopyFileW( patch->localfile, copy, TRUE ) ||
            !(longer = join( list ? list : L"", list ? L";" : L"", copy )))
            saver->failed = TRUE;
        else
        {
            free( list );
            list = longer;
        }
        free( copy );
    }
    save_property( saver, L"PATCH", list );
    free( list );
}

/* Called by the removal of the old product before it changes anything. */
void msi_save_state( MSIPACKAGE *package )
{
    struct saver saver = { package };
    WCHAR *unfinished, *finished;
    MSICOMPONENT *comp;
    MSIFOLDER *folder;
    MSIFILE *file;

    if (package->state_saved || package->restoring) return;
    package->state_saved = 1;

    if (!is_removal( package ) || !package->localfile || !(saver.folder = get_state_folder( package ))) return;

    unfinished = join( saver.folder, L"\\", STATE_FILE L".new" );
    finished = join( saver.folder, L"\\", STATE_FILE );
    saver.file = INVALID_HANDLE_VALUE;
    if (unfinished && finished)
        saver.file = CreateFileW( unfinished, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL );
    if (saver.file != INVALID_HANDLE_VALUE)
    {
        save_packages( &saver );
        save_property( &saver, L"ALLUSERS", package->Context == MSIINSTALLCONTEXT_MACHINE ? L"1" : L"" );
        save_features( &saver, L"ADDLOCAL", INSTALLSTATE_LOCAL );
        save_features( &saver, L"ADDSOURCE", INSTALLSTATE_SOURCE );
        save_features( &saver, L"ADVERTISE", INSTALLSTATE_ADVERTISED );
        LIST_FOR_EACH_ENTRY( folder, &package->folders, MSIFOLDER, entry )
            save_property( &saver, folder->Directory, folder->ResolvedTarget );
        LIST_FOR_EACH_ENTRY( comp, &package->components, MSICOMPONENT, entry )
        {
            if (comp->Enabled && comp->ActionRequest == INSTALLSTATE_ABSENT)
                write_record( &saver, RECORD_COMPONENT, comp->Component, string_size( comp->Component ), NULL, 0, NULL, 0 );
        }
        LIST_FOR_EACH_ENTRY( file, &package->files, MSIFILE, entry )
        {
            if (saver.failed) break;
            if (!file->TargetPath || msi_is_global_assembly( file->Component )) continue;
            if (msi_get_component_action( package, file->Component ) == INSTALLSTATE_ABSENT)
                save_file( &saver, file );
        }
        save_registry( &saver );
        if (!FlushFileBuffers( saver.file )) saver.failed = TRUE;
        CloseHandle( saver.file );
        if (saver.failed || !MoveFileExW( unfinished, finished, 0 ))
            ERR( "the state of %s could not be saved\n", debugstr_w(package->ProductCode) );
    }
    free( unfinished );
    free( finished );
    free( saver.folder );
}

/* Restoring */

static const BYTE *next_record( MSIPACKAGE *package, const BYTE *pos, struct record *record, const void *data[3] )
{
    const BYTE *end = package->restore_data + package->restore_size;
    DWORD i;

    if (!pos) pos = package->restore_data;
    if (!pos || (SIZE_T)(end - pos) < sizeof(*record)) return NULL;
    memcpy( record, pos, sizeof(*record) );
    pos += sizeof(*record);
    for (i = 0; i < 3; i++)
    {
        ULONGLONG size = ((ULONGLONG)record->size[i] + 7) & ~(ULONGLONG)7;

        if (size > (ULONGLONG)(end - pos)) return NULL;
        data[i] = record->size[i] ? pos : NULL;
        pos += size;
    }
    return pos;
}

static void restore_security( MSIPACKAGE *package, const WCHAR *path, const void *data )
{
    PSECURITY_DESCRIPTOR sd = (void *)data;
    SECURITY_DESCRIPTOR_CONTROL control;
    DWORD revision;

    if (GetSecurityDescriptorControl( sd, &control, &revision ) && (control & SE_DACL_AUTO_INHERITED))
        SetSecurityDescriptorControl( sd, SE_DACL_AUTO_INHERIT_REQ, SE_DACL_AUTO_INHERIT_REQ );

    msi_disable_fs_redirection( package );
    if (!SetFileSecurityW( path, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, sd ) &&
        !SetFileSecurityW( path, DACL_SECURITY_INFORMATION, sd ))
        WARN( "failed to restore the access rights of %s (%lu)\n", debugstr_w(path), GetLastError() );
    msi_revert_fs_redirection( package );
}

static void restore_file( MSIPACKAGE *package, const WCHAR *folder, const WCHAR *target, const WCHAR *name, const void *sd )
{
    WCHAR *copy = join( folder, L"\\", name ), *dir = wcsdup( target ), *end;

    if (dir && (end = wcsrchr( dir, '\\' )))
    {
        *end = 0;
        msi_create_full_path( package, dir );
    }
    free( dir );
    msi_set_file_attributes( package, target, FILE_ATTRIBUTE_NORMAL );
    if (!copy || !msi_copy_file( package, copy, target, FALSE ))
    {
        ERR( "failed to restore %s (%lu)\n", debugstr_w(target), GetLastError() );
        package->restore_failed = 1;
    }
    else if (sd) restore_security( package, target, sd );
    free( copy );
}

/* Called by the run that installs the old product again. */
UINT msi_load_state( MSIPACKAGE *package )
{
    const void *data[3];
    const BYTE *pos = NULL;
    struct record record;
    WCHAR *path, *folder;
    LARGE_INTEGER size;
    HANDLE file;
    DWORD read;

    if (is_removal( package ) || !(folder = get_state_folder( package ))) return ERROR_SUCCESS;

    path = join( folder, L"\\", STATE_FILE );
    file = path ? CreateFileW( path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL ) : INVALID_HANDLE_VALUE;
    free( path );
    if (file == INVALID_HANDLE_VALUE)
    {
        free( folder );
        return ERROR_INSTALL_FAILURE;
    }
    if (GetFileSizeEx( file, &size ) && size.QuadPart < MAXLONG && (package->restore_data = malloc( size.LowPart + 1 )) &&
        ReadFile( file, package->restore_data, size.LowPart, &read, NULL ) && read == size.LowPart)
    {
        package->restore_size = read;
        package->restoring = 1;
    }
    CloseHandle( file );
    if (!package->restoring)
    {
        free( folder );
        return ERROR_INSTALL_FAILURE;
    }
    while ((pos = next_record( package, pos, &record, data )))
    {
        if (record.kind == RECORD_PROPERTY)
            msi_set_property( package->db, data[0], data[1], -1 );
        else if (record.kind == RECORD_FILE && data[1])
            restore_file( package, folder, data[0], data[1], data[2] );
    }
    free( folder );
    return ERROR_SUCCESS;
}

/* Callers ask in the order in which the records were written, so the search goes on after the last hit. */
static BOOL has_record( MSIPACKAGE *package, enum record_kind kind, const WCHAR *name )
{
    const BYTE *pos, *start = package->restore_pos;
    const void *data[3];
    struct record record;
    BOOL wrapped = FALSE;

    for (pos = start;;)
    {
        if (!(pos = next_record( package, pos, &record, data )))
        {
            if (!start || wrapped) return FALSE;
            wrapped = TRUE;
            continue;
        }
        if (record.kind == kind && data[0] && !wcsicmp( data[0], name ))
        {
            package->restore_pos = pos;
            return TRUE;
        }
        if (wrapped && pos >= start) return FALSE;
    }
}

BOOL msi_restore_has_component( MSIPACKAGE *package, const WCHAR *component )
{
    return has_record( package, RECORD_COMPONENT, component );
}

BOOL msi_restore_has_file( MSIPACKAGE *package, const WCHAR *path )
{
    return has_record( package, RECORD_FILE, path );
}

/* Their work was done when the product was installed; again they would change the state that was saved. */
BOOL msi_restore_skips_action( const WCHAR *action )
{
    static const WCHAR *const actions[] =
    {
        L"AppSearch", L"CCPSearch", L"FindRelatedProducts", L"LaunchConditions", L"MoveFiles", L"PatchFiles",
        L"RemoveExistingProducts", L"RemoveFiles", L"RemoveIniValues", L"RemoveRegistryValues", L"RMCCPSearch"
    };
    UINT i;

    for (i = 0; i < ARRAY_SIZE(actions); i++)
        if (!wcscmp( action, actions[i] )) return TRUE;
    return FALSE;
}

/* Values go back last, over those that the package has written. */
void msi_restore_registry( MSIPACKAGE *package )
{
    const void *data[3];
    const BYTE *pos = NULL;
    struct key_place place;
    struct record record;
    HKEY root, key;
    LONG res;

    while ((pos = next_record( package, pos, &record, data )))
    {
        const BYTE *value = data[2];
        DWORD size = record.size[2];

        if (record.kind == RECORD_KEY && record.size[1] == sizeof(place)) memcpy( &place, data[1], sizeof(place) );
        else if (record.kind == RECORD_VALUE && size >= sizeof(place)) memcpy( &place, data[2], sizeof(place) );
        else continue;

        if (place.root == ROOT_INSTALL_PROPERTIES && data[1] && record.kind == RECORD_VALUE &&
            (!wcsicmp( data[1], L"LocalPackage" ) || !wcsicmp( data[1], L"ManagedLocalPackage" ))) continue;

        if (place.root > ROOT_UNINSTALL) root = (HKEY)(ULONG_PTR)(LONG)place.root;
        else if (open_product_root( package, place.root, TRUE, &root ))
        {
            package->restore_failed = 1;
            continue;
        }
        if (record.kind == RECORD_VALUE && size == sizeof(place))
        {
            if (!RegOpenKeyExW( root, data[0], 0, KEY_SET_VALUE | place.view, &key ))
            {
                RegDeleteValueW( key, data[1] );
                RegCloseKey( key );
            }
            res = ERROR_SUCCESS;
        }
        else if (!(res = RegCreateKeyExW( root, data[0], 0, NULL, 0, KEY_SET_VALUE | place.view, NULL, &key, NULL )))
        {
            if (record.kind == RECORD_VALUE)
                res = RegSetValueExW( key, data[1], 0, *(const DWORD *)(value + sizeof(place)),
                                      value + sizeof(place) + sizeof(DWORD), size - sizeof(place) - sizeof(DWORD) );
            RegCloseKey( key );
        }
        if (res)
        {
            ERR( "failed to restore %s in %s (%ld)\n", debugstr_w(data[1]), debugstr_w(data[0]), res );
            package->restore_failed = 1;
        }
        if (place.root <= ROOT_UNINSTALL) RegCloseKey( root );
    }
}

/* The upgrade */

BOOL msi_create_restore_folder( WCHAR name[FOLDER_NAME_LENGTH + 1] )
{
    SECURITY_ATTRIBUTES attributes = { sizeof(attributes) };
    WCHAR *path;
    LUID id;
    UINT i;
    BOOL ret = FALSE;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW( L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1,
                                                               &attributes.lpSecurityDescriptor, NULL )) return FALSE;
    for (i = 0; i < 16 && !ret; i++)
    {
        AllocateLocallyUniqueId( &id );
        swprintf( name, FOLDER_NAME_LENGTH + 1, L"%08x", (UINT)id.LowPart ^ (GetTickCount() << 12) );
        if (!(path = folder_path( name ))) break;
        ret = CreateDirectoryW( path, &attributes );
        if (ret && !is_trusted_folder( path ))
        {
            RemoveDirectoryW( path );
            ret = FALSE;
        }
        free( path );
        if (!ret && GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    LocalFree( attributes.lpSecurityDescriptor );
    if (!ret) WARN( "no folder to save the old product\n" );
    return ret;
}

/* Keeps the folder for a rollback when the product is gone and its state is complete. */
void msi_add_removed_product( MSIPACKAGE *package, const WCHAR *name, BOOL removed )
{
    WCHAR *path = folder_path( name ), *state = path ? join( path, L"\\", STATE_FILE ) : NULL;
    struct removed_product *product;

    if (removed && state && GetFileAttributesW( state ) != INVALID_FILE_ATTRIBUTES &&
        (product = malloc( sizeof(*product) )))
    {
        lstrcpynW( product->name, name, ARRAY_SIZE(product->name) );
        list_add_head( &package->removed_products, &product->entry );
    }
    else if (path) delete_folder( path );
    free( state );
    free( path );
}

static BOOL run_restore( const WCHAR *path, const WCHAR *name )
{
    static const WCHAR format[] = L"msiexec /qn /i \"%s\\" PRODUCT_FILE L"\" MSIRESTOREDIR=%s";
    SIZE_T len = ARRAY_SIZE(format) + lstrlenW( path ) + lstrlenW( name );
    WCHAR *cmd = malloc( len * sizeof(WCHAR) );
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION info;
    DWORD code = ERROR_INSTALL_FAILURE;
    BOOL ret;

    if (!cmd) return FALSE;
    swprintf( cmd, len, format, path, name );
    ret = CreateProcessW( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &info );
    free( cmd );
    if (!ret) return FALSE;
    CloseHandle( info.hThread );
    WaitForSingleObject( info.hProcess, INFINITE );
    GetExitCodeProcess( info.hProcess, &code );
    CloseHandle( info.hProcess );
    return code == ERROR_SUCCESS || code == ERROR_SUCCESS_REBOOT_REQUIRED || code == ERROR_SUCCESS_REBOOT_INITIATED;
}

UINT msi_restore_products( MSIPACKAGE *package )
{
    struct removed_product *product, *next;
    WCHAR *path;

    LIST_FOR_EACH_ENTRY_SAFE( product, next, &package->removed_products, struct removed_product, entry )
    {
        list_remove( &product->entry );
        if ((path = folder_path( product->name )))
        {
            if (run_restore( path, product->name )) delete_folder( path );
            else ERR( "the old product could not be restored, its files are in %s\n", debugstr_w(path) );
        }
        free( path );
        free( product );
    }
    return ERROR_SUCCESS;
}

void msi_forget_products( MSIPACKAGE *package )
{
    struct removed_product *product, *next;
    WCHAR *path;

    LIST_FOR_EACH_ENTRY_SAFE( product, next, &package->removed_products, struct removed_product, entry )
    {
        list_remove( &product->entry );
        if ((path = folder_path( product->name ))) delete_folder( path );
        free( path );
        free( product );
    }
}
