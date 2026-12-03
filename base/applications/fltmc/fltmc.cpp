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
#include <stdlib.h>
#include <fltuser.h>
#include <strsafe.h>
#include "resource.h"

EXTERN_C int wmain(int argc, WCHAR *argv[]);

#define HR_NO_MORE_ITEMS    HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS)
#define HR_FILTER_NOT_FOUND ((HRESULT)0x801F0013L)

typedef struct _ROW
{
    WCHAR Filter[128];
    WCHAR Volume[128];
    WCHAR Altitude[64];
    WCHAR Instance[128];
    ULONG Frame;
    ULONG Features;
    ULONG Instances;
} ROW;

static void
Print(ULONG MessageId, ...)
{
    WCHAR Format[2048];
    va_list args;

    if (LoadStringW(GetModuleHandleW(NULL), MessageId, Format, _countof(Format)))
    {
        va_start(args, MessageId);
        vwprintf(Format, args);
        va_end(args);
    }
}

static int
Fail(_In_ ULONG MessageId, _In_ HRESULT hr)
{
    WCHAR Buffer[512];
    DWORD Code = (HRESULT_FACILITY(hr) == FACILITY_WIN32) ? HRESULT_CODE(hr) : (DWORD)hr;

    Print(MessageId, (ULONG)hr);
    if (hr == HR_FILTER_NOT_FOUND)
        Print(IDS_TEXT_FILTER_NOT_FOUND);
    else if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                            NULL, Code, 0, Buffer, _countof(Buffer), NULL))
        wprintf(L"%s\n", Buffer);
    return 1;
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

static void
Text(_In_ PVOID Base, _In_ ULONG Total, _In_ USHORT Offset, _In_ USHORT Length, _Out_writes_(Count) PWSTR Out, _In_ ULONG Count)
{
    ULONG Chars = Length / sizeof(WCHAR);

    if ((ULONG)Offset + Length > Total)
        Chars = 0;
    if (Chars >= Count)
        Chars = Count - 1;
    CopyMemory(Out, (PUCHAR)Base + Offset, Chars * sizeof(WCHAR));
    Out[Chars] = UNICODE_NULL;
}

/* Writes Text at Column of a space-filled line. */
static void
Put(_Inout_updates_(Size) PWSTR Line, _In_ ULONG Size, _In_ ULONG Column, _In_ PCWSTR Text)
{
    ULONG i;

    for (i = 0; Text[i] != UNICODE_NULL && Column + i + 1 < Size; i++)
        Line[Column + i] = Text[i];
}

/* Right-aligns the integer part of an altitude so it ends at EndColumn; the fraction follows. */
static void
PutAltitude(_Inout_updates_(Size) PWSTR Line, _In_ ULONG Size, _In_ ULONG EndColumn, _In_ PCWSTR Altitude)
{
    ULONG Integer = 0;

    while (Altitude[Integer] != UNICODE_NULL && Altitude[Integer] != L'.')
        Integer++;
    Put(Line, Size, Integer < EndColumn ? EndColumn - Integer : 0, Altitude);
}

static void
EmitLine(_Inout_updates_(Size) PWSTR Line, _In_ ULONG Size, _In_ ULONG Length)
{
    Line[Length] = UNICODE_NULL;
    wprintf(L"%s\n", Line);
}

static void
Blank(_Out_writes_(Size) PWSTR Line, _In_ ULONG Size)
{
    ULONG i;

    for (i = 0; i < Size; i++)
        Line[i] = L' ';
    Line[Size - 1] = UNICODE_NULL;
}

static double
AltitudeValue(_In_ PCWSTR Altitude)
{
    return wcstod(Altitude, NULL);
}

static int __cdecl
CompareAltitudeDesc(const void *a, const void *b)
{
    double x = AltitudeValue(((const ROW *)a)->Altitude), y = AltitudeValue(((const ROW *)b)->Altitude);

    return (x < y) - (x > y);
}

static int __cdecl
CompareFilterName(const void *a, const void *b)
{
    return wcscmp(((const ROW *)a)->Filter, ((const ROW *)b)->Filter);
}

/* Stable by filter name: keeps the driver's volume order inside one filter. */
static void
SortByFilterName(ROW *Rows, ULONG Count)
{
    ULONG i, j;

    for (i = 1; i < Count; i++)
    {
        ROW Key = Rows[i];

        for (j = i; j > 0 && CompareFilterName(&Rows[j - 1], &Key) > 0; j--)
            Rows[j] = Rows[j - 1];
        Rows[j] = Key;
    }
}

