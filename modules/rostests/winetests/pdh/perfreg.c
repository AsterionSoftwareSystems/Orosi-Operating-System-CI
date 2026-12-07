/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     PDH counters read through HKEY_PERFORMANCE_DATA return live values
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdio.h>
#include <stdlib.h>
#include "windows.h"
#include "pdh.h"
#include "pdhmsg.h"
#include "winperf.h"
#include "winioctl.h"
#include "wine/test.h"

static volatile LONG stop_busy;

static DWORD WINAPI busy_thread( void *arg )
{
    while (!stop_busy) ;
    return 0;
}

static PDH_HCOUNTER add_counter( PDH_HQUERY query, const WCHAR *path )
{
    PDH_HCOUNTER counter = NULL;
    PDH_STATUS ret = PdhAddEnglishCounterW( query, path, 0, &counter );
    ok( ret == ERROR_SUCCESS, "%s: got %#lx\n", wine_dbgstr_w(path), ret );
    return ret == ERROR_SUCCESS ? counter : NULL;
}

static double get_double( PDH_HCOUNTER counter, DWORD flags, PDH_STATUS *status )
{
    PDH_FMT_COUNTERVALUE value;
    *status = PdhGetFormattedCounterValue( counter, PDH_FMT_DOUBLE | flags, NULL, &value );
    return *status ? -1.0 : value.doubleValue;
}

static void test_names(void)
{
    WCHAR name[64];
    DWORD index = 0, size;
    PDH_STATUS ret;

    if (PRIMARYLANGID( GetUserDefaultUILanguage() ) != LANG_ENGLISH)
    {
        skip( "counter names are localized on this system\n" );
        return;
    }
    /* Win11 26100 indices */
    ret = PdhLookupPerfIndexByNameW( NULL, L"Available MBytes", &index );
    ok( ret == ERROR_SUCCESS && index == 1382, "Available MBytes: ret %#lx index %lu\n", ret, index );
    ret = PdhLookupPerfIndexByNameW( NULL, L"LogicalDisk", &index );
    ok( ret == ERROR_SUCCESS && index == 236, "LogicalDisk: ret %#lx index %lu\n", ret, index );
    size = ARRAY_SIZE(name);
    ret = PdhLookupPerfNameByIndexW( NULL, 26, name, &size );
    ok( ret == ERROR_SUCCESS && !lstrcmpW( name, L"Committed Bytes" ), "26: ret %#lx %s\n", ret, wine_dbgstr_w(name) );
}

static BOOL multisz_has( const WCHAR *list, const WCHAR *str )
{
    for (; *list; list += lstrlenW( list ) + 1) if (!lstrcmpiW( list, str )) return TRUE;
    return FALSE;
}

static void test_enum(void)
{
    WCHAR *objects, counters[4096], instances[1024];
    DWORD size = 0, csize = ARRAY_SIZE(counters), isize = ARRAY_SIZE(instances);
    PDH_STATUS ret;

    ret = PdhEnumObjectsW( NULL, NULL, NULL, &size, PERF_DETAIL_WIZARD, TRUE );
    ok( ret == PDH_MORE_DATA && size, "PdhEnumObjectsW size: %#lx %lu\n", ret, size );
    objects = calloc( size + 1, sizeof(WCHAR) );
    ret = PdhEnumObjectsW( NULL, NULL, objects, &size, PERF_DETAIL_WIZARD, FALSE );
    ok( ret == ERROR_SUCCESS, "PdhEnumObjectsW: %#lx\n", ret );
    if (!ret && PRIMARYLANGID( GetUserDefaultUILanguage() ) == LANG_ENGLISH)
        ok( multisz_has( objects, L"Processor" ) && multisz_has( objects, L"Memory" ) &&
            multisz_has( objects, L"LogicalDisk" ), "objects incomplete\n" );
    free( objects );

    ret = PdhEnumObjectItemsW( NULL, NULL, L"LogicalDisk", counters, &csize, instances, &isize,
                               PERF_DETAIL_WIZARD, 0 );
    if (ret == PDH_CSTATUS_NO_OBJECT)
    {
        skip( "LogicalDisk is localized on this system\n" );
        return;
    }
    ok( ret == ERROR_SUCCESS, "PdhEnumObjectItemsW: %#lx\n", ret );
    if (!ret)
    {
        ok( multisz_has( counters, L"% Free Space" ) && multisz_has( counters, L"Disk Write Bytes/sec" ),
            "LogicalDisk counters incomplete\n" );
        ok( multisz_has( instances, L"C:" ) && multisz_has( instances, L"_Total" ), "LogicalDisk instances incomplete\n" );
    }
}

