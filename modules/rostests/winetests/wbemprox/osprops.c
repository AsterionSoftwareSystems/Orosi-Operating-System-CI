/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Win32_OperatingSystem properties Windows reports
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The constants are what Windows 11 26100 reported on a client system. The other values are
 * worked out here from the API each one describes, so the test also runs on Windows.
 */

#define COBJMACROS
#include <stdio.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windows.h"
#include "winternl.h"
#include "winioctl.h"
#include "ntddstor.h"
#include "tlhelp32.h"
#include "ocidl.h"
#include "initguid.h"
#include "objidl.h"
#include "wbemcli.h"
#include "wine/test.h"

static IWbemClassObject *os;

/* Reads a property of the one Win32_OperatingSystem row and checks its CIM type */
static BOOL get_prop( const WCHAR *name, CIMTYPE want, VARIANT *val )
{
    CIMTYPE type = 0;
    HRESULT hr;

    VariantInit( val );
    hr = IWbemClassObject_Get( os, name, 0, val, &type, NULL );
    ok( hr == S_OK, "%s: Get failed %#lx\n", wine_dbgstr_w(name), hr );
    if (hr != S_OK) return FALSE;
    ok( type == want, "%s: CIM type %ld, expected %ld\n", wine_dbgstr_w(name), type, want );
    return V_VT( val ) != VT_NULL && V_VT( val ) != VT_EMPTY;
}

/* The property as an unsigned number; FALSE when it is NULL */
static BOOL get_number( const WCHAR *name, CIMTYPE want, ULONGLONG *ret )
{
    VARIANT val, str;
    BOOL present = get_prop( name, want, &val );

    *ret = 0;
    if (present && V_VT( &val ) == VT_I4) *ret = (ULONG)V_I4( &val );
    else if (present && V_VT( &val ) == VT_I2) *ret = (USHORT)V_I2( &val );
    else if (present && V_VT( &val ) == VT_UI1) *ret = V_UI1( &val );
    else if (present)
    {
        VariantInit( &str );
        present = VariantChangeType( &str, &val, 0, VT_BSTR ) == S_OK;
        if (present) *ret = _wcstoui64( V_BSTR( &str ), NULL, 10 );
        VariantClear( &str );
    }
    VariantClear( &val );
    return present;
}

static void expect_number( const WCHAR *name, CIMTYPE want, ULONGLONG expected )
{
    ULONGLONG got;

    ok( get_number( name, want, &got ), "%s is NULL\n", wine_dbgstr_w(name) );
    ok( got == expected, "%s is %I64u, expected %I64u\n", wine_dbgstr_w(name), got, expected );
}

static void expect_boolean( const WCHAR *name, BOOL expected )
{
    VARIANT val;

    if (get_prop( name, CIM_BOOLEAN, &val ))
    {
        ok( V_VT( &val ) == VT_BOOL, "%s: variant type %u\n", wine_dbgstr_w(name), V_VT( &val ) );
        ok( !V_BOOL( &val ) == !expected, "%s is %d, expected %d\n", wine_dbgstr_w(name),
            V_BOOL( &val ) != 0, expected );
    }
    else ok( 0, "%s is NULL\n", wine_dbgstr_w(name) );
    VariantClear( &val );
}

static void expect_string( const WCHAR *name, const WCHAR *expected )
{
    VARIANT val;

    if (get_prop( name, CIM_STRING, &val ))
        ok( V_VT( &val ) == VT_BSTR && !wcscmp( V_BSTR( &val ), expected ), "%s is %s, expected %s\n",
            wine_dbgstr_w(name), V_VT( &val ) == VT_BSTR ? wine_dbgstr_w(V_BSTR( &val )) : "?",
            wine_dbgstr_w(expected) );
    else ok( 0, "%s is NULL\n", wine_dbgstr_w(name) );
    VariantClear( &val );
}

