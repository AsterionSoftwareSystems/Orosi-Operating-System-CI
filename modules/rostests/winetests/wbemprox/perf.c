/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Win32_PerfFormattedData_* classes return live values
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <stdio.h>
#include "windows.h"
#include "ocidl.h"
#include "initguid.h"
#include "objidl.h"
#include "wbemcli.h"
#include "wine/test.h"

static IWbemServices *services;
static volatile LONG stop_busy;

static IEnumWbemClassObject *run_query( const WCHAR *text )
{
    BSTR wql = SysAllocString( L"wql" ), query = SysAllocString( text );
    IEnumWbemClassObject *result = NULL;
    HRESULT hr;

    hr = IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result );
    ok( hr == S_OK, "%s: got %#lx\n", wine_dbgstr_w(text), hr );
    SysFreeString( query );
    SysFreeString( wql );
    return hr == S_OK ? result : NULL;
}

static IWbemClassObject *next_object( IEnumWbemClassObject *result )
{
    IWbemClassObject *obj;
    DWORD count = 0;

    if (IEnumWbemClassObject_Next( result, 10000, 1, &obj, &count ) != S_OK || !count) return NULL;
    return obj;
}

/* UINT64 properties come back as VT_BSTR and UINT32 ones as VT_I4 */
static ULONGLONG get_number( IWbemClassObject *obj, const WCHAR *prop, CIMTYPE expected )
{
    ULONGLONG ret = 0;
    CIMTYPE type = 0;
    VARIANT val;
    HRESULT hr;

    VariantInit( &val );
    hr = IWbemClassObject_Get( obj, prop, 0, &val, &type, NULL );
    ok( hr == S_OK, "%s: got %#lx\n", wine_dbgstr_w(prop), hr );
    ok( type == expected, "%s: type %#lx, expected %#lx\n", wine_dbgstr_w(prop), type, expected );
    if (V_VT( &val ) == VT_BSTR) ret = _wcstoui64( V_BSTR( &val ), NULL, 10 );
    else if (V_VT( &val ) == VT_I4) ret = (ULONG)V_I4( &val );
    else ok( 0, "%s: variant type %#x\n", wine_dbgstr_w(prop), V_VT( &val ) );
    VariantClear( &val );
    return ret;
}

static BOOL get_name( IWbemClassObject *obj, WCHAR *buf, UINT len )
{
    VARIANT val;
    BOOL ret = FALSE;

    VariantInit( &val );
    buf[0] = 0;
    if (IWbemClassObject_Get( obj, L"Name", 0, &val, NULL, NULL ) == S_OK && V_VT( &val ) == VT_BSTR)
    {
        lstrcpynW( buf, V_BSTR( &val ), len );
        ret = TRUE;
    }
    VariantClear( &val );
    return ret;
}

static void check_null( IWbemClassObject *obj, const WCHAR *prop )
{
    VARIANT val;
    HRESULT hr;

    VariantInit( &val );
    hr = IWbemClassObject_Get( obj, prop, 0, &val, NULL, NULL );
    ok( hr == S_OK && V_VT( &val ) == VT_NULL, "%s: hr %#lx vt %#x, expected NULL\n", wine_dbgstr_w(prop), hr,
        V_VT( &val ) );
    VariantClear( &val );
}

static DWORD WINAPI busy_thread( void *arg )
{
    while (!stop_busy) ;
    return 0;
}

static ULONGLONG total_processor_time( void )
{
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    ULONGLONG ret = ~0ull;

    result = run_query( L"SELECT Name,PercentProcessorTime FROM Win32_PerfFormattedData_PerfOS_Processor "
                        L"WHERE Name = '_Total'" );
    if (!result) return ret;
    if ((obj = next_object( result )))
    {
        ret = get_number( obj, L"PercentProcessorTime", CIM_UINT64 );
        IWbemClassObject_Release( obj );
    }
    IEnumWbemClassObject_Release( result );
    return ret;
}

