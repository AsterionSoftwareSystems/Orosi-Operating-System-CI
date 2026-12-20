/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Copyright 2026 Leeway Open Software */
/*
 * PDH counters read through HKEY_PERFORMANCE_DATA: counter paths are resolved
 * with the Perflib name table, raw samples come from the providers' perflib
 * objects, and formatted values follow the counter type.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"

#include "pdh.h"
#include "pdhmsg.h"
#include "winperf.h"

#include "wine/debug.h"
#include "perfreg.h"

WINE_DEFAULT_DEBUG_CHANNEL(pdh);

#ifndef PERF_COUNTER_100NS_QUEUELEN_TYPE
#define PERF_COUNTER_100NS_QUEUELEN_TYPE (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_QUEUELEN | PERF_TIMER_100NS | PERF_DELTA_COUNTER | PERF_DISPLAY_NO_SUFFIX)
#endif
#ifndef PERF_LARGE_RAW_FRACTION
#define PERF_LARGE_RAW_FRACTION (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_FRACTION | PERF_DISPLAY_PERCENT)
#endif

#define PERFREG_MAX_DATA (16 * 1024 * 1024)

/* Name tables "Counter 009" and "Help 009": index, text, index, text, ... */
static WCHAR *load_table( const WCHAR *value )
{
    DWORD size = 64 * 1024, got, type;
    WCHAR *text = NULL, *bigger;
    LONG err;

    for (;;)
    {
        if (!(bigger = realloc( text, size + 2 * sizeof(WCHAR) ))) break;
        text = bigger;
        got = size;
        err = RegQueryValueExW( HKEY_PERFORMANCE_DATA, value, NULL, &type, (BYTE *)text, &got );
        if (err == ERROR_MORE_DATA && size < PERFREG_MAX_DATA) { size *= 2; continue; }
        if (err || type != REG_MULTI_SZ) break;
        text[got / sizeof(WCHAR)] = 0;
        text[got / sizeof(WCHAR) + 1] = 0;
        return text;
    }
    free( text );
    return NULL;
}

static WCHAR *load_names( void )
{
    return load_table( L"Counter 009" );
}

static const WCHAR *name_of( const WCHAR *names, DWORD index )
{
    const WCHAR *p = names;

    while (*p)
    {
        DWORD value = wcstoul( p, NULL, 10 );
        p += wcslen( p ) + 1;
        if (!*p) break;
        if (value == index) return p;
        p += wcslen( p ) + 1;
    }
    return NULL;
}

static BOOL inside( DWORD offset, DWORD len, DWORD limit )
{
    return offset <= limit && len <= limit - offset;
}

/* Is one object, at offset start and at most limit bytes long, well formed? */
static BOOL valid_object( const BYTE *base, DWORD start, DWORD limit )
{
    const PERF_OBJECT_TYPE *obj = (const PERF_OBJECT_TYPE *)(base + start);
    DWORD total, pos, i;
    LONG k;

    if (!inside( 0, sizeof(*obj), limit )) return FALSE;
    total = obj->TotalByteLength;
    if (total < sizeof(*obj) || total > limit || obj->HeaderLength < sizeof(*obj) ||
        obj->DefinitionLength < obj->HeaderLength || obj->DefinitionLength > total)
        return FALSE;

    for (i = 0, pos = obj->HeaderLength; i < obj->NumCounters; i++)
    {
        const PERF_COUNTER_DEFINITION *def = (const PERF_COUNTER_DEFINITION *)(base + start + pos);
        if (!inside( pos, sizeof(*def), obj->DefinitionLength ) || def->ByteLength < sizeof(*def) ||
            !inside( pos, def->ByteLength, obj->DefinitionLength ))
            return FALSE;
        pos += def->ByteLength;
    }

    pos = obj->DefinitionLength;
    if (obj->NumInstances == PERF_NO_INSTANCES || obj->NumInstances <= 0)
    {
        const PERF_COUNTER_BLOCK *block = (const PERF_COUNTER_BLOCK *)(base + start + pos);
        if (obj->NumInstances == PERF_NO_INSTANCES)
            return inside( pos, sizeof(*block), total ) && inside( pos, block->ByteLength, total );
        return TRUE;
    }
    for (k = 0; k < obj->NumInstances; k++)
    {
        const PERF_INSTANCE_DEFINITION *inst = (const PERF_INSTANCE_DEFINITION *)(base + start + pos);
        const PERF_COUNTER_BLOCK *block;
        const WCHAR *name;

        if (!inside( pos, sizeof(*inst), total ) || inst->ByteLength < sizeof(*inst) ||
            !inside( pos, inst->ByteLength, total ) || inst->NameLength < sizeof(WCHAR) ||
            !inside( inst->NameOffset, inst->NameLength, inst->ByteLength ))
            return FALSE;
        /* the name must be terminated inside its own length */
        name = (const WCHAR *)((const BYTE *)inst + inst->NameOffset);
        if (name[inst->NameLength / sizeof(WCHAR) - 1]) return FALSE;
        pos += inst->ByteLength;
        block = (const PERF_COUNTER_BLOCK *)(base + start + pos);
        if (!inside( pos, sizeof(*block), total ) || block->ByteLength < sizeof(*block) ||
            !inside( pos, block->ByteLength, total ))
            return FALSE;
        pos += block->ByteLength;
    }
    return TRUE;
}

