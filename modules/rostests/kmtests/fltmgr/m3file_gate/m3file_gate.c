/*
 * PROJECT:     LiberNT kernel-mode tests - M3 file behaviour gate
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Exercise the minimum luafv-style minifilter contract.
 */

#include <ntifs.h>
#include <fltkernel.h>

#define KMT_DEFINE_TEST_FUNCTIONS
#include <kmt_test.h>

#define NDEBUG
#include <debug.h>

#include <kmt_public.h>

#include "m3file_gate.h"

#define M3FILE_GATE_TAG 'g3mM'

typedef struct _M3FILE_STREAM_CONTEXT
{
    ULONG Magic;
} M3FILE_STREAM_CONTEXT, *PM3FILE_STREAM_CONTEXT;

#define M3FILE_STREAM_MAGIC 0x4D334653

static PFLT_FILTER Filter;
static PDRIVER_OBJECT DriverObject;
static LONG Started;
static LONG Attached;
static LONG SeenNtfs;
static LONG SeenFat;
static LONG PreCreate;
static LONG PostCreate;
static LONG Redirected;
static LONG NameQueried;
static LONG PreRead;
static LONG PostRead;
static LONG PreWrite;
static LONG PostWrite;
static LONG PreSetInformation;
static LONG PreQueryDirectory;
static LONG PreCleanup;
static LONG PreClose;
static LONG StreamContexts;
static LONG StreamContextCleanups;

static NTSTATUS
TestMessageHandler(
    IN PDEVICE_OBJECT DeviceObject,
    IN ULONG ControlCode,
    IN PVOID Buffer OPTIONAL,
    IN SIZE_T InLength,
    IN OUT PSIZE_T OutLength);

static
BOOLEAN
IsSuffix(
    _In_ PCUNICODE_STRING Name,
    _In_ PCWSTR Suffix)
{
    UNICODE_STRING Tail;
    UNICODE_STRING End;

    RtlInitUnicodeString(&Tail, Suffix);
    if (Name == NULL || Name->Length < Tail.Length)
        return FALSE;

    End.Length = End.MaximumLength = Tail.Length;
    End.Buffer = (PWCH)((PUCHAR)Name->Buffer + Name->Length - Tail.Length);
    return RtlEqualUnicodeString(&End, &Tail, TRUE);
}

static
VOID
FLTAPI
StreamContextCleanup(
    _In_ PFLT_CONTEXT Context,
    _In_ FLT_CONTEXT_TYPE ContextType)
{
    PM3FILE_STREAM_CONTEXT Stream;

    UNREFERENCED_PARAMETER(ContextType);
    Stream = (PM3FILE_STREAM_CONTEXT)Context;
    if (Stream->Magic == M3FILE_STREAM_MAGIC)
        InterlockedIncrement(&StreamContextCleanups);
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreCreate(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    PFLT_FILE_NAME_INFORMATION NameInformation = NULL;
    UNICODE_STRING Target;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);

    InterlockedIncrement(&PreCreate);
    Status = FltGetFileNameInformation(Data,
                                       FLT_FILE_NAME_NORMALIZED |
                                       FLT_FILE_NAME_QUERY_DEFAULT,
                                       &NameInformation);
    if (NT_SUCCESS(Status))
    {
        InterlockedIncrement(&NameQueried);
        FltParseFileNameInformation(NameInformation);
        if (IsSuffix(&NameInformation->Name,
                     L"\\Program Files\\M3FileGate\\m3file-gate.txt") &&
            Data->Iopb->TargetFileObject != NULL &&
            !(Data->Iopb->Parameters.Create.Options & FILE_OPEN_BY_FILE_ID))
        {
            RtlInitUnicodeString(&Target, M3FILE_GATE_STORE_PATH);
            Status = IoReplaceFileObjectName(Data->Iopb->TargetFileObject,
                                             Target.Buffer,
                                             Target.Length);
            if (NT_SUCCESS(Status))
            {
                InterlockedIncrement(&Redirected);
                Data->IoStatus.Status = STATUS_REPARSE;
                Data->IoStatus.Information = IO_REPARSE;
                FltReleaseFileNameInformation(NameInformation);
                return FLT_PREOP_COMPLETE;
            }
        }
        FltReleaseFileNameInformation(NameInformation);
    }

    return FLT_PREOP_SUCCESS_WITH_CALLBACK;
}