static void test_processor(void)
{
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    SYSTEM_INFO info;
    HANDLE threads[64];
    WCHAR name[32], prev[32] = L"";
    ULONGLONG busy_max = 0, idle_min = 100, value;
    UINT rows = 0, i, nthreads;
    BOOL total = FALSE;

    GetSystemInfo( &info );

    /* the query the Performance Monitor module issues */
    result = run_query( L"SELECT Name,PercentProcessorTime,PercentIdleTime FROM Win32_PerfFormattedData_PerfOS_Processor" );
    if (!result) return;
    while ((obj = next_object( result )))
    {
        ULONGLONG busy = get_number( obj, L"PercentProcessorTime", CIM_UINT64 );
        ULONGLONG idle = get_number( obj, L"PercentIdleTime", CIM_UINT64 );

        ok( get_name( obj, name, ARRAY_SIZE(name) ), "no name\n" );
        ok( wcscmp( prev, name ) < 0, "order: %s after %s\n", wine_dbgstr_w(name), wine_dbgstr_w(prev) );
        ok( busy <= 100 && idle <= 100, "%s: busy %I64u idle %I64u\n", wine_dbgstr_w(name), busy, idle );
        trace( "processor %s: busy %I64u%% idle %I64u%%\n", wine_dbgstr_w(name), busy, idle );
        if (!lstrcmpW( name, L"_Total" )) total = TRUE;
        lstrcpyW( prev, name );
        rows++;
        IWbemClassObject_Release( obj );
    }
    IEnumWbemClassObject_Release( result );
    ok( total, "no _Total instance\n" );
    ok( rows == info.dwNumberOfProcessors + 1, "got %u rows for %lu processors\n", rows, info.dwNumberOfProcessors );

    result = run_query( L"SELECT * FROM Win32_PerfFormattedData_PerfOS_Processor WHERE Name = '0'" );
    if (result && (obj = next_object( result )))
    {
        check_null( obj, L"Caption" );
        check_null( obj, L"Frequency_PerfTime" );
        check_null( obj, L"Timestamp_Sys100NS" );
        value = get_number( obj, L"InterruptsPersec", CIM_UINT32 );
        trace( "InterruptsPersec %I64u\n", value );
        value = get_number( obj, L"PercentUserTime", CIM_UINT64 ) + get_number( obj, L"PercentPrivilegedTime", CIM_UINT64 );
        ok( value <= 101, "user + privileged = %I64u\n", value );
        IWbemClassObject_Release( obj );
    }
    if (result) IEnumWbemClassObject_Release( result );

    /* 12 s dwell, one sample a second: 5 s with every processor busy, then idle */
    nthreads = min( info.dwNumberOfProcessors, ARRAY_SIZE(threads) );
    stop_busy = 0;
    for (i = 0; i < nthreads; i++) threads[i] = CreateThread( NULL, 0, busy_thread, NULL, 0, NULL );
    for (i = 0; i < 12; i++)
    {
        if (i == 5)
        {
            stop_busy = 1;
            WaitForMultipleObjects( nthreads, threads, TRUE, INFINITE );
        }
        Sleep( 1000 );
        value = total_processor_time();
        trace( "t=%us %s _Total PercentProcessorTime %I64u\n", i + 1, i < 5 ? "busy" : "idle", value );
        ok( value <= 100, "t=%u: %I64u\n", i, value );
        if (i >= 1 && i < 5 && value > busy_max) busy_max = value;
        if (i >= 7 && value < idle_min) idle_min = value;
    }
    for (i = 0; i < nthreads; i++) CloseHandle( threads[i] );
    ok( busy_max >= 70, "busy processors read only %I64u%%\n", busy_max );
    ok( idle_min < busy_max, "idle %I64u%% not below busy %I64u%%\n", idle_min, busy_max );
}

static void test_memory(void)
{
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    MEMORYSTATUSEX status;
    ULONGLONG avail, committed, limit;
    UINT i;

    status.dwLength = sizeof(status);
    GlobalMemoryStatusEx( &status );

    for (i = 0; i < 2; i++)
    {
        result = run_query( L"SELECT * FROM Win32_PerfFormattedData_PerfOS_Memory" );
        if (!result) return;
        obj = next_object( result );
        ok( obj != NULL, "no instance\n" );
        if (obj)
        {
            check_null( obj, L"Name" );
            avail = get_number( obj, L"AvailableBytes", CIM_UINT64 );
            committed = get_number( obj, L"CommittedBytes", CIM_UINT64 );
            limit = get_number( obj, L"CommitLimit", CIM_UINT64 );
            ok( avail > 0 && avail <= status.ullTotalPhys, "AvailableBytes %I64u of %I64u\n", avail, status.ullTotalPhys );
            ok( get_number( obj, L"AvailableMBytes", CIM_UINT64 ) == avail >> 20, "AvailableMBytes mismatch\n" );
            ok( committed > 0 && committed <= limit, "CommittedBytes %I64u CommitLimit %I64u\n", committed, limit );
            ok( get_number( obj, L"PercentCommittedBytesInUse", CIM_UINT32 ) <= 100, "percent committed\n" );
            ok( get_number( obj, L"PoolNonpagedBytes", CIM_UINT64 ) > 0, "PoolNonpagedBytes is 0\n" );
            trace( "memory: available %I64u MB, committed %I64u of %I64u MB, %I64u page faults/s, cache %I64u bytes\n",
                   avail >> 20, committed >> 20, limit >> 20, get_number( obj, L"PageFaultsPersec", CIM_UINT32 ),
                   get_number( obj, L"CacheBytes", CIM_UINT64 ) );
            IWbemClassObject_Release( obj );
        }
        IEnumWbemClassObject_Release( result );
        Sleep( 1000 );
    }
}