static void test_values(void)
{
    PDH_HCOUNTER cpu, cpus, avail, committed, pct, free_pct, written, processes;
    PDH_FMT_COUNTERVALUE_ITEM_W *items;
    PDH_COUNTER_INFO_W *info;
    MEMORYSTATUSEX status;
    SYSTEM_INFO si;
    HANDLE threads[64], file;
    double value, busy_max = 0.0, idle_min = 100.0, write_max = 0.0;
    DWORD size, count, done, i, j, nthreads;
    PDH_HQUERY query;
    PDH_STATUS ret;
    WCHAR path[MAX_PATH];
    BYTE buf[4096];
    char *block;

    ret = PdhOpenQueryW( NULL, 0, &query );
    ok( ret == ERROR_SUCCESS, "PdhOpenQueryW: %#lx\n", ret );
    if (ret) return;

    cpu = add_counter( query, L"\\Processor(_Total)\\% Processor Time" );
    cpus = add_counter( query, L"\\Processor(*)\\% Processor Time" );
    avail = add_counter( query, L"\\Memory\\Available MBytes" );
    committed = add_counter( query, L"\\Memory\\Committed Bytes" );
    pct = add_counter( query, L"\\Memory\\% Committed Bytes In Use" );
    free_pct = add_counter( query, L"\\LogicalDisk(C:)\\% Free Space" );
    written = add_counter( query, L"\\LogicalDisk(_Total)\\Disk Write Bytes/sec" );
    processes = add_counter( query, L"\\System\\Processes" );
    if (!cpu || !cpus || !avail || !committed || !pct || !free_pct || !written || !processes)
    {
        PdhCloseQuery( query );
        return;
    }

    info = (PDH_COUNTER_INFO_W *)buf;
    size = sizeof(buf);
    ret = PdhGetCounterInfoW( pct, FALSE, &size, info );
    ok( ret == ERROR_SUCCESS && info->dwType == PERF_RAW_FRACTION, "type: ret %#lx %#lx\n", ret, info->dwType );

    ret = PdhCollectQueryData( query );
    ok( ret == ERROR_SUCCESS, "collect: %#lx\n", ret );

    /* single-sample counters are valid after one collection */
    status.dwLength = sizeof(status);
    GlobalMemoryStatusEx( &status );
    value = get_double( avail, 0, &ret );
    ok( !ret && value > 0 && value <= status.ullTotalPhys / (1024 * 1024), "Available MBytes %f (%#lx)\n", value, ret );
    value = get_double( committed, 0, &ret );
    ok( !ret && value > 0, "Committed Bytes %f (%#lx)\n", value, ret );
    value = get_double( pct, 0, &ret );
    ok( !ret && value > 0 && value <= 100, "%% Committed Bytes In Use %f (%#lx)\n", value, ret );
    value = get_double( free_pct, 0, &ret );
    ok( !ret && value > 0 && value <= 100, "%% Free Space %f (%#lx)\n", value, ret );
    value = get_double( processes, 0, &ret );
    ok( !ret && value >= 2, "Processes %f (%#lx)\n", value, ret );
    /* rate counters need a second sample */
    get_double( cpu, 0, &ret );
    ok( ret == PDH_INVALID_DATA, "one sample: %#lx\n", ret );

    /* 12 s dwell, one collection a second: 5 s with every processor busy, then idle */
    GetSystemInfo( &si );
    nthreads = min( si.dwNumberOfProcessors, ARRAY_SIZE(threads) );
    GetTempPathW( ARRAY_SIZE(path), path );
    lstrcatW( path, L"pdhdisk.tmp" );
    block = VirtualAlloc( NULL, 65536, MEM_COMMIT, PAGE_READWRITE );
    stop_busy = 0;
    for (i = 0; i < nthreads; i++) threads[i] = CreateThread( NULL, 0, busy_thread, NULL, 0, NULL );
    for (i = 0; i < 12; i++)
    {
        if (i == 5)
        {
            stop_busy = 1;
            WaitForMultipleObjects( nthreads, threads, TRUE, INFINITE );
        }
        if (i >= 8 && i < 10 && block)
        {
            memset( block, 0x5a, 65536 );
            file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                FILE_FLAG_WRITE_THROUGH | FILE_FLAG_NO_BUFFERING, NULL );
            if (file != INVALID_HANDLE_VALUE)
            {
                for (j = 0; j < 64; j++) WriteFile( file, block, 65536, &done, NULL );
                CloseHandle( file );
            }
        }
        Sleep( 1000 );
        ret = PdhCollectQueryData( query );
        ok( ret == ERROR_SUCCESS, "collect: %#lx\n", ret );
        value = get_double( cpu, 0, &ret );
        ok( !ret && value >= 0 && value <= 100, "t=%lu: %f (%#lx)\n", i, value, ret );
        trace( "t=%lus %s _Total %% Processor Time %.1f\n", i + 1, i < 5 ? "busy" : "idle", value );
        if (i >= 1 && i < 5 && value > busy_max) busy_max = value;
        if (i >= 7 && value < idle_min) idle_min = value;
        value = get_double( written, 0, &ret );
        if (!ret && value > write_max) write_max = value;
    }
    for (i = 0; i < nthreads; i++) CloseHandle( threads[i] );
    DeleteFileW( path );
    if (block) VirtualFree( block, 0, MEM_RELEASE );
    ok( busy_max >= 70, "busy processors read only %.1f%%\n", busy_max );
    ok( idle_min < busy_max, "idle %.1f%% not below busy %.1f%%\n", idle_min, busy_max );
    if (write_max > 0) ok( write_max >= 65536, "Disk Write Bytes/sec peaked at %f\n", write_max );
    else skip( "no disk write traffic was reported\n" );

    /* the wildcard counter returns every processor plus _Total */
    size = 0;
    ret = PdhGetFormattedCounterArrayW( cpus, PDH_FMT_DOUBLE, &size, &count, NULL );
    ok( ret == PDH_MORE_DATA, "array size: %#lx\n", ret );
    items = malloc( size );
    ret = PdhGetFormattedCounterArrayW( cpus, PDH_FMT_DOUBLE, &size, &count, items );
    ok( ret == ERROR_SUCCESS, "array: %#lx\n", ret );
    if (!ret)
    {
        BOOL total = FALSE;
        ok( count == si.dwNumberOfProcessors + 1, "%lu items for %lu processors\n", count, si.dwNumberOfProcessors );
        for (i = 0; i < count; i++)
        {
            ok( items[i].FmtValue.CStatus == ERROR_SUCCESS && items[i].FmtValue.doubleValue <= 100,
                "%s: status %#lx value %f\n", wine_dbgstr_w(items[i].szName), items[i].FmtValue.CStatus,
                items[i].FmtValue.doubleValue );
            if (!lstrcmpW( items[i].szName, L"_Total" )) total = TRUE;
        }
        ok( total, "no _Total item\n" );
    }
    free( items );
    PdhCloseQuery( query );
}

