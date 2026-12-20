/*
 * PROJECT:     Orosi API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The WMI classes behind System Information (msinfo32): System Summary and Components
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Every row is traced with its properties, so a VM run lists what each msinfo32 category shows.
 */

#define COBJMACROS
#include <stdio.h>
#include "windows.h"
#include "ocidl.h"
#include "initguid.h"
#include "objidl.h"
#include "wbemcli.h"
#include "setupapi.h"
#include "cfgmgr32.h"
#include "wine/test.h"

static IWbemServices *services;

struct prop
{
    const WCHAR *name;
    BOOL required;           /* must be present (not NULL) on every row */
};

/* The property as text, or NULL when it is NULL or missing */
static BOOL prop_text( IWbemClassObject *obj, const WCHAR *name, WCHAR *buf, UINT len )
{
    VARIANT val, str;
    BOOL ret = FALSE;

    VariantInit( &val );
    VariantInit( &str );
    buf[0] = 0;
    if (IWbemClassObject_Get( obj, name, 0, &val, NULL, NULL ) == S_OK && V_VT( &val ) != VT_NULL &&
        V_VT( &val ) != VT_EMPTY)
    {
        if (V_VT( &val ) == VT_BOOL)
            lstrcpynW( buf, V_BOOL( &val ) ? L"TRUE" : L"FALSE", len );
        else if (V_VT( &val ) & VT_ARRAY)
            lstrcpynW( buf, L"(array)", len );
        else if (VariantChangeType( &str, &val, 0, VT_BSTR ) == S_OK)
            lstrcpynW( buf, V_BSTR( &str ), len );
        ret = TRUE;
    }
    VariantClear( &str );
    VariantClear( &val );
    return ret;
}

/* Lists every row of the class; returns the row count, -1 if the query failed */
static int dump_class( const WCHAR *class, const struct prop *props, UINT count )
{
    BSTR wql = SysAllocString( L"wql" ), query;
    WCHAR text[160], buf[512];
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    DWORD got;
    int rows = 0;
    UINT i;
    HRESULT hr;

    swprintf( text, ARRAY_SIZE(text), L"SELECT * FROM %s", class );
    query = SysAllocString( text );
    hr = IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result );
    SysFreeString( query );
    SysFreeString( wql );
    ok( hr == S_OK, "%s: query failed %#lx\n", wine_dbgstr_w(class), hr );
    if (hr != S_OK) return -1;

    while (IEnumWbemClassObject_Next( result, 10000, 1, &obj, &got ) == S_OK && got)
    {
        /* one trace line per row: the test framework mutes a line after 42 occurrences */
        static char line[4096];
        int len = snprintf( line, sizeof(line), "%s[%d]:", wine_dbgstr_w(class), rows );

        for (i = 0; i < count; i++)
        {
            BOOL present = prop_text( obj, props[i].name, buf, ARRAY_SIZE(buf) );
            if (len >= 0 && len < (int)sizeof(line))
                len += snprintf( line + len, sizeof(line) - len, " %ls=%ls;", props[i].name,
                                 present ? buf : L"NULL" );
            if (props[i].required)
                ok( present && buf[0], "%s[%d].%s is missing\n", wine_dbgstr_w(class), rows,
                    wine_dbgstr_w(props[i].name) );
        }
        /* plain output: the framework mutes a trace line after 42 occurrences, and there are more rows */
        printf( "%s\n", line );
        IWbemClassObject_Release( obj );
        rows++;
    }
    IEnumWbemClassObject_Release( result );
    trace( "%s: %d rows\n", wine_dbgstr_w(class), rows );
    return rows;
}

#define DUMP(class, props) dump_class( class, props, ARRAY_SIZE(props) )

static ULONGLONG number( const WCHAR *class, const WCHAR *prop )
{
    BSTR wql = SysAllocString( L"wql" ), query;
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    WCHAR text[160], buf[64];
    ULONGLONG ret = 0;
    DWORD got;

    swprintf( text, ARRAY_SIZE(text), L"SELECT %s FROM %s", prop, class );
    query = SysAllocString( text );
    if (IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result ) == S_OK)
    {
        if (IEnumWbemClassObject_Next( result, 10000, 1, &obj, &got ) == S_OK && got)
        {
            if (prop_text( obj, prop, buf, ARRAY_SIZE(buf) )) ret = _wcstoui64( buf, NULL, 10 );
            IWbemClassObject_Release( obj );
        }
        IEnumWbemClassObject_Release( result );
    }
    SysFreeString( query );
    SysFreeString( wql );
    return ret;
}

