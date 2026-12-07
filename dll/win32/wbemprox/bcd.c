/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     root\WMI BcdStore / BcdObject / Bcd*Element classes over the
 *              bcdstore contract (BCD hive or freeldr.ini, chosen by bcdstore)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Class and method shapes follow the public Windows BCD WMI provider
 * documentation. Every read and write goes through sdk/lib/bcdstore; this
 * file never touches the BCD hive or freeldr.ini itself.
 */

#define COBJMACROS

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "wbemcli.h"

#include "wine/debug.h"
#include "wbemprox_private.h"

#include <reactos/bcdstore.h>

WINE_DEFAULT_DEBUG_CHANNEL(wbemprox);

/* ---- schema ------------------------------------------------------------ */

#define BCD_ELEMENT_KEYS \
    { L"ObjectId",      CIM_STRING|COL_FLAG_DYNAMIC|COL_FLAG_KEY }, \
    { L"StoreFilePath", CIM_STRING|COL_FLAG_DYNAMIC|COL_FLAG_KEY }, \
    { L"Type",          CIM_UINT32|COL_FLAG_KEY }

const struct column col_bcdstore[] =
{
    { L"FilePath",         CIM_STRING|COL_FLAG_DYNAMIC|COL_FLAG_KEY },
    /* methods */
    { L"CreateObject",     CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"DeleteObject",     CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"EnumerateObjects", CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"ExportStore",      CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"ImportStore",      CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"OpenObject",       CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"OpenStore",        CIM_FLAG_ARRAY|COL_FLAG_METHOD },
};

const struct column col_bcdobject[] =
{
    { L"Id",                    CIM_STRING|COL_FLAG_DYNAMIC|COL_FLAG_KEY },
    { L"StoreFilePath",         CIM_STRING|COL_FLAG_DYNAMIC|COL_FLAG_KEY },
    { L"Type",                  CIM_UINT32 },
    /* methods */
    { L"DeleteElement",         CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"EnumerateElements",     CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"EnumerateElementTypes", CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"GetElement",            CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"SetBooleanElement",     CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"SetIntegerElement",     CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"SetObjectElement",      CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"SetObjectListElement",  CIM_FLAG_ARRAY|COL_FLAG_METHOD },
    { L"SetStringElement",      CIM_FLAG_ARRAY|COL_FLAG_METHOD },
};

const struct column col_bcdelement[] = { BCD_ELEMENT_KEYS };
const struct column col_bcddeviceelement[] = { BCD_ELEMENT_KEYS };
const struct column col_bcdbooleanelement[] =
    { BCD_ELEMENT_KEYS, { L"Boolean", CIM_BOOLEAN } };
const struct column col_bcdintegerelement[] =
    { BCD_ELEMENT_KEYS, { L"Integer", CIM_UINT64 } };
const struct column col_bcdstringelement[] =
    { BCD_ELEMENT_KEYS, { L"String", CIM_STRING|COL_FLAG_DYNAMIC } };
const struct column col_bcdobjectelement[] =
    { BCD_ELEMENT_KEYS, { L"Id", CIM_STRING|COL_FLAG_DYNAMIC } };
const struct column col_bcdobjectlistelement[] =
    { BCD_ELEMENT_KEYS, { L"Ids", CIM_STRING|CIM_FLAG_ARRAY|COL_FLAG_DYNAMIC } };

/* Same layout as builtin.c's record_param (__PARAMETERS): packed, as table rows are read by column size */
#pragma pack(push,1)
struct record_bcdparam
{
    const WCHAR *class;
    const WCHAR *method;
    INT32        direction;
    const WCHAR *parameter;
    UINT32       type;
    UINT32       defaultvalue;
};
#pragma pack(pop)

#define OUT_RV(c, m) { c, m, -1, L"ReturnValue", CIM_BOOLEAN }
struct bcd_param_table
{
    struct record_bcdparam rows[BCD_PARAM_COUNT];
};