/* Windows lists these with no value on a client system: the property exists, its value is not checked */
static void expect_listed( const WCHAR *name, CIMTYPE want )
{
    VARIANT val;

    get_prop( name, want, &val );
    VariantClear( &val );
}

static void test_constants(void)
{
    expect_string( L"CreationClassName", L"Win32_OperatingSystem" );
    expect_string( L"CSCreationClassName", L"Win32_ComputerSystem" );
    expect_boolean( L"Distributed", FALSE );
    expect_number( L"EncryptionLevel", CIM_UINT32, 256 );
    expect_number( L"MaxNumberOfProcesses", CIM_UINT32, 0xffffffff );
    expect_number( L"NumberOfLicensedUsers", CIM_UINT32, 0 );
    expect_boolean( L"PortableOperatingSystem", FALSE );
    expect_number( L"OSProductSuite", CIM_UINT32, 256 );

    expect_listed( L"Description", CIM_STRING );
    expect_listed( L"LargeSystemCache", CIM_UINT32 );
    expect_listed( L"OtherTypeDescription", CIM_STRING );
    expect_listed( L"PAEEnabled", CIM_BOOLEAN );
    expect_listed( L"PlusProductID", CIM_STRING );
    expect_listed( L"PlusVersionNumber", CIM_STRING );
    expect_listed( L"TotalSwapSpaceSize", CIM_UINT64 );
}

static void test_name(void)
{
    WCHAR caption[256], windir[MAX_PATH], expected[512], volume[] = L"\\\\.\\C:";
    STORAGE_DEVICE_NUMBER number;
    VARIANT val;
    HANDLE handle;
    DWORD bytes;

    caption[0] = 0;
    if (get_prop( L"Caption", CIM_STRING, &val ) && V_VT( &val ) == VT_BSTR)
        lstrcpynW( caption, V_BSTR( &val ), ARRAY_SIZE(caption) );
    VariantClear( &val );
    GetWindowsDirectoryW( windir, ARRAY_SIZE(windir) );

    volume[4] = windir[0];
    handle = CreateFileW( volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL );
    ok( handle != INVALID_HANDLE_VALUE, "can't open the system volume %lu\n", GetLastError() );
    if (handle == INVALID_HANDLE_VALUE) return;
    ok( DeviceIoControl( handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &number, sizeof(number), &bytes, NULL ),
        "IOCTL_STORAGE_GET_DEVICE_NUMBER failed %lu\n", GetLastError() );
    CloseHandle( handle );

    /* the caption, the Windows directory as the system spells it, and the system partition */
    swprintf( expected, ARRAY_SIZE(expected), L"%s|%s|\\Device\\Harddisk%lu\\Partition%lu", caption, windir,
              number.DeviceNumber, number.PartitionNumber );
    expect_string( L"Name", expected );
}

static void test_system_device(void)
{
    WCHAR windir[MAX_PATH], drive[] = L"C:", device[MAX_PATH];

    GetWindowsDirectoryW( windir, ARRAY_SIZE(windir) );
    drive[0] = windir[0];
    ok( QueryDosDeviceW( drive, device, ARRAY_SIZE(device) ), "QueryDosDevice failed %lu\n", GetLastError() );
    expect_string( L"SystemDevice", device );
}

static void test_memory_limits(void)
{
    SYSTEM_INFO si;
    ULONGLONG user;

    GetSystemInfo( &si );
    user = (ULONG_PTR)si.lpMaximumApplicationAddress - (ULONG_PTR)si.lpMinimumApplicationAddress + 1;
    expect_number( L"MaxProcessMemorySize", CIM_UINT64, user / 1024 );
}

/* SystemPageFileInformation, as ntdll returns it */
struct pagefile_entry
{
    ULONG NextEntryOffset;
    ULONG TotalSize;
    ULONG TotalInUse;
    ULONG PeakUsage;
    UNICODE_STRING PageFileName;
};