static BOOL raw_value( PDH_HQUERY query, const WCHAR *path, LONGLONG *value )
{
    PDH_HCOUNTER counter = NULL;
    PDH_RAW_COUNTER raw;
    DWORD type;

    if (PdhAddEnglishCounterW( query, path, 0, &counter ) || PdhCollectQueryData( query ) ||
        PdhGetRawCounterValue( counter, &type, &raw ) || raw.CStatus > PDH_CSTATUS_NEW_DATA) return FALSE;
    *value = raw.FirstValue;
    return TRUE;
}

static BOOL drive0_read_bytes( LONGLONG *bytes )
{
    DISK_PERFORMANCE perf;
    DWORD returned;
    HANDLE handle = CreateFileW( L"\\\\.\\PhysicalDrive0", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    BOOL ret;

    if (handle == INVALID_HANDLE_VALUE) return FALSE;
    ret = DeviceIoControl( handle, IOCTL_DISK_PERFORMANCE, NULL, 0, &perf, sizeof(perf), &returned, NULL );
    CloseHandle( handle );
    *bytes = perf.BytesRead.QuadPart;
    return ret;
}

/* MIB_IFROW layout, read through GetIfTable without linking iphlpapi */
struct ifrow
{
    WCHAR name[256];
    DWORD index, type, mtu, speed, physlen;
    BYTE phys[8];
    DWORD admin, oper, change, in_octets, in_ucast, in_nucast, in_discards, in_errors, in_unknown, out_octets,
          out_ucast, out_nucast, out_discards, out_errors, out_qlen, descr_len;
    BYTE descr[256];
};
struct iftable { DWORD count; struct ifrow rows[1]; };

static BOOL first_interface( struct ifrow *row )
{
    DWORD (WINAPI *get_if_table)(struct iftable *, ULONG *, BOOL);
    HMODULE module = LoadLibraryW( L"iphlpapi.dll" );
    struct iftable *table;
    ULONG size = 0;
    BOOL found = FALSE;
    DWORD i;

    if (!module || !(get_if_table = (void *)GetProcAddress( module, "GetIfTable" ))) return FALSE;
    if (get_if_table( NULL, &size, FALSE ) == ERROR_INSUFFICIENT_BUFFER && (table = malloc( size )))
    {
        if (!get_if_table( table, &size, TRUE ))
            for (i = 0; i < table->count && !found; i++)
                if (table->rows[i].type != 24) { *row = table->rows[i]; found = TRUE; }
        free( table );
    }
    FreeLibrary( module );
    return found;
}

static void test_physdisk_netif(void)
{
    WCHAR counters[4096], instances[2048], path[512], disk0[64] = {0}, *p;
    DWORD csize = ARRAY_SIZE(counters), isize = ARRAY_SIZE(instances), index = 0;
    LONGLONG before, raw, after;
    PDH_HQUERY query;
    struct ifrow row1, row2;
    PDH_STATUS ret;

    if (PRIMARYLANGID( GetUserDefaultUILanguage() ) != LANG_ENGLISH)
    {
        skip( "counter names are localized on this system\n" );
        return;
    }
    ret = PdhLookupPerfIndexByNameW( NULL, L"PhysicalDisk", &index );
    ok( ret == ERROR_SUCCESS && index == 234, "PhysicalDisk: ret %#lx index %lu\n", ret, index );
    ret = PdhLookupPerfIndexByNameW( NULL, L"Network Interface", &index );
    ok( ret == ERROR_SUCCESS && index == 510, "Network Interface: ret %#lx index %lu\n", ret, index );

    /* PhysicalDisk: Windows counters, "N C:" instances and _Total */
    ret = PdhEnumObjectItemsW( NULL, NULL, L"PhysicalDisk", counters, &csize, instances, &isize, PERF_DETAIL_WIZARD, 0 );
    ok( ret == ERROR_SUCCESS, "PhysicalDisk items: %#lx\n", ret );
    if (!ret)
    {
        ok( multisz_has( counters, L"% Disk Read Time" ) && multisz_has( counters, L"Disk Writes/sec" ) &&
            multisz_has( counters, L"Avg. Disk Queue Length" ), "PhysicalDisk counters incomplete\n" );
        ok( multisz_has( instances, L"_Total" ), "PhysicalDisk has no _Total\n" );
        for (p = instances; *p; p += lstrlenW( p ) + 1) if (p[0] == '0' && (!p[1] || p[1] == ' ')) lstrcpynW( disk0, p, ARRAY_SIZE(disk0) );
        ok( disk0[0] && wcsstr( disk0, L"C:" ), "no PhysicalDisk instance for disk 0 with C: (%s)\n", wine_dbgstr_w(disk0) );
    }
    if (disk0[0] && !PdhOpenQueryW( NULL, 0, &query ))
    {
        /* the raw byte count lies between two reads of the same disk's own statistics */
        _snwprintf( path, ARRAY_SIZE(path), L"\\PhysicalDisk(%s)\\Disk Read Bytes/sec", disk0 );
        if (!drive0_read_bytes( &before )) skip( "IOCTL_DISK_PERFORMANCE not available on PhysicalDrive0\n" );
        else
        {
            ok( raw_value( query, path, &raw ), "no raw value for %s\n", wine_dbgstr_w(path) );
            drive0_read_bytes( &after );
            ok( before <= raw && raw <= after, "disk 0 read bytes %s not within %s..%s\n",
                wine_dbgstr_longlong(raw), wine_dbgstr_longlong(before), wine_dbgstr_longlong(after) );
        }
        PdhCloseQuery( query );
    }
    if (disk0[0] && !PdhOpenQueryW( NULL, 0, &query ))
    {
        /* written bytes show up as a positive rate */
        WCHAR file[MAX_PATH], dir[MAX_PATH];
        PDH_HCOUNTER written;
        PDH_STATUS status;
        static BYTE data[1 << 20];
        HANDLE handle;
        DWORD done, i;
        double rate;

        _snwprintf( path, ARRAY_SIZE(path), L"\\PhysicalDisk(%s)\\Disk Write Bytes/sec", disk0 );
        written = add_counter( query, path );
        PdhCollectQueryData( query );
        GetTempPathW( MAX_PATH, dir );
        GetTempFileNameW( dir, L"pd", 0, file );
        handle = CreateFileW( file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH | FILE_FLAG_DELETE_ON_CLOSE, NULL );
        if (handle != INVALID_HANDLE_VALUE)
        {
            for (i = 0; i < 4; i++) WriteFile( handle, data, sizeof(data), &done, NULL );
            FlushFileBuffers( handle );
            CloseHandle( handle );
        }
        Sleep( 1000 );
        PdhCollectQueryData( query );
        rate = written ? get_double( written, 0, &status ) : -1.0;
        ok( written && !status && rate > 0.0, "Disk Write Bytes/sec %f (status %#lx) after a 4 MB write-through\n", rate, status );
        PdhCloseQuery( query );
    }

    /* Network Interface: an instance per adapter, values from the interface table */
    csize = ARRAY_SIZE(counters);
    isize = ARRAY_SIZE(instances);
    ret = PdhEnumObjectItemsW( NULL, NULL, L"Network Interface", counters, &csize, instances, &isize, PERF_DETAIL_WIZARD, 0 );
    ok( ret == ERROR_SUCCESS, "Network Interface items: %#lx\n", ret );
    if (ret) return;
    ok( multisz_has( counters, L"Bytes Total/sec" ) && multisz_has( counters, L"Current Bandwidth" ),
        "Network Interface counters incomplete\n" );
    if (!first_interface( &row1 ) || !instances[0])
    {
        skip( "no network adapter\n" );
        return;
    }
    ok( !multisz_has( instances, L"_Total" ), "Network Interface has a _Total instance\n" );
    if (!PdhOpenQueryW( NULL, 0, &query ))
    {
        _snwprintf( path, ARRAY_SIZE(path), L"\\Network Interface(%s)\\Bytes Received/sec", instances );
        ok( raw_value( query, path, &raw ), "no raw value for %s\n", wine_dbgstr_w(path) );
        first_interface( &row2 );
        ok( row1.in_octets <= raw && raw <= row2.in_octets, "%s: received bytes %s not within %lu..%lu\n",
            wine_dbgstr_w(instances), wine_dbgstr_longlong(raw), row1.in_octets, row2.in_octets );
        PdhCloseQuery( query );
    }
    if (!PdhOpenQueryW( NULL, 0, &query ))
    {
        _snwprintf( path, ARRAY_SIZE(path), L"\\Network Interface(%s)\\Current Bandwidth", instances );
        ok( raw_value( query, path, &raw ) && raw == row1.speed, "Current Bandwidth %s, interface speed %lu\n",
            wine_dbgstr_longlong(raw), row1.speed );
        PdhCloseQuery( query );
    }
    trace( "PhysicalDisk disk 0 %s; Network Interface %s, speed %lu\n", wine_dbgstr_w(disk0), wine_dbgstr_w(instances), row1.speed );
}

START_TEST(perfreg)
{
    test_names();
    test_enum();
    test_values();
    test_physdisk_netif();
}
