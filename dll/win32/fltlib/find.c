/*
 * PROJECT:     Filesystem Filter Manager library
 * LICENSE:     GPL - See COPYING in the top level directory
 * PURPOSE:     Filter, volume and instance enumeration and attach/detach over the FltMgr control device
 */

#include <stdarg.h>

#define WIN32_NO_STATUS

#include <windef.h>
#include <winbase.h>

#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <fltuser.h>
#include <fltmgr_shared.h>

#include "fltlib.h"

#define FLTLIB_SIGNATURE 'bLlF'
#define FLTLIB_MAX_NAME  (MAXUSHORT / sizeof(WCHAR))

typedef struct _FLTLIB_OBJECT
{
    ULONG Signature;
    ULONG Kind;
    ULONG Index;
    PWSTR Names[3]; /* filter, volume, instance */
} FLTLIB_OBJECT, *PFLTLIB_OBJECT;

static
HRESULT
StatusToHResult(_In_ NTSTATUS Status)
{
    ULONG Error;

    /* Filter Manager statuses (0xC01Cxxxx) surface as 0x801Fxxxx. */
    if ((Status & 0xFFFF0000) == 0xC01C0000)
        return (HRESULT)(0x801F0000 | (Status & 0xFFFF));

    Error = RtlNtStatusToDosError(Status);
    if (Error == ERROR_MR_MID_NOT_FOUND)
        return HRESULT_FROM_NT(Status);

    return HRESULT_FROM_WIN32(Error);
}