static void test_logicaldisk(void)
{
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    WCHAR name[32], path[MAX_PATH];
    ULONGLONG written = 0, value;
    BOOL have_c = FALSE, have_total = FALSE;
    char *block = VirtualAlloc( NULL, 65536, MEM_COMMIT, PAGE_READWRITE );
    HANDLE file;
    DWORD done;
    UINT i;

    result = run_query( L"SELECT * FROM Win32_PerfFormattedData_PerfDisk_LogicalDisk" );
    if (!result) return;
    while ((obj = next_object( result )))
    {
        get_name( obj, name, ARRAY_SIZE(name) );
        value = get_number( obj, L"FreeMegabytes", CIM_UINT32 );
        ok( get_number( obj, L"PercentFreeSpace", CIM_UINT32 ) <= 100, "%s: percent free\n", wine_dbgstr_w(name) );
        trace( "disk %s: %I64u MB free, %I64u%% free, %I64u%% idle\n", wine_dbgstr_w(name), value,
               get_number( obj, L"PercentFreeSpace", CIM_UINT32 ), get_number( obj, L"PercentIdleTime", CIM_UINT64 ) );
        if (!lstrcmpiW( name, L"C:" ))
        {
            have_c = TRUE;
            ok( value > 0, "C: FreeMegabytes is 0\n" );
        }
        if (!lstrcmpW( name, L"_Total" )) have_total = TRUE;
        IWbemClassObject_Release( obj );
    }
    IEnumWbemClassObject_Release( result );
    ok( have_c && have_total, "C: %d _Total %d\n", have_c, have_total );

    /* write through to C: and look for the traffic in the counters */
    GetTempPathW( ARRAY_SIZE(path), path );
    lstrcatW( path, L"perfdisk.tmp" );
    if (!block) return;
    memset( block, 0x5a, 65536 );
    for (i = 0; i < 4; i++)
    {
        file = CreateFileW( path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                            FILE_FLAG_WRITE_THROUGH | FILE_FLAG_NO_BUFFERING, NULL );
        if (file != INVALID_HANDLE_VALUE)
        {
            UINT j;
            for (j = 0; j < 64; j++) WriteFile( file, block, 65536, &done, NULL );
            CloseHandle( file );
        }
        result = run_query( L"SELECT Name,DiskWriteBytesPersec FROM Win32_PerfFormattedData_PerfDisk_LogicalDisk "
                            L"WHERE Name = 'C:'" );
        if (result && (obj = next_object( result )))
        {
            value = get_number( obj, L"DiskWriteBytesPersec", CIM_UINT64 );
            trace( "C: DiskWriteBytesPersec %I64u\n", value );
            if (value > written) written = value;
            IWbemClassObject_Release( obj );
        }
        if (result) IEnumWbemClassObject_Release( result );
        Sleep( 500 );
    }
    DeleteFileW( path );
    VirtualFree( block, 0, MEM_RELEASE );
    if (!written) skip( "the C: volume reports no IOCTL_DISK_PERFORMANCE counters\n" );
    else ok( written >= 65536, "DiskWriteBytesPersec peaked at %I64u\n", written );
}

START_TEST(perf)
{
    BSTR path = SysAllocString( L"ROOT\\CIMV2" );
    IWbemLocator *locator;
    HRESULT hr;

    CoInitialize( NULL );
    CoInitializeSecurity( NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT,
                          RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL );
    hr = CoCreateInstance( &CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator );
    if (hr != S_OK)
    {
        win_skip( "can't create instance of WbemLocator\n" );
        return;
    }
    hr = IWbemLocator_ConnectServer( locator, path, NULL, NULL, NULL, 0, NULL, NULL, &services );
    ok( hr == S_OK, "failed to get IWbemServices interface %#lx\n", hr );
    if (hr == S_OK)
    {
        test_processor();
        test_memory();
        test_logicaldisk();
        IWbemServices_Release( services );
    }
    IWbemLocator_Release( locator );
    SysFreeString( path );
    CoUninitialize();
}