static void test_system_summary(void)
{
    static const struct prop compsys[] = {
        { L"Name", TRUE }, { L"Manufacturer", TRUE }, { L"Model", TRUE }, { L"SystemType", TRUE },
        { L"TotalPhysicalMemory", TRUE }, { L"NumberOfProcessors", TRUE }, { L"NumberOfLogicalProcessors", TRUE },
        { L"Domain", FALSE }, { L"UserName", FALSE } };
    static const struct prop os[] = {
        { L"Caption", TRUE }, { L"Version", TRUE }, { L"BuildNumber", TRUE }, { L"OSArchitecture", TRUE },
        { L"Manufacturer", TRUE }, { L"WindowsDirectory", TRUE }, { L"SystemDirectory", TRUE },
        { L"SystemDrive", TRUE }, { L"Locale", TRUE }, { L"TotalVisibleMemorySize", TRUE },
        { L"FreePhysicalMemory", TRUE }, { L"TotalVirtualMemorySize", TRUE }, { L"FreeVirtualMemory", TRUE },
        { L"InstallDate", FALSE }, { L"LastBootUpTime", TRUE } };
    static const struct prop cpu[] = {
        { L"Name", TRUE }, { L"Manufacturer", TRUE }, { L"MaxClockSpeed", TRUE }, { L"NumberOfCores", TRUE },
        { L"NumberOfLogicalProcessors", TRUE }, { L"Architecture", TRUE }, { L"ProcessorId", FALSE } };
    static const struct prop bios[] = {
        { L"Manufacturer", TRUE }, { L"SMBIOSBIOSVersion", TRUE }, { L"ReleaseDate", FALSE },
        { L"Version", TRUE }, { L"SerialNumber", FALSE } };
    static const struct prop board[] = {
        { L"Manufacturer", TRUE }, { L"Product", FALSE }, { L"SerialNumber", FALSE }, { L"Version", FALSE } };
    MEMORYSTATUSEX mem;
    SYSTEM_INFO si;

    ok( DUMP( L"Win32_ComputerSystem", compsys ) == 1, "one Win32_ComputerSystem\n" );
    ok( DUMP( L"Win32_OperatingSystem", os ) == 1, "one Win32_OperatingSystem\n" );
    ok( DUMP( L"Win32_Processor", cpu ) >= 1, "at least one Win32_Processor\n" );
    ok( DUMP( L"Win32_BIOS", bios ) == 1, "one Win32_BIOS\n" );
    ok( DUMP( L"Win32_BaseBoard", board ) >= 1, "a Win32_BaseBoard\n" );

    /* the values are the machine's own */
    mem.dwLength = sizeof(mem);
    GlobalMemoryStatusEx( &mem );
    GetSystemInfo( &si );
    ok( number( L"Win32_ComputerSystem", L"TotalPhysicalMemory" ) == mem.ullTotalPhys, "TotalPhysicalMemory %I64u, expected %I64u\n",
        number( L"Win32_ComputerSystem", L"TotalPhysicalMemory" ), mem.ullTotalPhys );
    ok( number( L"Win32_ComputerSystem", L"NumberOfLogicalProcessors" ) == si.dwNumberOfProcessors,
        "NumberOfLogicalProcessors\n" );
    ok( number( L"Win32_OperatingSystem", L"TotalVisibleMemorySize" ) == mem.ullTotalPhys / 1024,
        "TotalVisibleMemorySize %I64u KB\n", number( L"Win32_OperatingSystem", L"TotalVisibleMemorySize" ) );
    ok( number( L"Win32_Processor", L"MaxClockSpeed" ) > 0, "MaxClockSpeed is 0\n" );

    /* Name is the CPU brand string, as in the registry */
    {
        WCHAR brand[128], buf[128];
        DWORD size = sizeof(brand);
        BSTR wql = SysAllocString( L"wql" ), query = SysAllocString( L"SELECT Name FROM Win32_Processor" );
        IEnumWbemClassObject *result;
        IWbemClassObject *obj;
        DWORD got;

        if (!RegGetValueW( HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                           L"ProcessorNameString", RRF_RT_REG_SZ, NULL, brand, &size ) &&
            IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result ) == S_OK)
        {
            if (IEnumWbemClassObject_Next( result, 10000, 1, &obj, &got ) == S_OK && got)
            {
                ok( prop_text( obj, L"Name", buf, ARRAY_SIZE(buf) ) && !wcscmp( buf, brand ),
                    "processor Name %s, expected %s\n", wine_dbgstr_w(buf), wine_dbgstr_w(brand) );
                IWbemClassObject_Release( obj );
            }
            IEnumWbemClassObject_Release( result );
        }
        SysFreeString( query );
        SysFreeString( wql );
    }
}