static
HRESULT
DeviceIoctl(_In_ ULONG Access,
            _In_ ULONG IoControlCode,
            _In_reads_bytes_(InLength) PVOID In,
            _In_ ULONG InLength,
            _Out_writes_bytes_opt_(OutLength) PVOID Out,
            _In_ ULONG OutLength,
            _Out_opt_ PULONG BytesReturned)
{
    IO_STATUS_BLOCK IoStatusBlock = { 0 };
    NTSTATUS Status;
    HANDLE hFltMgr;

    if (BytesReturned != NULL)
        *BytesReturned = 0;

    hFltMgr = CreateFileW(L"\\\\.\\FltMgr",
                          Access,
                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL,
                          OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL,
                          NULL);
    if (hFltMgr == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    Status = NtDeviceIoControlFile(hFltMgr,
                                   NULL,
                                   NULL,
                                   NULL,
                                   &IoStatusBlock,
                                   IoControlCode,
                                   In,
                                   InLength,
                                   Out,
                                   OutLength);
    if (Status == STATUS_PENDING)
    {
        Status = NtWaitForSingleObject(hFltMgr, FALSE, NULL);
        if (NT_SUCCESS(Status))
            Status = IoStatusBlock.Status;
    }
    CloseHandle(hFltMgr);

    if (NT_SUCCESS(Status))
    {
        if (BytesReturned != NULL)
            *BytesReturned = (ULONG)IoStatusBlock.Information;
        return S_OK;
    }

    /* STATUS_BUFFER_OVERFLOW with a ULONG carries the size the caller needs. */
    if (Status == STATUS_BUFFER_OVERFLOW && IoStatusBlock.Information == sizeof(ULONG) &&
        Out != NULL && OutLength >= sizeof(ULONG))
    {
        if (BytesReturned != NULL)
            *BytesReturned = *(PULONG)Out;
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

    return StatusToHResult(Status);
}

static
BOOL
NameOk(_In_opt_ LPCWSTR Name,
       _In_ BOOL Required)
{
    SIZE_T Length;

    if (Name == NULL)
        return !Required;

    Length = wcslen(Name);
    return (Length != 0 || !Required) && Length <= FLTLIB_MAX_NAME;
}

static
PFLTLIB_OBJECT
NewObject(_In_ ULONG Kind,
          _In_opt_ LPCWSTR Filter,
          _In_opt_ LPCWSTR Volume,
          _In_opt_ LPCWSTR Instance)
{
    LPCWSTR Source[3] = { Filter, Volume, Instance };
    PFLTLIB_OBJECT Object;
    ULONG i;

    Object = RtlAllocateHeap(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Object));
    if (Object == NULL)
        return NULL;

    Object->Signature = FLTLIB_SIGNATURE;
    Object->Kind = Kind;

    for (i = 0; i < 3; i++)
    {
        SIZE_T Size;

        if (Source[i] == NULL)
            continue;

        Size = (wcslen(Source[i]) + 1) * sizeof(WCHAR);
        Object->Names[i] = RtlAllocateHeap(GetProcessHeap(), 0, Size);
        if (Object->Names[i] == NULL)
        {
            while (i-- > 0)
                RtlFreeHeap(GetProcessHeap(), 0, Object->Names[i]);
            RtlFreeHeap(GetProcessHeap(), 0, Object);
            return NULL;
        }
        RtlCopyMemory(Object->Names[i], Source[i], Size);
    }

    return Object;
}

static
HRESULT
FreeObject(_In_opt_ PVOID Handle)
{
    PFLTLIB_OBJECT Object = Handle;
    ULONG i;

    if (Object == NULL || Object == INVALID_HANDLE_VALUE || Object->Signature != FLTLIB_SIGNATURE)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    Object->Signature = 0;
    for (i = 0; i < 3; i++)
    {
        if (Object->Names[i] != NULL)
            RtlFreeHeap(GetProcessHeap(), 0, Object->Names[i]);
    }
    RtlFreeHeap(GetProcessHeap(), 0, Object);
    return S_OK;
}

static
PFLTLIB_OBJECT
CheckObject(_In_opt_ PVOID Handle)
{
    PFLTLIB_OBJECT Object = Handle;

    if (Object == NULL || Object == INVALID_HANDLE_VALUE || Object->Signature != FLTLIB_SIGNATURE)
        return NULL;
    return Object;
}

/* Issue one query described by the object's kind and names. */
static
HRESULT
Query(_In_ ULONG IoControlCode,
      _In_ ULONG Kind,
      _In_ ULONG Class,
      _In_ ULONG Index,
      _In_opt_ PWSTR *Names,
      _Out_writes_bytes_to_(BufferSize, *BytesReturned) PVOID Buffer,
      _In_ ULONG BufferSize,
      _Out_ PULONG BytesReturned)
{
    PFLT_QUERY_REQUEST Request;
    ULONG Lengths[3] = { 0, 0, 0 };
    ULONG Total, i;
    PUCHAR Cursor;
    HRESULT hr;

    *BytesReturned = 0;
    if (Buffer == NULL && BufferSize != 0)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    Total = FIELD_OFFSET(FLT_QUERY_REQUEST, Strings);
    for (i = 0; i < 3; i++)
    {
        if (Names != NULL && Names[i] != NULL)
            Lengths[i] = (ULONG)(wcslen(Names[i]) * sizeof(WCHAR));
        Total += Lengths[i];
    }

    Request = RtlAllocateHeap(GetProcessHeap(), HEAP_ZERO_MEMORY, Total);
    if (Request == NULL)
        return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);

    Request->Kind = Kind;
    Request->InformationClass = Class;
    Request->Index = Index;
    Request->FilterLength = (USHORT)Lengths[0];
    Request->VolumeLength = (USHORT)Lengths[1];
    Request->InstanceLength = (USHORT)Lengths[2];

    Cursor = (PUCHAR)Request->Strings;
    for (i = 0; i < 3; i++)
    {
        if (Lengths[i] != 0)
            RtlCopyMemory(Cursor, Names[i], Lengths[i]);
        Cursor += Lengths[i];
    }

    hr = DeviceIoctl(GENERIC_READ, IoControlCode, Request, Total, Buffer, BufferSize, BytesReturned);
    RtlFreeHeap(GetProcessHeap(), 0, Request);
    return hr;
}