/* __PARAMETERS rows of root\wmi (registered in builtin.c) */
const struct bcd_param_table data_bcdparam =
{{
    { L"BcdStore", L"CreateObject", 1, L"Id", CIM_STRING },
    { L"BcdStore", L"CreateObject", 1, L"Type", CIM_UINT32 },
    { L"BcdStore", L"CreateObject", -1, L"Object", CIM_OBJECT },
    OUT_RV( L"BcdStore", L"CreateObject" ),
    { L"BcdStore", L"DeleteObject", 1, L"Id", CIM_STRING },
    OUT_RV( L"BcdStore", L"DeleteObject" ),
    { L"BcdStore", L"EnumerateObjects", 1, L"Type", CIM_UINT32 },
    { L"BcdStore", L"EnumerateObjects", -1, L"Objects", CIM_OBJECT|CIM_FLAG_ARRAY },
    OUT_RV( L"BcdStore", L"EnumerateObjects" ),
    { L"BcdStore", L"ExportStore", 1, L"File", CIM_STRING },
    OUT_RV( L"BcdStore", L"ExportStore" ),
    { L"BcdStore", L"ImportStore", 1, L"File", CIM_STRING },
    OUT_RV( L"BcdStore", L"ImportStore" ),
    { L"BcdStore", L"OpenObject", 1, L"Id", CIM_STRING },
    { L"BcdStore", L"OpenObject", -1, L"Object", CIM_OBJECT },
    OUT_RV( L"BcdStore", L"OpenObject" ),
    { L"BcdStore", L"OpenStore", 1, L"File", CIM_STRING },
    { L"BcdStore", L"OpenStore", -1, L"Store", CIM_OBJECT },
    OUT_RV( L"BcdStore", L"OpenStore" ),
    { L"BcdObject", L"DeleteElement", 1, L"Type", CIM_UINT32 },
    OUT_RV( L"BcdObject", L"DeleteElement" ),
    { L"BcdObject", L"EnumerateElements", -1, L"Elements", CIM_OBJECT|CIM_FLAG_ARRAY },
    OUT_RV( L"BcdObject", L"EnumerateElements" ),
    { L"BcdObject", L"EnumerateElementTypes", -1, L"Types", CIM_UINT32|CIM_FLAG_ARRAY },
    OUT_RV( L"BcdObject", L"EnumerateElementTypes" ),
    { L"BcdObject", L"GetElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"GetElement", -1, L"Element", CIM_OBJECT },
    OUT_RV( L"BcdObject", L"GetElement" ),
    { L"BcdObject", L"SetBooleanElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"SetBooleanElement", 1, L"Boolean", CIM_BOOLEAN },
    OUT_RV( L"BcdObject", L"SetBooleanElement" ),
    { L"BcdObject", L"SetIntegerElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"SetIntegerElement", 1, L"Integer", CIM_UINT64 },
    OUT_RV( L"BcdObject", L"SetIntegerElement" ),
    { L"BcdObject", L"SetObjectElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"SetObjectElement", 1, L"Id", CIM_STRING },
    OUT_RV( L"BcdObject", L"SetObjectElement" ),
    { L"BcdObject", L"SetObjectListElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"SetObjectListElement", 1, L"Ids", CIM_STRING|CIM_FLAG_ARRAY },
    OUT_RV( L"BcdObject", L"SetObjectListElement" ),
    { L"BcdObject", L"SetStringElement", 1, L"Type", CIM_UINT32 },
    { L"BcdObject", L"SetStringElement", 1, L"String", CIM_STRING },
    OUT_RV( L"BcdObject", L"SetStringElement" ),
}};

#pragma pack(push,1)
struct record_bcdstore
{
    const WCHAR  *filepath;
    class_method *create_object;
    class_method *delete_object;
    class_method *enumerate_objects;
    class_method *export_store;
    class_method *import_store;
    class_method *open_object;
    class_method *open_store;
};
struct record_bcdobject
{
    const WCHAR  *id;
    const WCHAR  *storefilepath;
    UINT32        type;
    class_method *delete_element;
    class_method *enumerate_elements;
    class_method *enumerate_element_types;
    class_method *get_element;
    class_method *set_boolean_element;
    class_method *set_integer_element;
    class_method *set_object_element;
    class_method *set_object_list_element;
    class_method *set_string_element;
};
struct record_bcdelement
{
    const WCHAR *objectid;
    const WCHAR *storefilepath;
    UINT32       type;
};
#pragma pack(pop)

/* ---- helpers --------------------------------------------------------- */

/* File stores opened through BcdStore.OpenStore in this process, so their
 * objects stay addressable by path ("" = the system store, always present). */
static CRITICAL_SECTION bcd_cs;
static CRITICAL_SECTION_DEBUG bcd_debug =
{
    0, 0, &bcd_cs,
    { &bcd_debug.ProcessLocksList, &bcd_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": bcd_cs") }
};
static CRITICAL_SECTION bcd_cs = { &bcd_debug, -1, 0, 0, 0, 0 };
static WCHAR **bcd_files;
static UINT bcd_file_count;

static void remember_store_file( const WCHAR *path )
{
    WCHAR **tmp, *copy;
    UINT i;

    if (!path || !*path) return;
    EnterCriticalSection( &bcd_cs );
    for (i = 0; i < bcd_file_count; i++)
        if (!wcsicmp( bcd_files[i], path )) break;
    if (i == bcd_file_count && (copy = wcsdup( path )))
    {
        if ((tmp = realloc( bcd_files, (bcd_file_count + 1) * sizeof(*tmp) )))
        {
            bcd_files = tmp;
            bcd_files[bcd_file_count++] = copy;
        }
        else free( copy );
    }
    LeaveCriticalSection( &bcd_cs );
}

/* Snapshot of the store paths: "" first, then the opened files */
static WCHAR **get_store_paths( UINT *count )
{
    WCHAR **ret;
    UINT i;

    EnterCriticalSection( &bcd_cs );
    if ((ret = calloc( bcd_file_count + 1, sizeof(*ret) )))
    {
        ret[0] = wcsdup( L"" );
        for (i = 0; i < bcd_file_count; i++) ret[i + 1] = wcsdup( bcd_files[i] );
        *count = bcd_file_count + 1;
    }
    LeaveCriticalSection( &bcd_cs );
    return ret;
}

static void free_store_paths( WCHAR **paths, UINT count )
{
    UINT i;
    for (i = 0; i < count; i++) free( paths[i] );
    free( paths );
}

static HRESULT map_bcd_error( DWORD error )
{
    switch (error)
    {
    case ERROR_SUCCESS:             return S_OK;
    case ERROR_ACCESS_DENIED:
    case ERROR_PRIVILEGE_NOT_HELD:  return WBEM_E_ACCESS_DENIED;
    case ERROR_NOT_SUPPORTED:       return WBEM_E_NOT_SUPPORTED;
    case ERROR_NOT_FOUND:
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:      return WBEM_E_NOT_FOUND;
    case ERROR_INVALID_PARAMETER:   return WBEM_E_INVALID_PARAMETER;
    case ERROR_ALREADY_EXISTS:      return WBEM_E_ALREADY_EXISTS;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:         return E_OUTOFMEMORY;
    default:                        return HRESULT_FROM_WIN32( error );
    }
}

static DWORD open_store( const WCHAR *path, PBCD_STORE *store )
{
    return (!path || !*path) ? BcdOpenSystemStore( store ) : BcdOpenStoreFile( path, store );
}

static BOOL match_bcd_row( const struct table *table, UINT row, const struct expr *cond, enum fill_status *status )
{
    LONGLONG val;
    UINT type;

    if (!cond)
    {
        *status = FILL_STATUS_UNFILTERED;
        return TRUE;
    }
    if (eval_cond( table, row, cond, &val, &type ) != S_OK)
    {
        *status = FILL_STATUS_FAILED;
        return FALSE;
    }
    *status = FILL_STATUS_FILTERED;
    return val != 0;
}

static BOOL grow_table( struct table *table, UINT row_count, UINT row_size )
{
    if (row_count <= table->num_rows_allocated) return TRUE;
    {
        UINT count = max( row_count, max( 8, table->num_rows_allocated * 2 ) );
        BYTE *data = realloc( table->data, count * row_size );
        if (!data) return FALSE;
        memset( data + table->num_rows_allocated * row_size, 0, (count - table->num_rows_allocated) * row_size );
        table->data = data;
        table->num_rows_allocated = count;
    }
    return TRUE;
}

static WCHAR *guid_text( const GUID *id )
{
    WCHAR buf[40];
    BcdGuidToString( id, buf, ARRAY_SIZE(buf) );
    return wcsdup( buf );
}

/* Quoted WQL string: backslash and double quote escaped */
static WCHAR *quote_path_string( const WCHAR *str )
{
    UINT len = 0, i, j;
    WCHAR *ret;

    for (i = 0; str[i]; i++) len += (str[i] == '\\' || str[i] == '"') ? 2 : 1;
    if (!(ret = malloc( (len + 3) * sizeof(WCHAR) ))) return NULL;
    ret[0] = '"';
    for (i = 0, j = 1; str[i]; i++)
    {
        if (str[i] == '\\' || str[i] == '"') ret[j++] = '\\';
        ret[j++] = str[i];
    }
    ret[j++] = '"';
    ret[j] = 0;
    return ret;
}

static HRESULT get_instance( const WCHAR *path, IWbemClassObject **obj )
{
    return get_object( WBEMPROX_NAMESPACE_WMI, path, obj );
}

static HRESULT get_store_instance( const WCHAR *file, IWbemClassObject **obj )
{
    WCHAR *quoted, *path;
    UINT len;
    HRESULT hr;

    if (!(quoted = quote_path_string( file ))) return E_OUTOFMEMORY;
    len = lstrlenW( quoted ) + 32;
    if ((path = malloc( len * sizeof(WCHAR) )))
    {
        swprintf( path, len, L"BcdStore.FilePath=%s", quoted );
        hr = get_instance( path, obj );
        free( path );
    }
    else hr = E_OUTOFMEMORY;
    free( quoted );
    return hr;
}

static HRESULT get_object_instance( const WCHAR *file, const GUID *id, IWbemClassObject **obj )
{
    WCHAR *quoted, *path, idtext[40];
    UINT len;
    HRESULT hr;

    BcdGuidToString( id, idtext, ARRAY_SIZE(idtext) );
    if (!(quoted = quote_path_string( file ))) return E_OUTOFMEMORY;
    len = lstrlenW( quoted ) + 96;
    if ((path = malloc( len * sizeof(WCHAR) )))
    {
        swprintf( path, len, L"BcdObject.Id=\"%s\",StoreFilePath=%s", idtext, quoted );
        hr = get_instance( path, obj );
        free( path );
    }
    else hr = E_OUTOFMEMORY;
    free( quoted );
    return hr;
}

static const WCHAR *element_class( ULONG element )
{
    switch (BCD_FORMAT( element ))
    {
    case BCD_FORMAT_DEVICE:     return L"BcdDeviceElement";
    case BCD_FORMAT_STRING:     return L"BcdStringElement";
    case BCD_FORMAT_OBJECT:     return L"BcdObjectElement";
    case BCD_FORMAT_OBJECTLIST: return L"BcdObjectListElement";
    case BCD_FORMAT_INTEGER:    return L"BcdIntegerElement";
    case BCD_FORMAT_BOOLEAN:    return L"BcdBooleanElement";
    default:                    return L"BcdElement";
    }
}

static HRESULT get_element_instance( const WCHAR *file, const GUID *id, ULONG element, IWbemClassObject **obj )
{
    WCHAR *quoted, *path, idtext[40];
    UINT len;
    HRESULT hr;

    BcdGuidToString( id, idtext, ARRAY_SIZE(idtext) );
    if (!(quoted = quote_path_string( file ))) return E_OUTOFMEMORY;
    len = lstrlenW( quoted ) + 128;
    if ((path = malloc( len * sizeof(WCHAR) )))
    {
        swprintf( path, len, L"%s.ObjectId=\"%s\",StoreFilePath=%s,Type=%lu",
                  element_class( element ), idtext, quoted, element );
        hr = get_instance( path, obj );
        free( path );
    }
    else hr = E_OUTOFMEMORY;
    free( quoted );
    return hr;
}

static WCHAR *get_string_param( IWbemClassObject *obj, const WCHAR *name )
{
    VARIANT var;
    WCHAR *ret = NULL;

    if (!obj || IWbemClassObject_Get( obj, name, 0, &var, NULL, NULL ) != S_OK) return NULL;
    if (V_VT( &var ) == VT_BSTR) ret = wcsdup( V_BSTR( &var ) ? V_BSTR( &var ) : L"" );
    else if (V_VT( &var ) == VT_NULL || V_VT( &var ) == VT_EMPTY) ret = wcsdup( L"" );
    VariantClear( &var );
    return ret;
}

static BOOL get_integer_param( IWbemClassObject *obj, const WCHAR *name, ULONGLONG *value )
{
    VARIANT var, conv;
    BOOL ret = FALSE;

    if (!obj || IWbemClassObject_Get( obj, name, 0, &var, NULL, NULL ) != S_OK) return FALSE;
    if (V_VT( &var ) == VT_BSTR && V_BSTR( &var ))
    {
        WCHAR *end;
        *value = _wcstoui64( V_BSTR( &var ), &end, 0 );
        ret = (end != V_BSTR( &var ) && !*end);
    }
    else if (V_VT( &var ) != VT_NULL && V_VT( &var ) != VT_EMPTY)
    {
        VariantInit( &conv );
        if (VariantChangeType( &conv, &var, 0, VT_UI8 ) == S_OK)
        {
            *value = V_UI8( &conv );
            ret = TRUE;
        }
        else if (VariantChangeType( &conv, &var, 0, VT_I8 ) == S_OK)
        {
            *value = (ULONGLONG)V_I8( &conv );
            ret = TRUE;
        }
    }
    VariantClear( &var );
    return ret;
}

/* Out-parameter object with ReturnValue = TRUE; *params is NULL when the caller wants none */
static HRESULT create_out_params( const WCHAR *class, const WCHAR *method, IWbemClassObject **out,
                                  IWbemClassObject **params )
{
    IWbemClassObject *sig;
    VARIANT var;
    HRESULT hr;

    *params = NULL;
    if (!out) return S_OK;
    if ((hr = create_signature( WBEMPROX_NAMESPACE_WMI, class, method, PARAM_OUT, &sig )) != S_OK) return hr;
    if (!sig) return WBEM_E_FAILED;
    hr = IWbemClassObject_SpawnInstance( sig, 0, params );
    IWbemClassObject_Release( sig );
    if (hr != S_OK) return hr;
    V_VT( &var ) = VT_BOOL;
    V_BOOL( &var ) = VARIANT_TRUE;
    return IWbemClassObject_Put( *params, L"ReturnValue", 0, &var, CIM_BOOLEAN );
}

static HRESULT put_object( IWbemClassObject *params, const WCHAR *name, IWbemClassObject *obj )
{
    VARIANT var;

    if (!params) return S_OK;
    V_VT( &var ) = VT_UNKNOWN;
    V_UNKNOWN( &var ) = (IUnknown *)obj;
    return IWbemClassObject_Put( params, name, 0, &var, CIM_OBJECT );
}

static HRESULT put_object_array( IWbemClassObject *params, const WCHAR *name, IWbemClassObject **objs, UINT count )
{
    SAFEARRAY *sa;
    VARIANT var;
    LONG i;
    HRESULT hr;

    if (!params) return S_OK;
    if (!(sa = SafeArrayCreateVector( VT_UNKNOWN, 0, count ))) return E_OUTOFMEMORY;
    for (i = 0; i < (LONG)count; i++)
    {
        if ((hr = SafeArrayPutElement( sa, &i, objs[i] )) != S_OK)
        {
            SafeArrayDestroy( sa );
            return hr;
        }
    }
    V_VT( &var ) = VT_ARRAY | VT_UNKNOWN;
    V_ARRAY( &var ) = sa;
    hr = IWbemClassObject_Put( params, name, 0, &var, CIM_OBJECT|CIM_FLAG_ARRAY );
    SafeArrayDestroy( sa );
    return hr;
}

static HRESULT finish_out_params( HRESULT hr, IWbemClassObject *params, IWbemClassObject **out )
{
    if (hr == S_OK && out)
    {
        *out = params;
        return S_OK;
    }
    if (params) IWbemClassObject_Release( params );
    return hr;
}

/* The store and object an instance method runs on */
struct bcd_target
{
    WCHAR *file;
    PBCD_STORE store;
    GUID id;
};

static HRESULT open_target( IWbemClassObject *obj, BOOL object, struct bcd_target *target )
{
    WCHAR *idtext = NULL;
    DWORD error;

    memset( target, 0, sizeof(*target) );
    if (!(target->file = get_string_param( obj, object ? L"StoreFilePath" : L"FilePath" )))
        return WBEM_E_INVALID_PARAMETER;
    if (object)
    {
        if (!(idtext = get_string_param( obj, L"Id" )) || !BcdStringToGuid( idtext, &target->id ))
        {
            free( idtext );
            free( target->file );
            return WBEM_E_INVALID_PARAMETER;
        }
        free( idtext );
    }
    if ((error = open_store( target->file, &target->store )))
    {
        free( target->file );
        return map_bcd_error( error );
    }
    return S_OK;
}

static void close_target( struct bcd_target *target )
{
    if (target->store) BcdCloseStore( target->store );
    free( target->file );
}

static HRESULT resolve_id_param( struct bcd_target *target, IWbemClassObject *in, const WCHAR *name, GUID *id )
{
    WCHAR *text = get_string_param( in, name );
    DWORD error;

    if (!text || !*text)
    {
        free( text );
        return WBEM_E_INVALID_PARAMETER;
    }
    error = BcdResolveId( target->store, text, id );
    free( text );
    return map_bcd_error( error );
}

/* ---- fill functions ---------------------------------------------------- */

enum fill_status fill_bcdstore( struct table *table, const struct expr *cond )
{
    struct record_bcdstore *rec;
    enum fill_status status = FILL_STATUS_UNFILTERED;
    WCHAR **paths;
    UINT count, i, row = 0;

    if (!(paths = get_store_paths( &count ))) return FILL_STATUS_FAILED;
    if (!grow_table( table, count, sizeof(*rec) ))
    {
        free_store_paths( paths, count );
        return FILL_STATUS_FAILED;
    }
    for (i = 0; i < count; i++)
    {
        rec = (struct record_bcdstore *)(table->data + row * sizeof(*rec));
        rec->filepath          = paths[i];
        paths[i]               = NULL;
        rec->create_object     = bcdstore_create_object;
        rec->delete_object     = bcdstore_delete_object;
        rec->enumerate_objects = bcdstore_enumerate_objects;
        rec->export_store      = bcdstore_export_store;
        rec->import_store      = bcdstore_import_store;
        rec->open_object       = bcdstore_open_object;
        rec->open_store        = bcdstore_open_store;
        if (!match_bcd_row( table, row, cond, &status )) free_row_values( table, row );
        else row++;
    }
    free_store_paths( paths, count );
    table->num_rows = row;
    return status;
}

enum fill_status fill_bcdobject( struct table *table, const struct expr *cond )
{
    struct record_bcdobject *rec;
    enum fill_status status = FILL_STATUS_UNFILTERED;
    PBCD_STORE store;
    WCHAR **paths;
    GUID *ids;
    ULONG count, type, i;
    UINT npaths, p, row = 0;

    if (!(paths = get_store_paths( &npaths ))) return FILL_STATUS_FAILED;
    for (p = 0; p < npaths; p++)
    {
        if (open_store( paths[p], &store )) continue;
        if (!BcdEnumerateObjects( store, 0, &ids, &count ))
        {
            for (i = 0; i < count; i++)
            {
                if (BcdGetObjectType( store, &ids[i], &type )) type = 0;
                if (!grow_table( table, row + 1, sizeof(*rec) )) break;
                rec = (struct record_bcdobject *)(table->data + row * sizeof(*rec));
                rec->id                      = guid_text( &ids[i] );
                rec->storefilepath           = wcsdup( paths[p] );
                rec->type                    = type;
                rec->delete_element          = bcdobject_delete_element;
                rec->enumerate_elements      = bcdobject_enumerate_elements;
                rec->enumerate_element_types = bcdobject_enumerate_element_types;
                rec->get_element             = bcdobject_get_element;
                rec->set_boolean_element     = bcdobject_set_boolean_element;
                rec->set_integer_element     = bcdobject_set_integer_element;
                rec->set_object_element      = bcdobject_set_object_element;
                rec->set_object_list_element = bcdobject_set_object_list_element;
                rec->set_string_element      = bcdobject_set_string_element;
                if (!match_bcd_row( table, row, cond, &status )) free_row_values( table, row );
                else row++;
            }
            BcdFree( ids );
        }
        BcdCloseStore( store );
    }
    free_store_paths( paths, npaths );
    table->num_rows = row;
    return status;
}

/* Value column of an element row, by format */
static UINT element_row_size( ULONG format )
{
    UINT size = sizeof(struct record_bcdelement);
    switch (format)
    {
    case BCD_FORMAT_BOOLEAN:    return size + sizeof(int);
    case BCD_FORMAT_INTEGER:    return size + sizeof(UINT64);
    case BCD_FORMAT_STRING:
    case BCD_FORMAT_OBJECT:     return size + sizeof(WCHAR *);
    case BCD_FORMAT_OBJECTLIST: return size + sizeof(struct array *);
    default:                    return size;
    }
}

static struct array *multi_sz_to_array( const WCHAR *multi )
{
    struct array *ret;
    const WCHAR *p;
    UINT count = 0, i;

    if (!(ret = calloc( 1, sizeof(*ret) ))) return NULL;
    for (p = multi; p && *p; p += lstrlenW( p ) + 1) count++;
    ret->elem_size = sizeof(WCHAR *);
    ret->count = count;
    if (count && !(ret->ptr = calloc( count, sizeof(WCHAR *) )))
    {
        free( ret );
        return NULL;
    }
    for (p = multi, i = 0; i < count; p += lstrlenW( p ) + 1, i++)
        ((WCHAR **)ret->ptr)[i] = wcsdup( p );
    return ret;
}

static void set_element_value( BYTE *ptr, ULONG format, const BCD_VALUE *value )
{
    switch (format)
    {
    case BCD_FORMAT_BOOLEAN:    *(int *)ptr = value->Boolean ? -1 : 0; break;
    case BCD_FORMAT_INTEGER:    memcpy( ptr, &value->Integer, sizeof(UINT64) ); break;
    case BCD_FORMAT_STRING:
    case BCD_FORMAT_OBJECT:     *(WCHAR **)ptr = wcsdup( value->String ? value->String : L"" ); break;
    case BCD_FORMAT_OBJECTLIST: *(struct array **)ptr = multi_sz_to_array( value->String ); break;
    default: break;
    }
}

/* format 0 = every element (BcdElement) with the key columns only */
static enum fill_status fill_elements( struct table *table, const struct expr *cond, ULONG format )
{
    enum fill_status status = FILL_STATUS_UNFILTERED;
    UINT row_size = element_row_size( format ), npaths, p, row = 0;
    struct record_bcdelement *rec;
    PBCD_STORE store;
    BCD_VALUE value;
    WCHAR **paths;
    GUID *ids;
    ULONG *elements, count, nelements, i, e;

    if (!(paths = get_store_paths( &npaths ))) return FILL_STATUS_FAILED;
    for (p = 0; p < npaths; p++)
    {
        if (open_store( paths[p], &store )) continue;
        if (!BcdEnumerateObjects( store, 0, &ids, &count ))
        {
            for (i = 0; i < count; i++)
            {
                if (BcdEnumerateElements( store, &ids[i], &elements, &nelements )) continue;
                for (e = 0; e < nelements; e++)
                {
                    if (format && BCD_FORMAT( elements[e] ) != format) continue;
                    if (!grow_table( table, row + 1, row_size )) break;
                    rec = (struct record_bcdelement *)(table->data + row * row_size);
                    rec->objectid      = guid_text( &ids[i] );
                    rec->storefilepath = wcsdup( paths[p] );
                    rec->type          = elements[e];
                    if (format && format != BCD_FORMAT_DEVICE)
                    {
                        memset( &value, 0, sizeof(value) );
                        if (!BcdGetElement( store, &ids[i], elements[e], &value ))
                        {
                            set_element_value( (BYTE *)(rec + 1), format, &value );
                            BcdFreeValue( &value );
                        }
                        else if (format == BCD_FORMAT_STRING || format == BCD_FORMAT_OBJECT)
                            *(WCHAR **)(rec + 1) = wcsdup( L"" );
                    }
                    if (!match_bcd_row( table, row, cond, &status )) free_row_values( table, row );
                    else row++;
                }
                BcdFree( elements );
            }
            BcdFree( ids );
        }
        BcdCloseStore( store );
    }
    free_store_paths( paths, npaths );
    table->num_rows = row;
    return status;
}

enum fill_status fill_bcdelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, 0 ); }
enum fill_status fill_bcddeviceelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_DEVICE ); }
enum fill_status fill_bcdbooleanelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_BOOLEAN ); }
enum fill_status fill_bcdintegerelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_INTEGER ); }
enum fill_status fill_bcdstringelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_STRING ); }
enum fill_status fill_bcdobjectelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_OBJECT ); }
enum fill_status fill_bcdobjectlistelement( struct table *table, const struct expr *cond )
{ return fill_elements( table, cond, BCD_FORMAT_OBJECTLIST ); }

