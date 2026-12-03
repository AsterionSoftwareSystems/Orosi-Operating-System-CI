/*
 * PROJECT:     LiberNT user-account-control file virtualization filter
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     File virtualization minifilter: for a virtualization-enabled
 *              token, a write denied under a protected root is redirected to
 *              the per-user virtual store and reads merge the store over the
 *              original. This commit registers the filter and its callback
 *              surface; the eligibility gate, protected-root classifier, store
 *              resolver, write redirection and read merge land in later commits.
 */

#include "luafv.h"

#define NDEBUG
#include <debug.h>

PFLT_FILTER gLuafvFilter = NULL;

static
VOID
FLTAPI
LuafvStreamContextCleanup(
    _In_ PFLT_CONTEXT Context,
    _In_ FLT_CONTEXT_TYPE ContextType)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(ContextType);
}

static
NTSTATUS
FLTAPI
LuafvInstanceSetup(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_SETUP_FLAGS Flags,
    _In_ DEVICE_TYPE VolumeDeviceType,
    _In_ FLT_FILESYSTEM_TYPE VolumeFilesystemType)
{
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(VolumeFilesystemType);

    /* Only local disk filesystems host a virtual store. */
    if (VolumeDeviceType != FILE_DEVICE_DISK_FILE_SYSTEM)
        return STATUS_FLT_DO_NOT_ATTACH;

    return STATUS_SUCCESS;
}

static
NTSTATUS
FLTAPI
LuafvInstanceQueryTeardown(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_QUERY_TEARDOWN_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(Flags);
    return STATUS_SUCCESS;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreCreate(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);

    /* Pass-through until the eligibility gate and redirect land. */
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreRead(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreWrite(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreSetInformation(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreDirectoryControl(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static CONST FLT_OPERATION_REGISTRATION LuafvOperations[] =
{
    { IRP_MJ_CREATE, 0, LuafvPreCreate, NULL },
    { IRP_MJ_READ, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreRead, NULL },
    { IRP_MJ_WRITE, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreWrite, NULL },
    { IRP_MJ_SET_INFORMATION, 0, LuafvPreSetInformation, NULL },
    { IRP_MJ_DIRECTORY_CONTROL, 0, LuafvPreDirectoryControl, NULL },
    { IRP_MJ_OPERATION_END }
};

static CONST FLT_CONTEXT_REGISTRATION LuafvContexts[] =
{
    { FLT_STREAM_CONTEXT, 0, LuafvStreamContextCleanup, sizeof(LUAFV_STREAM_CONTEXT), LUAFV_POOL_TAG },
    { FLT_CONTEXT_END }
};

static NTSTATUS FLTAPI LuafvUnload(_In_ FLT_FILTER_UNLOAD_FLAGS Flags);

static CONST FLT_REGISTRATION LuafvRegistration =
{
    sizeof(FLT_REGISTRATION),
    FLT_REGISTRATION_VERSION,
    0,
    LuafvContexts,
    LuafvOperations,
    LuafvUnload,
    LuafvInstanceSetup,
    LuafvInstanceQueryTeardown,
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
NTSTATUS
FLTAPI
LuafvUnload(
    _In_ FLT_FILTER_UNLOAD_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(Flags);

    if (gLuafvFilter != NULL)
    {
        FltUnregisterFilter(gLuafvFilter);
        gLuafvFilter = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    Status = FltRegisterFilter(DriverObject, &LuafvRegistration, &gLuafvFilter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = FltStartFiltering(gLuafvFilter);
    if (!NT_SUCCESS(Status))
    {
        FltUnregisterFilter(gLuafvFilter);
        gLuafvFilter = NULL;
    }
    return Status;
}