/* Keeps only the leading objects whose lengths and offsets stay inside the returned data */
static void clamp_data( PERF_DATA_BLOCK *data, DWORD size )
{
    DWORD i, pos = data->HeaderLength;

    if (pos < sizeof(*data) || pos > size)
    {
        data->NumObjectTypes = 0;
        return;
    }
    for (i = 0; i < data->NumObjectTypes; i++)
    {
        if (!valid_object( (const BYTE *)data, pos, size - pos )) break;
        pos += ((const PERF_OBJECT_TYPE *)((const BYTE *)data + pos))->TotalByteLength;
    }
    if (i < data->NumObjectTypes) WARN( "malformed perflib data, keeping %lu of %lu objects\n", i, data->NumObjectTypes );
    data->NumObjectTypes = i;
}

/* PERF_DATA_BLOCK for one object index, or for "Global" when index is 0 */
static PERF_DATA_BLOCK *query_data( DWORD index )
{
    DWORD size = 64 * 1024, got, type;
    BYTE *data = NULL, *bigger;
    WCHAR value[16];
    LONG err;

    if (index) swprintf( value, ARRAY_SIZE(value), L"%lu", index );
    else lstrcpyW( value, L"Global" );
    for (;;)
    {
        if (!(bigger = realloc( data, size ))) break;
        data = bigger;
        got = size;
        err = RegQueryValueExW( HKEY_PERFORMANCE_DATA, value, NULL, &type, data, &got );
        if (err == ERROR_MORE_DATA && size < PERFREG_MAX_DATA) { size *= 2; continue; }
        if (err || got < sizeof(PERF_DATA_BLOCK) || memcmp( ((PERF_DATA_BLOCK *)data)->Signature, L"PERF", 8 ))
            break;
        clamp_data( (PERF_DATA_BLOCK *)data, got );
        return (PERF_DATA_BLOCK *)data;
    }
    free( data );
    return NULL;
}

static PERF_OBJECT_TYPE *first_object( PERF_DATA_BLOCK *data )
{
    return data->NumObjectTypes ? (PERF_OBJECT_TYPE *)((BYTE *)data + data->HeaderLength) : NULL;
}

static PERF_OBJECT_TYPE *next_object( PERF_OBJECT_TYPE *obj )
{
    return (PERF_OBJECT_TYPE *)((BYTE *)obj + obj->TotalByteLength);
}

static PERF_OBJECT_TYPE *find_object( PERF_DATA_BLOCK *data, DWORD index )
{
    PERF_OBJECT_TYPE *obj = first_object( data );
    DWORD i;

    for (i = 0; obj && i < data->NumObjectTypes; i++, obj = next_object( obj ))
        if (obj->ObjectNameTitleIndex == index) return obj;
    return NULL;
}

static PERF_COUNTER_DEFINITION *counter_def( PERF_OBJECT_TYPE *obj, DWORD n )
{
    PERF_COUNTER_DEFINITION *def = (PERF_COUNTER_DEFINITION *)((BYTE *)obj + obj->HeaderLength);
    while (n--) def = (PERF_COUNTER_DEFINITION *)((BYTE *)def + def->ByteLength);
    return def;
}