static void test_components(void)
{
    static const struct prop video[] = {
        { L"Name", TRUE }, { L"PNPDeviceID", TRUE }, { L"AdapterRAM", FALSE }, { L"DriverVersion", FALSE },
        { L"CurrentHorizontalResolution", TRUE }, { L"CurrentVerticalResolution", TRUE },
        { L"CurrentBitsPerPixel", TRUE }, { L"VideoProcessor", FALSE } };
    static const struct prop sound[] = {
        { L"Name", TRUE }, { L"Manufacturer", FALSE }, { L"PNPDeviceID", TRUE }, { L"Status", TRUE } };
    static const struct prop net[] = {
        { L"Name", TRUE }, { L"AdapterType", FALSE }, { L"MACAddress", FALSE }, { L"PNPDeviceID", FALSE },
        { L"Speed", FALSE } };
    static const struct prop disk[] = {
        { L"Model", TRUE }, { L"Size", TRUE }, { L"InterfaceType", FALSE }, { L"MediaType", FALSE },
        { L"Partitions", FALSE }, { L"PNPDeviceID", FALSE }, { L"SerialNumber", FALSE } };
    static const struct prop logical[] = {
        { L"DeviceID", TRUE }, { L"FileSystem", FALSE }, { L"Size", FALSE }, { L"FreeSpace", FALSE },
        { L"VolumeName", FALSE }, { L"DriveType", TRUE } };
    static const struct prop cdrom[] = {
        { L"Name", TRUE }, { L"Drive", FALSE }, { L"PNPDeviceID", FALSE }, { L"MediaLoaded", FALSE } };
    static const struct prop keyboard[] = {
        { L"Name", TRUE }, { L"Description", TRUE }, { L"Layout", TRUE }, { L"NumberOfFunctionKeys", TRUE },
        { L"PNPDeviceID", TRUE }, { L"Status", TRUE }, { L"ConfigManagerErrorCode", TRUE } };
    static const struct prop mouse[] = {
        { L"Name", TRUE }, { L"HardwareType", TRUE }, { L"DeviceInterface", TRUE }, { L"PointingType", TRUE },
        { L"NumberOfButtons", TRUE }, { L"Manufacturer", FALSE }, { L"InfFileName", FALSE },
        { L"InfSection", FALSE }, { L"PNPDeviceID", TRUE }, { L"Status", TRUE } };
    static const struct prop usb[] = {
        { L"Name", TRUE }, { L"Manufacturer", FALSE }, { L"PNPDeviceID", TRUE }, { L"ProtocolSupported", TRUE },
        { L"Status", TRUE } };
    WCHAR layout[KL_NAMELENGTH];

    ok( DUMP( L"Win32_VideoController", video ) >= 1, "a Win32_VideoController\n" );
    DUMP( L"Win32_SoundDevice", sound );
    DUMP( L"Win32_NetworkAdapter", net );
    ok( DUMP( L"Win32_DiskDrive", disk ) >= 1, "a Win32_DiskDrive\n" );
    ok( DUMP( L"Win32_LogicalDisk", logical ) >= 1, "a Win32_LogicalDisk\n" );
    DUMP( L"Win32_CDROMDrive", cdrom );
    ok( DUMP( L"Win32_Keyboard", keyboard ) >= 1, "a Win32_Keyboard\n" );
    ok( DUMP( L"Win32_PointingDevice", mouse ) >= 1, "a Win32_PointingDevice\n" );
    DUMP( L"Win32_USBController", usb );

    ok( number( L"Win32_Keyboard", L"NumberOfFunctionKeys" ) == (ULONGLONG)GetKeyboardType( 2 ), "function keys\n" );
    if (GetKeyboardLayoutNameW( layout ))
    {
        BSTR wql = SysAllocString( L"wql" ), query = SysAllocString( L"SELECT Layout FROM Win32_Keyboard" );
        IEnumWbemClassObject *result;
        IWbemClassObject *obj;
        WCHAR buf[16];
        DWORD got;

        if (IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result ) == S_OK)
        {
            if (IEnumWbemClassObject_Next( result, 10000, 1, &obj, &got ) == S_OK && got)
            {
                ok( prop_text( obj, L"Layout", buf, ARRAY_SIZE(buf) ) && !lstrcmpiW( buf, layout ),
                    "Layout %s, expected %s\n", wine_dbgstr_w(buf), wine_dbgstr_w(layout) );
                IWbemClassObject_Release( obj );
            }
            IEnumWbemClassObject_Release( result );
        }
        SysFreeString( query );
        SysFreeString( wql );
    }
}