static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
PostCreate(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    PFLT_CONTEXT Context = NULL;
    PFLT_CONTEXT OldContext = NULL;
    PM3FILE_STREAM_CONTEXT Stream;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(CompletionContext);
    UNREFERENCED_PARAMETER(Flags);

    InterlockedIncrement(&PostCreate);
    if (!NT_SUCCESS(Data->IoStatus.Status) || FltObjects->FileObject == NULL)
        return FLT_POSTOP_FINISHED_PROCESSING;

    Status = FltAllocateContext(Filter,
                                FLT_STREAM_CONTEXT,
                                sizeof(M3FILE_STREAM_CONTEXT),
                                NonPagedPool,
                                &Context);
    if (!NT_SUCCESS(Status))
        return FLT_POSTOP_FINISHED_PROCESSING;

    Stream = (PM3FILE_STREAM_CONTEXT)Context;
    Stream->Magic = M3FILE_STREAM_MAGIC;
    Status = FltSetStreamContext(FltObjects->Instance,
                                 FltObjects->FileObject,
                                 FLT_SET_CONTEXT_KEEP_IF_EXISTS,
                                 Context,
                                 &OldContext);
    if (NT_SUCCESS(Status))
        InterlockedIncrement(&StreamContexts);
    if (OldContext != NULL)
        FltReleaseContext(OldContext);
    FltReleaseContext(Context);
    return FLT_POSTOP_FINISHED_PROCESSING;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreRead(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreRead);
    return FLT_PREOP_SUCCESS_WITH_CALLBACK;
}

static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
PostRead(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    UNREFERENCED_PARAMETER(Flags);
    InterlockedIncrement(&PostRead);
    return FLT_POSTOP_FINISHED_PROCESSING;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreWrite(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreWrite);
    return FLT_PREOP_SUCCESS_WITH_CALLBACK;
}

