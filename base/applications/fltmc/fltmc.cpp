/*
* PROJECT:     ReactOS fltmc utility
* LICENSE:     GPL - See COPYING in the top level directory
* FILE:        base/applications/fltmc/fltmc.cpp
* PURPOSE:     Control utility for file system filter drivers
* PROGRAMMERS: Copyright 2016 Ged Murphy (gedmurphy@gmail.com)
*/

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wchar.h>
#include <fltuser.h>
#include <strsafe.h>
#include "resource.h"

EXTERN_C int wmain(int argc, WCHAR *argv[]);

/* Column layout of the listings (name, instances, altitude, frame ...). */
#define FILTERS_ROW      L"%-*s  %*s  %*s  %*s\n"

static void
Print(ULONG MessageId, ...)
{
    WCHAR Format[1024];
    va_list args;

    if (LoadStringW(GetModuleHandleW(NULL), MessageId, Format, _countof(Format)))
    {
        va_start(args, MessageId);
        vwprintf(Format, args);
        va_end(args);
    }
}

static void
PrintErrorText(_In_ HRESULT hr)
{
    WCHAR Buffer[512];
    DWORD Code = HRESULT_FACILITY(hr) == FACILITY_WIN32 ? HRESULT_CODE(hr) : (DWORD)hr;

    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, Code, 0, Buffer, _countof(Buffer), NULL))
    {
        wprintf(L"%s\n", Buffer);
    }
}

static int
Fail(_In_ ULONG MessageId, _In_ HRESULT hr)
{
    Print(MessageId, hr);
    PrintErrorText(hr);
    return (int)hr;
}

static HRESULT
EnableLoadPrivilege()
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE hToken;
    DWORD Error = ERROR_SUCCESS;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return HRESULT_FROM_WIN32(GetLastError());

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(NULL, SE_LOAD_DRIVER_NAME, &Privileges.Privileges[0].Luid) ||
        !AdjustTokenPrivileges(hToken, FALSE, &Privileges, sizeof(Privileges), NULL, NULL) ||
        GetLastError() == ERROR_NOT_ALL_ASSIGNED)
    {
        Error = GetLastError();
    }

    CloseHandle(hToken);
    return Error == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(Error);
}

static PCWSTR
Text(_In_ PVOID Base, _In_ USHORT Offset, _In_ USHORT Length, _Out_writes_(Count) PWSTR Out, _In_ ULONG Count)
{
    ULONG Chars = Length / sizeof(WCHAR);

    if (Chars >= Count)
        Chars = Count - 1;
    CopyMemory(Out, (PUCHAR)Base + Offset, Chars * sizeof(WCHAR));
    Out[Chars] = UNICODE_NULL;
    return Out;
}

static void
PrintFilterRow(_In_ PVOID Buffer)
{
    PFILTER_AGGREGATE_STANDARD_INFORMATION Info = (PFILTER_AGGREGATE_STANDARD_INFORMATION)Buffer;
    WCHAR Name[128], Altitude[64], Instances[16], Frame[16];

    if (Info->Flags & FLTFL_ASI_IS_MINIFILTER)
    {
        Text(Info, Info->Type.MiniFilter.FilterNameBufferOffset, Info->Type.MiniFilter.FilterNameLength, Name, _countof(Name));
        Text(Info, Info->Type.MiniFilter.FilterAltitudeBufferOffset, Info->Type.MiniFilter.FilterAltitudeLength, Altitude, _countof(Altitude));
        StringCchPrintfW(Instances, _countof(Instances), L"%lu", Info->Type.MiniFilter.NumberOfInstances);
        StringCchPrintfW(Frame, _countof(Frame), L"%lu", Info->Type.MiniFilter.FrameID);
    }
    else
    {
        Text(Info, Info->Type.LegacyFilter.FilterNameBufferOffset, Info->Type.LegacyFilter.FilterNameLength, Name, _countof(Name));
        Text(Info, Info->Type.LegacyFilter.FilterAltitudeBufferOffset, Info->Type.LegacyFilter.FilterAltitudeLength, Altitude, _countof(Altitude));
        StringCchCopyW(Instances, _countof(Instances), L"<Legacy>");
        Frame[0] = UNICODE_NULL;
    }

    wprintf(FILTERS_ROW, 30, Name, 13, Instances, 12, Altitude, 5, Frame);
}