static void test_hardware_resources(void)
{
    static const struct prop irq[] = {
        { L"Name", TRUE }, { L"IRQNumber", TRUE }, { L"Hardware", TRUE }, { L"Shareable", FALSE },
        { L"TriggerType", TRUE }, { L"Status", TRUE } };
    static const struct prop dma[] = { { L"Name", TRUE }, { L"DMAChannel", TRUE }, { L"Status", TRUE } };
    static const struct prop mem[] = {
        { L"Name", TRUE }, { L"StartingAddress", TRUE }, { L"EndingAddress", TRUE }, { L"Status", TRUE } };
    static const struct prop port[] = {
        { L"Name", TRUE }, { L"StartingAddress", TRUE }, { L"EndingAddress", TRUE }, { L"Alias", TRUE },
        { L"Status", TRUE } };

    /* every PC has interrupts, I/O ports and device memory in use */
    ok( DUMP( L"Win32_IRQResource", irq ) >= 1, "a Win32_IRQResource\n" );
    DUMP( L"Win32_DMAChannel", dma );
    ok( DUMP( L"Win32_DeviceMemoryAddress", mem ) >= 1, "a Win32_DeviceMemoryAddress\n" );
    ok( DUMP( L"Win32_PortResource", port ) >= 1, "a Win32_PortResource\n" );
}

static void test_software_environment(void)
{
    static const struct prop driver[] = {
        { L"Name", TRUE }, { L"DisplayName", TRUE }, { L"PathName", FALSE }, { L"ServiceType", TRUE },
        { L"StartMode", TRUE }, { L"State", TRUE }, { L"Started", TRUE }, { L"ErrorControl", TRUE },
        { L"Status", TRUE } };
    static const struct prop service[] = {
        { L"Name", TRUE }, { L"DisplayName", TRUE }, { L"State", TRUE }, { L"StartMode", TRUE },
        { L"ServiceType", TRUE } };
    static const struct prop startup[] = { { L"Command", FALSE }, { L"Location", FALSE }, { L"User", FALSE } };
    static const struct prop env[] = { { L"Name", TRUE }, { L"VariableValue", FALSE }, { L"UserName", TRUE } };

    ok( DUMP( L"Win32_SystemDriver", driver ) >= 1, "a Win32_SystemDriver\n" );
    ok( DUMP( L"Win32_Service", service ) >= 1, "a Win32_Service\n" );
    DUMP( L"Win32_StartupCommand", startup );
    ok( DUMP( L"Win32_Environment", env ) >= 1, "a Win32_Environment\n" );
}

/* Every row of one query, as "prop1|prop2|..." strings; returns the count, -1 on failure */
static int query_rows( const WCHAR *wql_text, const WCHAR *const *props, UINT count, WCHAR rows[][300], int max )
{
    BSTR wql = SysAllocString( L"wql" ), query = SysAllocString( wql_text );
    IEnumWbemClassObject *result;
    IWbemClassObject *obj;
    WCHAR buf[256];
    DWORD got;
    int n = 0;
    UINT i;
    HRESULT hr = IWbemServices_ExecQuery( services, wql, query, 0, NULL, &result );

    SysFreeString( query );
    SysFreeString( wql );
    ok( hr == S_OK, "%s failed %#lx\n", wine_dbgstr_w(wql_text), hr );
    if (hr != S_OK) return -1;
    while (n < max && IEnumWbemClassObject_Next( result, 10000, 1, &obj, &got ) == S_OK && got)
    {
        rows[n][0] = 0;
        for (i = 0; i < count; i++)
        {
            if (i) wcscat( rows[n], L"|" );
            prop_text( obj, props[i], buf, ARRAY_SIZE(buf) );
            if (wcslen( rows[n] ) + wcslen( buf ) < 290) wcscat( rows[n], buf );
        }
        IWbemClassObject_Release( obj );
        n++;
    }
    IEnumWbemClassObject_Release( result );
    return n;
}