static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
PostWrite(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    UNREFERENCED_PARAMETER(Flags);
    InterlockedIncrement(&PostWrite);
    return FLT_POSTOP_FINISHED_PROCESSING;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreSetInformation(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreSetInformation);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreQueryDirectory(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreQueryDirectory);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreCleanup(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreCleanup);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
PreClose(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    InterlockedIncrement(&PreClose);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
NTSTATUS
FLTAPI
InstanceSetup(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_SETUP_FLAGS Flags,
    _In_ DEVICE_TYPE VolumeDeviceType,
    _In_ FLT_FILESYSTEM_TYPE VolumeFilesystemType)
{
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(Flags);

    if (VolumeDeviceType != FILE_DEVICE_DISK_FILE_SYSTEM)
        return STATUS_FLT_DO_NOT_ATTACH;
    if (VolumeFilesystemType == FLT_FSTYPE_NTFS)
        InterlockedIncrement(&SeenNtfs);
    if (VolumeFilesystemType == FLT_FSTYPE_FAT)
        InterlockedIncrement(&SeenFat);
    InterlockedIncrement(&Attached);
    return STATUS_SUCCESS;
}

static CONST FLT_OPERATION_REGISTRATION Operations[] =
{
    { IRP_MJ_CREATE, 0, PreCreate, PostCreate },
    { IRP_MJ_READ, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, PreRead, PostRead },
    { IRP_MJ_WRITE, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, PreWrite, PostWrite },
    { IRP_MJ_SET_INFORMATION, 0, PreSetInformation, NULL },
    { IRP_MJ_QUERY_DIRECTORY, 0, PreQueryDirectory, NULL },
    { IRP_MJ_CLEANUP, 0, PreCleanup, NULL },
    { IRP_MJ_CLOSE, 0, PreClose, NULL },
    { IRP_MJ_OPERATION_END }
};

static CONST FLT_CONTEXT_REGISTRATION Contexts[] =
{
    { FLT_STREAM_CONTEXT, 0, StreamContextCleanup, sizeof(M3FILE_STREAM_CONTEXT), M3FILE_GATE_TAG },
    { FLT_CONTEXT_END }
};

static CONST FLT_REGISTRATION Registration =
{
    sizeof(FLT_REGISTRATION),
    FLT_REGISTRATION_VERSION,
    FLTFL_REGISTRATION_DO_NOT_SUPPORT_SERVICE_STOP,
    Contexts,
    Operations,
    NULL,
    InstanceSetup,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
#if FLT_MGR_LONGHORN
    NULL,
    NULL,
#endif
};

static
VOID
ResetCounts(VOID)
{
    InterlockedExchange(&Attached, 0);
    InterlockedExchange(&SeenNtfs, 0);
    InterlockedExchange(&SeenFat, 0);
    InterlockedExchange(&PreCreate, 0);
    InterlockedExchange(&PostCreate, 0);
    InterlockedExchange(&Redirected, 0);
    InterlockedExchange(&NameQueried, 0);
    InterlockedExchange(&PreRead, 0);
    InterlockedExchange(&PostRead, 0);
    InterlockedExchange(&PreWrite, 0);
    InterlockedExchange(&PostWrite, 0);
    InterlockedExchange(&PreSetInformation, 0);
    InterlockedExchange(&PreQueryDirectory, 0);
    InterlockedExchange(&PreCleanup, 0);
    InterlockedExchange(&PreClose, 0);
    InterlockedExchange(&StreamContexts, 0);
    InterlockedExchange(&StreamContextCleanups, 0);
}

static
VOID
StartFilter(VOID)
{
    NTSTATUS Status;

    ResetCounts();
    Status = FltRegisterFilter(DriverObject, &Registration, &Filter);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    Status = FltStartFiltering(Filter);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        FltUnregisterFilter(Filter);
        Filter = NULL;
        return;
    }
    InterlockedExchange(&Started, 1);
}

static
VOID
StopFilter(VOID)
{
    if (Filter != NULL)
    {
        FltUnregisterFilter(Filter);
        Filter = NULL;
    }
    InterlockedExchange(&Started, 0);
}

static
VOID
CheckFilter(VOID)
{
    ok(Started != 0, "filter was not started\n");
    ok(Attached > 0, "filter did not attach to a disk filesystem\n");
    ok(PreCreate > 0 && PostCreate > 0, "create callbacks did not run\n");
    ok(NameQueried > 0, "normalized name query did not run\n");
    ok(Redirected > 0, "STATUS_REPARSE redirection did not run\n");
    ok(PreWrite > 0 && PostWrite > 0, "write callbacks did not run\n");
    ok(PreRead > 0 && PostRead > 0, "read callbacks did not run\n");
    ok(PreSetInformation > 0, "set-information callback did not run\n");
    ok(PreQueryDirectory > 0, "query-directory callback did not run\n");
    ok(PreCleanup > 0 && PreClose > 0, "cleanup/close callbacks did not run\n");
    ok(StreamContexts > 0, "stream context was not attached\n");
}

NTSTATUS
TestEntry(
    IN PDRIVER_OBJECT Object,
    IN PCUNICODE_STRING RegistryPath,
    OUT PCWSTR *DeviceName,
    IN OUT INT *Flags)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    UNREFERENCED_PARAMETER(Flags);
    DriverObject = Object;
    *DeviceName = L"M3FileGate";
    KmtRegisterMessageHandler(IOCTL_M3FILE_GATE_START, NULL, TestMessageHandler);
    KmtRegisterMessageHandler(IOCTL_M3FILE_GATE_CHECK, NULL, TestMessageHandler);
    KmtRegisterMessageHandler(IOCTL_M3FILE_GATE_STOP, NULL, TestMessageHandler);
    return STATUS_SUCCESS;
}

VOID
TestUnload(IN PDRIVER_OBJECT Object)
{
    UNREFERENCED_PARAMETER(Object);
    StopFilter();
}

static
NTSTATUS
TestMessageHandler(
    IN PDEVICE_OBJECT DeviceObject,
    IN ULONG ControlCode,
    IN PVOID Buffer OPTIONAL,
    IN SIZE_T InLength,
    IN OUT PSIZE_T OutLength)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(InLength);
    UNREFERENCED_PARAMETER(OutLength);

    switch (ControlCode)
    {
        case IOCTL_M3FILE_GATE_START:
            StartFilter();
            return STATUS_SUCCESS;
        case IOCTL_M3FILE_GATE_CHECK:
            CheckFilter();
            return STATUS_SUCCESS;
        case IOCTL_M3FILE_GATE_STOP:
            StopFilter();
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
    }
}