static int
ListFilters()
{
    BYTE Buffer[1024];
    ULONG Bytes;
    HANDLE Find;
    HRESULT hr;

    hr = FilterFindFirst(FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    if (hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
    {
        Print(IDS_DISPLAY_FILTERS1);
        wprintf(L"------------------------------  -------------  ------------  -----\n");
        return 0;
    }
    if (FAILED(hr))
        return Fail(IDS_ERROR_FILTERS, hr);

    Print(IDS_DISPLAY_FILTERS1);
    wprintf(L"------------------------------  -------------  ------------  -----\n");
    do
    {
        PrintFilterRow(Buffer);
        hr = FilterFindNext(Find, FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    } while (SUCCEEDED(hr));

    FilterFindClose(Find);
    if (hr != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
        return Fail(IDS_ERROR_FILTERS, hr);
    return 0;
}

static void
PrintInstanceRow(_In_ PVOID Buffer)
{
    PINSTANCE_AGGREGATE_STANDARD_INFORMATION Info = (PINSTANCE_AGGREGATE_STANDARD_INFORMATION)Buffer;
    WCHAR Filter[128], Volume[128], Altitude[64], Instance[128], Frame[16], Features[16];

    if (!(Info->Flags & FLTFL_IASI_IS_MINIFILTER))
        return;

    Text(Info, Info->Type.MiniFilter.FilterNameBufferOffset, Info->Type.MiniFilter.FilterNameLength, Filter, _countof(Filter));
    Text(Info, Info->Type.MiniFilter.VolumeNameBufferOffset, Info->Type.MiniFilter.VolumeNameLength, Volume, _countof(Volume));
    Text(Info, Info->Type.MiniFilter.AltitudeBufferOffset, Info->Type.MiniFilter.AltitudeLength, Altitude, _countof(Altitude));
    Text(Info, Info->Type.MiniFilter.InstanceNameBufferOffset, Info->Type.MiniFilter.InstanceNameLength, Instance, _countof(Instance));
    StringCchPrintfW(Frame, _countof(Frame), L"%lu", Info->Type.MiniFilter.FrameID);
    StringCchPrintfW(Features, _countof(Features), L"%08lX", Info->Type.MiniFilter.SupportedFeatures);

    wprintf(L"%-20s  %-37s  %12s  %-22s  %5s  %8s\n", Filter, Volume, Altitude, Instance, Frame, Features);
}

static HRESULT
EnumInstances(_In_ HRESULT (WINAPI *First)(LPCWSTR, INSTANCE_INFORMATION_CLASS, LPVOID, DWORD, LPDWORD, LPHANDLE),
              _In_ HRESULT (WINAPI *Next)(HANDLE, INSTANCE_INFORMATION_CLASS, LPVOID, DWORD, LPDWORD),
              _In_ HRESULT (WINAPI *Close)(HANDLE),
              _In_ LPCWSTR Name,
              _Inout_ PBOOL Header)
{
    BYTE Buffer[2048];
    ULONG Bytes;
    HANDLE Find;
    HRESULT hr;

    hr = First(Name, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    if (FAILED(hr))
        return hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS) ? S_OK : hr;

    do
    {
        if (!*Header)
        {
            Print(IDS_DISPLAY_INSTANCES);
            wprintf(L"--------------------  -------------------------------------  ------------  ----------------------  -----  --------\n");
            *Header = TRUE;
        }
        PrintInstanceRow(Buffer);
        hr = Next(Find, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    } while (SUCCEEDED(hr));

    Close(Find);
    return hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS) ? S_OK : hr;
}

static int
ListInstances(_In_opt_ LPCWSTR FilterName, _In_opt_ LPCWSTR VolumeName)
{
    BOOL Header = FALSE;
    HRESULT hr;

    if (VolumeName != NULL)
    {
        hr = EnumInstances(FilterVolumeInstanceFindFirst, FilterVolumeInstanceFindNext,
                           FilterVolumeInstanceFindClose, VolumeName, &Header);
    }
    else if (FilterName != NULL)
    {
        hr = EnumInstances(FilterInstanceFindFirst, FilterInstanceFindNext,
                           FilterInstanceFindClose, FilterName, &Header);
    }
    else
    {
        BYTE Buffer[1024];
        ULONG Bytes;
        HANDLE Find;

        hr = FilterFindFirst(FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
        while (SUCCEEDED(hr))
        {
            PFILTER_AGGREGATE_STANDARD_INFORMATION Info = (PFILTER_AGGREGATE_STANDARD_INFORMATION)Buffer;
            WCHAR Name[128];

            if (Info->Flags & FLTFL_ASI_IS_MINIFILTER)
            {
                Text(Info, Info->Type.MiniFilter.FilterNameBufferOffset, Info->Type.MiniFilter.FilterNameLength, Name, _countof(Name));
                hr = EnumInstances(FilterInstanceFindFirst, FilterInstanceFindNext,
                                   FilterInstanceFindClose, Name, &Header);
                if (FAILED(hr))
                    break;
            }
            hr = FilterFindNext(Find, FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
        }
        if (hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
            hr = S_OK;
        FilterFindClose(Find);
    }

    if (FAILED(hr))
        return Fail(IDS_ERROR_INSTANCES, hr);
    if (!Header)
    {
        Print(IDS_DISPLAY_INSTANCES);
        wprintf(L"--------------------  -------------------------------------  ------------  ----------------------  -----  --------\n");
    }
    return 0;
}

static void
PrintVolumeRow(_In_ PVOID Buffer)
{
    PFILTER_VOLUME_STANDARD_INFORMATION Info = (PFILTER_VOLUME_STANDARD_INFORMATION)Buffer;
    WCHAR Volume[128], Dos[16], FileSystem[32], Status[16];

    Text(Info, FIELD_OFFSET(FILTER_VOLUME_STANDARD_INFORMATION, FilterVolumeName), Info->FilterVolumeNameLength, Volume, _countof(Volume));
    if (FAILED(FilterGetDosName(Volume, Dos, _countof(Dos))))
        Dos[0] = UNICODE_NULL;

    switch (Info->FileSystemType)
    {
    case FLT_FSTYPE_MUP:   StringCchCopyW(FileSystem, _countof(FileSystem), L"Remote"); break;
    case FLT_FSTYPE_NTFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"NTFS"); break;
    case FLT_FSTYPE_FAT:   StringCchCopyW(FileSystem, _countof(FileSystem), L"FAT"); break;
    case FLT_FSTYPE_EXFAT: StringCchCopyW(FileSystem, _countof(FileSystem), L"exFAT"); break;
    case FLT_FSTYPE_REFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"ReFS"); break;
    case FLT_FSTYPE_CDFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"CDFS"); break;
    case FLT_FSTYPE_UDFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"UDFS"); break;
    case FLT_FSTYPE_RAW:   StringCchCopyW(FileSystem, _countof(FileSystem), L"RAW"); break;
    case FLT_FSTYPE_NPFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"NamedPipe"); break;
    case FLT_FSTYPE_MSFS:  StringCchCopyW(FileSystem, _countof(FileSystem), L"Mailslot"); break;
    default:               StringCchCopyW(FileSystem, _countof(FileSystem), L"<Unknown>"); break;
    }

    Status[0] = UNICODE_NULL;
    if (Info->Flags & FLTFL_VSI_DETACHED_VOLUME)
        StringCchCopyW(Status, _countof(Status), L"Detached");

    wprintf(L"%-30s  %-39s  %-10s  %-8s\n", Dos, Volume, FileSystem, Status);
}

static int
ListVolumes()
{
    BYTE Buffer[1024];
    ULONG Bytes;
    HANDLE Find;
    HRESULT hr;

    Print(IDS_DISPLAY_VOLUMES);
    wprintf(L"------------------------------  ---------------------------------------  ----------  --------\n");

    hr = FilterVolumeFindFirst(FilterVolumeStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    if (hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
        return 0;
    if (FAILED(hr))
        return Fail(IDS_ERROR_VOLUMES, hr);

    do
    {
        PrintVolumeRow(Buffer);
        hr = FilterVolumeFindNext(Find, FilterVolumeStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    } while (SUCCEEDED(hr));

    FilterVolumeFindClose(Find);
    if (hr != HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
        return Fail(IDS_ERROR_VOLUMES, hr);
    return 0;
}

static int
LoadUnload(_In_ LPCWSTR Name, _In_ BOOL Load)
{
    HRESULT hr = EnableLoadPrivilege();

    if (FAILED(hr))
        return Fail(IDS_ERROR_PRIV, hr);

    hr = Load ? FilterLoad(Name) : FilterUnload(Name);
    if (FAILED(hr))
        return Fail(Load ? IDS_ERROR_LOAD : IDS_ERROR_UNLOAD, hr);
    return 0;
}

static int
AttachDetach(_In_ BOOL Attach, _In_ int argc, _In_ WCHAR *argv[])
{
    LPCWSTR Instance = NULL, Altitude = NULL;
    HRESULT hr;
    int i;

    if (argc < 4)
    {
        Print(Attach ? IDS_USAGE_ATTACH : IDS_USAGE_DETACH);
        return 0;
    }

    for (i = 4; i < argc; i++)
    {
        if (!_wcsicmp(argv[i], L"-i") && i + 1 < argc && Attach)
            Instance = argv[++i];
        else if (!_wcsicmp(argv[i], L"-a") && i + 1 < argc && Attach)
            Altitude = argv[++i];
        else if (!Attach && Instance == NULL)
            Instance = argv[i];
        else
        {
            Print(Attach ? IDS_USAGE_ATTACH : IDS_USAGE_DETACH);
            return 0;
        }
    }

    hr = EnableLoadPrivilege();
    if (FAILED(hr))
        return Fail(IDS_ERROR_PRIV, hr);

    if (!Attach)
        hr = FilterDetach(argv[2], argv[3], Instance);
    else if (Altitude != NULL)
        hr = FilterAttachAtAltitude(argv[2], argv[3], Altitude, Instance, 0, NULL);
    else
        hr = FilterAttach(argv[2], argv[3], Instance, 0, NULL);

    if (FAILED(hr))
        return Fail(Attach ? IDS_ERROR_ATTACH : IDS_ERROR_DETACH, hr);
    return 0;
}

int wmain(int argc, WCHAR *argv[])
{
    wprintf(L"\n");

    if (argc < 2 || !_wcsicmp(argv[1], L"filters"))
    {
        if (argc < 3)
            return ListFilters();
        Print(IDS_USAGE_FILTERS);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"help"))
    {
        Print(IDS_USAGE);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"load") || !_wcsicmp(argv[1], L"unload"))
    {
        BOOL Load = !_wcsicmp(argv[1], L"load");

        if (argc == 3)
            return LoadUnload(argv[2], Load);
        Print(Load ? IDS_USAGE_LOAD : IDS_USAGE_UNLOAD);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"volumes"))
    {
        if (argc == 2)
            return ListVolumes();
        Print(IDS_USAGE_VOLUMES);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"instances"))
    {
        if (argc == 2)
            return ListInstances(NULL, NULL);
        if (argc == 4 && !_wcsicmp(argv[2], L"-f"))
            return ListInstances(argv[3], NULL);
        if (argc == 4 && !_wcsicmp(argv[2], L"-v"))
            return ListInstances(NULL, argv[3]);
        Print(IDS_USAGE_INSTANCES);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"attach"))
        return AttachDetach(TRUE, argc, argv);
    if (!_wcsicmp(argv[1], L"detach"))
        return AttachDetach(FALSE, argc, argv);

    Print(IDS_USAGE);
    return 0;
}