static ROW *
GrowRows(ROW *Rows, ULONG *Capacity, ULONG Count)
{
    if (Count < *Capacity)
        return Rows;

    *Capacity = *Capacity ? *Capacity * 2 : 32;
    return (ROW *)HeapReAlloc(GetProcessHeap(), 0, Rows, *Capacity * sizeof(ROW));

}

static HRESULT
CollectFilters(_Out_ ROW **Out, _Out_ ULONG *Count)
{
    BYTE Buffer[1024];
    ULONG Bytes, Capacity = 0;
    ROW *Rows = NULL;
    HANDLE Find = INVALID_HANDLE_VALUE;
    HRESULT hr;

    *Out = NULL;
    *Count = 0;

    Rows = (ROW *)HeapAlloc(GetProcessHeap(), 0, 32 * sizeof(ROW));
    if (Rows == NULL)
        return E_OUTOFMEMORY;
    Capacity = 32;

    hr = FilterFindFirst(FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    while (SUCCEEDED(hr))
    {
        PFILTER_AGGREGATE_STANDARD_INFORMATION Info = (PFILTER_AGGREGATE_STANDARD_INFORMATION)Buffer;
        ROW *Row;

        Rows = GrowRows(Rows, &Capacity, *Count);
        if (Rows == NULL)
            return E_OUTOFMEMORY;
        Row = &Rows[(*Count)++];
        ZeroMemory(Row, sizeof(*Row));
        if (Info->Flags & FLTFL_ASI_IS_MINIFILTER)
        {
            Text(Info, Bytes, Info->Type.MiniFilter.FilterNameBufferOffset, Info->Type.MiniFilter.FilterNameLength, Row->Filter, _countof(Row->Filter));
            Text(Info, Bytes, Info->Type.MiniFilter.FilterAltitudeBufferOffset, Info->Type.MiniFilter.FilterAltitudeLength, Row->Altitude, _countof(Row->Altitude));
            Row->Instances = Info->Type.MiniFilter.NumberOfInstances;
            Row->Frame = Info->Type.MiniFilter.FrameID;
        }
        else
        {
            Text(Info, Bytes, Info->Type.LegacyFilter.FilterNameBufferOffset, Info->Type.LegacyFilter.FilterNameLength, Row->Filter, _countof(Row->Filter));
            Text(Info, Bytes, Info->Type.LegacyFilter.FilterAltitudeBufferOffset, Info->Type.LegacyFilter.FilterAltitudeLength, Row->Altitude, _countof(Row->Altitude));
        }
        hr = FilterFindNext(Find, FilterAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    }

    if (Find != INVALID_HANDLE_VALUE)
        FilterFindClose(Find);
    *Out = Rows;
    return hr == HR_NO_MORE_ITEMS ? S_OK : hr;
}

static int
ListFilters()
{
    WCHAR Line[160];
    ROW *Rows;
    ULONG Count, i;
    HRESULT hr = CollectFilters(&Rows, &Count);

    if (FAILED(hr))
        return Fail(IDS_ERR_FILTERS, hr);

    Print(IDS_HEAD_FILTERS);
    qsort(Rows, Count, sizeof(ROW), CompareAltitudeDesc);
    for (i = 0; i < Count; i++)
    {
        WCHAR Number[16];

        Blank(Line, _countof(Line));
        Put(Line, _countof(Line), 0, Rows[i].Filter);
        StringCchPrintfW(Number, _countof(Number), L"%lu", Rows[i].Instances);
        Put(Line, _countof(Line), 40, Number);
        PutAltitude(Line, _countof(Line), 54, Rows[i].Altitude);
        StringCchPrintfW(Number, _countof(Number), L"%lu", Rows[i].Frame);
        Put(Line, _countof(Line), 63, Number);
        {
            ULONG Length = 63 + (ULONG)wcslen(Number);
            EmitLine(Line, _countof(Line), Length);
        }
    }
    HeapFree(GetProcessHeap(), 0, Rows);
    return 0;
}

static void
VolumeDisplayName(_In_ PCWSTR NtName, _Out_writes_(Count) PWSTR Out, _In_ ULONG Count)
{
    WCHAR Dos[16];

    if (SUCCEEDED(FilterGetDosName(NtName, Dos, _countof(Dos))) && Dos[0] != UNICODE_NULL)
        StringCchCopyW(Out, Count, Dos);
    else
        StringCchCopyW(Out, Count, NtName);
}

static HRESULT
CollectInstances(_In_opt_ LPCWSTR FilterName, _In_opt_ LPCWSTR VolumeName, _Inout_ ROW **Rows, _Inout_ ULONG *Capacity, _Inout_ ULONG *Count)
{
    BYTE Buffer[2048];
    ULONG Bytes;
    HANDLE Find = INVALID_HANDLE_VALUE;
    HRESULT hr;

    if (VolumeName != NULL)
        hr = FilterVolumeInstanceFindFirst(VolumeName, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    else
        hr = FilterInstanceFindFirst(FilterName, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);

    while (SUCCEEDED(hr))
    {
        PINSTANCE_AGGREGATE_STANDARD_INFORMATION Info = (PINSTANCE_AGGREGATE_STANDARD_INFORMATION)Buffer;

        if (Info->Flags & FLTFL_IASI_IS_MINIFILTER)
        {
            WCHAR Nt[128];
            ROW *Row;

            *Rows = GrowRows(*Rows, Capacity, *Count);
            if (*Rows == NULL)
                return E_OUTOFMEMORY;
            Row = &(*Rows)[(*Count)++];
            ZeroMemory(Row, sizeof(*Row));
            Text(Info, Bytes, Info->Type.MiniFilter.FilterNameBufferOffset, Info->Type.MiniFilter.FilterNameLength, Row->Filter, _countof(Row->Filter));
            Text(Info, Bytes, Info->Type.MiniFilter.VolumeNameBufferOffset, Info->Type.MiniFilter.VolumeNameLength, Nt, _countof(Nt));
            VolumeDisplayName(Nt, Row->Volume, _countof(Row->Volume));
            Text(Info, Bytes, Info->Type.MiniFilter.AltitudeBufferOffset, Info->Type.MiniFilter.AltitudeLength, Row->Altitude, _countof(Row->Altitude));
            Text(Info, Bytes, Info->Type.MiniFilter.InstanceNameBufferOffset, Info->Type.MiniFilter.InstanceNameLength, Row->Instance, _countof(Row->Instance));
            Row->Frame = Info->Type.MiniFilter.FrameID;
            Row->Features = Info->Type.MiniFilter.SupportedFeatures;
        }

        if (FilterName != NULL && VolumeName == NULL)
            hr = FilterInstanceFindNext(Find, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
        else
            hr = FilterVolumeInstanceFindNext(Find, InstanceAggregateStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    }

    if (Find != INVALID_HANDLE_VALUE)
    {
        if (VolumeName != NULL)
            FilterVolumeInstanceFindClose(Find);
        else
            FilterInstanceFindClose(Find);
    }
    return hr == HR_NO_MORE_ITEMS ? S_OK : hr;
}

static int
ListInstances(_In_opt_ LPCWSTR FilterName, _In_opt_ LPCWSTR VolumeName)
{
    WCHAR Line[200], Number[16], Nt[160];
    ROW *Rows = (ROW *)HeapAlloc(GetProcessHeap(), 0, 32 * sizeof(ROW));
    ULONG Capacity = 32, Count = 0, i;
    HRESULT hr = S_OK;

    if (Rows == NULL)
        return Fail(IDS_ERR_INSTANCES, E_OUTOFMEMORY);

    if (VolumeName != NULL)
    {
        /* Win11 accepts the DOS name; the driver resolves it. */
        hr = CollectInstances(NULL, VolumeName, &Rows, &Capacity, &Count);
    }
    else if (FilterName != NULL)
    {
        hr = CollectInstances(FilterName, NULL, &Rows, &Capacity, &Count);
    }
    else
    {
        ROW *Filters;
        ULONG FilterCount, f;

        hr = CollectFilters(&Filters, &FilterCount);
        for (f = 0; SUCCEEDED(hr) && f < FilterCount; f++)
            hr = CollectInstances(Filters[f].Filter, NULL, &Rows, &Capacity, &Count);
        HeapFree(GetProcessHeap(), 0, Filters);
    }

    if (FAILED(hr))
        return Fail(IDS_ERR_INSTANCES, hr);

    if (VolumeName != NULL)
    {
        qsort(Rows, Count, sizeof(ROW), CompareAltitudeDesc);
        Print(IDS_HEAD_INST_V, VolumeName);
    }
    else if (FilterName != NULL)
    {
        Print(IDS_HEAD_INST_F, FilterName);
    }
    else
    {
        SortByFilterName(Rows, Count);
        Print(IDS_HEAD_INST);
    }

    for (i = 0; i < Count; i++)
    {
        ULONG Length;

        UNREFERENCED_PARAMETER(Nt);
        Blank(Line, _countof(Line));
        if (VolumeName != NULL)
        {
            Put(Line, _countof(Line), 0, Rows[i].Filter);
            PutAltitude(Line, _countof(Line), 31, Rows[i].Altitude);
            Put(Line, _countof(Line), 36, Rows[i].Instance);
            StringCchPrintfW(Number, _countof(Number), L"%lu", Rows[i].Frame);
            Put(Line, _countof(Line), 62, Number);
            StringCchPrintfW(Number, _countof(Number), L"%08lx", Rows[i].Features);
            Put(Line, _countof(Line), 68, Number);
            Length = 78;
        }
        else if (FilterName != NULL)
        {
            Put(Line, _countof(Line), 0, Rows[i].Volume);
            PutAltitude(Line, _countof(Line), 48, Rows[i].Altitude);
            Put(Line, _countof(Line), 53, Rows[i].Instance);
            StringCchPrintfW(Number, _countof(Number), L"%lu", Rows[i].Frame);
            Put(Line, _countof(Line), 79, Number);
            Length = 84;
        }
        else
        {
            Put(Line, _countof(Line), 0, Rows[i].Filter);
            Put(Line, _countof(Line), 22, Rows[i].Volume);
            PutAltitude(Line, _countof(Line), 70, Rows[i].Altitude);
            Put(Line, _countof(Line), 75, Rows[i].Instance);
            StringCchPrintfW(Number, _countof(Number), L"%lu", Rows[i].Frame);
            Put(Line, _countof(Line), 101, Number);
            StringCchPrintfW(Number, _countof(Number), L"%08lx", Rows[i].Features);
            Put(Line, _countof(Line), 107, Number);
            Length = 117;
        }
        EmitLine(Line, _countof(Line), Length);
    }
    HeapFree(GetProcessHeap(), 0, Rows);
    return 0;
}

static int
ListVolumes()
{
    BYTE Buffer[1024];
    WCHAR Line[200];
    ULONG Bytes;
    HANDLE Find = INVALID_HANDLE_VALUE;
    HRESULT hr;

    hr = FilterVolumeFindFirst(FilterVolumeStandardInformation, Buffer, sizeof(Buffer), &Bytes, &Find);
    if (FAILED(hr) && hr != HR_NO_MORE_ITEMS)
        return Fail(IDS_ERR_VOLUMES, hr);

    Print(IDS_HEAD_VOLUMES);
    while (SUCCEEDED(hr))
    {
        PFILTER_VOLUME_STANDARD_INFORMATION Info = (PFILTER_VOLUME_STANDARD_INFORMATION)Buffer;
        WCHAR Volume[128], Dos[16];
        PCWSTR FileSystem;

        Text(Info, Bytes, FIELD_OFFSET(FILTER_VOLUME_STANDARD_INFORMATION, FilterVolumeName), Info->FilterVolumeNameLength, Volume, _countof(Volume));
        if (FAILED(FilterGetDosName(Volume, Dos, _countof(Dos))))
            Dos[0] = UNICODE_NULL;

        switch (Info->FileSystemType)
        {
        case FLT_FSTYPE_MUP:   FileSystem = L"Remote"; break;
        case FLT_FSTYPE_NTFS:  FileSystem = L"NTFS"; break;
        case FLT_FSTYPE_FAT:   FileSystem = L"FAT"; break;
        case FLT_FSTYPE_EXFAT: FileSystem = L"exFAT"; break;
        case FLT_FSTYPE_REFS:  FileSystem = L"ReFS"; break;
        case FLT_FSTYPE_CDFS:  FileSystem = L"CDFS"; break;
        case FLT_FSTYPE_UDFS:  FileSystem = L"UDFS"; break;
        case FLT_FSTYPE_RAW:   FileSystem = L"RAW"; break;
        case FLT_FSTYPE_NPFS:  FileSystem = L"NamedPipe"; break;
        case FLT_FSTYPE_MSFS:  FileSystem = L"Mailslot"; break;
        default:               FileSystem = L"<Unknown>"; break;
        }

        Blank(Line, _countof(Line));
        Put(Line, _countof(Line), 0, Dos);
        Put(Line, _countof(Line), 32, Volume);
        Put(Line, _countof(Line), 73, FileSystem);
        EmitLine(Line, _countof(Line), 85);

        hr = FilterVolumeFindNext(Find, FilterVolumeStandardInformation, Buffer, sizeof(Buffer), &Bytes);
    }

    if (Find != INVALID_HANDLE_VALUE)
        FilterVolumeFindClose(Find);
    if (hr != HR_NO_MORE_ITEMS)
        return Fail(IDS_ERR_VOLUMES, hr);
    return 0;
}

static int
LoadUnload(_In_ LPCWSTR Name, _In_ BOOL Load)
{
    HRESULT hr = EnableLoadPrivilege();

    if (FAILED(hr))
        return Fail(IDS_ERR_PRIV, hr);

    hr = Load ? FilterLoad(Name) : FilterUnload(Name);
    if (FAILED(hr))
        return Fail(Load ? IDS_ERR_LOAD : IDS_ERR_UNLOAD, hr);
    return 0;
}

static int
AttachDetach(_In_ BOOL Attach, _In_ int argc, _In_ WCHAR *argv[])
{
    LPCWSTR Instance = NULL, Altitude = NULL;
    WCHAR Created[128] = L"";
    HRESULT hr;
    int i;

    if (argc < 4)
    {
        Print(Attach ? IDS_USAGE_ATTACH : IDS_USAGE_DETACH);
        return 1;
    }

    for (i = 4; i < argc; i++)
    {
        if (Attach && !_wcsicmp(argv[i], L"-i") && i + 1 < argc)
            Instance = argv[++i];
        else if (Attach && !_wcsicmp(argv[i], L"-a") && i + 1 < argc)
            Altitude = argv[++i];
        else if (!Attach && Instance == NULL)
            Instance = argv[i];
        else
        {
            Print(Attach ? IDS_USAGE_ATTACH : IDS_USAGE_DETACH);
            return 1;
        }
    }

    hr = EnableLoadPrivilege();
    if (FAILED(hr))
        return Fail(IDS_ERR_PRIV, hr);

    if (!Attach)
        hr = FilterDetach(argv[2], argv[3], Instance);
    else if (Altitude != NULL)
        hr = FilterAttachAtAltitude(argv[2], argv[3], Altitude, Instance, sizeof(Created), Created);
    else
        hr = FilterAttach(argv[2], argv[3], Instance, sizeof(Created), Created);

    if (FAILED(hr))
        return Fail(Attach ? IDS_ERR_ATTACH : IDS_ERR_DETACH, hr);
    if (Attach && Created[0] != UNICODE_NULL)
        Print(IDS_ATTACHED, Created);
    return 0;
}

static int
Help(_In_opt_ LPCWSTR Command)
{
    if (Command == NULL)
        Print(IDS_USAGE);
    else if (!_wcsicmp(Command, L"load"))
        Print(IDS_USAGE_LOAD);
    else if (!_wcsicmp(Command, L"unload"))
        Print(IDS_USAGE_UNLOAD);
    else if (!_wcsicmp(Command, L"filters"))
        Print(IDS_USAGE_FILTERS);
    else if (!_wcsicmp(Command, L"instances"))
        Print(IDS_USAGE_INSTANCES);
    else if (!_wcsicmp(Command, L"volumes"))
        Print(IDS_USAGE_VOLUMES);
    else if (!_wcsicmp(Command, L"attach"))
        Print(IDS_USAGE_ATTACH);
    else if (!_wcsicmp(Command, L"detach"))
        Print(IDS_USAGE_DETACH);
    else
    {
        Print(IDS_INVALID);
        Print(IDS_USAGE);
        return 1;
    }
    return 0;
}

int wmain(int argc, WCHAR *argv[])
{
    if (argc < 2 || !_wcsicmp(argv[1], L"filters"))
    {
        if (argc < 3)
            return ListFilters();
        Print(IDS_USAGE_FILTERS);
        return 1;
    }
    if (!_wcsicmp(argv[1], L"help") || !_wcsicmp(argv[1], L"/?") || !_wcsicmp(argv[1], L"-?"))
        return Help(argc > 2 ? argv[2] : NULL);
    if (!_wcsicmp(argv[1], L"load") || !_wcsicmp(argv[1], L"unload"))
    {
        BOOL Load = !_wcsicmp(argv[1], L"load");

        if (argc == 3)
            return LoadUnload(argv[2], Load);
        Print(Load ? IDS_USAGE_LOAD : IDS_USAGE_UNLOAD);
        return 1;
    }
    if (!_wcsicmp(argv[1], L"volumes"))
    {
        if (argc == 2)
            return ListVolumes();
        Print(IDS_USAGE_VOLUMES);
        return 1;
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
        return 1;
    }
    if (!_wcsicmp(argv[1], L"attach"))
        return AttachDetach(TRUE, argc, argv);
    if (!_wcsicmp(argv[1], L"detach"))
        return AttachDetach(FALSE, argc, argv);

    Print(IDS_INVALID);
    Print(IDS_USAGE);
    return 1;
}