static BOOL is_base( DWORD type )
{
    return (type & 0x00070000) == PERF_COUNTER_BASE;
}

static PERF_INSTANCE_DEFINITION *first_instance( PERF_OBJECT_TYPE *obj )
{
    if (obj->NumInstances == PERF_NO_INSTANCES || obj->NumInstances <= 0) return NULL;
    return (PERF_INSTANCE_DEFINITION *)((BYTE *)obj + obj->DefinitionLength);
}

static PERF_COUNTER_BLOCK *instance_block( PERF_INSTANCE_DEFINITION *inst )
{
    return (PERF_COUNTER_BLOCK *)((BYTE *)inst + inst->ByteLength);
}

static PERF_INSTANCE_DEFINITION *next_instance( PERF_INSTANCE_DEFINITION *inst )
{
    PERF_COUNTER_BLOCK *block = instance_block( inst );
    return (PERF_INSTANCE_DEFINITION *)((BYTE *)block + block->ByteLength);
}

static const WCHAR *instance_name( PERF_INSTANCE_DEFINITION *inst )
{
    return (const WCHAR *)((BYTE *)inst + inst->NameOffset);
}

static LONGLONG read_counter( PERF_COUNTER_BLOCK *block, PERF_COUNTER_DEFINITION *def )
{
    BYTE *p = (BYTE *)block + def->CounterOffset;
    DWORD size = def->CounterSize == sizeof(LONGLONG) ? sizeof(LONGLONG) : sizeof(DWORD);

    if (!inside( def->CounterOffset, size, block->ByteLength )) return 0;
    if (size == sizeof(LONGLONG)) return *(LONGLONG UNALIGNED *)p;
    return *(DWORD UNALIGNED *)p;
}

