/*
 * PROJECT:     LiberNT System Information
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     System summary window
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>

#include "resource.h"

#include "console.hpp"
namespace orosi {
static const WCHAR g_CurrentVersionKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
static const WCHAR g_BiosKey[] = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
static const WCHAR g_ProcessorKey[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";

static BOOL
ReadMachineString(
    _In_ PCWSTR Key,
    _In_ PCWSTR Name,
    _Out_writes_(Count) PWSTR Buffer,
    _In_ DWORD Count)
{
    DWORD Size = Count * sizeof(WCHAR);

    Buffer[0] = UNICODE_NULL;
    return RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_REG_SZ, NULL, Buffer, &Size) == ERROR_SUCCESS;
}

Rows localSummary(){
    Rows rows;
    HINSTANCE g_Instance=GetModuleHandleW(nullptr);
    auto AddItem=[&](UINT id,PCWSTR value){WCHAR name[128]{};if(*value&&LoadStringW(g_Instance,id,name,128))rows.push_back({name,L"System",value});};
    auto AddString=[&](UINT id,UINT valueId){WCHAR value[128]{};if(LoadStringW(g_Instance,valueId,value,128))AddItem(id,value);};
    auto AddSize=[&](UINT id,ULONGLONG bytes){WCHAR value[64]{};if(StrFormatByteSizeW(bytes,value,64))AddItem(id,value);};    WCHAR Text[512], Part[256], Other[128], Format[128];
    OSVERSIONINFOW Version;
    SYSTEM_INFO Info;
    MEMORYSTATUSEX Memory;
    TIME_ZONE_INFORMATION Zone;
    DWORD Size, ZoneId;




    ReadMachineString(g_CurrentVersionKey, L"ProductName", Text, ARRAYSIZE(Text));
    AddItem(IDS_OS_NAME, Text);

    ZeroMemory(&Version, sizeof(Version));
    Version.dwOSVersionInfoSize = sizeof(Version);
    if (GetVersionExW(&Version) &&
        LoadStringW(g_Instance, IDS_VERSION_FORMAT, Format, ARRAYSIZE(Format)) &&
        SUCCEEDED(StringCchPrintfW(Text, ARRAYSIZE(Text), Format, Version.dwMajorVersion,
                                   Version.dwMinorVersion, Version.dwBuildNumber, Version.dwBuildNumber)))
    {
        AddItem(IDS_VERSION, Text);
    }

    Size = ARRAYSIZE(Text);
    if (GetComputerNameW(Text, &Size))
        AddItem(IDS_SYSTEM_NAME, Text);

    ReadMachineString(g_BiosKey, L"SystemManufacturer", Text, ARRAYSIZE(Text));
    AddItem(IDS_MANUFACTURER, Text);
    ReadMachineString(g_BiosKey, L"SystemProductName", Text, ARRAYSIZE(Text));
    AddItem(IDS_MODEL, Text);

    GetNativeSystemInfo(&Info);
    if (Info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64)
        AddString(IDS_SYSTEM_TYPE, IDS_TYPE_X64);
    else if (Info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64)
        AddString(IDS_SYSTEM_TYPE, IDS_TYPE_ARM64);
    else if (Info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL)
        AddString(IDS_SYSTEM_TYPE, IDS_TYPE_X86);
#ifdef PROCESSOR_ARCHITECTURE_RISCV64
    else if (Info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_RISCV64)
        AddString(IDS_SYSTEM_TYPE, IDS_TYPE_RISCV64);
#endif

    if (ReadMachineString(g_ProcessorKey, L"ProcessorNameString", Part, ARRAYSIZE(Part)) &&
        LoadStringW(g_Instance, IDS_PROCESSOR_FORMAT, Format, ARRAYSIZE(Format)) &&
        SUCCEEDED(StringCchPrintfW(Text, ARRAYSIZE(Text), Format, Part, Info.dwNumberOfProcessors)))
    {
        AddItem(IDS_PROCESSOR, Text);
    }

    ReadMachineString(g_BiosKey, L"BIOSVendor", Text, ARRAYSIZE(Text));
    if (ReadMachineString(g_BiosKey, L"BIOSVersion", Part, ARRAYSIZE(Part)))
    {
        if (Text[0]) StringCchCatW(Text, ARRAYSIZE(Text), L" ");
        StringCchCatW(Text, ARRAYSIZE(Text), Part);
    }
    if (ReadMachineString(g_BiosKey, L"BIOSReleaseDate", Part, ARRAYSIZE(Part)))
    {
        if (Text[0]) StringCchCatW(Text, ARRAYSIZE(Text), L", ");
        StringCchCatW(Text, ARRAYSIZE(Text), Part);
    }
    AddItem(IDS_BIOS, Text);

    if (GetWindowsDirectoryW(Text, ARRAYSIZE(Text)))
        AddItem(IDS_WINDOWS_DIRECTORY, Text);
    if (GetSystemDirectoryW(Text, ARRAYSIZE(Text)))
        AddItem(IDS_SYSTEM_DIRECTORY, Text);

    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SCOUNTRY, Text, ARRAYSIZE(Text)))
        AddItem(IDS_LOCALE, Text);

    Size = ARRAYSIZE(Part);
    if (GetComputerNameW(Part, &Size))
    {
        Size = ARRAYSIZE(Other);
        if (GetUserNameW(Other, &Size) &&
            SUCCEEDED(StringCchPrintfW(Text, ARRAYSIZE(Text), L"%s\\%s", Part, Other)))
        {
            AddItem(IDS_USER_NAME, Text);
        }
    }

    ZoneId = GetTimeZoneInformation(&Zone);
    if (ZoneId != TIME_ZONE_ID_INVALID)
        AddItem(IDS_TIME_ZONE, ZoneId == TIME_ZONE_ID_DAYLIGHT ? Zone.DaylightName : Zone.StandardName);

    ZeroMemory(&Memory, sizeof(Memory));
    Memory.dwLength = sizeof(Memory);
    if (GlobalMemoryStatusEx(&Memory))
    {
        AddSize(IDS_TOTAL_PHYSICAL, Memory.ullTotalPhys);
        AddSize(IDS_AVAILABLE_PHYSICAL, Memory.ullAvailPhys);
        AddSize(IDS_TOTAL_VIRTUAL, Memory.ullTotalPageFile);
        AddSize(IDS_AVAILABLE_VIRTUAL, Memory.ullAvailPageFile);
        if (Memory.ullTotalPageFile > Memory.ullTotalPhys)
            AddSize(IDS_PAGE_FILE, Memory.ullTotalPageFile - Memory.ullTotalPhys);
    }

    return rows;
}
}