static void test_paging_files(void)
{
    NTSTATUS (WINAPI *pNtQuerySystemInformation)( SYSTEM_INFORMATION_CLASS, void *, ULONG, ULONG * ) =
        (void *)GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQuerySystemInformation" );
    ULONGLONG size, free, total = 0;
    const struct pagefile_entry *entry;
    ULONG needed = 0, offset = 0, files = 0;
    static char buf[0x10000];
    SYSTEM_INFO si;
    NTSTATUS status;

    ok( get_number( L"SizeStoredInPagingFiles", CIM_UINT64, &size ), "SizeStoredInPagingFiles is NULL\n" );
    ok( get_number( L"FreeSpaceInPagingFiles", CIM_UINT64, &free ), "FreeSpaceInPagingFiles is NULL\n" );
    ok( free <= size, "free %I64u KB in paging files of %I64u KB\n", free, size );

    /* the size is the sum of the page files the system has, so it is not 0 when there is one */
    GetSystemInfo( &si );
    status = pNtQuerySystemInformation( 18 /* SystemPageFileInformation */, buf, sizeof(buf), &needed );
    ok( !status, "SystemPageFileInformation failed %#lx\n", status );
    if (!status && needed >= sizeof(*entry))
    {
        for (;;)
        {
            entry = (const struct pagefile_entry *)(buf + offset);
            total += (ULONGLONG)entry->TotalSize * si.dwPageSize / 1024;
            files++;
            if (!entry->NextEntryOffset || offset + entry->NextEntryOffset + sizeof(*entry) > needed) break;
            offset += entry->NextEntryOffset;
        }
    }
    ok( size == total, "SizeStoredInPagingFiles is %I64u KB, %lu page files hold %I64u KB\n", size, files, total );
    trace( "paging files: %I64u KB, %I64u KB free\n", size, free );
}

static void test_dep(void)
{
    UINT (WINAPI *pGetSystemDEPPolicy)(void) =
        (void *)GetProcAddress( GetModuleHandleW( L"kernel32.dll" ), "GetSystemDEPPolicy" );
    BOOL available = IsProcessorFeaturePresent( PF_NX_ENABLED );
    UINT policy;

    if (!pGetSystemDEPPolicy)
    {
        win_skip( "GetSystemDEPPolicy is not available\n" );
        return;
    }
    policy = pGetSystemDEPPolicy();

    expect_boolean( L"DataExecutionPrevention_Available", available );
    expect_boolean( L"DataExecutionPrevention_Drivers", available );
    expect_boolean( L"DataExecutionPrevention_32BitApplications", available && policy != 0 /* always off */ );
    expect_number( L"DataExecutionPrevention_SupportPolicy", CIM_UINT8, policy );
}

static void test_debug_and_boost(void)
{
    DWORD separation = 2, size = sizeof(separation), value, type;
    HKEY key;

    expect_boolean( L"Debug", GetSystemMetrics( SM_DEBUG ) != 0 );

    /* a system without the value boosts as the default, 2 */
    if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\PriorityControl", 0,
                        KEY_QUERY_VALUE, &key ))
    {
        if (!RegQueryValueExW( key, L"Win32PrioritySeparation", NULL, &type, (BYTE *)&value, &size ) &&
            type == REG_DWORD)
            separation = value;
        RegCloseKey( key );
    }
    expect_number( L"ForegroundApplicationBoost", CIM_UINT8, separation & 3 );
}