/* ---- BcdStore methods ---------------------------------------------------- */

HRESULT bcdstore_open_store( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params, *store_obj = NULL;
    PBCD_STORE store;
    WCHAR *file;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!(file = get_string_param( in, L"File" ))) return WBEM_E_INVALID_PARAMETER;
    if ((hr = map_bcd_error( open_store( file, &store ) )) == S_OK)
    {
        BcdCloseStore( store );
        remember_store_file( file );
        hr = get_store_instance( file, &store_obj );
    }
    if (hr == S_OK) hr = create_out_params( L"BcdStore", L"OpenStore", out, &params );
    else params = NULL;
    if (hr == S_OK) hr = put_object( params, L"Store", store_obj );
    if (store_obj) IWbemClassObject_Release( store_obj );
    free( file );
    return finish_out_params( hr, params, out );
}

HRESULT bcdstore_enumerate_objects( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params = NULL, **objs = NULL;
    struct bcd_target target;
    ULONGLONG type = 0;
    ULONG count = 0, i, made = 0;
    GUID *ids = NULL;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!get_integer_param( in, L"Type", &type )) return WBEM_E_INVALID_PARAMETER;
    if ((hr = open_target( obj, FALSE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdEnumerateObjects( target.store, (ULONG)type, &ids, &count ) );
    /* instances are filled from fresh store handles */
    BcdCloseStore( target.store );
    target.store = NULL;
    if (hr == S_OK && count && !(objs = calloc( count, sizeof(*objs) ))) hr = E_OUTOFMEMORY;
    for (i = 0; hr == S_OK && i < count; i++)
    {
        if ((hr = get_object_instance( target.file, &ids[i], &objs[i] )) == S_OK) made++;
    }
    if (hr == S_OK) hr = create_out_params( L"BcdStore", L"EnumerateObjects", out, &params );
    if (hr == S_OK) hr = put_object_array( params, L"Objects", objs, made );
    for (i = 0; i < made; i++) IWbemClassObject_Release( objs[i] );
    free( objs );
    if (ids) BcdFree( ids );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdstore_open_object( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params = NULL, *object = NULL;
    struct bcd_target target;
    ULONG type;
    GUID id;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if ((hr = open_target( obj, FALSE, &target )) != S_OK) return hr;
    if ((hr = resolve_id_param( &target, in, L"Id", &id )) == S_OK)
        hr = map_bcd_error( BcdGetObjectType( target.store, &id, &type ) );
    BcdCloseStore( target.store );
    target.store = NULL;
    if (hr == S_OK) hr = get_object_instance( target.file, &id, &object );
    if (hr == S_OK) hr = create_out_params( L"BcdStore", L"OpenObject", out, &params );
    if (hr == S_OK) hr = put_object( params, L"Object", object );
    if (object) IWbemClassObject_Release( object );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdstore_create_object( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params = NULL, *object = NULL;
    struct bcd_target target;
    ULONGLONG type;
    WCHAR *idtext;
    GUID id;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!get_integer_param( in, L"Type", &type )) return WBEM_E_INVALID_PARAMETER;
    idtext = get_string_param( in, L"Id" );
    if (!idtext || !BcdStringToGuid( idtext, &id ))
    {
        free( idtext );
        return WBEM_E_INVALID_PARAMETER;
    }
    free( idtext );
    if ((hr = open_target( obj, FALSE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdCreateObject( target.store, &id, (ULONG)type ) );
    if (hr == S_OK) hr = map_bcd_error( BcdFlushStore( target.store ) );
    BcdCloseStore( target.store );
    target.store = NULL;
    if (hr == S_OK) hr = get_object_instance( target.file, &id, &object );
    if (hr == S_OK) hr = create_out_params( L"BcdStore", L"CreateObject", out, &params );
    if (hr == S_OK) hr = put_object( params, L"Object", object );
    if (object) IWbemClassObject_Release( object );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdstore_delete_object( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params = NULL;
    struct bcd_target target;
    GUID id;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if ((hr = open_target( obj, FALSE, &target )) != S_OK) return hr;
    if ((hr = resolve_id_param( &target, in, L"Id", &id )) == S_OK)
        hr = map_bcd_error( BcdDeleteObject( target.store, &id ) );
    if (hr == S_OK) hr = map_bcd_error( BcdFlushStore( target.store ) );
    if (hr == S_OK) hr = create_out_params( L"BcdStore", L"DeleteObject", out, &params );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

static HRESULT store_file_method( IWbemClassObject *obj, IWbemClassObject *in, IWbemClassObject **out,
                                  const WCHAR *method, DWORD (*func)( PBCD_STORE, PCWSTR ) )
{
    IWbemClassObject *params = NULL;
    struct bcd_target target;
    WCHAR *file;
    HRESULT hr;

    if (!(file = get_string_param( in, L"File" )) || !*file)
    {
        free( file );
        return WBEM_E_INVALID_PARAMETER;
    }
    if ((hr = open_target( obj, FALSE, &target )) == S_OK)
    {
        hr = map_bcd_error( func( target.store, file ) );
        if (hr == S_OK) hr = create_out_params( L"BcdStore", method, out, &params );
        close_target( &target );
    }
    free( file );
    return finish_out_params( hr, params, out );
}

HRESULT bcdstore_export_store( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );
    return store_file_method( obj, in, out, L"ExportStore", BcdExportStore );
}

HRESULT bcdstore_import_store( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );
    return store_file_method( obj, in, out, L"ImportStore", BcdImportStore );
}

/* ---- BcdObject methods --------------------------------------------------- */

HRESULT bcdobject_enumerate_element_types( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                           IWbemClassObject **out )
{
    IWbemClassObject *params = NULL;
    struct bcd_target target;
    ULONG *elements = NULL, count = 0;
    SAFEARRAY *sa = NULL;
    VARIANT var;
    LONG i;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if ((hr = open_target( obj, TRUE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdEnumerateElements( target.store, &target.id, &elements, &count ) );
    if (hr == S_OK && !(sa = SafeArrayCreateVector( VT_UI4, 0, count ))) hr = E_OUTOFMEMORY;
    for (i = 0; hr == S_OK && i < (LONG)count; i++) hr = SafeArrayPutElement( sa, &i, &elements[i] );
    if (hr == S_OK) hr = create_out_params( L"BcdObject", L"EnumerateElementTypes", out, &params );
    if (hr == S_OK && params)
    {
        V_VT( &var ) = VT_ARRAY | VT_UI4;
        V_ARRAY( &var ) = sa;
        hr = IWbemClassObject_Put( params, L"Types", 0, &var, CIM_UINT32|CIM_FLAG_ARRAY );
    }
    if (sa) SafeArrayDestroy( sa );
    if (elements) BcdFree( elements );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdobject_enumerate_elements( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                      IWbemClassObject **out )
{
    IWbemClassObject *params = NULL, **objs = NULL;
    struct bcd_target target;
    ULONG *elements = NULL, count = 0, i, made = 0;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if ((hr = open_target( obj, TRUE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdEnumerateElements( target.store, &target.id, &elements, &count ) );
    /* the element rows are filled from a fresh store handle */
    BcdCloseStore( target.store );
    target.store = NULL;
    if (hr == S_OK && count && !(objs = calloc( count, sizeof(*objs) ))) hr = E_OUTOFMEMORY;
    for (i = 0; hr == S_OK && i < count; i++)
    {
        if ((hr = get_element_instance( target.file, &target.id, elements[i], &objs[made] )) == S_OK) made++;
    }
    if (hr == S_OK) hr = create_out_params( L"BcdObject", L"EnumerateElements", out, &params );
    if (hr == S_OK) hr = put_object_array( params, L"Elements", objs, made );
    for (i = 0; i < made; i++) IWbemClassObject_Release( objs[i] );
    free( objs );
    if (elements) BcdFree( elements );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdobject_get_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in, IWbemClassObject **out )
{
    IWbemClassObject *params = NULL, *element = NULL;
    struct bcd_target target;
    ULONGLONG type;
    BCD_VALUE value;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!get_integer_param( in, L"Type", &type )) return WBEM_E_INVALID_PARAMETER;
    if ((hr = open_target( obj, TRUE, &target )) != S_OK) return hr;
    memset( &value, 0, sizeof(value) );
    hr = map_bcd_error( BcdGetElement( target.store, &target.id, (ULONG)type, &value ) );
    if (hr == S_OK) BcdFreeValue( &value );
    BcdCloseStore( target.store );
    target.store = NULL;
    if (hr == S_OK) hr = get_element_instance( target.file, &target.id, (ULONG)type, &element );
    if (hr == S_OK) hr = create_out_params( L"BcdObject", L"GetElement", out, &params );
    if (hr == S_OK) hr = put_object( params, L"Element", element );
    if (element) IWbemClassObject_Release( element );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

static HRESULT set_element( IWbemClassObject *obj, IWbemClassObject *in, IWbemClassObject **out,
                            const WCHAR *method, ULONG format, BCD_VALUE *value )
{
    IWbemClassObject *params = NULL;
    struct bcd_target target;
    ULONGLONG type;
    HRESULT hr;

    if (!get_integer_param( in, L"Type", &type ) || BCD_FORMAT( (ULONG)type ) != format)
        return WBEM_E_INVALID_PARAMETER;
    value->Format = format;
    if ((hr = open_target( obj, TRUE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdSetElement( target.store, &target.id, (ULONG)type, value ) );
    if (hr == S_OK) hr = map_bcd_error( BcdFlushStore( target.store ) );
    if (hr == S_OK) hr = create_out_params( L"BcdObject", method, out, &params );
    close_target( &target );
    return finish_out_params( hr, params, out );
}

HRESULT bcdobject_set_integer_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                       IWbemClassObject **out )
{
    BCD_VALUE value;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    memset( &value, 0, sizeof(value) );
    if (!get_integer_param( in, L"Integer", &value.Integer )) return WBEM_E_INVALID_PARAMETER;
    return set_element( obj, in, out, L"SetIntegerElement", BCD_FORMAT_INTEGER, &value );
}

HRESULT bcdobject_set_boolean_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                       IWbemClassObject **out )
{
    BCD_VALUE value;
    ULONGLONG flag;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    memset( &value, 0, sizeof(value) );
    if (!get_integer_param( in, L"Boolean", &flag )) return WBEM_E_INVALID_PARAMETER;
    value.Boolean = (flag != 0);
    return set_element( obj, in, out, L"SetBooleanElement", BCD_FORMAT_BOOLEAN, &value );
}

HRESULT bcdobject_set_string_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                      IWbemClassObject **out )
{
    BCD_VALUE value;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    memset( &value, 0, sizeof(value) );
    if (!(value.String = get_string_param( in, L"String" ))) return WBEM_E_INVALID_PARAMETER;
    value.Length = lstrlenW( value.String ) + 1;
    hr = set_element( obj, in, out, L"SetStringElement", BCD_FORMAT_STRING, &value );
    free( value.String );
    return hr;
}

HRESULT bcdobject_set_object_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                      IWbemClassObject **out )
{
    BCD_VALUE value;
    WCHAR text[40];
    GUID id;
    WCHAR *idtext;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    idtext = get_string_param( in, L"Id" );
    if (!idtext || !BcdStringToGuid( idtext, &id ))
    {
        free( idtext );
        return WBEM_E_INVALID_PARAMETER;
    }
    free( idtext );
    BcdGuidToString( &id, text, ARRAY_SIZE(text) );
    memset( &value, 0, sizeof(value) );
    value.String = text;
    value.Length = lstrlenW( text ) + 1;
    return set_element( obj, in, out, L"SetObjectElement", BCD_FORMAT_OBJECT, &value );
}

HRESULT bcdobject_set_object_list_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                           IWbemClassObject **out )
{
    BCD_VALUE value;
    VARIANT var, item;
    SAFEARRAY *sa;
    LONG lower, upper, i;
    WCHAR *multi = NULL, *p, text[40];
    GUID id;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!in || IWbemClassObject_Get( in, L"Ids", 0, &var, NULL, NULL ) != S_OK) return WBEM_E_INVALID_PARAMETER;
    if (!(V_VT( &var ) & VT_ARRAY) || !(sa = V_ARRAY( &var )) ||
        SafeArrayGetLBound( sa, 1, &lower ) != S_OK || SafeArrayGetUBound( sa, 1, &upper ) != S_OK)
    {
        VariantClear( &var );
        return WBEM_E_INVALID_PARAMETER;
    }
    hr = (multi = calloc( (upper - lower + 1) * 39 + 2, sizeof(WCHAR) )) ? S_OK : E_OUTOFMEMORY;
    for (i = lower, p = multi; hr == S_OK && i <= upper; i++)
    {
        VariantInit( &item );
        if ((V_VT( &var ) & VT_TYPEMASK) == VT_BSTR)
        {
            V_VT( &item ) = VT_BSTR;
            hr = SafeArrayGetElement( sa, &i, &V_BSTR( &item ) );
        }
        else if ((V_VT( &var ) & VT_TYPEMASK) == VT_VARIANT)
            hr = SafeArrayGetElement( sa, &i, &item );
        else hr = WBEM_E_INVALID_PARAMETER;
        if (hr == S_OK && (V_VT( &item ) != VT_BSTR || !BcdStringToGuid( V_BSTR( &item ), &id )))
            hr = WBEM_E_INVALID_PARAMETER;
        if (hr == S_OK)
        {
            BcdGuidToString( &id, text, ARRAY_SIZE(text) );
            lstrcpyW( p, text );
            p += lstrlenW( text ) + 1;
        }
        VariantClear( &item );
    }
    VariantClear( &var );
    if (hr == S_OK)
    {
        *p++ = 0;
        memset( &value, 0, sizeof(value) );
        value.String = multi;
        value.Length = p - multi;
        hr = set_element( obj, in, out, L"SetObjectListElement", BCD_FORMAT_OBJECTLIST, &value );
    }
    free( multi );
    return hr;
}

HRESULT bcdobject_delete_element( IWbemClassObject *obj, IWbemContext *context, IWbemClassObject *in,
                                  IWbemClassObject **out )
{
    IWbemClassObject *params = NULL;
    struct bcd_target target;
    ULONGLONG type;
    HRESULT hr;

    TRACE( "%p, %p, %p, %p\n", obj, context, in, out );

    if (!get_integer_param( in, L"Type", &type )) return WBEM_E_INVALID_PARAMETER;
    if ((hr = open_target( obj, TRUE, &target )) != S_OK) return hr;
    hr = map_bcd_error( BcdDeleteElement( target.store, &target.id, (ULONG)type ) );
    if (hr == S_OK) hr = map_bcd_error( BcdFlushStore( target.store ) );
    if (hr == S_OK) hr = create_out_params( L"BcdObject", L"DeleteElement", out, &params );
    close_target( &target );
    return finish_out_params( hr, params, out );
}