static
HRESULT
FindFirst(_In_ ULONG Kind,
          _In_opt_ LPCWSTR Filter,
          _In_opt_ LPCWSTR Volume,
          _In_ ULONG Class,
          _Out_writes_bytes_to_(BufferSize, *BytesReturned) LPVOID Buffer,
          _In_ DWORD BufferSize,
          _Out_ LPDWORD BytesReturned,
          _Out_ PHANDLE FindHandle)
{
    PFLTLIB_OBJECT Object;
    HRESULT hr;

    *FindHandle = INVALID_HANDLE_VALUE;
    *BytesReturned = 0;

    Object = NewObject(Kind, Filter, Volume, NULL);
    if (Object == NULL)
        return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);

    hr = Query(IOCTL_FILTER_FIND_FIRST, Kind, Class, 0, Object->Names, Buffer, BufferSize, BytesReturned);
    if (FAILED(hr))
    {
        FreeObject(Object);
        return hr;
    }

    Object->Index = 1;
    *FindHandle = Object;
    return S_OK;
}

static
HRESULT
FindNext(_In_ HANDLE FindHandle,
         _In_ ULONG Kind,
         _In_ ULONG Class,
         _Out_writes_bytes_to_(BufferSize, *BytesReturned) LPVOID Buffer,
         _In_ DWORD BufferSize,
         _Out_ LPDWORD BytesReturned)
{
    PFLTLIB_OBJECT Object = CheckObject(FindHandle);
    HRESULT hr;

    *BytesReturned = 0;
    if (Object == NULL || Object->Kind != Kind)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    hr = Query(IOCTL_FILTER_FIND_NEXT, Kind, Class, Object->Index, Object->Names, Buffer, BufferSize, BytesReturned);
    if (SUCCEEDED(hr))
        Object->Index++;
    return hr;
}

