/*
 * Performance Data Helper (pdh.dll)
 *
 * Copyright 2007 Andrey Turkin
 * Copyright 2007 Hans Leidekker
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>
#include <math.h>

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winternl.h"

#include "pdh.h"
#include "pdhmsg.h"
#include "winperf.h"

#include "wine/debug.h"
#include "wine/list.h"
#include "perfreg.h"

WINE_DEFAULT_DEBUG_CHANNEL(pdh);

static CRITICAL_SECTION pdh_handle_cs;
static CRITICAL_SECTION_DEBUG pdh_handle_cs_debug =
{
    0, 0, &pdh_handle_cs,
    { &pdh_handle_cs_debug.ProcessLocksList,
      &pdh_handle_cs_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": pdh_handle_cs") }
};
static CRITICAL_SECTION pdh_handle_cs = { &pdh_handle_cs_debug, -1, 0, 0, 0, 0 };

static inline WCHAR *pdh_strdup_aw( const char *src )
{
    int len;
    WCHAR *dst;

    if (!src) return NULL;
    len = MultiByteToWideChar( CP_ACP, 0, src, -1, NULL, 0 );
    if ((dst = malloc( len * sizeof(WCHAR) ))) MultiByteToWideChar( CP_ACP, 0, src, -1, dst, len );
    return dst;
}

union value
{
    LONG     longvalue;
    double   doublevalue;
    LONGLONG largevalue;
};

struct counter
{
    DWORD           magic;                          /* signature */
    struct list     entry;                          /* list entry */
    WCHAR          *path;                           /* identifier */
    DWORD           type;                           /* counter type */
    DWORD           status;                         /* update status */
    LONG            scale;                          /* scale factor */
    LONG            defaultscale;                   /* default scale factor */
    DWORD_PTR       user;                           /* user data */
    DWORD_PTR       queryuser;                      /* query user data */
    LONGLONG        base;                           /* samples per second */
    FILETIME        stamp;                          /* time stamp */
    void (CALLBACK *collect)( struct counter * );   /* collect callback */
    union value     one;                            /* first value */
    union value     two;                            /* second value */
    ULONGLONG       previous_total;                 /* prior processor time sample */
    ULONGLONG       previous_idle;                  /* prior processor idle sample */
    BOOL            have_previous;                  /* processor time sample valid */
    struct perfreg_counter *reg;                    /* read through HKEY_PERFORMANCE_DATA */
    DWORD           column;                         /* Orosi: log column + 1; 0 for live data */
};

#define PDH_MAGIC_COUNTER   0x50444831 /* 'PDH1' */

static struct counter *create_counter( void )
{
    struct counter *counter;

    if ((counter = calloc( 1, sizeof(struct counter) )))
    {
        counter->magic = PDH_MAGIC_COUNTER;
        return counter;
    }
    return NULL;
}

static void destroy_counter( struct counter *counter )
{
    /* Ensure compiler doesn't optimize out the assignment with 0. */
    SecureZeroMemory( &counter->magic, sizeof( counter->magic ) );
    perfreg_free( counter->reg );
    free( counter->path );
    free( counter );
}

struct pdhlog;

#define PDH_MAGIC_QUERY     0x50444830 /* 'PDH0' */

struct query
{
    DWORD       magic;      /* signature */
    DWORD_PTR   user;       /* user data */
    HANDLE      thread;     /* collect thread */
    DWORD       interval;   /* collect interval */
    HANDLE      wait;       /* wait event */
    HANDLE      stop;       /* stop event */
    struct list counters;   /* counter list */
    struct pdhlog *log;     /* Orosi: the log read instead of live data */
    BOOL        ownlog;     /* the query opened the log and closes it */
    DWORD       next;       /* next log sample */
    DWORD       last;       /* last log sample of the time range */
};

static struct query *create_query( void )
{
    struct query *query;

    if ((query = calloc( 1, sizeof(struct query) )))
    {
        query->magic = PDH_MAGIC_QUERY;
        list_init( &query->counters );
        return query;
    }
    return NULL;
}

static void destroy_query( struct query *query )
{
    /* Ensure compiler doesn't optimize out the assignment with 0. */
    SecureZeroMemory( &query->magic, sizeof( query->magic ) );
    free( query );
}

struct source
{
    DWORD           index;                          /* name index */
    const WCHAR    *path;                           /* identifier */
    void (CALLBACK *collect)( struct counter * );   /* collect callback */
    DWORD           type;                           /* counter type */
    LONG            scale;                          /* default scale factor */
    LONGLONG        base;                           /* samples per second */
};

static void CALLBACK collect_uptime( struct counter *counter )
{
    counter->two.largevalue = GetTickCount64();
    counter->status = PDH_CSTATUS_VALID_DATA;
}

typedef struct
{
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
} PDH_PROCESSOR_POWER_INFORMATION;

static ULONG processor_index_from_path( const WCHAR *path )
{
    const WCHAR *open, *comma;
    WCHAR *end;
    ULONG index;

    open = wcschr( path, '(' );
    if (!open) return MAXDWORD;
    comma = wcschr( open + 1, ',' );
    if (!comma || !wcsncmp( comma + 1, L"_Total", 6 )) return MAXDWORD;
    index = wcstoul( comma + 1, &end, 10 );
    if (end == comma + 1 || *end != ')') return MAXDWORD;
    return index;
}

static BOOL query_processor_power( const WCHAR *path, ULONG *current, ULONG *maximum )
{
    SYSTEM_INFO info;
    PDH_PROCESSOR_POWER_INFORMATION *power;
    ULONG index, count, i;
    ULONGLONG current_sum = 0, maximum_sum = 0;
    NTSTATUS status;

    GetSystemInfo( &info );
    count = info.dwNumberOfProcessors;
    if (!count) return FALSE;
    if (!(power = calloc( count, sizeof(*power) ))) return FALSE;
    status = NtPowerInformation( ProcessorInformation, NULL, 0,
                                 power, count * sizeof(*power) );
    if (status < 0)
    {
        free( power );
        return FALSE;
    }

    index = processor_index_from_path( path );
    if (index < count)
    {
        *current = power[index].CurrentMhz;
        *maximum = power[index].MaxMhz;
    }
    else
    {
        for (i = 0; i < count; ++i)
        {
            current_sum += power[i].CurrentMhz;
            maximum_sum += power[i].MaxMhz;
        }
        *current = (ULONG)(current_sum / count);
        *maximum = (ULONG)(maximum_sum / count);
    }
    free( power );
    return TRUE;
}

static void CALLBACK collect_processor_frequency( struct counter *counter )
{
    ULONG current, maximum;

    if (!query_processor_power( counter->path, &current, &maximum ))
    {
        counter->status = PDH_CSTATUS_INVALID_DATA;
        return;
    }
    counter->one.longvalue = current;
    counter->two.largevalue = 0;
    counter->status = PDH_CSTATUS_VALID_DATA;
}

static void CALLBACK collect_maximum_frequency_percent( struct counter *counter )
{
    ULONG current, maximum;

    if (!query_processor_power( counter->path, &current, &maximum ) || !maximum)
    {
        counter->status = PDH_CSTATUS_INVALID_DATA;
        return;
    }
    counter->one.longvalue = (ULONG)(((ULONGLONG)current * 100) / maximum);
    counter->two.largevalue = 0;
    counter->status = PDH_CSTATUS_VALID_DATA;
}

static void CALLBACK collect_processor_utility( struct counter *counter )
{
    SYSTEM_PROCESSOR_PERFORMANCE_INFORMATION *performance;
    SYSTEM_INFO info;
    ULONG index, count, i, returned = 0;
    ULONGLONG total = 0, idle = 0, delta_total, delta_idle, utility = 0;
    NTSTATUS status;

    GetSystemInfo( &info );
    count = info.dwNumberOfProcessors;
    if (!count || !(performance = calloc( count, sizeof(*performance) )))
    {
        counter->status = PDH_CSTATUS_INVALID_DATA;
        return;
    }
    status = NtQuerySystemInformation( SystemProcessorPerformanceInformation,
                                       performance, count * sizeof(*performance),
                                       &returned );
    if (status < 0)
    {
        free( performance );
        counter->status = PDH_CSTATUS_INVALID_DATA;
        return;
    }

    index = processor_index_from_path( counter->path );
    for (i = 0; i < count; ++i)
    {
        if (index < count && i != index) continue;
        total += performance[i].KernelTime.QuadPart + performance[i].UserTime.QuadPart;
        idle += performance[i].IdleTime.QuadPart;
    }
    free( performance );

    if (counter->have_previous && total > counter->previous_total)
    {
        delta_total = total - counter->previous_total;
        delta_idle = idle - counter->previous_idle;
        if (delta_idle < delta_total)
            utility = ((delta_total - delta_idle) * 100) / delta_total;
    }
    counter->previous_total = total;
    counter->previous_idle = idle;
    counter->have_previous = TRUE;
    counter->one.largevalue = utility;
    counter->two.largevalue = 100;
    counter->status = PDH_CSTATUS_VALID_DATA;
}

#define TYPE_PROCESSOR_TIME \
    (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_RATE | PERF_TIMER_100NS | PERF_DELTA_COUNTER | \
     PERF_INVERSE_COUNTER | PERF_DISPLAY_PERCENT)

#define TYPE_UPTIME \
    (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_ELAPSED | PERF_OBJECT_TIMER | PERF_DISPLAY_SECONDS)

#define TYPE_PROCESSOR_UTILITY \
    (PERF_SIZE_LARGE | PERF_TYPE_COUNTER | PERF_COUNTER_FRACTION | PERF_DISPLAY_NOSHOW)

/* counter source registry */
static const struct source counter_sources[] =
{
    { 6,   L"\\Processor(_Total)\\% Processor Time", collect_processor_utility, TYPE_PROCESSOR_TIME, 0, 0 },
    { 6,   L"\\Processor Information(_Total)\\% Processor Time", collect_processor_utility, TYPE_PROCESSOR_TIME, 0, 0 },
    { 3114, L"\\Processor Information(*)\\Processor Frequency", collect_processor_frequency, PERF_COUNTER_RAWCOUNT, 0, 0 },
    { 3116, L"\\Processor Information(*)\\% of Maximum Frequency", collect_maximum_frequency_percent, PERF_COUNTER_RAWCOUNT, 0, 0 },
    { 3132, L"\\Processor Information(*)\\% Processor Utility", collect_processor_utility, TYPE_PROCESSOR_UTILITY, 0, 0 },
    { 674, L"\\System\\System Up Time",              collect_uptime,         TYPE_UPTIME,         -3, 1000 }
};

static const WCHAR pdh_objectsW[] = L"Processor\0Processor Information\0System\0";
static const WCHAR processor_countersW[] = L"% Processor Time\0";
static const WCHAR processor_information_countersW[] =
    L"% Processor Time\0Processor Frequency\0% of Maximum Frequency\0% Processor Utility\0";
static const WCHAR system_countersW[] = L"System Up Time\0";
static const WCHAR empty_multiszW[] = L"\0";