static void test_mui_languages(void)
{
    WCHAR name[LOCALE_NAME_MAX_LENGTH];
    LONG lower, upper, i;
    BOOL found = FALSE;
    BSTR language;
    VARIANT val;

    ok( LCIDToLocaleName( MAKELCID( GetUserDefaultUILanguage(), SORT_DEFAULT ), name, ARRAY_SIZE(name), 0 ),
        "LCIDToLocaleName failed %lu\n", GetLastError() );
    if (!get_prop( L"MUILanguages", CIM_STRING | CIM_FLAG_ARRAY, &val ))
    {
        ok( 0, "MUILanguages is NULL\n" );
        VariantClear( &val );
        return;
    }
    ok( V_VT( &val ) == (VT_ARRAY | VT_BSTR), "MUILanguages is variant type %#x\n", V_VT( &val ) );
    if (V_VT( &val ) == (VT_ARRAY | VT_BSTR))
    {
        SafeArrayGetLBound( V_ARRAY( &val ), 1, &lower );
        SafeArrayGetUBound( V_ARRAY( &val ), 1, &upper );
        ok( upper >= lower, "MUILanguages is empty\n" );
        for (i = lower; i <= upper; i++)
        {
            if (SafeArrayGetElement( V_ARRAY( &val ), &i, &language ) != S_OK) continue;
            trace( "MUILanguages[%ld] %s\n", i, wine_dbgstr_w( language ) );
            if (!wcsicmp( language, name )) found = TRUE;
            SysFreeString( language );
        }
        ok( found, "the user interface language %s is not in MUILanguages\n", wine_dbgstr_w( name ) );
    }
    VariantClear( &val );
}

static void test_counts(void)
{
    PROCESSENTRY32W entry = { sizeof(entry) };
    DWORD sessions[64], session, nsessions = 0, i;
    ULONGLONG processes, users, counted = 0;
    HANDLE snap;

    ok( get_number( L"NumberOfProcesses", CIM_UINT32, &processes ), "NumberOfProcesses is NULL\n" );
    ok( get_number( L"NumberOfUsers", CIM_UINT32, &users ), "NumberOfUsers is NULL\n" );

    snap = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
    ok( snap != INVALID_HANDLE_VALUE, "CreateToolhelp32Snapshot failed %lu\n", GetLastError() );
    if (snap == INVALID_HANDLE_VALUE) return;
    if (Process32FirstW( snap, &entry ))
    {
        do
        {
            counted++;
            if (!ProcessIdToSessionId( entry.th32ProcessID, &session ) || !session) continue;
            for (i = 0; i < nsessions && sessions[i] != session; i++) ;
            if (i == nsessions && nsessions < ARRAY_SIZE(sessions)) sessions[nsessions++] = session;
        } while (Process32NextW( snap, &entry ));
    }
    CloseHandle( snap );

    /* this process is one of them, and processes come and go between the two counts */
    ok( processes >= 1 && processes >= counted / 2, "NumberOfProcesses is %I64u, counted %I64u\n", processes,
        counted );
    ok( processes + 20 >= counted && processes <= counted + 20, "NumberOfProcesses is %I64u, counted %I64u\n",
        processes, counted );
    ok( users == nsessions, "NumberOfUsers is %I64u, sessions with processes %lu\n", users, nsessions );
}

START_TEST(osprops)
{
    BSTR path = SysAllocString( L"ROOT\\CIMV2" ), wql = SysAllocString( L"wql" );
    BSTR query = SysAllocString( L"SELECT * FROM Win32_OperatingSystem" );
    IEnumWbemClassObject *result;
    IWbemServices *services;
    IWbemLocator *locator;
    DWORD got = 0;
    HRESULT hr;

    CoInitialize( NULL );
    CoInitializeSecurity( NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL,
                          EOAC_NONE, NULL );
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
        hr = IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result );
        ok( hr == S_OK, "query failed %#lx\n", hr );
        if (hr == S_OK)
        {
            ok( IEnumWbemClassObject_Next( result, 10000, 1, &os, &got ) == S_OK && got == 1,
                "no Win32_OperatingSystem row\n" );
            if (got == 1)
            {
                test_constants();
                test_name();
                test_system_device();
                test_memory_limits();
                test_paging_files();
                test_dep();
                test_debug_and_boost();
                test_counts();
                test_mui_languages();
                IWbemClassObject_Release( os );
            }
            IEnumWbemClassObject_Release( result );
        }
        IWbemServices_Release( services );
    }
    IWbemLocator_Release( locator );
    SysFreeString( query );
    SysFreeString( wql );
    SysFreeString( path );
    CoUninitialize();
}