/* System Information's Ports and Problem Devices pages */
static void test_ports_problems(void)
{
    static const struct prop serial[] = {
        { L"DeviceID", TRUE }, { L"Name", TRUE }, { L"PNPDeviceID", TRUE }, { L"MaxBaudRate", TRUE },
        { L"ProviderType", TRUE }, { L"ConfigManagerErrorCode", TRUE }, { L"Status", TRUE } };
    static const struct prop parallel[] = {
        { L"DeviceID", TRUE }, { L"Name", TRUE }, { L"PNPDeviceID", TRUE }, { L"ConfigManagerErrorCode", TRUE },
        { L"Status", TRUE } };
    static const WCHAR *const id_prop[] = { L"DeviceID" };
    static const WCHAR *const pnp_props[] = { L"DeviceID", L"ConfigManagerErrorCode", L"Status" };
    static WCHAR rows[2048][300];
    WCHAR value[64], data[64], id[MAX_DEVICE_ID_LEN];
    DWORD index, vlen, dlen, type, missing = 0, present = 0, problems = 0;
    SP_DEVINFO_DATA device;
    HDEVINFO devices;
    HKEY key;
    int n, i, mapped = 0;

    /* Ports: Win32_SerialPort matches the SERIALCOMM device map, name by name */
    DUMP( L"Win32_SerialPort", serial );
    n = query_rows( L"SELECT DeviceID FROM Win32_SerialPort", id_prop, 1, rows, 64 );
    if (!RegOpenKeyExW( HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key ))
    {
        for (index = 0;; index++)
        {
            BOOL found = FALSE;
            vlen = ARRAY_SIZE(value);
            dlen = sizeof(data);
            if (RegEnumValueW( key, index, value, &vlen, NULL, &type, (BYTE *)data, &dlen )) break;
            if (type != REG_SZ) continue;
            mapped++;
            for (i = 0; i < n; i++) if (!lstrcmpiW( rows[i], data )) found = TRUE;
            ok( found, "serial port %s from SERIALCOMM is not a Win32_SerialPort\n", wine_dbgstr_w(data) );
        }
        RegCloseKey( key );
    }
    ok( n == mapped, "Win32_SerialPort: %d rows, SERIALCOMM %d ports\n", n, mapped );
    ok( DUMP( L"Win32_ParallelPort", parallel ) >= 0, "Win32_ParallelPort query\n" );

    /* Problem Devices: every present device is listed with a CM code other than 45 (not connected),
     * and Status agrees with the code */
    n = query_rows( L"SELECT DeviceID,ConfigManagerErrorCode,Status FROM Win32_PnPEntity", pnp_props, 3, rows,
                    ARRAY_SIZE(rows) );
    for (i = 0; i < n; i++)
    {
        WCHAR *code = wcschr( rows[i], '|' ), *status = code ? wcschr( code + 1, '|' ) : NULL;
        ULONG problem;
        if (!code || !status) continue;
        problem = wcstoul( code + 1, NULL, 10 );
        if (problem && problem != 45)
        {
            problems++;
            printf( "Problem device: %ls\n", rows[i] );
        }
        ok( !wcscmp( status + 1, !problem ? L"OK" : problem == 45 ? L"Unknown" : L"Error" ),
            "Win32_PnPEntity %s: status does not match its code\n", wine_dbgstr_w(rows[i]) );
    }
    devices = SetupDiGetClassDevsW( NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT );
    ok( devices != INVALID_HANDLE_VALUE, "SetupDiGetClassDevsW failed %lu\n", GetLastError() );
    device.cbSize = sizeof(device);
    for (index = 0; devices != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo( devices, index, &device ); index++)
    {
        BOOL found = FALSE;
        size_t len;
        if (!SetupDiGetDeviceInstanceIdW( devices, &device, id, ARRAY_SIZE(id), NULL )) continue;
        present++;
        len = wcslen( id );
        for (i = 0; i < n && !found; i++)
            if (!_wcsnicmp( rows[i], id, len ) && rows[i][len] == '|' && wcsncmp( rows[i] + len, L"|45|", 4 )) found = TRUE;
        if (!found && missing++ < 5) ok( 0, "present device %s is not a connected Win32_PnPEntity\n", wine_dbgstr_w(id) );
    }
    if (devices != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList( devices );
    ok( !missing, "%lu of %lu present devices missing from Win32_PnPEntity\n", missing, present );
    trace( "Win32_PnPEntity: %d rows, %lu present devices, %lu problem devices; SERIALCOMM %d\n", n, present,
           problems, mapped );
}

START_TEST(msinfo)
{
    BSTR path = SysAllocString( L"ROOT\\CIMV2" );
    IWbemLocator *locator;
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
        test_system_summary();
        test_components();
        test_hardware_resources();
        test_software_environment();
        test_ports_problems();
        IWbemServices_Release( services );
    }
    IWbemLocator_Release( locator );
    SysFreeString( path );
    CoUninitialize();
}