static BOOL is_local_machine( const WCHAR *name, DWORD len )
{
    WCHAR buf[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD buflen = ARRAY_SIZE(buf);

    if (!GetComputerNameW( buf, &buflen )) return FALSE;
    return len == buflen && !wcsnicmp( name, buf, buflen );
}

static BOOL pdh_match_path( LPCWSTR fullpath, LPCWSTR path )
{
    const WCHAR *p, *wildcard, *close;

    if (path[0] == '\\' && path[1] == '\\' && (p = wcschr( path + 2, '\\' )) &&
        is_local_machine( path + 2, p - path - 2 ))
    {
        path += p - path;
    }
    wildcard = wcsstr( fullpath, L"(*)" );
    if (wildcard && (close = wcschr( path, ')' )))
    {
        SIZE_T prefix = wildcard - fullpath + 1;
        return !wcsncmp( fullpath, path, prefix ) && !wcscmp( wildcard + 3, close + 1 );
    }
    if (wcschr( path, '\\' )) p = fullpath;
    else p = wcsrchr( fullpath, '\\' ) + 1;
    return !wcscmp( p, path );
}

static PDH_STATUS write_multiszW( const WCHAR *source, DWORD required, WCHAR *buffer, DWORD *size )
{
    if (!size) return PDH_INVALID_ARGUMENT;
    if (!buffer || *size < required)
    {
        if (buffer && *size) buffer[0] = 0;
        *size = required;
        return PDH_MORE_DATA;
    }
    memcpy( buffer, source, required * sizeof(*buffer) );
    *size = required;
    return ERROR_SUCCESS;
}

static PDH_STATUS write_processor_instancesW( WCHAR *buffer, DWORD *size )
{
    SYSTEM_INFO info;
    WCHAR name[32];
    WCHAR *current;
    DWORD count, i, required = 1;

    if (!size) return PDH_INVALID_ARGUMENT;
    GetSystemInfo( &info );
    count = info.dwNumberOfProcessors;
    for (i = 0; i < count; ++i)
    {
        swprintf( name, ARRAY_SIZE(name), L"0,%lu", i );
        required += lstrlenW( name ) + 1;
    }
    required += ARRAY_SIZE(L"0,_Total") + ARRAY_SIZE(L"_Total");

    if (!buffer || *size < required)
    {
        if (buffer && *size) buffer[0] = 0;
        *size = required;
        return PDH_MORE_DATA;
    }

    current = buffer;
    for (i = 0; i < count; ++i)
    {
        swprintf( name, ARRAY_SIZE(name), L"0,%lu", i );
        lstrcpyW( current, name );
        current += lstrlenW( current ) + 1;
    }
    lstrcpyW( current, L"0,_Total" );
    current += ARRAY_SIZE(L"0,_Total");
    lstrcpyW( current, L"_Total" );
    current += ARRAY_SIZE(L"_Total");
    *current = 0;
    *size = required;
    return ERROR_SUCCESS;
}

/* Orosi: performance counter logs in the Windows comma and tab separated formats
 * ("(PDH-CSV 4.0)" / "(PDH-TSV 4.0)"): a header line with the counter paths, then one
 * line per sample with the local time and each counter's formatted value. */
#define PDH_MAGIC_LOG       0x50444832 /* 'PDH2' */

struct pdhlog
{
    DWORD          magic;      /* signature */
    DWORD          type;       /* PDH_LOG_TYPE_CSV or PDH_LOG_TYPE_TSV */
    BOOL           write;      /* opened for writing */
    HANDLE         file;       /* write: the log file */
    struct query  *query;      /* write: the counters logged */
    DWORD          columns;    /* read: counter columns */
    WCHAR        **paths;      /* read: the path of each column */
    DWORD          records;    /* read: samples */
    FILETIME      *stamps;     /* read: local time of each sample */
    double        *values;     /* read: records x columns, NaN where the log has no value */
};

static PDH_STATUS open_log_query( struct pdhlog *log, BOOL own, DWORD_PTR userdata, PDH_HQUERY *handle );
static PDH_STATUS bind_log( const WCHAR *list, struct pdhlog **log );

static double log_nan( void )
{
    volatile double zero = 0.0;
    return zero / zero;
}

static void free_log( struct pdhlog *log )
{
    DWORD i;

    if (!log) return;
    SecureZeroMemory( &log->magic, sizeof(log->magic) );
    if (log->file && log->file != INVALID_HANDLE_VALUE) CloseHandle( log->file );
    if (log->paths) for (i = 0; i < log->columns; i++) free( log->paths[i] );
    free( log->paths );
    free( log->stamps );
    free( log->values );
    free( log );
}

/* the path without its "\\machine" prefix */
static const WCHAR *log_path_tail( const WCHAR *path )
{
    const WCHAR *p;

    if (path[0] != '\\' || path[1] != '\\') return path;
    return (p = wcschr( path + 2, '\\' )) ? p : path;
}

/* the column of a counter path; the machine is compared only when both name one */
static int log_column( const struct pdhlog *log, const WCHAR *path )
{
    DWORD i;

    for (i = 0; i < log->columns; i++)
    {
        const WCHAR *column = log->paths[i];
        if (lstrcmpiW( log_path_tail( column ), log_path_tail( path ) )) continue;
        if (path[0] == '\\' && path[1] == '\\' && column[0] == '\\' && column[1] == '\\' &&
            (log_path_tail( column ) - column != log_path_tail( path ) - path ||
             _wcsnicmp( column, path, log_path_tail( path ) - path ))) continue;
        return (int)i;
    }
    return -1;
}

/* splits one line into fields; quotes are removed and doubled quotes kept as one */
static DWORD split_log_line( WCHAR *line, WCHAR sep, WCHAR **fields, DWORD max )
{
    DWORD count = 0;
    WCHAR *p = line, *out;

    while (count < max)
    {
        out = p;
        fields[count++] = out;
        if (*p == '"')
        {
            p++;
            while (*p)
            {
                if (*p == '"' && p[1] == '"') { *out++ = '"'; p += 2; }
                else if (*p == '"') { p++; break; }
                else *out++ = *p++;
            }
            while (*p && *p != sep) p++;
        }
        else while (*p && *p != sep) *out++ = *p++;
        if (*p != sep)
        {
            *out = 0;
            break;
        }
        *out = 0;
        p++;
    }
    return count;
}

/* "MM/dd/yyyy HH:mm:ss.fff", always US order in PDH logs */
static BOOL parse_log_time( const WCHAR *text, FILETIME *stamp )
{
    SYSTEMTIME st = {0};
    unsigned int mo, d, y, h, mi, s, ms = 0;

    if (swscanf( text, L"%u/%u/%u %u:%u:%u.%u", &mo, &d, &y, &h, &mi, &s, &ms ) < 6) return FALSE;
    st.wMonth = mo; st.wDay = d; st.wYear = y; st.wHour = h; st.wMinute = mi; st.wSecond = s; st.wMilliseconds = ms;
    return SystemTimeToFileTime( &st, stamp );
}

static PDH_STATUS read_log( const WCHAR *name, struct pdhlog **result )
{
    HANDLE file;
    LARGE_INTEGER size;
    char *bytes;
    WCHAR *text, *line, *next, **fields = NULL;
    DWORD read, chars, capacity = 0, count, i, max_fields = 0;
    struct pdhlog *log;
    WCHAR sep;
    UINT cp = CP_ACP;
    int skip = 0;

    file = CreateFileW( name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? PDH_FILE_NOT_FOUND : PDH_LOG_FILE_OPEN_ERROR;
    if (!GetFileSizeEx( file, &size ) || size.QuadPart > 0x10000000)
    {
        CloseHandle( file );
        return PDH_LOG_FILE_OPEN_ERROR;
    }
    if (!(bytes = malloc( size.LowPart + 4 )))
    {
        CloseHandle( file );
        return PDH_MEMORY_ALLOCATION_FAILURE;
    }
    if (!ReadFile( file, bytes, size.LowPart, &read, NULL ))
    {
        free( bytes );
        CloseHandle( file );
        return PDH_LOG_FILE_OPEN_ERROR;
    }
    CloseHandle( file );
    memset( bytes + read, 0, 4 );   /* a UTF-16 text of odd length still ends in a whole NUL character */

    if (read >= 2 && (BYTE)bytes[0] == 0xff && (BYTE)bytes[1] == 0xfe)
    {
        text = wcsdup( (WCHAR *)(bytes + 2) );
    }
    else
    {
        if (read >= 3 && (BYTE)bytes[0] == 0xef && (BYTE)bytes[1] == 0xbb && (BYTE)bytes[2] == 0xbf) { cp = CP_UTF8; skip = 3; }
        chars = MultiByteToWideChar( cp, 0, bytes + skip, read - skip, NULL, 0 );
        if ((text = malloc( (chars + 1) * sizeof(WCHAR) )))
        {
            MultiByteToWideChar( cp, 0, bytes + skip, read - skip, text, chars );
            text[chars] = 0;
        }
    }
    free( bytes );
    if (!text) return PDH_MEMORY_ALLOCATION_FAILURE;

    if (!wcsncmp( text, L"\"(PDH-CSV", 9 )) sep = ',';
    else if (!wcsncmp( text, L"\"(PDH-TSV", 9 )) sep = '\t';
    else
    {
        free( text );
        return PDH_UNKNOWN_LOG_FORMAT;
    }
    if (!(log = calloc( 1, sizeof(*log) )))
    {
        free( text );
        return PDH_MEMORY_ALLOCATION_FAILURE;
    }
    log->magic = PDH_MAGIC_LOG;
    log->type = sep == ',' ? PDH_LOG_TYPE_CSV : PDH_LOG_TYPE_TSV;

    for (line = text; line && *line; line = next)
    {
        WCHAR *end = line;
        while (*end && *end != '\n' && *end != '\r') end++;
        next = *end ? end + 1 : NULL;
        if (next && *end == '\r' && *next == '\n') next++;
        *end = 0;
        if (!*line) continue;

        if (!fields)
        {
            /* the header: the first field names the format, the others the counters */
            max_fields = 2;
            for (end = line; *end; end++) if (*end == sep) max_fields++;
            if (!(fields = malloc( max_fields * sizeof(*fields) ))) break;
            count = split_log_line( line, sep, fields, max_fields );
            log->columns = count ? count - 1 : 0;
            if (!(log->paths = calloc( log->columns + 1, sizeof(*log->paths) ))) break;
            for (i = 0; i < log->columns; i++) log->paths[i] = wcsdup( fields[i + 1] );
            continue;
        }

        count = split_log_line( line, sep, fields, max_fields );
        if (!count) continue;
        if (log->records == capacity)
        {
            DWORD grow = capacity ? capacity * 2 : 64;
            FILETIME *stamps = realloc( log->stamps, grow * sizeof(*stamps) );
            double *values;
            if (!stamps) break;
            log->stamps = stamps;
            if (!(values = realloc( log->values, (size_t)grow * (log->columns ? log->columns : 1) * sizeof(*values) ))) break;
            log->values = values;
            capacity = grow;
        }
        if (!parse_log_time( fields[0], &log->stamps[log->records] )) continue;
        for (i = 0; i < log->columns; i++)
        {
            WCHAR *v = i + 1 < count ? fields[i + 1] : NULL, *stop;
            double value;
            while (v && *v == ' ') v++;
            value = v && *v ? wcstod( v, &stop ) : log_nan();
            if (v && *v && stop == v) value = log_nan();
            log->values[(size_t)log->records * log->columns + i] = value;
        }
        log->records++;
    }
    free( fields );
    free( text );
    if (!log->paths)
    {
        free_log( log );
        return PDH_UNKNOWN_LOG_FORMAT;
    }
    *result = log;
    return ERROR_SUCCESS;
}

/* caller must hold the lock: moves a log query to its next sample */
static PDH_STATUS collect_log_data( struct query *query )
{
    struct pdhlog *log = query->log;
    struct list *item;
    DWORD record;

    if (query->next > query->last || query->next >= log->records) return PDH_NO_MORE_DATA;
    record = query->next++;
    LIST_FOR_EACH( item, &query->counters )
    {
        struct counter *counter = LIST_ENTRY( item, struct counter, entry );
        double value = log->values[(size_t)record * log->columns + counter->column - 1];

        counter->two.doublevalue = value;
        counter->status = value != value ? PDH_CSTATUS_INVALID_DATA : PDH_CSTATUS_VALID_DATA;
        counter->stamp = log->stamps[record];
    }
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhAddCounterA   (PDH.@)
 */
PDH_STATUS WINAPI PdhAddCounterA( PDH_HQUERY query, LPCSTR path,
                                  DWORD_PTR userdata, PDH_HCOUNTER *counter )
{
    PDH_STATUS ret;
    WCHAR *pathW;

    TRACE("%p %s %Ix %p\n", query, debugstr_a(path), userdata, counter);

    if (!path) return PDH_INVALID_ARGUMENT;

    if (!(pathW = pdh_strdup_aw( path )))
        return PDH_MEMORY_ALLOCATION_FAILURE;

    ret = PdhAddCounterW( query, pathW, userdata, counter );

    free( pathW );
    return ret;
}

/***********************************************************************
 *              PdhAddCounterW   (PDH.@)
 */
PDH_STATUS WINAPI PdhAddCounterW( PDH_HQUERY hquery, LPCWSTR path,
                                  DWORD_PTR userdata, PDH_HCOUNTER *hcounter )
{
    struct query *query = hquery;
    struct perfreg_counter *reg;
    struct counter *counter;
    unsigned int i;

    TRACE("%p %s %Ix %p\n", hquery, debugstr_w(path), userdata, hcounter);

    if (!path  || !hcounter) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    *hcounter = NULL;

    if (query->log)
    {
        int column = log_column( query->log, path );
        if (column < 0)
        {
            LeaveCriticalSection( &pdh_handle_cs );
            return PDH_CSTATUS_NO_COUNTER;
        }
        if (!(counter = create_counter()))
        {
            LeaveCriticalSection( &pdh_handle_cs );
            return PDH_MEMORY_ALLOCATION_FAILURE;
        }
        counter->path      = wcsdup( path );
        counter->column    = column + 1;
        counter->type      = PERF_COUNTER_RAWCOUNT;
        counter->status    = PDH_CSTATUS_INVALID_DATA;     /* no sample read yet */
        counter->queryuser = query->user;
        counter->user      = userdata;
        list_add_tail( &query->counters, &counter->entry );
        *hcounter = counter;
        LeaveCriticalSection( &pdh_handle_cs );
        return ERROR_SUCCESS;
    }

    /* the providers' perflib data first; the built-in sources cover what no provider publishes */
    if (!perfreg_open( path, &reg ))
    {
        if ((counter = create_counter()))
        {
            counter->path         = wcsdup( path );
            counter->reg          = reg;
            counter->type         = reg->type;
            counter->defaultscale = reg->scale;
            counter->queryuser    = query->user;
            counter->user         = userdata;

            list_add_tail( &query->counters, &counter->entry );
            *hcounter = counter;

            LeaveCriticalSection( &pdh_handle_cs );
            return ERROR_SUCCESS;
        }
        perfreg_free( reg );
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_MEMORY_ALLOCATION_FAILURE;
    }

    for (i = 0; i < ARRAY_SIZE(counter_sources); i++)
    {
        if (pdh_match_path( counter_sources[i].path, path ))
        {
            if ((counter = create_counter()))
            {
                counter->path         = wcsdup( path );
                counter->collect      = counter_sources[i].collect;
                counter->type         = counter_sources[i].type;
                counter->defaultscale = counter_sources[i].scale;
                counter->base         = counter_sources[i].base;
                counter->queryuser    = query->user;
                counter->user         = userdata;

                list_add_tail( &query->counters, &counter->entry );
                *hcounter = counter;

                LeaveCriticalSection( &pdh_handle_cs );
                return ERROR_SUCCESS;
            }
            LeaveCriticalSection( &pdh_handle_cs );
            return PDH_MEMORY_ALLOCATION_FAILURE;
        }
    }
    LeaveCriticalSection( &pdh_handle_cs );
    return PDH_CSTATUS_NO_COUNTER;
}

/***********************************************************************
 *              PdhAddEnglishCounterA   (PDH.@)
 */
PDH_STATUS WINAPI PdhAddEnglishCounterA( PDH_HQUERY query, LPCSTR path,
                                         DWORD_PTR userdata, PDH_HCOUNTER *counter )
{
    TRACE("%p %s %Ix %p\n", query, debugstr_a(path), userdata, counter);

    if (!counter) return PDH_INVALID_ARGUMENT;
    if (!query) return PDH_INVALID_HANDLE;
    return PdhAddCounterA( query, path, userdata, counter );
}

/***********************************************************************
 *              PdhAddEnglishCounterW   (PDH.@)
 */
PDH_STATUS WINAPI PdhAddEnglishCounterW( PDH_HQUERY query, LPCWSTR path,
                                         DWORD_PTR userdata, PDH_HCOUNTER *counter )
{
    TRACE("%p %s %Ix %p\n", query, debugstr_w(path), userdata, counter);

    if (!counter) return PDH_INVALID_ARGUMENT;
    if (!query) return PDH_INVALID_HANDLE;
    return PdhAddCounterW( query, path, userdata, counter );
}

/* caller must hold counter lock */
static PDH_STATUS format_value( struct counter *counter, DWORD format, union value *raw1,
                                union value *raw2, PDH_FMT_COUNTERVALUE *value )
{
    LONG factor;

    factor = counter->scale ? counter->scale : counter->defaultscale;
    if (counter->column)                            /* a logged value, already formatted */
    {
        double logged = raw2->doublevalue * (counter->scale ? pow( 10, counter->scale ) : 1.0);
        if (format & PDH_FMT_LONG) value->longValue = (LONG)logged;
        else if (format & PDH_FMT_LARGE) value->largeValue = (LONGLONG)logged;
        else if (format & PDH_FMT_DOUBLE) value->doubleValue = logged;
        else return PDH_INVALID_ARGUMENT;
        return ERROR_SUCCESS;
    }
    if (counter->type == PERF_COUNTER_RAWCOUNT)
    {
        if (format & PDH_FMT_LONG) value->longValue = raw1->longvalue;
        else if (format & PDH_FMT_LARGE) value->largeValue = raw1->longvalue;
        else if (format & PDH_FMT_DOUBLE) value->doubleValue = raw1->longvalue;
        else return PDH_INVALID_ARGUMENT;
        return ERROR_SUCCESS;
    }
    if (counter->type == TYPE_PROCESSOR_UTILITY || counter->collect == collect_processor_utility)
    {
        double utility = raw2->largevalue ?
                         (double)raw1->largevalue * 100.0 / raw2->largevalue : 0.0;
        if (format & PDH_FMT_LONG) value->longValue = (LONG)utility;
        else if (format & PDH_FMT_LARGE) value->largeValue = (LONGLONG)utility;
        else if (format & PDH_FMT_DOUBLE) value->doubleValue = utility;
        else return PDH_INVALID_ARGUMENT;
        return ERROR_SUCCESS;
    }
    if (format & PDH_FMT_LONG)
    {
        if (format & PDH_FMT_1000) value->longValue = raw2->longvalue * 1000;
        else value->longValue = raw2->longvalue * pow( 10, factor );
    }
    else if (format & PDH_FMT_LARGE)
    {
        if (format & PDH_FMT_1000) value->largeValue = raw2->largevalue * 1000;
        else value->largeValue = raw2->largevalue * pow( 10, factor );
    }
    else if (format & PDH_FMT_DOUBLE)
    {
        if (format & PDH_FMT_1000) value->doubleValue = raw2->doublevalue * 1000;
        else value->doubleValue = raw2->doublevalue * pow( 10, factor );
    }
    else
    {
        WARN("unknown format %lx\n", format);
        return PDH_INVALID_ARGUMENT;
    }
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhCalculateCounterFromRawValue   (PDH.@)
 */
PDH_STATUS WINAPI PdhCalculateCounterFromRawValue( PDH_HCOUNTER handle, DWORD format,
                                                   PPDH_RAW_COUNTER raw1, PPDH_RAW_COUNTER raw2,
                                                   PPDH_FMT_COUNTERVALUE value )
{
    PDH_STATUS ret;
    struct counter *counter = handle;

    TRACE("%p 0x%08lx %p %p %p\n", handle, format, raw1, raw2, value);

    if (!value) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    if (counter->reg)
    {
        struct perfreg_sample old = {{0}}, cur = {{0}};
        double result;

        /* raw1 is the newer sample, raw2 the older one; the time base frequency is the counter's */
        cur.first = raw1->FirstValue;
        cur.second = raw1->SecondValue;
        cur.freq = counter->reg->cur_count ? counter->reg->cur[0].freq : 0;
        if (raw2)
        {
            old.first = raw2->FirstValue;
            old.second = raw2->SecondValue;
        }
        if (!(ret = perfreg_calc( counter->type, raw2 ? &old : NULL, &cur, &result )))
        {
            if (format & PDH_FMT_LONG) value->longValue = (LONG)result;
            else if (format & PDH_FMT_LARGE) value->largeValue = (LONGLONG)result;
            else if (format & PDH_FMT_DOUBLE) value->doubleValue = result;
            else ret = PDH_INVALID_ARGUMENT;
            value->CStatus = ret;
        }
    }
    else
        ret = format_value( counter, format, (union value *)&raw1->SecondValue,
                                             (union value *)&raw2->SecondValue, value );

    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}


/***********************************************************************
 *              PdhCloseQuery   (PDH.@)
 */
PDH_STATUS WINAPI PdhCloseQuery( PDH_HQUERY handle )
{
    struct query *query = handle;
    struct list *item, *next;

    TRACE("%p\n", handle);

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    if (query->thread)
    {
        HANDLE thread = query->thread;
        SetEvent( query->stop );
        LeaveCriticalSection( &pdh_handle_cs );

        WaitForSingleObject( thread, INFINITE );

        EnterCriticalSection( &pdh_handle_cs );
        if (query->magic != PDH_MAGIC_QUERY)
        {
            LeaveCriticalSection( &pdh_handle_cs );
            return ERROR_SUCCESS;
        }
        CloseHandle( query->stop );
        CloseHandle( query->thread );
        query->thread = NULL;
    }

    LIST_FOR_EACH_SAFE( item, next, &query->counters )
    {
        struct counter *counter = LIST_ENTRY( item, struct counter, entry );

        list_remove( &counter->entry );
        destroy_counter( counter );
    }

    if (query->ownlog) free_log( query->log );
    destroy_query( query );

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/* caller must hold query lock */
static void collect_query_data( struct query *query )
{
    struct list *item;

    LIST_FOR_EACH( item, &query->counters )
    {
        SYSTEMTIME time;
        struct counter *counter = LIST_ENTRY( item, struct counter, entry );

        if (counter->reg)
        {
            counter->status = perfreg_collect( counter->reg );
            if (!counter->status)
            {
                counter->one.largevalue = counter->reg->cur[0].first;
                counter->two.largevalue = counter->reg->cur[0].second;
            }
        }
        else counter->collect( counter );

        GetLocalTime( &time );
        SystemTimeToFileTime( &time, &counter->stamp );
    }
}

/***********************************************************************
 *              PdhCollectQueryData   (PDH.@)
 */
PDH_STATUS WINAPI PdhCollectQueryData( PDH_HQUERY handle )
{
    struct query *query = handle;

    TRACE("%p\n", handle);

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    if (list_empty( &query->counters ))
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_NO_DATA;
    }

    if (query->log)
    {
        PDH_STATUS ret = collect_log_data( query );
        LeaveCriticalSection( &pdh_handle_cs );
        return ret;
    }
    collect_query_data( query );

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

static DWORD CALLBACK collect_query_thread( void *arg )
{
    struct query *query = arg;
    DWORD interval = query->interval;
    HANDLE stop = query->stop;

    for (;;)
    {
        if (WaitForSingleObject( stop, interval ) != WAIT_TIMEOUT) ExitThread( 0 );

        EnterCriticalSection( &pdh_handle_cs );
        if (query->magic != PDH_MAGIC_QUERY)
        {
            LeaveCriticalSection( &pdh_handle_cs );
            ExitThread( PDH_INVALID_HANDLE );
        }

        collect_query_data( query );

        if (!SetEvent( query->wait ))
        {
            LeaveCriticalSection( &pdh_handle_cs );
            ExitThread( 0 );
        }
        LeaveCriticalSection( &pdh_handle_cs );
    }
}

/***********************************************************************
 *              PdhCollectQueryDataEx   (PDH.@)
 */
PDH_STATUS WINAPI PdhCollectQueryDataEx( PDH_HQUERY handle, DWORD interval, HANDLE event )
{
    PDH_STATUS ret;
    struct query *query = handle;

    TRACE("%p %ld %p\n", handle, interval, event);

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (query->log)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_DATA_SOURCE_IS_LOG_FILE;
    }
    if (list_empty( &query->counters ))
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_NO_DATA;
    }
    if (query->thread)
    {
        HANDLE thread = query->thread;
        SetEvent( query->stop );
        LeaveCriticalSection( &pdh_handle_cs );

        WaitForSingleObject( thread, INFINITE );

        EnterCriticalSection( &pdh_handle_cs );
        if (query->magic != PDH_MAGIC_QUERY)
        {
            LeaveCriticalSection( &pdh_handle_cs );
            return PDH_INVALID_HANDLE;
        }
        CloseHandle( query->thread );
        query->thread = NULL;
    }
    else if (!(query->stop = CreateEventW( NULL, FALSE, FALSE, NULL )))
    {
        ret = GetLastError();
        LeaveCriticalSection( &pdh_handle_cs );
        return ret;
    }
    query->wait = event;
    query->interval = interval * 1000;
    if (!(query->thread = CreateThread( NULL, 0, collect_query_thread, query, 0, NULL )))
    {
        ret = GetLastError();
        CloseHandle( query->stop );

        LeaveCriticalSection( &pdh_handle_cs );
        return ret;
    }

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhCollectQueryDataWithTime   (PDH.@)
 */
PDH_STATUS WINAPI PdhCollectQueryDataWithTime( PDH_HQUERY handle, LONGLONG *timestamp )
{
    struct query *query = handle;
    struct counter *counter;
    struct list *item;

    TRACE("%p %p\n", handle, timestamp);

    if (!timestamp) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (list_empty( &query->counters ))
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_NO_DATA;
    }

    if (query->log)
    {
        PDH_STATUS ret = collect_log_data( query );
        if (ret)
        {
            LeaveCriticalSection( &pdh_handle_cs );
            return ret;
        }
    }
    else collect_query_data( query );

    item = list_head( &query->counters );
    counter = LIST_ENTRY( item, struct counter, entry );

    *timestamp = ((LONGLONG)counter->stamp.dwHighDateTime << 32) | counter->stamp.dwLowDateTime;

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhExpandWildCardPathA   (PDH.@)
 */
PDH_STATUS WINAPI PdhExpandWildCardPathA( LPCSTR szDataSource, LPCSTR szWildCardPath, LPSTR mszExpandedPathList, LPDWORD pcchPathListLength, DWORD dwFlags )
{
    FIXME("%s, %s, %p, %p, 0x%lx: stub\n", debugstr_a(szDataSource), debugstr_a(szWildCardPath), mszExpandedPathList, pcchPathListLength, dwFlags);
    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhExpandWildCardPathW   (PDH.@)
 */
PDH_STATUS WINAPI PdhExpandWildCardPathW( LPCWSTR szDataSource, LPCWSTR szWildCardPath, LPWSTR mszExpandedPathList, LPDWORD pcchPathListLength, DWORD dwFlags )
{
    FIXME("%s, %s, %p, %p, 0x%lx: stub\n", debugstr_w(szDataSource), debugstr_w(szWildCardPath), mszExpandedPathList, pcchPathListLength, dwFlags);
    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhExpandCounterPathA   (PDH.@)
 */
PDH_STATUS WINAPI PdhExpandCounterPathA( LPCSTR szWildCardPath, LPSTR mszExpandedPathList, LPDWORD pcchPathListLength )
{
    FIXME("%s, %p, %p: stub\n", debugstr_a(szWildCardPath), mszExpandedPathList, pcchPathListLength);
    return PdhExpandWildCardPathA(NULL, szWildCardPath, mszExpandedPathList, pcchPathListLength, 0);
}

/***********************************************************************
 *              PdhExpandCounterPathW   (PDH.@)
 */
PDH_STATUS WINAPI PdhExpandCounterPathW( LPCWSTR szWildCardPath, LPWSTR mszExpandedPathList, LPDWORD pcchPathListLength )
{
    FIXME("%s, %p, %p: stub\n", debugstr_w(szWildCardPath), mszExpandedPathList, pcchPathListLength);
    return PdhExpandWildCardPathW(NULL, szWildCardPath, mszExpandedPathList, pcchPathListLength, 0);
}

/***********************************************************************
 *              PdhGetCounterInfoA   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetCounterInfoA( PDH_HCOUNTER handle, BOOLEAN text, LPDWORD size, PPDH_COUNTER_INFO_A info )
{
    struct counter *counter = handle;

    TRACE("%p %d %p %p\n", handle, text, size, info);

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (!size)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_ARGUMENT;
    }
    if (*size < sizeof(PDH_COUNTER_INFO_A))
    {
        *size = sizeof(PDH_COUNTER_INFO_A);
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_MORE_DATA;
    }

    memset( info, 0, sizeof(PDH_COUNTER_INFO_A) );

    info->dwType          = counter->type;
    info->CStatus         = counter->status;
    info->lScale          = counter->scale;
    info->lDefaultScale   = counter->defaultscale;
    info->dwUserData      = counter->user;
    info->dwQueryUserData = counter->queryuser;

    *size = sizeof(PDH_COUNTER_INFO_A);

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/* Splits "\\machine\object(parent/instance#index)\counter" into its parts (the machine defaults to the local one) */
#ifndef PDH_MAX_INSTANCE_NAME
#define PDH_MAX_INSTANCE_NAME 1024
#endif

struct counter_path_parts
{
    WCHAR machine[MAX_COMPUTERNAME_LENGTH + 3];
    WCHAR object[PDH_MAX_COUNTER_NAME];
    WCHAR instance[PDH_MAX_INSTANCE_NAME];
    WCHAR parent[PDH_MAX_INSTANCE_NAME];
    DWORD index;
    WCHAR counter[PDH_MAX_COUNTER_NAME];
};

static BOOL split_counter_path( const WCHAR *path, struct counter_path_parts *parts )
{
    const WCHAR *p = path, *end, *open, *close, *slash, *hash;
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;

    memset( parts, 0, sizeof(*parts) );
    if (p[0] == '\\' && p[1] == '\\')
    {
        if (!(end = wcschr( p + 2, '\\' )) || end - p >= ARRAY_SIZE(parts->machine)) return FALSE;
        memcpy( parts->machine, p, (end - p) * sizeof(WCHAR) );
        p = end;
    }
    else
    {
        parts->machine[0] = parts->machine[1] = '\\';
        if (!GetComputerNameW( parts->machine + 2, &len )) parts->machine[0] = 0;
    }
    if (*p++ != '\\' || !(end = wcsrchr( p, '\\' )) || end == p || !end[1]) return FALSE;
    if (wcslen( end + 1 ) >= ARRAY_SIZE(parts->counter)) return FALSE;
    lstrcpyW( parts->counter, end + 1 );
    if ((open = wcschr( p, '(' )) && open < end)
    {
        close = end - 1;
        if (*close != ')' || close - open - 1 >= ARRAY_SIZE(parts->instance)) return FALSE;
        memcpy( parts->instance, open + 1, (close - open - 1) * sizeof(WCHAR) );
        if ((slash = wcschr( parts->instance, '/' )))
        {
            memcpy( parts->parent, parts->instance, (slash - parts->instance) * sizeof(WCHAR) );
            memmove( parts->instance, slash + 1, (wcslen( slash + 1 ) + 1) * sizeof(WCHAR) );
        }
        if ((hash = wcsrchr( parts->instance, '#' )))
        {
            parts->index = wcstoul( hash + 1, NULL, 10 );
            *(WCHAR *)hash = 0;
        }
        end = open;
    }
    if (end - p >= ARRAY_SIZE(parts->object)) return FALSE;
    memcpy( parts->object, p, (end - p) * sizeof(WCHAR) );
    return parts->object[0] != 0;
}

/* Appends a string after the structure; NULL for an empty optional element */
static WCHAR *place_string( WCHAR **next, const WCHAR *str, BOOL optional )
{
    WCHAR *at = *next;

    if (optional && !str[0]) return NULL;
    lstrcpyW( at, str );
    *next = at + wcslen( str ) + 1;
    return at;
}

/***********************************************************************
 *              PdhGetCounterInfoW   (PDH.@)
 *
 * The structure is followed by the full path, the path elements and, when asked for, the explain text
 * (the counter's Help entry); *size receives the length needed and PDH_MORE_DATA when it is short.
 */
PDH_STATUS WINAPI PdhGetCounterInfoW( PDH_HCOUNTER handle, BOOLEAN text, LPDWORD size, PPDH_COUNTER_INFO_W info )
{
    struct counter *counter = handle;
    struct counter_path_parts parts;
    WCHAR *explain = NULL, *next;
    DWORD chars = 0, needed;
    BOOL have_parts;

    TRACE("%p %d %p %p\n", handle, text, size, info);

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (!size)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_ARGUMENT;
    }

    have_parts = counter->path && split_counter_path( counter->path, &parts );
    if (!have_parts) memset( &parts, 0, sizeof(parts) );
    if (text && counter->reg && perfreg_explain( counter->reg->index, NULL, &chars ) == PDH_MORE_DATA && chars)
    {
        if ((explain = malloc( chars * sizeof(WCHAR) )) && perfreg_explain( counter->reg->index, explain, &chars ))
        {
            free( explain );
            explain = NULL;
        }
    }

    needed = sizeof(PDH_COUNTER_INFO_W) + sizeof(WCHAR) *
             ((counter->path ? wcslen( counter->path ) + 1 : 1) + wcslen( parts.machine ) + 1 + wcslen( parts.object ) + 1 +
              wcslen( parts.instance ) + 1 + wcslen( parts.parent ) + 1 + wcslen( parts.counter ) + 1 +
              (explain ? wcslen( explain ) + 1 : 0));
    if (!info || *size < needed)
    {
        *size = needed;
        LeaveCriticalSection( &pdh_handle_cs );
        free( explain );
        return PDH_MORE_DATA;
    }

    memset( info, 0, sizeof(PDH_COUNTER_INFO_W) );
    info->dwLength        = needed;
    info->dwType          = counter->type;
    info->CVersion        = PDH_CVERSION_WIN50;
    info->CStatus         = counter->status;
    info->lScale          = counter->scale;
    info->lDefaultScale   = counter->defaultscale;
    info->dwUserData      = counter->user;
    info->dwQueryUserData = counter->queryuser;

    next = (WCHAR *)(info + 1);
    info->szFullPath = place_string( &next, counter->path ? counter->path : L"", FALSE );
    info->szMachineName    = place_string( &next, parts.machine, TRUE );
    info->szObjectName     = place_string( &next, parts.object, FALSE );
    info->szInstanceName   = place_string( &next, parts.instance, TRUE );
    info->szParentInstance = place_string( &next, parts.parent, TRUE );
    info->dwInstanceIndex  = parts.index;
    info->szCounterName    = place_string( &next, parts.counter, FALSE );
    if (explain) info->szExplainText = place_string( &next, explain, FALSE );

    *size = needed;

    LeaveCriticalSection( &pdh_handle_cs );
    free( explain );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhGetCounterTimeBase   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetCounterTimeBase( PDH_HCOUNTER handle, LONGLONG *base )
{
    struct counter *counter = handle;

    TRACE("%p %p\n", handle, base);

    if (!base) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    *base = counter->base;

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhGetDllVersion   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetDllVersion( LPDWORD version )
{
    if (!version)
        return PDH_INVALID_ARGUMENT;

    *version = PDH_VERSION;

    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhGetFormattedCounterValue   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetFormattedCounterValue( PDH_HCOUNTER handle, DWORD format,
                                               LPDWORD type, PPDH_FMT_COUNTERVALUE value )
{
    PDH_STATUS ret;
    struct counter *counter = handle;

    TRACE("%p %lx %p %p\n", handle, format, type, value);

    if (!value) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (counter->status)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_DATA;
    }
    if (counter->reg)
        ret = perfreg_value( counter->reg, 0, format, counter->scale ? counter->scale : counter->defaultscale, value );
    else
        ret = format_value( counter, format, &counter->one, &counter->two, value );
    if (!ret)
    {
        value->CStatus = ERROR_SUCCESS;
        if (type) *type = counter->type;
    }

    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/* one item per collected instance, the names stored after the items */
static PDH_STATUS get_registry_counter_array( struct counter *counter, DWORD format, LPDWORD bufsize,
                                              LPDWORD count, void *buffer, BOOL wide )
{
    const struct perfreg_counter *reg = counter->reg;
    PDH_FMT_COUNTERVALUE_ITEM_W *item = buffer;
    DWORD needed, i, len;
    char *name;

    needed = reg->cur_count * sizeof(PDH_FMT_COUNTERVALUE_ITEM_W);
    for (i = 0; i < reg->cur_count; i++)
        needed += wide ? (lstrlenW( reg->cur[i].name ) + 1) * sizeof(WCHAR)
                       : WideCharToMultiByte( CP_ACP, 0, reg->cur[i].name, -1, NULL, 0, NULL, NULL );
    *count = reg->cur_count;
    if (!buffer || *bufsize < needed)
    {
        *bufsize = needed;
        return PDH_MORE_DATA;
    }

    name = (char *)buffer + reg->cur_count * sizeof(PDH_FMT_COUNTERVALUE_ITEM_W);
    for (i = 0; i < reg->cur_count; i++)
    {
        if (perfreg_value( reg, i, format, counter->scale ? counter->scale : counter->defaultscale,
                           &item[i].FmtValue ))
        {
            memset( &item[i].FmtValue, 0, sizeof(item[i].FmtValue) );
            item[i].FmtValue.CStatus = PDH_CSTATUS_INVALID_DATA;
        }
        if (wide)
        {
            len = (lstrlenW( reg->cur[i].name ) + 1) * sizeof(WCHAR);
            memcpy( name, reg->cur[i].name, len );
        }
        else len = WideCharToMultiByte( CP_ACP, 0, reg->cur[i].name, -1, name, needed, NULL, NULL );
        item[i].szName = (LPWSTR)name;
        name += len;
    }
    *bufsize = needed;
    return ERROR_SUCCESS;
}

/* caller must hold counter lock; PDH_FMT_COUNTERVALUE_ITEM_A and _W share the same layout */
static PDH_STATUS get_formatted_counter_array( PDH_HCOUNTER handle, DWORD format,
                                                LPDWORD bufsize, LPDWORD count, void *buffer, BOOL wide )
{
    PDH_STATUS ret;
    struct counter *counter = handle;
    PDH_FMT_COUNTERVALUE value;
    DWORD needed = sizeof(PDH_FMT_COUNTERVALUE_ITEM_W) + (wide ? sizeof(WCHAR) : sizeof(CHAR));

    if (counter->reg && counter->reg->cur_count)
        return get_registry_counter_array( counter, format, bufsize, count, buffer, wide );
    *count = 1;

    if (!buffer || *bufsize < needed)
    {
        *bufsize = needed;
        return PDH_MORE_DATA;
    }

    if (counter->reg)
        ret = perfreg_value( counter->reg, 0, format, counter->scale ? counter->scale : counter->defaultscale, &value );
    else
        ret = format_value( counter, format, &counter->one, &counter->two, &value );
    if (!ret)
    {
        PPDH_FMT_COUNTERVALUE_ITEM_W item = buffer;
        char *name = (char *)buffer + sizeof(PDH_FMT_COUNTERVALUE_ITEM_W);
        item->FmtValue = value;
        item->FmtValue.CStatus = ERROR_SUCCESS;
        if (wide)
        {
            item->szName = (LPWSTR)name;
            *(WCHAR *)name = 0;
        }
        else
        {
            ((PPDH_FMT_COUNTERVALUE_ITEM_A)item)->szName = (LPSTR)name;
            *name = 0;
        }
    }
    *bufsize = needed;
    return ret;
}

/***********************************************************************
 *              PdhGetFormattedCounterArrayW   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetFormattedCounterArrayW( PDH_HCOUNTER handle, DWORD format,
                                                 LPDWORD bufsize, LPDWORD count,
                                                 PPDH_FMT_COUNTERVALUE_ITEM_W buffer )
{
    PDH_STATUS ret;
    struct counter *counter = handle;

    TRACE("%p %lx %p %p %p\n", handle, format, bufsize, count, buffer);

    if (!bufsize || !count || !handle) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (counter->status)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_DATA;
    }

    ret = get_formatted_counter_array( handle, format, bufsize, count, buffer, TRUE );

    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/***********************************************************************
 *              PdhGetFormattedCounterArrayA   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetFormattedCounterArrayA( PDH_HCOUNTER handle, DWORD format,
                                                 LPDWORD bufsize, LPDWORD count,
                                                 PPDH_FMT_COUNTERVALUE_ITEM_A buffer )
{
    PDH_STATUS ret;
    struct counter *counter = handle;

    TRACE("%p %lx %p %p %p\n", handle, format, bufsize, count, buffer);

    if (!bufsize || !count || !handle) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (counter->status)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_DATA;
    }

    ret = get_formatted_counter_array( handle, format, bufsize, count, buffer, FALSE );

    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/***********************************************************************
 *              PdhGetRawCounterValue   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetRawCounterValue( PDH_HCOUNTER handle, LPDWORD type,
                                         PPDH_RAW_COUNTER value )
{
    struct counter *counter = handle;

    TRACE("%p %p %p\n", handle, type, value);

    if (!value) return PDH_INVALID_ARGUMENT;

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    value->CStatus                  = counter->status;
    value->TimeStamp.dwLowDateTime  = counter->stamp.dwLowDateTime;
    value->TimeStamp.dwHighDateTime = counter->stamp.dwHighDateTime;
    value->FirstValue               = counter->one.largevalue;
    value->SecondValue              = counter->two.largevalue;
    value->MultiCount               = 1; /* FIXME */

    if (type) *type = counter->type;

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhLookupPerfIndexByNameA   (PDH.@)
 */
PDH_STATUS WINAPI PdhLookupPerfIndexByNameA( LPCSTR machine, LPCSTR name, LPDWORD index )
{
    PDH_STATUS ret;
    WCHAR *machineW = NULL;
    WCHAR *nameW;

    TRACE("%s %s %p\n", debugstr_a(machine), debugstr_a(name), index);

    if (!name) return PDH_INVALID_ARGUMENT;

    if (machine && !(machineW = pdh_strdup_aw( machine ))) return PDH_MEMORY_ALLOCATION_FAILURE;

    if (!(nameW = pdh_strdup_aw( name )))
        return PDH_MEMORY_ALLOCATION_FAILURE;

    ret = PdhLookupPerfIndexByNameW( machineW, nameW, index );

    free( nameW );
    free( machineW );
    return ret;
}

/***********************************************************************
 *              PdhLookupPerfIndexByNameW   (PDH.@)
 */
PDH_STATUS WINAPI PdhLookupPerfIndexByNameW( LPCWSTR machine, LPCWSTR name, LPDWORD index )
{
    unsigned int i;

    TRACE("%s %s %p\n", debugstr_w(machine), debugstr_w(name), index);

    if (!name || !index) return PDH_INVALID_ARGUMENT;

    if (machine)
    {
        FIXME("remote machine not supported\n");
        return PDH_CSTATUS_NO_MACHINE;
    }
    for (i = 0; i < ARRAY_SIZE(counter_sources); i++)
    {
        if (pdh_match_path( counter_sources[i].path, name ))
        {
            *index = counter_sources[i].index;
            return ERROR_SUCCESS;
        }
    }
    return perfreg_lookup_index( name, index );
}

/***********************************************************************
 *              PdhLookupPerfNameByIndexA   (PDH.@)
 */
PDH_STATUS WINAPI PdhLookupPerfNameByIndexA( LPCSTR machine, DWORD index, LPSTR buffer, LPDWORD size )
{
    PDH_STATUS ret;
    WCHAR *machineW = NULL;
    WCHAR bufferW[PDH_MAX_COUNTER_NAME];
    DWORD sizeW = ARRAY_SIZE(bufferW);

    TRACE("%s %ld %p %p\n", debugstr_a(machine), index, buffer, size);

    if (!buffer || !size) return PDH_INVALID_ARGUMENT;

    if (machine && !(machineW = pdh_strdup_aw( machine ))) return PDH_MEMORY_ALLOCATION_FAILURE;

    if (!(ret = PdhLookupPerfNameByIndexW( machineW, index, bufferW, &sizeW )))
    {
        int required = WideCharToMultiByte( CP_ACP, 0, bufferW, -1, NULL, 0, NULL, NULL );

        if (*size < required) ret = PDH_MORE_DATA;
        else WideCharToMultiByte( CP_ACP, 0, bufferW, -1, buffer, required, NULL, NULL );
        *size = required;
    }
    free( machineW );
    return ret;
}

/* Names of counters and objects registered with the performance library (Perflib\Text009 "Counter"):
 * REG_MULTI_SZ of index, name pairs, served through HKEY_PERFORMANCE_DATA ("Counter 009"). */
static PDH_STATUS pdh_lookup_registry_name( DWORD index, WCHAR *buffer, DWORD *size )
{
    DWORD cb = 8192, type;
    WCHAR *text = NULL, *p;
    LONG err;

    for (;;)
    {
        WCHAR *bigger = realloc( text, cb );

        if (!bigger)
        {
            free( text );
            return PDH_MEMORY_ALLOCATION_FAILURE;
        }
        text = bigger;
        DWORD got = cb;
        err = RegQueryValueExW( HKEY_PERFORMANCE_DATA, L"Counter 009", NULL, &type, (BYTE *)text, &got );
        if (err != ERROR_MORE_DATA || cb >= 4 * 1024 * 1024) { cb = got; break; }
        cb *= 2;
    }
    if (err != ERROR_SUCCESS || type != REG_MULTI_SZ)
    {
        free( text );
        return PDH_INVALID_ARGUMENT;
    }
    for (p = text; cb >= sizeof(WCHAR) && *p; )
    {
        WCHAR *name = p + lstrlenW( p ) + 1;
        unsigned int required;

        if (!*name && !name[1]) break;
        if (wcstoul( p, NULL, 10 ) == index && *name)
        {
            PDH_STATUS ret = ERROR_SUCCESS;

            required = lstrlenW( name ) + 1;
            if (*size < required) ret = PDH_MORE_DATA;
            else lstrcpyW( buffer, name );
            *size = required;
            free( text );
            return ret;
        }
        p = name + lstrlenW( name ) + 1;
    }
    free( text );
    return PDH_INVALID_ARGUMENT;
}

/***********************************************************************
 *              PdhLookupPerfNameByIndexW   (PDH.@)
 */
PDH_STATUS WINAPI PdhLookupPerfNameByIndexW( LPCWSTR machine, DWORD index, LPWSTR buffer, LPDWORD size )
{
    PDH_STATUS ret;
    unsigned int i;

    TRACE("%s %ld %p %p\n", debugstr_w(machine), index, buffer, size);

    if (machine)
    {
        FIXME("remote machine not supported\n");
        return PDH_CSTATUS_NO_MACHINE;
    }

    if (!buffer || !size) return PDH_INVALID_ARGUMENT;
    if (!index) return ERROR_SUCCESS;

    for (i = 0; i < ARRAY_SIZE(counter_sources); i++)
    {
        if (counter_sources[i].index == index)
        {
            WCHAR *p = wcsrchr( counter_sources[i].path, '\\' ) + 1;
            unsigned int required = lstrlenW( p ) + 1;

            if (*size < required) ret = PDH_MORE_DATA;
            else
            {
                lstrcpyW( buffer, p );
                ret = ERROR_SUCCESS;
            }
            *size = required;
            return ret;
        }
    }
    return pdh_lookup_registry_name( index, buffer, size );
}

/***********************************************************************
 *              PdhOpenQueryA   (PDH.@)
 */
PDH_STATUS WINAPI PdhOpenQueryA( LPCSTR source, DWORD_PTR userdata, PDH_HQUERY *query )
{
    PDH_STATUS ret;
    WCHAR *sourceW = NULL;

    TRACE("%s %Ix %p\n", debugstr_a(source), userdata, query);

    if (source && !(sourceW = pdh_strdup_aw( source ))) return PDH_MEMORY_ALLOCATION_FAILURE;

    ret = PdhOpenQueryW( sourceW, userdata, query );
    free( sourceW );

    return ret;
}

/***********************************************************************
 *              PdhOpenQueryW   (PDH.@)
 */
PDH_STATUS WINAPI PdhOpenQueryW( LPCWSTR source, DWORD_PTR userdata, PDH_HQUERY *handle )
{
    struct query *query;

    TRACE("%s %Ix %p\n", debugstr_w(source), userdata, handle);

    if (!handle) return PDH_INVALID_ARGUMENT;

    if (source)                                     /* a log file name */
    {
        struct pdhlog *log;
        PDH_STATUS ret;

        EnterCriticalSection( &pdh_handle_cs );
        if (!(ret = read_log( source, &log )) && (ret = open_log_query( log, TRUE, userdata, handle ))) free_log( log );
        LeaveCriticalSection( &pdh_handle_cs );
        return ret;
    }
    if ((query = create_query()))
    {
        query->user = userdata;
        *handle = query;

        return ERROR_SUCCESS;
    }
    return PDH_MEMORY_ALLOCATION_FAILURE;
}

/***********************************************************************
 *              PdhRemoveCounter   (PDH.@)
 */
PDH_STATUS WINAPI PdhRemoveCounter( PDH_HCOUNTER handle )
{
    struct counter *counter = handle;

    TRACE("%p\n", handle);

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }

    list_remove( &counter->entry );
    destroy_counter( counter );

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhSetCounterScaleFactor   (PDH.@)
 */
PDH_STATUS WINAPI PdhSetCounterScaleFactor( PDH_HCOUNTER handle, LONG factor )
{
    struct counter *counter = handle;

    TRACE("%p\n", handle);

    EnterCriticalSection( &pdh_handle_cs );
    if (!counter || counter->magic != PDH_MAGIC_COUNTER)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (factor < PDH_MIN_SCALE || factor > PDH_MAX_SCALE)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_ARGUMENT;
    }

    counter->scale = factor;

    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhValidatePathA   (PDH.@)
 */
PDH_STATUS WINAPI PdhValidatePathA( LPCSTR path )
{
    PDH_STATUS ret;
    WCHAR *pathW;

    TRACE("%s\n", debugstr_a(path));

    if (!path) return PDH_INVALID_ARGUMENT;
    if (!(pathW = pdh_strdup_aw( path ))) return PDH_MEMORY_ALLOCATION_FAILURE;

    ret = PdhValidatePathW( pathW );

    free( pathW );
    return ret;
}

static PDH_STATUS validate_path( LPCWSTR path )
{
    if (!path || !*path) return PDH_INVALID_ARGUMENT;
    if (*path++ != '\\' || !wcschr( path, '\\' )) return PDH_CSTATUS_BAD_COUNTERNAME;
    return ERROR_SUCCESS;
 }

/***********************************************************************
 *              PdhValidatePathW   (PDH.@)
 */
PDH_STATUS WINAPI PdhValidatePathW( LPCWSTR path )
{
    PDH_STATUS ret;
    unsigned int i;

    TRACE("%s\n", debugstr_w(path));

    if ((ret = validate_path( path ))) return ret;

    for (i = 0; i < ARRAY_SIZE(counter_sources); i++)
        if (pdh_match_path( counter_sources[i].path, path )) return ERROR_SUCCESS;

    return PDH_CSTATUS_NO_COUNTER;
}

/***********************************************************************
 *              PdhVbAddCounter   (PDH.@)
 */
PDH_STATUS WINAPI PdhVbAddCounter( PDH_HQUERY query, LPCSTR path, PDH_HCOUNTER *counter )
{
    FIXME("%p, %s, %p: stub!\n", query, debugstr_a(path), counter);

    if (!path) return PDH_INVALID_ARGUMENT;

    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhVbGetDoubleCounterValue   (PDH.@)
 */
double WINAPI PdhVbGetDoubleCounterValue( PDH_HCOUNTER handle, PDH_STATUS *counter_status )
{
    PDH_FMT_COUNTERVALUE value;
    PDH_STATUS status;

    TRACE( "%p %p\n", handle, counter_status );

    memset( &value, 0, sizeof(value) );
    status = PdhGetFormattedCounterValue( handle, PDH_FMT_DOUBLE, NULL, &value );

    if (counter_status) *counter_status = status;
    return value.doubleValue;
}

/***********************************************************************
 *              PdhValidatePathExA   (PDH.@)
 */
PDH_STATUS WINAPI PdhValidatePathExA( PDH_HLOG source, LPCSTR path )
{
    TRACE("%p %s\n", source, debugstr_a(path));

    if (source)
    {
        FIXME("log file data source not supported\n");
        return ERROR_SUCCESS;
    }
    return PdhValidatePathA( path );
}

/***********************************************************************
 *              PdhValidatePathExW   (PDH.@)
 */
PDH_STATUS WINAPI PdhValidatePathExW( PDH_HLOG source, LPCWSTR path )
{
    TRACE("%p %s\n", source, debugstr_w(path));

    if (source)
    {
        FIXME("log file data source not supported\n");
        return ERROR_SUCCESS;
    }
    return PdhValidatePathW( path );
}

/***********************************************************************
 *              PdhMakeCounterPathA   (PDH.@)
 */
PDH_STATUS WINAPI PdhMakeCounterPathA( PDH_COUNTER_PATH_ELEMENTS_A *e, LPSTR buffer,
                                       LPDWORD buflen, DWORD flags )
{
    PDH_STATUS ret = PDH_MEMORY_ALLOCATION_FAILURE;
    PDH_COUNTER_PATH_ELEMENTS_W eW;
    WCHAR *bufferW;
    DWORD buflenW;

    TRACE("%p %p %p 0x%08lx\n", e, buffer, buflen, flags);

    if (!e || !buflen) return PDH_INVALID_ARGUMENT;

    memset( &eW, 0, sizeof(eW) );
    if (e->szMachineName    && !(eW.szMachineName    = pdh_strdup_aw( e->szMachineName ))) goto done;
    if (e->szObjectName     && !(eW.szObjectName     = pdh_strdup_aw( e->szObjectName ))) goto done;
    if (e->szInstanceName   && !(eW.szInstanceName   = pdh_strdup_aw( e->szInstanceName ))) goto done;
    if (e->szParentInstance && !(eW.szParentInstance = pdh_strdup_aw( e->szParentInstance ))) goto done;
    if (e->szCounterName    && !(eW.szCounterName    = pdh_strdup_aw( e->szCounterName ))) goto done;
    eW.dwInstanceIndex = e->dwInstanceIndex;

    buflenW = 0;
    ret = PdhMakeCounterPathW( &eW, NULL, &buflenW, flags );
    if (ret == PDH_MORE_DATA)
    {
        if ((bufferW = malloc( buflenW * sizeof(WCHAR) )))
        {
            if (!(ret = PdhMakeCounterPathW( &eW, bufferW, &buflenW, flags )))
            {
                int len = WideCharToMultiByte(CP_ACP, 0, bufferW, -1, NULL, 0, NULL, NULL);
                if (*buflen >= len) WideCharToMultiByte(CP_ACP, 0, bufferW, -1, buffer, *buflen, NULL, NULL);
                else ret = PDH_MORE_DATA;
                *buflen = len;
            }
            free( bufferW );
        }
        else
            ret = PDH_MEMORY_ALLOCATION_FAILURE;
    }

done:
    free( eW.szMachineName );
    free( eW.szObjectName );
    free( eW.szInstanceName );
    free( eW.szParentInstance );
    free( eW.szCounterName );
    return ret;
}

/***********************************************************************
 *              PdhMakeCounterPathW   (PDH.@)
 */
PDH_STATUS WINAPI PdhMakeCounterPathW( PDH_COUNTER_PATH_ELEMENTS_W *e, LPWSTR buffer,
                                       LPDWORD buflen, DWORD flags )
{
    WCHAR path[PDH_MAX_COUNTER_NAME], instance[12];
    PDH_STATUS ret = ERROR_SUCCESS;
    DWORD len;

    TRACE("%p %p %p 0x%08lx\n", e, buffer, buflen, flags);

    if (flags) FIXME("unimplemented flags 0x%08lx\n", flags);

    if (!e || !e->szCounterName || !e->szObjectName || !buflen)
        return PDH_INVALID_ARGUMENT;

    path[0] = 0;
    if (e->szMachineName)
    {
        lstrcatW(path, L"\\\\");
        lstrcatW(path, e->szMachineName);
    }
    lstrcatW(path, L"\\");
    lstrcatW(path, e->szObjectName);
    if (e->szInstanceName)
    {
        lstrcatW(path, L"(");
        if (e->szParentInstance)
        {
            lstrcatW(path, e->szParentInstance);
            lstrcatW(path, L"/");
        }
        lstrcatW(path, e->szInstanceName);
        swprintf(instance, ARRAY_SIZE(instance), L"#%u", e->dwInstanceIndex);
        lstrcatW(path, instance);
        lstrcatW(path, L")");
    }
    lstrcatW(path, L"\\");
    lstrcatW(path, e->szCounterName);

    len = lstrlenW(path) + 1;
    if (*buflen >= len) lstrcpyW(buffer, path);
    else ret = PDH_MORE_DATA;
    *buflen = len;
    return ret;
}

/***********************************************************************
 *              PdhEnumObjectItemsA   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectItemsA(LPCSTR szDataSource, LPCSTR szMachineName, LPCSTR szObjectName,
                                      LPSTR mszCounterList, LPDWORD pcchCounterListLength, LPSTR mszInstanceList,
                                      LPDWORD pcchInstanceListLength, DWORD dwDetailLevel, DWORD dwFlags)
{
    FIXME("%s, %s, %s, %p, %p, %p, %p, %ld, 0x%lx: stub\n", debugstr_a(szDataSource), debugstr_a(szMachineName),
         debugstr_a(szObjectName), mszCounterList, pcchCounterListLength, mszInstanceList,
         pcchInstanceListLength, dwDetailLevel, dwFlags);

    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhEnumObjectItemsW   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectItemsW(LPCWSTR szDataSource, LPCWSTR szMachineName, LPCWSTR szObjectName,
                                      LPWSTR mszCounterList, LPDWORD pcchCounterListLength, LPWSTR mszInstanceList,
                                      LPDWORD pcchInstanceListLength, DWORD dwDetailLevel, DWORD dwFlags)
{
    const WCHAR *counter_source;
    const WCHAR *instance_source;
    DWORD counter_required;
    DWORD instance_required;
    PDH_STATUS counter_status;
    PDH_STATUS instance_status;
    BOOL processor_object;
    BOOL processor_information_object;

    TRACE("%s, %s, %s, %p, %p, %p, %p, %ld, 0x%lx\n", debugstr_w(szDataSource), debugstr_w(szMachineName), debugstr_w(szObjectName), mszCounterList, pcchCounterListLength, mszInstanceList, pcchInstanceListLength, dwDetailLevel, dwFlags);

    if (szDataSource && szObjectName)              /* the counters of a log file */
    {
        struct pdhlog *log;
        PDH_STATUS ret;
        if ((ret = read_log( szDataSource, &log ))) return ret;
        ret = PdhEnumObjectItemsHW( log, szMachineName, szObjectName, mszCounterList, pcchCounterListLength,
                                    mszInstanceList, pcchInstanceListLength, dwDetailLevel, dwFlags );
        free_log( log );
        return ret;
    }
    if (szDataSource || !szObjectName) return PDH_INVALID_ARGUMENT;
    if (szMachineName) return PDH_CSTATUS_NO_MACHINE;
    if (!pcchCounterListLength || !pcchInstanceListLength) return PDH_INVALID_ARGUMENT;
    counter_status = perfreg_enum_items( szObjectName, mszCounterList, pcchCounterListLength,
                                         mszInstanceList, pcchInstanceListLength );
    if (counter_status != PDH_CSTATUS_NO_OBJECT) return counter_status;
    processor_object = !lstrcmpiW( szObjectName, L"Processor" );
    processor_information_object = !lstrcmpiW( szObjectName, L"Processor Information" );
    if (processor_object || processor_information_object)
    {
        if (processor_information_object)
        {
            counter_source = processor_information_countersW;
            counter_required = ARRAY_SIZE(processor_information_countersW);
            instance_source = NULL;
            instance_required = 0;
        }
        else
        {
            counter_source = processor_countersW;
            counter_required = ARRAY_SIZE(processor_countersW);
            instance_source = L"_Total\0";
            instance_required = ARRAY_SIZE(L"_Total\0");
        }
    }
    else if (!lstrcmpiW( szObjectName, L"System" ))
    {
        counter_source = system_countersW;
        counter_required = ARRAY_SIZE(system_countersW);
        instance_source = empty_multiszW;
        instance_required = ARRAY_SIZE(empty_multiszW);
    }
    else return PDH_CSTATUS_NO_OBJECT;

    counter_status = write_multiszW( counter_source, counter_required, mszCounterList, pcchCounterListLength );
    if (processor_information_object)
        instance_status = write_processor_instancesW( mszInstanceList, pcchInstanceListLength );
    else
        instance_status = write_multiszW( instance_source, instance_required, mszInstanceList, pcchInstanceListLength );
    if (counter_status == PDH_MORE_DATA || instance_status == PDH_MORE_DATA) return PDH_MORE_DATA;
    if (counter_status != ERROR_SUCCESS) return counter_status;
    return instance_status;
}

/***********************************************************************
 *              PdhSetDefaultRealTimeDataSource   (PDH.@)
 */
PDH_STATUS WINAPI PdhSetDefaultRealTimeDataSource( DWORD source )
{
    FIXME("%lu\n", source);
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhGetLogFileTypeA   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetLogFileTypeA(const char *log, DWORD *type)
{
    WCHAR *logW;
    PDH_STATUS ret;

    if (!log) return PDH_INVALID_ARGUMENT;
    if (!(logW = pdh_strdup_aw( log ))) return PDH_MEMORY_ALLOCATION_FAILURE;
    ret = PdhGetLogFileTypeW( logW, type );
    free( logW );
    return ret;
}

/***********************************************************************
 *              PdhGetLogFileTypeW   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetLogFileTypeW(const WCHAR *log, DWORD *type)
{
    struct pdhlog *opened;
    PDH_STATUS ret;

    TRACE("%s, %p\n", debugstr_w(log), type);

    if (!log || !type) return PDH_INVALID_ARGUMENT;
    if ((ret = read_log( log, &opened ))) return ret;
    *type = opened->type;
    free_log( opened );
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhBindInputDataSourceA   (PDH.@)
 */
PDH_STATUS WINAPI PdhBindInputDataSourceA(PDH_HLOG *source, const char *filenamelist)
{
    WCHAR *listW = NULL;
    const char *p;
    PDH_STATUS ret;
    int len;

    if (!source) return PDH_INVALID_ARGUMENT;
    if (filenamelist && *filenamelist)
    {
        for (p = filenamelist; *p; p += strlen( p ) + 1);
        len = MultiByteToWideChar( CP_ACP, 0, filenamelist, (int)(p - filenamelist + 1), NULL, 0 );
        if (!(listW = malloc( len * sizeof(WCHAR) ))) return PDH_MEMORY_ALLOCATION_FAILURE;
        MultiByteToWideChar( CP_ACP, 0, filenamelist, (int)(p - filenamelist + 1), listW, len );
    }
    ret = PdhBindInputDataSourceW( source, listW );
    free( listW );
    return ret;
}

/***********************************************************************
 *              PdhBindInputDataSourceW   (PDH.@)
 */
PDH_STATUS WINAPI PdhBindInputDataSourceW(PDH_HLOG *source, const WCHAR *filenamelist)
{
    struct pdhlog *log;
    PDH_STATUS ret;

    TRACE("%p %s\n", source, debugstr_w(filenamelist));

    if (!source) return PDH_INVALID_ARGUMENT;
    EnterCriticalSection( &pdh_handle_cs );
    ret = bind_log( filenamelist, &log );
    LeaveCriticalSection( &pdh_handle_cs );
    *source = ret ? NULL : log;
    return ret;
}

/***********************************************************************
 *              PdhConnectMachineA   (PDH.@)
 */
PDH_STATUS WINAPI PdhConnectMachineW(const WCHAR *name);

PDH_STATUS WINAPI PdhConnectMachineA(const char *name)
{
    PDH_STATUS ret;
    WCHAR *nameW;

    TRACE("%s\n", debugstr_a(name));

    if (!name) return PdhConnectMachineW( NULL );
    nameW = pdh_strdup_aw( name );
    if (!nameW) return PDH_MEMORY_ALLOCATION_FAILURE;
    ret = PdhConnectMachineW( nameW );
    free( nameW );
    return ret;
}

/***********************************************************************
 *              PdhConnectMachineW   (PDH.@)
 */
PDH_STATUS WINAPI PdhConnectMachineW(const WCHAR *name)
{
    DWORD len;

    TRACE("%s\n", debugstr_w(name));

    if (!name) return ERROR_SUCCESS;
    len = lstrlenW( name );
    if (!len) return PDH_INVALID_ARGUMENT;
    if (len > 2 && name[0] == '\\' && name[1] == '\\')
    {
        name += 2;
        len -= 2;
    }
    if (is_local_machine( name, len )) return ERROR_SUCCESS;
    return PDH_CSTATUS_NO_MACHINE;
}

static PDH_STATUS enum_machinesA(char *list, DWORD *size)
{
    const DWORD required = 2;

    if (!size) return PDH_INVALID_ARGUMENT;
    if (!list || *size < required)
    {
        if (list && *size) list[0] = 0;
        *size = required;
        return PDH_MORE_DATA;
    }
    list[0] = 0;
    list[1] = 0;
    *size = required;
    return ERROR_SUCCESS;
}

static PDH_STATUS enum_machinesW(WCHAR *list, DWORD *size)
{
    const DWORD required = 2;

    if (!size) return PDH_INVALID_ARGUMENT;
    if (!list || *size < required)
    {
        if (list && *size) list[0] = 0;
        *size = required;
        return PDH_MORE_DATA;
    }
    list[0] = 0;
    list[1] = 0;
    *size = required;
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhEnumMachinesA   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumMachinesA(const char *source, char *list, DWORD *size)
{
    TRACE("%s %p %p\n", debugstr_a(source), list, size);

    if (source) return PDH_INVALID_ARGUMENT;
    return enum_machinesA( list, size );
}

/***********************************************************************
 *              PdhEnumMachinesW   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumMachinesW(const WCHAR *source, WCHAR *list, DWORD *size)
{
    TRACE("%s %p %p\n", debugstr_w(source), list, size);

    if (source) return PDH_INVALID_ARGUMENT;
    return enum_machinesW( list, size );
}

/***********************************************************************
 *              PdhEnumObjectsA   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectsA(const char *source, const char *machine, char *list,
                                  DWORD *size, DWORD detail, BOOL refresh)
{
    FIXME("%s %s %p %p %lu %d: stub\n", debugstr_a(source),debugstr_a(machine), list, size, detail, refresh);
    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhEnumObjectsW   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectsW(const WCHAR *source, const WCHAR *machine, WCHAR *list,
                                  DWORD *size, DWORD detail, BOOL refresh)
{
    PDH_STATUS ret;

    TRACE("%s %s %p %p %lu %d\n", debugstr_w(source), debugstr_w(machine), list, size, detail, refresh);

    if (source)                                     /* the objects of a log file */
    {
        struct pdhlog *log;
        if ((ret = read_log( source, &log ))) return ret;
        ret = PdhEnumObjectsHW( log, machine, list, size, detail, refresh );
        free_log( log );
        return ret;
    }
    if (machine) return PDH_CSTATUS_NO_MACHINE;
    if (!size) return PDH_INVALID_ARGUMENT;
    if ((ret = perfreg_enum_objects( list, size )) != PDH_CSTATUS_NO_OBJECT) return ret;
    return write_multiszW( pdh_objectsW, ARRAY_SIZE(pdh_objectsW), list, size );
}

/***********************************************************************
 *              PdhGetRawCounterArrayA   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetRawCounterArrayA(PDH_HCOUNTER counter, DWORD *size, DWORD *count, PDH_RAW_COUNTER_ITEM_A *buffer)
{
    FIXME("%p %p %p %p: stub\n", counter, size, count, buffer);
    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              PdhGetRawCounterArrayW   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetRawCounterArrayW(PDH_HCOUNTER counter, DWORD *size, DWORD *count, PDH_RAW_COUNTER_ITEM_W *buffer)
{
    FIXME("%p %p %p %p: stub\n", counter, size, count, buffer);
    return PDH_NOT_IMPLEMENTED;
}

/***********************************************************************
 *              Orosi: performance counter logs (comma and tab separated)
 */

static BOOL write_log_text( HANDLE file, const WCHAR *text )
{
    int len = WideCharToMultiByte( CP_ACP, 0, text, -1, NULL, 0, NULL, NULL );
    char *bytes;
    DWORD written;
    BOOL ok;

    if (len <= 1) return TRUE;
    if (!(bytes = malloc( len ))) return FALSE;
    WideCharToMultiByte( CP_ACP, 0, text, -1, bytes, len, NULL, NULL );
    ok = WriteFile( file, bytes, len - 1, &written, NULL ) && written == (DWORD)(len - 1);
    free( bytes );
    return ok;
}

/* appends one quoted field and its separator to a line buffer */
static BOOL append_field( WCHAR **line, size_t *used, size_t *capacity, const WCHAR *text, WCHAR sep, BOOL first )
{
    size_t need = *used + wcslen( text ) * 2 + 4;
    const WCHAR *p;

    if (need >= *capacity)
    {
        size_t grow = need * 2;
        WCHAR *bigger = realloc( *line, grow * sizeof(WCHAR) );
        if (!bigger) return FALSE;
        *line = bigger;
        *capacity = grow;
    }
    if (!first) (*line)[(*used)++] = sep;
    (*line)[(*used)++] = '"';
    for (p = text; *p; p++)
    {
        if (*p == '"') (*line)[(*used)++] = '"';
        (*line)[(*used)++] = *p;
    }
    (*line)[(*used)++] = '"';
    (*line)[*used] = 0;
    return TRUE;
}

static BOOL end_line( WCHAR **line, size_t *used, size_t *capacity )
{
    if (*used + 3 >= *capacity)
    {
        WCHAR *bigger = realloc( *line, (*capacity + 8) * sizeof(WCHAR) );
        if (!bigger) return FALSE;
        *line = bigger;
        *capacity += 8;
    }
    (*line)[(*used)++] = '\r';
    (*line)[(*used)++] = '\n';
    (*line)[*used] = 0;
    return TRUE;
}

/* caller must hold the lock: the header line, "(PDH-CSV 4.0) (time zone)(bias)" and the counter paths */
static PDH_STATUS write_log_header( struct pdhlog *log )
{
    TIME_ZONE_INFORMATION tz;
    WCHAR first[128], machine[MAX_COMPUTERNAME_LENGTH + 3] = L"\\\\", *line = NULL;
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    size_t used = 0, capacity = 0;
    struct list *item;
    BOOL ok;

    GetTimeZoneInformation( &tz );
    GetComputerNameW( machine + 2, &len );
    swprintf( first, ARRAY_SIZE(first), L"(PDH-%s 4.0) (%s)(%ld)", log->type == PDH_LOG_TYPE_TSV ? L"TSV" : L"CSV",
              tz.StandardName, tz.Bias );
    ok = append_field( &line, &used, &capacity, first, 0, TRUE );
    LIST_FOR_EACH( item, &log->query->counters )
    {
        struct counter *counter = LIST_ENTRY( item, struct counter, entry );
        WCHAR *full;

        if (!ok) break;
        if (counter->path[0] == '\\' && counter->path[1] == '\\')
            ok = append_field( &line, &used, &capacity, counter->path, log->type == PDH_LOG_TYPE_TSV ? '\t' : ',', FALSE );
        else if ((full = malloc( (wcslen( machine ) + wcslen( counter->path ) + 1) * sizeof(WCHAR) )))
        {
            lstrcpyW( full, machine );
            lstrcatW( full, counter->path );
            ok = append_field( &line, &used, &capacity, full, log->type == PDH_LOG_TYPE_TSV ? '\t' : ',', FALSE );
            free( full );
        }
        else ok = FALSE;
    }
    ok = ok && end_line( &line, &used, &capacity ) && write_log_text( log->file, line );
    free( line );
    return ok ? ERROR_SUCCESS : PDH_LOG_FILE_CREATE_ERROR;
}

/***********************************************************************
 *              PdhOpenLogW   (PDH.@)
 */
PDH_STATUS WINAPI PdhOpenLogW( LPCWSTR name, DWORD access, LPDWORD type, PDH_HQUERY hquery, DWORD max_size,
                               LPCWSTR caption, PDH_HLOG *handle )
{
    struct query *query = hquery;
    struct pdhlog *log;
    DWORD disposition;
    LARGE_INTEGER size;
    PDH_STATUS ret;

    TRACE("%s %#lx %p %p %lu %s %p\n", debugstr_w(name), access, type, hquery, max_size, debugstr_w(caption), handle);

    if (!name || !*name || !type || !handle) return PDH_INVALID_ARGUMENT;
    *handle = NULL;

    if ((access & PDH_LOG_ACCESS_MASK) == PDH_LOG_READ_ACCESS)
    {
        EnterCriticalSection( &pdh_handle_cs );
        if (!(ret = read_log( name, &log )))
        {
            *type = log->type;
            *handle = log;
        }
        LeaveCriticalSection( &pdh_handle_cs );
        return ret;
    }
    if ((access & PDH_LOG_ACCESS_MASK) != PDH_LOG_WRITE_ACCESS) return PDH_INVALID_ARGUMENT;
    if (*type != PDH_LOG_TYPE_CSV && *type != PDH_LOG_TYPE_TSV)
    {
        FIXME("log type %lu not supported\n", *type);
        return PDH_NOT_IMPLEMENTED;
    }
    if (access & PDH_LOG_OPT_CIRCULAR) FIXME("circular logs are written as linear logs\n");
    switch (access & PDH_LOG_CREATE_MASK)
    {
    case PDH_LOG_CREATE_NEW:    disposition = CREATE_NEW; break;
    case PDH_LOG_CREATE_ALWAYS: disposition = CREATE_ALWAYS; break;
    case PDH_LOG_OPEN_ALWAYS:   disposition = OPEN_ALWAYS; break;
    case PDH_LOG_OPEN_EXISTING: disposition = OPEN_EXISTING; break;
    default: return PDH_INVALID_ARGUMENT;
    }

    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY || query->log)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (!(log = calloc( 1, sizeof(*log) )))
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_MEMORY_ALLOCATION_FAILURE;
    }
    log->magic = PDH_MAGIC_LOG;
    log->type = *type;
    log->write = TRUE;
    log->query = query;
    log->file = CreateFileW( name, GENERIC_WRITE, FILE_SHARE_READ, NULL, disposition, FILE_ATTRIBUTE_NORMAL, NULL );
    if (log->file == INVALID_HANDLE_VALUE)
    {
        DWORD error = GetLastError();
        free_log( log );
        LeaveCriticalSection( &pdh_handle_cs );
        return error == ERROR_FILE_EXISTS ? PDH_FILE_ALREADY_EXISTS : PDH_LOG_FILE_CREATE_ERROR;
    }
    if (GetFileSizeEx( log->file, &size ) && size.QuadPart)
    {
        SetFilePointer( log->file, 0, NULL, FILE_END );   /* appending to a log keeps its header */
        ret = ERROR_SUCCESS;
    }
    else ret = write_log_header( log );
    if (ret) free_log( log );
    else *handle = log;
    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/***********************************************************************
 *              PdhOpenLogA   (PDH.@)
 */
PDH_STATUS WINAPI PdhOpenLogA( LPCSTR name, DWORD access, LPDWORD type, PDH_HQUERY query, DWORD max_size,
                               LPCSTR caption, PDH_HLOG *handle )
{
    WCHAR *nameW = NULL, *captionW = NULL;
    PDH_STATUS ret;

    if (name && !(nameW = pdh_strdup_aw( name ))) return PDH_MEMORY_ALLOCATION_FAILURE;
    if (caption && !(captionW = pdh_strdup_aw( caption )))
    {
        free( nameW );
        return PDH_MEMORY_ALLOCATION_FAILURE;
    }
    ret = PdhOpenLogW( nameW, access, type, query, max_size, captionW, handle );
    free( nameW );
    free( captionW );
    return ret;
}

/***********************************************************************
 *              PdhUpdateLogW   (PDH.@)
 */
PDH_STATUS WINAPI PdhUpdateLogW( PDH_HLOG handle, LPCWSTR comment )
{
    struct pdhlog *log = handle;
    WCHAR stamp[32], number[64], *line = NULL;
    size_t used = 0, capacity = 0;
    struct list *item;
    SYSTEMTIME now;
    WCHAR sep;
    BOOL ok;

    TRACE("%p %s\n", handle, debugstr_w(comment));

    EnterCriticalSection( &pdh_handle_cs );
    if (!log || log->magic != PDH_MAGIC_LOG || !log->write || !log->query || log->query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    sep = log->type == PDH_LOG_TYPE_TSV ? '\t' : ',';
    if (!list_empty( &log->query->counters )) collect_query_data( log->query );
    GetLocalTime( &now );
    swprintf( stamp, ARRAY_SIZE(stamp), L"%02u/%02u/%04u %02u:%02u:%02u.%03u", now.wMonth, now.wDay, now.wYear,
              now.wHour, now.wMinute, now.wSecond, now.wMilliseconds );
    ok = append_field( &line, &used, &capacity, stamp, sep, TRUE );
    LIST_FOR_EACH( item, &log->query->counters )
    {
        struct counter *counter = LIST_ENTRY( item, struct counter, entry );
        PDH_FMT_COUNTERVALUE value;

        if (!ok) break;
        if (PdhGetFormattedCounterValue( counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL, &value ) == ERROR_SUCCESS &&
            (value.CStatus == PDH_CSTATUS_VALID_DATA || value.CStatus == PDH_CSTATUS_NEW_DATA))
            swprintf( number, ARRAY_SIZE(number), L"%.15g", value.doubleValue );
        else
            lstrcpyW( number, L" " );                  /* no value for this sample, as Windows writes it */
        ok = append_field( &line, &used, &capacity, number, sep, FALSE );
    }
    ok = ok && end_line( &line, &used, &capacity ) && write_log_text( log->file, line );
    free( line );
    LeaveCriticalSection( &pdh_handle_cs );
    return ok ? ERROR_SUCCESS : PDH_LOG_FILE_CREATE_ERROR;
}

/***********************************************************************
 *              PdhUpdateLogA   (PDH.@)
 */
PDH_STATUS WINAPI PdhUpdateLogA( PDH_HLOG handle, LPCSTR comment )
{
    WCHAR *commentW = NULL;
    PDH_STATUS ret;

    if (comment && !(commentW = pdh_strdup_aw( comment ))) return PDH_MEMORY_ALLOCATION_FAILURE;
    ret = PdhUpdateLogW( handle, commentW );
    free( commentW );
    return ret;
}

/***********************************************************************
 *              PdhCloseLog   (PDH.@)
 */
PDH_STATUS WINAPI PdhCloseLog( PDH_HLOG handle, DWORD flags )
{
    struct pdhlog *log = handle;
    struct query *query = NULL;

    TRACE("%p %#lx\n", handle, flags);

    EnterCriticalSection( &pdh_handle_cs );
    if (!log || log->magic != PDH_MAGIC_LOG)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (log->write && (flags & PDH_FLAGS_CLOSE_QUERY)) query = log->query;
    free_log( log );
    LeaveCriticalSection( &pdh_handle_cs );
    if (query) PdhCloseQuery( query );
    return ERROR_SUCCESS;
}

/* opens the first log of a list of file names (each NUL-terminated, the list ends with an empty name) */
static PDH_STATUS bind_log( const WCHAR *list, struct pdhlog **log )
{
    const WCHAR *next;

    *log = NULL;
    if (!list || !*list) return ERROR_SUCCESS;
    next = list + wcslen( list ) + 1;
    if (*next) FIXME("only the first log of %s is read\n", debugstr_w(list));
    return read_log( list, log );
}

static PDH_STATUS open_log_query( struct pdhlog *log, BOOL own, DWORD_PTR userdata, PDH_HQUERY *handle )
{
    struct query *query;

    if (!(query = create_query())) return PDH_MEMORY_ALLOCATION_FAILURE;
    query->user = userdata;
    query->log = log;
    query->ownlog = own;
    query->next = 0;
    query->last = log->records ? log->records - 1 : 0;
    *handle = query;
    return ERROR_SUCCESS;
}

/***********************************************************************
 *              PdhOpenQueryH   (PDH.@)
 */
PDH_STATUS WINAPI PdhOpenQueryH( PDH_HLOG source, DWORD_PTR userdata, PDH_HQUERY *handle )
{
    struct pdhlog *log = source;
    PDH_STATUS ret;

    TRACE("%p %Ix %p\n", source, userdata, handle);

    if (!handle) return PDH_INVALID_ARGUMENT;
    if (source == H_REALTIME_DATASOURCE) return PdhOpenQueryW( NULL, userdata, handle );
    EnterCriticalSection( &pdh_handle_cs );
    if (log->magic != PDH_MAGIC_LOG || log->write) ret = PDH_INVALID_HANDLE;
    else ret = open_log_query( log, FALSE, userdata, handle );
    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/***********************************************************************
 *              PdhGetDataSourceTimeRangeH   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetDataSourceTimeRangeH( PDH_HLOG source, LPDWORD entries, PPDH_TIME_INFO info, LPDWORD size )
{
    struct pdhlog *log = source;
    PDH_STATUS ret = ERROR_SUCCESS;

    TRACE("%p %p %p %p\n", source, entries, info, size);

    if (!entries || !size) return PDH_INVALID_ARGUMENT;
    if (source == H_REALTIME_DATASOURCE) return PDH_DATA_SOURCE_IS_REAL_TIME;
    EnterCriticalSection( &pdh_handle_cs );
    if (log->magic != PDH_MAGIC_LOG || log->write) ret = PDH_INVALID_HANDLE;
    else if (!info || *size < sizeof(*info))
    {
        *size = sizeof(*info);
        ret = PDH_MORE_DATA;
    }
    else
    {
        memset( info, 0, sizeof(*info) );
        if (log->records)
        {
            info->StartTime = ((LONGLONG)log->stamps[0].dwHighDateTime << 32) | log->stamps[0].dwLowDateTime;
            info->EndTime = ((LONGLONG)log->stamps[log->records - 1].dwHighDateTime << 32) | log->stamps[log->records - 1].dwLowDateTime;
        }
        info->SampleCount = log->records;
        *entries = 1;
        *size = sizeof(*info);
    }
    LeaveCriticalSection( &pdh_handle_cs );
    return ret;
}

/***********************************************************************
 *              PdhGetDataSourceTimeRangeW   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetDataSourceTimeRangeW( LPCWSTR source, LPDWORD entries, PPDH_TIME_INFO info, LPDWORD size )
{
    struct pdhlog *log;
    PDH_STATUS ret;

    TRACE("%s %p %p %p\n", debugstr_w(source), entries, info, size);

    if (!source) return PDH_DATA_SOURCE_IS_REAL_TIME;
    if ((ret = read_log( source, &log ))) return ret;
    ret = PdhGetDataSourceTimeRangeH( log, entries, info, size );
    free_log( log );
    return ret;
}

/***********************************************************************
 *              PdhGetDataSourceTimeRangeA   (PDH.@)
 */
PDH_STATUS WINAPI PdhGetDataSourceTimeRangeA( LPCSTR source, LPDWORD entries, PPDH_TIME_INFO info, LPDWORD size )
{
    WCHAR *sourceW = NULL;
    PDH_STATUS ret;

    if (source && !(sourceW = pdh_strdup_aw( source ))) return PDH_MEMORY_ALLOCATION_FAILURE;
    ret = PdhGetDataSourceTimeRangeW( sourceW, entries, info, size );
    free( sourceW );
    return ret;
}

/***********************************************************************
 *              PdhSetQueryTimeRange   (PDH.@)
 */
PDH_STATUS WINAPI PdhSetQueryTimeRange( PDH_HQUERY handle, PPDH_TIME_INFO info )
{
    struct query *query = handle;
    DWORD i, first = MAXDWORD, last = 0;

    TRACE("%p %p\n", handle, info);

    if (!info || info->StartTime > info->EndTime) return PDH_INVALID_ARGUMENT;
    EnterCriticalSection( &pdh_handle_cs );
    if (!query || query->magic != PDH_MAGIC_QUERY)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_INVALID_HANDLE;
    }
    if (!query->log)
    {
        LeaveCriticalSection( &pdh_handle_cs );
        return PDH_DATA_SOURCE_IS_REAL_TIME;
    }
    for (i = 0; i < query->log->records; i++)
    {
        LONGLONG t = ((LONGLONG)query->log->stamps[i].dwHighDateTime << 32) | query->log->stamps[i].dwLowDateTime;
        if (t < info->StartTime || t > info->EndTime) continue;
        if (first == MAXDWORD) first = i;
        last = i;
    }
    query->next = first;                        /* MAXDWORD: nothing in the range, collection reports no more data */
    query->last = last;
    LeaveCriticalSection( &pdh_handle_cs );
    return ERROR_SUCCESS;
}

/* the objects of a log, or the counters and instances of one of its objects, as multi-strings */
static BOOL add_unique( WCHAR **list, size_t *used, size_t *capacity, const WCHAR *item )
{
    const WCHAR *p;
    size_t len = wcslen( item ) + 1;

    for (p = *list; p && *p; p += wcslen( p ) + 1) if (!lstrcmpiW( p, item )) return TRUE;
    if (*used + len + 1 > *capacity)
    {
        size_t grow = (*used + len + 1) * 2;
        WCHAR *bigger = realloc( *list, grow * sizeof(WCHAR) );
        if (!bigger) return FALSE;
        *list = bigger;
        *capacity = grow;
    }
    memcpy( *list + *used, item, len * sizeof(WCHAR) );
    *used += len;
    (*list)[*used] = 0;
    return TRUE;
}

static PDH_STATUS log_multisz( WCHAR *list, size_t used, WCHAR *buffer, DWORD *size )
{
    PDH_STATUS ret;

    if (!list) return write_multiszW( L"\0", 2, buffer, size );   /* an empty list */
    ret = write_multiszW( list, (DWORD)used + 1, buffer, size );
    return ret;
}

/***********************************************************************
 *              PdhEnumObjectsHW   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectsHW( PDH_HLOG source, LPCWSTR machine, PZZWSTR buffer, LPDWORD size, DWORD detail, BOOL refresh )
{
    struct pdhlog *log = source;
    struct counter_path_parts parts;
    WCHAR *list = NULL;
    size_t used = 0, capacity = 0;
    PDH_STATUS ret = ERROR_SUCCESS;
    DWORD i;

    TRACE("%p %s %p %p %lu %d\n", source, debugstr_w(machine), buffer, size, detail, refresh);

    if (source == H_REALTIME_DATASOURCE) return PdhEnumObjectsW( NULL, machine, buffer, size, detail, refresh );
    if (!size) return PDH_INVALID_ARGUMENT;
    EnterCriticalSection( &pdh_handle_cs );
    if (log->magic != PDH_MAGIC_LOG || log->write) ret = PDH_INVALID_HANDLE;
    else
    {
        for (i = 0; i < log->columns && !ret; i++)
            if (split_counter_path( log->paths[i], &parts ) && !add_unique( &list, &used, &capacity, parts.object ))
                ret = PDH_MEMORY_ALLOCATION_FAILURE;
        if (!ret) ret = log_multisz( list, used, buffer, size );
    }
    LeaveCriticalSection( &pdh_handle_cs );
    free( list );
    return ret;
}

/***********************************************************************
 *              PdhEnumObjectItemsHW   (PDH.@)
 */
PDH_STATUS WINAPI PdhEnumObjectItemsHW( PDH_HLOG source, LPCWSTR machine, LPCWSTR object, PZZWSTR counters,
                                        LPDWORD counters_size, PZZWSTR instances, LPDWORD instances_size,
                                        DWORD detail, DWORD flags )
{
    struct pdhlog *log = source;
    struct counter_path_parts parts;
    WCHAR *names = NULL, *items = NULL;
    size_t names_used = 0, names_capacity = 0, items_used = 0, items_capacity = 0;
    PDH_STATUS ret = ERROR_SUCCESS, ret2;
    BOOL found = FALSE;
    DWORD i;

    TRACE("%p %s %s %p %p %p %p %lu %#lx\n", source, debugstr_w(machine), debugstr_w(object), counters, counters_size,
          instances, instances_size, detail, flags);

    if (source == H_REALTIME_DATASOURCE)
        return PdhEnumObjectItemsW( NULL, machine, object, counters, counters_size, instances, instances_size, detail, flags );
    if (!object || !counters_size || !instances_size) return PDH_INVALID_ARGUMENT;
    EnterCriticalSection( &pdh_handle_cs );
    if (log->magic != PDH_MAGIC_LOG || log->write) ret = PDH_INVALID_HANDLE;
    else
    {
        for (i = 0; i < log->columns && !ret; i++)
        {
            WCHAR instance[PDH_MAX_INSTANCE_NAME * 2 + 2];

            if (!split_counter_path( log->paths[i], &parts ) || lstrcmpiW( parts.object, object )) continue;
            found = TRUE;
            if (!add_unique( &names, &names_used, &names_capacity, parts.counter )) ret = PDH_MEMORY_ALLOCATION_FAILURE;
            if (parts.instance[0])
            {
                if (parts.parent[0]) swprintf( instance, ARRAY_SIZE(instance), L"%s/%s", parts.parent, parts.instance );
                else lstrcpyW( instance, parts.instance );
                if (!add_unique( &items, &items_used, &items_capacity, instance )) ret = PDH_MEMORY_ALLOCATION_FAILURE;
            }
        }
        if (!ret && !found) ret = PDH_CSTATUS_NO_OBJECT;
        if (!ret)
        {
            ret = log_multisz( names, names_used, counters, counters_size );
            ret2 = log_multisz( items, items_used, instances, instances_size );
            if (ret == PDH_MORE_DATA || ret2 == PDH_MORE_DATA) ret = PDH_MORE_DATA;
            else if (!ret) ret = ret2;
        }
    }
    LeaveCriticalSection( &pdh_handle_cs );
    free( names );
    free( items );
    return ret;
}