/* "\\machine\Object(Instance)\Counter" or "\Object\Counter", local machine only */
static BOOL parse_path( const WCHAR *path, WCHAR *object, WCHAR *instance, WCHAR *counter )
{
    const WCHAR *p = path, *end, *open;
    WCHAR machine[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = ARRAY_SIZE(machine);

    instance[0] = 0;
    if (p[0] == '\\' && p[1] == '\\')
    {
        if (!(end = wcschr( p + 2, '\\' ))) return FALSE;
        if (!GetComputerNameW( machine, &len ) || (DWORD)(end - p - 2) != len || wcsnicmp( p + 2, machine, len ))
            return FALSE;
        p = end;
    }
    if (*p++ != '\\' || !(end = wcsrchr( p, '\\' )) || end == p || !end[1]) return FALSE;
    if (wcslen( end + 1 ) >= PERFREG_NAME) return FALSE;
    lstrcpyW( counter, end + 1 );

    if ((open = wcschr( p, '(' )) && open < end)
    {
        const WCHAR *close = end - 1;
        if (*close != ')' || close - open - 1 >= PERFREG_NAME || open - p >= PERFREG_NAME) return FALSE;
        memcpy( instance, open + 1, (close - open - 1) * sizeof(WCHAR) );
        instance[close - open - 1] = 0;
        end = open;
    }
    if (end - p >= PERFREG_NAME) return FALSE;
    memcpy( object, p, (end - p) * sizeof(WCHAR) );
    object[end - p] = 0;
    return object[0] != 0;
}

/* Finds the object and counter definitions for an object name and a counter name */
static PERF_DATA_BLOCK *resolve( const WCHAR *names, const WCHAR *object, const WCHAR *counter,
                                 PERF_OBJECT_TYPE **out_obj, DWORD *out_def, PDH_STATUS *status )
{
    const WCHAR *p = names;

    *status = PDH_CSTATUS_NO_OBJECT;
    while (*p)
    {
        DWORD index = wcstoul( p, NULL, 10 ), i;
        PERF_DATA_BLOCK *data;
        PERF_OBJECT_TYPE *obj;

        p += wcslen( p ) + 1;
        if (!*p) break;
        if (wcsicmp( p, object )) { p += wcslen( p ) + 1; continue; }
        p += wcslen( p ) + 1;

        if (!(data = query_data( index ))) continue;
        if (!(obj = find_object( data, index ))) { free( data ); continue; }
        *status = PDH_CSTATUS_NO_COUNTER;
        for (i = 0; i < obj->NumCounters; i++)
        {
            PERF_COUNTER_DEFINITION *def = counter_def( obj, i );
            const WCHAR *name = name_of( names, def->CounterNameTitleIndex );

            if (!is_base( def->CounterType ) && name && !wcsicmp( name, counter ))
            {
                *out_obj = obj;
                *out_def = i;
                *status = ERROR_SUCCESS;
                return data;
            }
        }
        free( data );
    }
    return NULL;
}

PDH_STATUS perfreg_open( const WCHAR *path, struct perfreg_counter **out )
{
    WCHAR object[PERFREG_NAME], instance[PERFREG_NAME], counter[PERFREG_NAME];
    struct perfreg_counter *reg;
    PERF_COUNTER_DEFINITION *def;
    PERF_INSTANCE_DEFINITION *inst;
    PERF_OBJECT_TYPE *obj;
    PERF_DATA_BLOCK *data;
    PDH_STATUS status;
    WCHAR *names;
    DWORD n;
    LONG i;

    *out = NULL;
    if (!parse_path( path, object, instance, counter )) return PDH_CSTATUS_BAD_COUNTERNAME;
    if (!(names = load_names())) return PDH_CSTATUS_NO_OBJECT;
    data = resolve( names, object, counter, &obj, &n, &status );
    free( names );
    if (!data) return status;

    def = counter_def( obj, n );
    status = ERROR_SUCCESS;
    if (obj->NumInstances == PERF_NO_INSTANCES)
    {
        if (instance[0]) status = PDH_CSTATUS_NO_INSTANCE;
    }
    else if (!instance[0]) status = PDH_CSTATUS_NO_INSTANCE;
    else if (wcscmp( instance, L"*" ))
    {
        status = PDH_CSTATUS_NO_INSTANCE;
        for (i = 0, inst = first_instance( obj ); inst && i < obj->NumInstances; i++, inst = next_instance( inst ))
            if (!wcsicmp( instance_name( inst ), instance )) { status = ERROR_SUCCESS; break; }
    }
    if (status || !(reg = calloc( 1, sizeof(*reg) )))
    {
        free( data );
        return status ? status : PDH_MEMORY_ALLOCATION_FAILURE;
    }

    reg->object = obj->ObjectNameTitleIndex;
    reg->index = def->CounterNameTitleIndex;
    reg->type = def->CounterType;
    reg->scale = def->DefaultScale;
    reg->wildcard = !wcscmp( instance, L"*" );
    lstrcpyW( reg->instance, instance );
    free( data );
    *out = reg;
    return ERROR_SUCCESS;
}

void perfreg_free( struct perfreg_counter *reg )
{
    if (!reg) return;
    free( reg->cur );
    free( reg->prev );
    free( reg );
}

/* The time base a counter type is measured against */
static LONGLONG time_base( DWORD type, PERF_DATA_BLOCK *data, PERF_OBJECT_TYPE *obj )
{
    if ((type & 0x00300000) == PERF_TIMER_100NS) return data->PerfTime100nSec.QuadPart;
    if (type & PERF_OBJECT_TIMER) return obj->PerfTime.QuadPart;
    return data->PerfTime.QuadPart;
}

static LONGLONG time_freq( DWORD type, PERF_DATA_BLOCK *data, PERF_OBJECT_TYPE *obj )
{
    if ((type & 0x00300000) == PERF_TIMER_100NS) return 10000000;
    if (type & PERF_OBJECT_TIMER) return obj->PerfFreq.QuadPart;
    return data->PerfFreq.QuadPart;
}

static void sample_block( struct perfreg_sample *s, PERF_DATA_BLOCK *data, PERF_OBJECT_TYPE *obj,
                          PERF_COUNTER_BLOCK *block, DWORD n )
{
    PERF_COUNTER_DEFINITION *def = counter_def( obj, n );

    s->first = read_counter( block, def );
    if (n + 1 < obj->NumCounters && is_base( counter_def( obj, n + 1 )->CounterType ))
        s->second = read_counter( block, counter_def( obj, n + 1 ) );
    else
        s->second = time_base( def->CounterType, data, obj );
    s->freq = time_freq( def->CounterType, data, obj );
}

PDH_STATUS perfreg_collect( struct perfreg_counter *reg )
{
    struct perfreg_sample *samples = NULL;
    PERF_INSTANCE_DEFINITION *inst;
    PERF_OBJECT_TYPE *obj;
    PERF_DATA_BLOCK *data;
    DWORD n, count = 0;
    LONG i;

    if (!(data = query_data( reg->object ))) return PDH_CSTATUS_NO_OBJECT;
    if (!(obj = find_object( data, reg->object )))
    {
        free( data );
        return PDH_CSTATUS_NO_OBJECT;
    }
    for (n = 0; n < obj->NumCounters; n++)
    {
        PERF_COUNTER_DEFINITION *def = counter_def( obj, n );
        if (def->CounterNameTitleIndex == reg->index && !is_base( def->CounterType )) break;
    }
    if (n == obj->NumCounters)
    {
        free( data );
        return PDH_CSTATUS_NO_COUNTER;
    }

    if (obj->NumInstances == PERF_NO_INSTANCES)
    {
        if ((samples = calloc( 1, sizeof(*samples) )))
        {
            sample_block( samples, data, obj, (PERF_COUNTER_BLOCK *)((BYTE *)obj + obj->DefinitionLength), n );
            count = 1;
        }
    }
    else if (obj->NumInstances > 0 && (samples = calloc( obj->NumInstances, sizeof(*samples) )))
    {
        for (i = 0, inst = first_instance( obj ); inst && i < obj->NumInstances; i++, inst = next_instance( inst ))
        {
            if (!reg->wildcard && wcsicmp( instance_name( inst ), reg->instance )) continue;
            lstrcpynW( samples[count].name, instance_name( inst ), PERFREG_NAME );
            sample_block( &samples[count], data, obj, instance_block( inst ), n );
            count++;
        }
    }
    free( data );
    if (!count)
    {
        free( samples );
        return PDH_CSTATUS_NO_INSTANCE;
    }

    free( reg->prev );
    reg->prev = reg->cur;
    reg->prev_count = reg->cur_count;
    reg->cur = samples;
    reg->cur_count = count;
    return ERROR_SUCCESS;
}

static BOOL needs_two_samples( DWORD type )
{
    switch (type)
    {
    case PERF_COUNTER_RAWCOUNT:
    case PERF_COUNTER_LARGE_RAWCOUNT:
    case PERF_COUNTER_RAWCOUNT_HEX:
    case PERF_COUNTER_LARGE_RAWCOUNT_HEX:
    case PERF_RAW_FRACTION:
    case PERF_LARGE_RAW_FRACTION:
    case PERF_ELAPSED_TIME:
        return FALSE;
    }
    return TRUE;
}

PDH_STATUS perfreg_calc( DWORD type, const struct perfreg_sample *old, const struct perfreg_sample *cur,
                         double *result )
{
    double n, d;

    switch (type)
    {
    case PERF_COUNTER_RAWCOUNT:
    case PERF_COUNTER_LARGE_RAWCOUNT:
    case PERF_COUNTER_RAWCOUNT_HEX:
    case PERF_COUNTER_LARGE_RAWCOUNT_HEX:
        *result = (double)cur->first;
        return ERROR_SUCCESS;
    case PERF_RAW_FRACTION:
    case PERF_LARGE_RAW_FRACTION:
        *result = cur->second ? 100.0 * cur->first / cur->second : 0.0;
        return ERROR_SUCCESS;
    case PERF_ELAPSED_TIME:
        *result = cur->freq ? (double)(cur->second - cur->first) / cur->freq : 0.0;
        return ERROR_SUCCESS;
    }

    if (!old) return PDH_INVALID_DATA;
    n = (double)(cur->first - old->first);
    d = (double)(cur->second - old->second);
    if (d <= 0) return PDH_CALC_NEGATIVE_DENOMINATOR;

    switch (type)
    {
    case PERF_COUNTER_COUNTER:
    case PERF_COUNTER_BULK_COUNT:
        *result = cur->freq ? n / (d / cur->freq) : 0.0;
        break;
    case PERF_100NSEC_TIMER:
    case PERF_COUNTER_TIMER:
        *result = 100.0 * n / d;
        break;
    case PERF_100NSEC_TIMER_INV:
    case PERF_COUNTER_TIMER_INV:
        *result = 100.0 * (1.0 - n / d);
        break;
    case PERF_COUNTER_100NS_QUEUELEN_TYPE:
    case PERF_COUNTER_QUEUELEN_TYPE:
        *result = n / d;
        break;
    default:
        FIXME( "counter type %#lx\n", type );
        return PDH_INVALID_DATA;
    }
    if (*result < 0) *result = 0;
    return ERROR_SUCCESS;
}

PDH_STATUS perfreg_value( const struct perfreg_counter *reg, DWORD i, DWORD format, LONG scale,
                          PDH_FMT_COUNTERVALUE *value )
{
    const struct perfreg_sample *old = NULL;
    PDH_STATUS status;
    double result = 0.0, factor;
    DWORD j;

    if (!reg->cur_count && !i && !needs_two_samples( reg->type ))
    {
        /* nothing collected yet: a single-sample counter reads as zero */
        static const struct perfreg_sample zero;
        if ((status = perfreg_calc( reg->type, NULL, &zero, &result ))) return status;
        goto format;
    }
    if (i >= reg->cur_count) return PDH_INVALID_DATA;
    if (needs_two_samples( reg->type ))
    {
        for (j = 0; j < reg->prev_count; j++)
            if (!wcscmp( reg->prev[j].name, reg->cur[i].name )) { old = &reg->prev[j]; break; }
        if (!old) return PDH_INVALID_DATA;
    }
    if ((status = perfreg_calc( reg->type, old, &reg->cur[i], &result ))) return status;

format:
    if ((reg->type & PERF_DISPLAY_PERCENT) && result > 100.0 && !(format & PDH_FMT_NOCAP100)) result = 100.0;
    if (!(format & PDH_FMT_NOSCALE) && scale)
    {
        for (factor = 1.0, j = 0; j < (DWORD)abs( scale ); j++) factor *= 10.0;
        result = scale > 0 ? result * factor : result / factor;
    }
    if (format & PDH_FMT_1000) result *= 1000.0;

    if (format & PDH_FMT_LONG) value->longValue = (LONG)result;
    else if (format & PDH_FMT_LARGE) value->largeValue = (LONGLONG)result;
    else if (format & PDH_FMT_DOUBLE) value->doubleValue = result;
    else return PDH_INVALID_ARGUMENT;
    value->CStatus = ERROR_SUCCESS;
    return ERROR_SUCCESS;
}

static PDH_STATUS write_list( const WCHAR *list, DWORD len, WCHAR *buffer, DWORD *size )
{
    if (!buffer || *size < len)
    {
        if (buffer && *size) buffer[0] = 0;
        *size = len;
        return PDH_MORE_DATA;
    }
    memcpy( buffer, list, len * sizeof(WCHAR) );
    *size = len;
    return ERROR_SUCCESS;
}

/* Appends a string to a growing multi-string; *len counts characters without the final terminator */
static BOOL append( WCHAR **list, DWORD *len, DWORD *cap, const WCHAR *str )
{
    DWORD add = (DWORD)wcslen( str ) + 1;
    WCHAR *bigger;

    if (*len + add + 1 > *cap)
    {
        DWORD grow = max( *cap * 2, *len + add + 64 );
        if (!(bigger = realloc( *list, grow * sizeof(WCHAR) ))) return FALSE;
        *list = bigger;
        *cap = grow;
    }
    memcpy( *list + *len, str, add * sizeof(WCHAR) );
    *len += add;
    (*list)[*len] = 0;
    return TRUE;
}

PDH_STATUS perfreg_enum_objects( WCHAR *buffer, DWORD *size )
{
    PERF_DATA_BLOCK *data;
    PERF_OBJECT_TYPE *obj;
    WCHAR *names, *list = NULL;
    DWORD len = 0, cap = 0, i;
    PDH_STATUS status = PDH_CSTATUS_NO_OBJECT;

    if (!(names = load_names())) return status;
    if ((data = query_data( 0 )))
    {
        for (i = 0, obj = first_object( data ); obj && i < data->NumObjectTypes; i++, obj = next_object( obj ))
        {
            const WCHAR *name = name_of( names, obj->ObjectNameTitleIndex );
            if (name && !append( &list, &len, &cap, name )) break;
        }
        free( data );
    }
    free( names );
    if (len) status = write_list( list, len + 1, buffer, size );
    free( list );
    return status;
}

PDH_STATUS perfreg_enum_items( const WCHAR *object, WCHAR *counters, DWORD *counters_size,
                               WCHAR *instances, DWORD *instances_size )
{
    PERF_INSTANCE_DEFINITION *inst;
    PERF_OBJECT_TYPE *obj = NULL;
    PERF_DATA_BLOCK *data = NULL;
    WCHAR *names, *clist = NULL, *ilist = NULL;
    DWORD clen = 0, ccap = 0, ilen = 0, icap = 0, i;
    PDH_STATUS status = PDH_CSTATUS_NO_OBJECT, s1, s2;
    const WCHAR *p;
    LONG k;

    if (!(names = load_names())) return status;
    for (p = names; *p && !obj; )
    {
        DWORD index = wcstoul( p, NULL, 10 );
        p += wcslen( p ) + 1;
        if (!*p) break;
        if (!wcsicmp( p, object ) && (data = query_data( index )) && !(obj = find_object( data, index )))
        {
            free( data );
            data = NULL;
        }
        p += wcslen( p ) + 1;
    }
    if (obj)
    {
        for (i = 0; i < obj->NumCounters; i++)
        {
            PERF_COUNTER_DEFINITION *def = counter_def( obj, i );
            const WCHAR *name = name_of( names, def->CounterNameTitleIndex );
            if (!is_base( def->CounterType ) && name) append( &clist, &clen, &ccap, name );
        }
        for (k = 0, inst = first_instance( obj ); inst && k < obj->NumInstances; k++, inst = next_instance( inst ))
            append( &ilist, &ilen, &icap, instance_name( inst ) );

        s1 = write_list( clist ? clist : L"\0", clen + 1, counters, counters_size );
        if (obj->NumInstances == PERF_NO_INSTANCES)
            s2 = write_list( L"\0", 1, instances, instances_size );
        else
            s2 = write_list( ilist ? ilist : L"\0", ilen + 1, instances, instances_size );
        status = (s1 == PDH_MORE_DATA || s2 == PDH_MORE_DATA) ? PDH_MORE_DATA : (s1 ? s1 : s2);
    }
    free( data );
    free( names );
    free( clist );
    free( ilist );
    return status;
}

/* The first index the name table gives a name, as Windows returns it */
/* Explain text of a counter: the Help table entry that follows its name index */
PDH_STATUS perfreg_explain( DWORD index, WCHAR *buffer, DWORD *chars )
{
    PDH_STATUS status = PDH_STRING_NOT_FOUND;
    const WCHAR *text;
    WCHAR *help;
    DWORD len;

    if (!(help = load_table( L"Help 009" ))) return status;
    if ((text = name_of( help, index + 1 )))
    {
        len = wcslen( text ) + 1;
        if (buffer && *chars >= len)
        {
            memcpy( buffer, text, len * sizeof(WCHAR) );
            status = ERROR_SUCCESS;
        }
        else status = PDH_MORE_DATA;
        *chars = len;
    }
    free( help );
    return status;
}

PDH_STATUS perfreg_lookup_index( const WCHAR *name, DWORD *index )
{
    PDH_STATUS status = PDH_STRING_NOT_FOUND;
    const WCHAR *p;
    WCHAR *names;

    if (!(names = load_names())) return status;
    for (p = names; *p; )
    {
        DWORD value = wcstoul( p, NULL, 10 );
        p += wcslen( p ) + 1;
        if (!*p) break;
        if (value && !wcsicmp( p, name ))
        {
            *index = value;
            status = ERROR_SUCCESS;
            break;
        }
        p += wcslen( p ) + 1;
    }
    free( names );
    return status;
}