static
HRESULT
Validate(_In_ ULONG Kind,
         _In_ ULONG Class,
         _In_opt_ PWSTR *Names)
{
    UCHAR Buffer[1024];
    ULONG Returned;
    HRESULT hr;

    hr = Query(IOCTL_FILTER_GET_INFO, Kind, Class, 0, Names, Buffer, sizeof(Buffer), &Returned);
    if (hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
        hr = S_OK;
    return hr;
}

_Must_inspect_result_
HRESULT
WINAPI
FilterCreate(_In_ LPCWSTR lpFilterName,
             _Outptr_ HFILTER *hFilter)
{
    PFLTLIB_OBJECT Object;
    HRESULT hr;

    if (hFilter == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    *hFilter = INVALID_HANDLE_VALUE;
    if (!NameOk(lpFilterName, TRUE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    Object = NewObject(FltQueryKindFilter, lpFilterName, NULL, NULL);
    if (Object == NULL)
        return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);

    hr = Validate(FltQueryKindFilter, FilterFullInformation, Object->Names);
    if (FAILED(hr))
    {
        FreeObject(Object);
        return hr;
    }

    *hFilter = Object;
    return S_OK;
}

HRESULT
WINAPI
FilterClose(_In_ HFILTER hFilter)
{
    return FreeObject(hFilter);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterInstanceCreate(_In_ LPCWSTR lpFilterName,
                     _In_ LPCWSTR lpVolumeName,
                     _In_opt_ LPCWSTR lpInstanceName,
                     _Outptr_ HFILTER_INSTANCE *hInstance)
{
    PFLTLIB_OBJECT Object;
    HRESULT hr;

    if (hInstance == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    *hInstance = INVALID_HANDLE_VALUE;
    if (!NameOk(lpFilterName, TRUE) || !NameOk(lpVolumeName, TRUE) || !NameOk(lpInstanceName, FALSE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    Object = NewObject(FltQueryKindInstance, lpFilterName, lpVolumeName, lpInstanceName);
    if (Object == NULL)
        return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);

    hr = Validate(FltQueryKindInstance, InstanceBasicInformation, Object->Names);
    if (FAILED(hr))
    {
        FreeObject(Object);
        return hr;
    }

    *hInstance = Object;
    return S_OK;
}

HRESULT
WINAPI
FilterInstanceClose(_In_ HFILTER_INSTANCE hInstance)
{
    return FreeObject(hInstance);
}

static
HRESULT
AttachDetach(_In_ BOOL Attach,
             _In_ LPCWSTR lpFilterName,
             _In_ LPCWSTR lpVolumeName,
             _In_opt_ LPCWSTR lpAltitude,
             _In_opt_ LPCWSTR lpInstanceName,
             _In_ DWORD dwCreatedInstanceNameLength,
             _Out_writes_bytes_opt_(dwCreatedInstanceNameLength) LPWSTR lpCreatedInstanceName)
{
    LPCWSTR Source[4] = { lpFilterName, lpVolumeName, lpInstanceName, lpAltitude };
    PFLT_ATTACH_REQUEST Request;
    ULONG Lengths[4] = { 0, 0, 0, 0 };
    ULONG Total, i;
    PUCHAR Cursor;
    HRESULT hr;

    if (!NameOk(lpFilterName, TRUE) || !NameOk(lpVolumeName, TRUE) ||
        !NameOk(lpInstanceName, FALSE) || !NameOk(lpAltitude, FALSE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    Total = FIELD_OFFSET(FLT_ATTACH_REQUEST, Strings);
    for (i = 0; i < 4; i++)
    {
        if (Source[i] != NULL)
            Lengths[i] = (ULONG)(wcslen(Source[i]) * sizeof(WCHAR));
        Total += Lengths[i];
    }

    Request = RtlAllocateHeap(GetProcessHeap(), HEAP_ZERO_MEMORY, Total);
    if (Request == NULL)
        return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);

    Request->FilterLength = (USHORT)Lengths[0];
    Request->VolumeLength = (USHORT)Lengths[1];
    Request->InstanceLength = (USHORT)Lengths[2];
    Request->AltitudeLength = (USHORT)Lengths[3];

    Cursor = (PUCHAR)Request->Strings;
    for (i = 0; i < 4; i++)
    {
        if (Lengths[i] != 0)
            RtlCopyMemory(Cursor, Source[i], Lengths[i]);
        Cursor += Lengths[i];
    }

    hr = DeviceIoctl(GENERIC_WRITE,
                     Attach ? IOCTL_FILTER_ATTATCH : IOCTL_FILTER_DETATCH,
                     Request, Total, NULL, 0, NULL);
    RtlFreeHeap(GetProcessHeap(), 0, Request);

    if (SUCCEEDED(hr) && Attach && lpCreatedInstanceName != NULL && dwCreatedInstanceNameLength != 0)
    {
        PWSTR Names[3] = { (PWSTR)lpFilterName, (PWSTR)lpVolumeName, (PWSTR)lpInstanceName };
        UCHAR Buffer[1024];
        PINSTANCE_BASIC_INFORMATION Basic = (PINSTANCE_BASIC_INFORMATION)Buffer;
        ULONG Returned;

        hr = Query(IOCTL_FILTER_GET_INFO, FltQueryKindInstance, InstanceBasicInformation, 0,
                   Names, Buffer, sizeof(Buffer), &Returned);
        if (SUCCEEDED(hr))
        {
            if (Basic->InstanceNameLength + sizeof(WCHAR) > dwCreatedInstanceNameLength)
            {
                hr = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            }
            else
            {
                RtlCopyMemory(lpCreatedInstanceName,
                              Buffer + Basic->InstanceNameBufferOffset,
                              Basic->InstanceNameLength);
                lpCreatedInstanceName[Basic->InstanceNameLength / sizeof(WCHAR)] = UNICODE_NULL;
            }
        }
    }

    return hr;
}

_Must_inspect_result_
HRESULT
WINAPI
FilterAttach(_In_ LPCWSTR lpFilterName,
             _In_ LPCWSTR lpVolumeName,
             _In_opt_ LPCWSTR lpInstanceName,
             _In_opt_ DWORD dwCreatedInstanceNameLength,
             _Out_writes_bytes_opt_(dwCreatedInstanceNameLength) LPWSTR lpCreatedInstanceName)
{
    return AttachDetach(TRUE, lpFilterName, lpVolumeName, NULL, lpInstanceName,
                        dwCreatedInstanceNameLength, lpCreatedInstanceName);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterAttachAtAltitude(_In_ LPCWSTR lpFilterName,
                       _In_ LPCWSTR lpVolumeName,
                       _In_ LPCWSTR lpAltitude,
                       _In_opt_ LPCWSTR lpInstanceName,
                       _In_opt_ DWORD dwCreatedInstanceNameLength,
                       _Out_writes_bytes_opt_(dwCreatedInstanceNameLength) LPWSTR lpCreatedInstanceName)
{
    if (!NameOk(lpAltitude, TRUE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return AttachDetach(TRUE, lpFilterName, lpVolumeName, lpAltitude, lpInstanceName,
                        dwCreatedInstanceNameLength, lpCreatedInstanceName);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterDetach(_In_ LPCWSTR lpFilterName,
             _In_ LPCWSTR lpVolumeName,
             _In_opt_ LPCWSTR lpInstanceName)
{
    return AttachDetach(FALSE, lpFilterName, lpVolumeName, NULL, lpInstanceName, 0, NULL);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterFindFirst(_In_ FILTER_INFORMATION_CLASS dwInformationClass,
                _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                _In_ DWORD dwBufferSize,
                _Out_ LPDWORD lpBytesReturned,
                _Out_ LPHANDLE lpFilterFind)
{
    if (lpBytesReturned == NULL || lpFilterFind == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindFirst(FltQueryKindFilter, NULL, NULL, dwInformationClass,
                     lpBuffer, dwBufferSize, lpBytesReturned, lpFilterFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterFindNext(_In_ HANDLE hFilterFind,
               _In_ FILTER_INFORMATION_CLASS dwInformationClass,
               _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
               _In_ DWORD dwBufferSize,
               _Out_ LPDWORD lpBytesReturned)
{
    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindNext(hFilterFind, FltQueryKindFilter, dwInformationClass, lpBuffer, dwBufferSize, lpBytesReturned);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterFindClose(_In_ HANDLE hFilterFind)
{
    return FreeObject(hFilterFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterVolumeFindFirst(_In_ FILTER_VOLUME_INFORMATION_CLASS dwInformationClass,
                      _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                      _In_ DWORD dwBufferSize,
                      _Out_ LPDWORD lpBytesReturned,
                      _Out_ PHANDLE lpVolumeFind)
{
    if (lpBytesReturned == NULL || lpVolumeFind == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindFirst(FltQueryKindVolume, NULL, NULL, dwInformationClass,
                     lpBuffer, dwBufferSize, lpBytesReturned, lpVolumeFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterVolumeFindNext(_In_ HANDLE hVolumeFind,
                     _In_ FILTER_VOLUME_INFORMATION_CLASS dwInformationClass,
                     _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                     _In_ DWORD dwBufferSize,
                     _Out_ LPDWORD lpBytesReturned)
{
    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindNext(hVolumeFind, FltQueryKindVolume, dwInformationClass, lpBuffer, dwBufferSize, lpBytesReturned);
}

HRESULT
WINAPI
FilterVolumeFindClose(_In_ HANDLE hVolumeFind)
{
    return FreeObject(hVolumeFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterInstanceFindFirst(_In_ LPCWSTR lpFilterName,
                        _In_ INSTANCE_INFORMATION_CLASS dwInformationClass,
                        _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                        _In_ DWORD dwBufferSize,
                        _Out_ LPDWORD lpBytesReturned,
                        _Out_ LPHANDLE lpFilterInstanceFind)
{
    if (lpBytesReturned == NULL || lpFilterInstanceFind == NULL || !NameOk(lpFilterName, TRUE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindFirst(FltQueryKindFilterInstance, lpFilterName, NULL, dwInformationClass,
                     lpBuffer, dwBufferSize, lpBytesReturned, lpFilterInstanceFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterInstanceFindNext(_In_ HANDLE hFilterInstanceFind,
                       _In_ INSTANCE_INFORMATION_CLASS dwInformationClass,
                       _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                       _In_ DWORD dwBufferSize,
                       _Out_ LPDWORD lpBytesReturned)
{
    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindNext(hFilterInstanceFind, FltQueryKindFilterInstance, dwInformationClass,
                    lpBuffer, dwBufferSize, lpBytesReturned);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterInstanceFindClose(_In_ HANDLE hFilterInstanceFind)
{
    return FreeObject(hFilterInstanceFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterVolumeInstanceFindFirst(_In_ LPCWSTR lpVolumeName,
                              _In_ INSTANCE_INFORMATION_CLASS dwInformationClass,
                              _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                              _In_ DWORD dwBufferSize,
                              _Out_ LPDWORD lpBytesReturned,
                              _Out_ LPHANDLE lpVolumeInstanceFind)
{
    if (lpBytesReturned == NULL || lpVolumeInstanceFind == NULL || !NameOk(lpVolumeName, TRUE))
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindFirst(FltQueryKindVolumeInstance, NULL, lpVolumeName, dwInformationClass,
                     lpBuffer, dwBufferSize, lpBytesReturned, lpVolumeInstanceFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterVolumeInstanceFindNext(_In_ HANDLE hVolumeInstanceFind,
                             _In_ INSTANCE_INFORMATION_CLASS dwInformationClass,
                             _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                             _In_ DWORD dwBufferSize,
                             _Out_ LPDWORD lpBytesReturned)
{
    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    return FindNext(hVolumeInstanceFind, FltQueryKindVolumeInstance, dwInformationClass,
                    lpBuffer, dwBufferSize, lpBytesReturned);
}

HRESULT
WINAPI
FilterVolumeInstanceFindClose(_In_ HANDLE hVolumeInstanceFind)
{
    return FreeObject(hVolumeInstanceFind);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterGetInformation(_In_ HFILTER hFilter,
                     _In_ FILTER_INFORMATION_CLASS dwInformationClass,
                     _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                     _In_ DWORD dwBufferSize,
                     _Out_ LPDWORD lpBytesReturned)
{
    PFLTLIB_OBJECT Object = CheckObject(hFilter);

    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    if (Object == NULL || Object->Kind != FltQueryKindFilter)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    return Query(IOCTL_FILTER_GET_INFO, FltQueryKindFilter, dwInformationClass, 0,
                 Object->Names, lpBuffer, dwBufferSize, lpBytesReturned);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterInstanceGetInformation(_In_ HFILTER_INSTANCE hInstance,
                             _In_ INSTANCE_INFORMATION_CLASS dwInformationClass,
                             _Out_writes_bytes_to_(dwBufferSize, *lpBytesReturned) LPVOID lpBuffer,
                             _In_ DWORD dwBufferSize,
                             _Out_ LPDWORD lpBytesReturned)
{
    PFLTLIB_OBJECT Object = CheckObject(hInstance);

    if (lpBytesReturned == NULL)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    if (Object == NULL || Object->Kind != FltQueryKindInstance)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    return Query(IOCTL_FILTER_GET_INFO, FltQueryKindInstance, dwInformationClass, 0,
                 Object->Names, lpBuffer, dwBufferSize, lpBytesReturned);
}

_Must_inspect_result_
HRESULT
WINAPI
FilterGetDosName(_In_ LPCWSTR lpVolumeName,
                 _Out_writes_(dwDosNameBufferSize) LPWSTR lpDosName,
                 _In_ DWORD dwDosNameBufferSize)
{
    WCHAR Drive[3] = L"A:";
    WCHAR Target[MAX_PATH];
    UNICODE_STRING Wanted;
    SIZE_T Length;

    if (!NameOk(lpVolumeName, TRUE) || lpDosName == NULL || dwDosNameBufferSize == 0)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    RtlInitUnicodeString(&Wanted, lpVolumeName);

    for (; Drive[0] <= L'Z'; Drive[0]++)
    {
        UNICODE_STRING Found;

        if (QueryDosDeviceW(Drive, Target, RTL_NUMBER_OF(Target)) == 0)
            continue;

        RtlInitUnicodeString(&Found, Target);
        if (!RtlEqualUnicodeString(&Wanted, &Found, TRUE))
            continue;

        Length = wcslen(Drive);
        if (Length + 1 > dwDosNameBufferSize)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        RtlCopyMemory(lpDosName, Drive, (Length + 1) * sizeof(WCHAR));
        return S_OK;
    }

    lpDosName[0] = UNICODE_NULL;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}
