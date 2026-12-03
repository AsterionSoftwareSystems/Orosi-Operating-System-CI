/*
 * PROJECT:     LiberNT Filter Manager
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver entry and control device
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "fltmgr.h"
#include <wdmsec.h>

#define NDEBUG
#include <debug.h>

DRIVER_INITIALIZE DriverEntry;

FLTP_GLOBALS FltGlobals;

static
NTSTATUS
FltpCreateNamedDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PCWSTR DeviceName,
    _In_ PCWSTR LinkName,
    _In_ BOOLEAN AdminOnly,
    _Out_ PDEVICE_OBJECT *DeviceObject)
{
    UNICODE_STRING Name, Link;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, DeviceName);
    if (AdminOnly)
    {
        Status = IoCreateDeviceSecure(DriverObject,
                                      0,
                                      &Name,
                                      FILE_DEVICE_DISK_FILE_SYSTEM,
                                      FILE_DEVICE_SECURE_OPEN,
                                      FALSE,
                                      &SDDL_DEVOBJ_SYS_ALL_ADM_ALL,
                                      NULL,
                                      DeviceObject);
    }
    else
    {
        Status = IoCreateDevice(DriverObject,
                                0,
                                &Name,
                                FILE_DEVICE_DISK_FILE_SYSTEM,
                                FILE_DEVICE_SECURE_OPEN,
                                FALSE,
                                DeviceObject);
    }
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlInitUnicodeString(&Link, LinkName);
    Status = IoCreateSymbolicLink(&Link, &Name);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(*DeviceObject);
        *DeviceObject = NULL;
        return Status;
    }

    (*DeviceObject)->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static
NTSTATUS
FltpLoadUnload(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ BOOLEAN Load)
{
    PFILTER_NAME Input = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    UNICODE_STRING Name;

    if (Input == NULL ||
        InputLength < FIELD_OFFSET(FILTER_NAME, FilterName) ||
        Input->Length == 0 ||
        (Input->Length & 1) ||
        InputLength < FIELD_OFFSET(FILTER_NAME, FilterName) + (ULONG)Input->Length)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!SeSinglePrivilegeCheck(SeExports->SeLoadDriverPrivilege, Irp->RequestorMode))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    Name.Buffer = Input->FilterName;
    Name.Length = Name.MaximumLength = Input->Length;

    return Load ? FltLoadFilter(&Name) : FltUnloadFilter(&Name);
}

static
NTSTATUS
FltpSliceQuery(
    _In_ PFLT_QUERY_REQUEST Request,
    _In_ ULONG Length,
    _Out_writes_(3) UNICODE_STRING Names[3])
{
    ULONG Header = FIELD_OFFSET(FLT_QUERY_REQUEST, Strings);
    ULONG Total;
    PUCHAR Cursor;
    USHORT Lengths[3];
    ULONG Index;

    if (Length < Header)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Lengths[0] = Request->FilterLength;
    Lengths[1] = Request->VolumeLength;
    Lengths[2] = Request->InstanceLength;
    Total = Header;
    for (Index = 0; Index < 3; Index++)
    {
        if (Lengths[Index] & 1)
        {
            return STATUS_INVALID_PARAMETER;
        }
        Total += Lengths[Index];
    }
    if (Length < Total)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Cursor = (PUCHAR)Request + Header;
    for (Index = 0; Index < 3; Index++)
    {
        Names[Index].Buffer = Lengths[Index] ? (PWCHAR)Cursor : NULL;
        Names[Index].Length = Names[Index].MaximumLength = Lengths[Index];
        Cursor += Lengths[Index];
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
FltpQueryInstanceByName(
    _In_ PFLT_FILTER Filter,
    _In_ PFLT_VOLUME Volume,
    _In_opt_ PCUNICODE_STRING InstanceName,
    _In_ INSTANCE_INFORMATION_CLASS Class,
    _Out_writes_bytes_to_opt_(OutLength, *BytesReturned) PVOID Output,
    _In_ ULONG OutLength,
    _Out_ PULONG BytesReturned)
{
    PFLT_INSTANCE *Instances;
    ULONG Count = 0, Position;
    NTSTATUS Status;

    *BytesReturned = 0;

    Status = FltEnumerateInstances(Volume, Filter, NULL, 0, &Count);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    if (Count == 0)
    {
        return STATUS_FLT_INSTANCE_NOT_FOUND;
    }

    Count += 4;
    Instances = ExAllocatePoolWithTag(PagedPool, Count * sizeof(PFLT_INSTANCE), FLT_TAG_GENERAL);
    if (Instances == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = FltEnumerateInstances(Volume, Filter, Instances, Count, &Count);
    if (NT_SUCCESS(Status))
    {
        PFLT_INSTANCE Match = NULL;

        for (Position = 0; Position < Count; Position++)
        {
            if (InstanceName == NULL || InstanceName->Length == 0 ||
                RtlEqualUnicodeString(&Instances[Position]->Name, InstanceName, TRUE))
            {
                Match = Instances[Position];
                break;
            }
        }

        if (Match != NULL)
        {
            Status = FltGetInstanceInformation(Match, Class, Output, OutLength, BytesReturned);
        }
        else
        {
            Status = STATUS_FLT_INSTANCE_NOT_FOUND;
        }

        for (Position = 0; Position < Count; Position++)
        {
            ExReleaseRundownProtection(&Instances[Position]->Base.RundownRef);
        }
    }

    ExFreePoolWithTag(Instances, FLT_TAG_GENERAL);
    return Status;
}

static CONST ULONG FltpMaxClass[] =
{
    0,
    FilterAggregateStandardInformation,
    FilterVolumeStandardInformation,
    InstanceAggregateStandardInformation,
    InstanceAggregateStandardInformation,
    InstanceAggregateStandardInformation
};

static
NTSTATUS
FltpQuery(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ BOOLEAN ByName)
{
    ULONG InLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Output = Irp->AssociatedIrp.SystemBuffer;
    PFLT_QUERY_REQUEST Request;
    UNICODE_STRING Names[3];
    PFLT_FILTER Filter = NULL;
    PFLT_VOLUME Volume = NULL;
    NTSTATUS Status;
    ULONG Returned = 0;

    if (Output == NULL || InLength < FIELD_OFFSET(FLT_QUERY_REQUEST, Strings))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Buffered I/O shares one buffer for input and output, so work on a copy of the request. */
    Request = ExAllocatePoolWithTag(PagedPool, InLength, FLT_TAG_GENERAL);
    if (Request == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Request, Output, InLength);
    RtlZeroMemory(Output, OutLength);

    Status = FltpSliceQuery(Request, InLength, Names);
    if (!NT_SUCCESS(Status))
    {
        goto Done;
    }

    if (Request->Kind < FltQueryKindFilter || Request->Kind > FltQueryKindInstance ||
        Request->InformationClass > FltpMaxClass[Request->Kind])
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    switch (Request->Kind)
    {
        case FltQueryKindFilter:
            if (!ByName)
            {
                Status = FltEnumerateFilterInformation(Request->Index,
                                                       Request->InformationClass,
                                                       Output, OutLength, &Returned);
                break;
            }
            Status = FltGetFilterFromName(&Names[0], &Filter);
            if (NT_SUCCESS(Status))
            {
                Status = FltGetFilterInformation(Filter, Request->InformationClass,
                                                 Output, OutLength, &Returned);
            }
            break;

        case FltQueryKindVolume:
            if (!ByName)
            {
                Status = FltEnumerateVolumeInformation(NULL, Request->Index,
                                                       Request->InformationClass,
                                                       Output, OutLength, &Returned);
                break;
            }
            Status = FltGetVolumeFromName(NULL, &Names[1], &Volume);
            if (NT_SUCCESS(Status))
            {
                Status = FltGetVolumeInformation(Volume, Request->InformationClass,
                                                 Output, OutLength, &Returned);
            }
            break;

        case FltQueryKindFilterInstance:
            Status = FltGetFilterFromName(&Names[0], &Filter);
            if (NT_SUCCESS(Status))
            {
                Status = FltEnumerateInstanceInformationByFilter(Filter, Request->Index,
                                                                 Request->InformationClass,
                                                                 Output, OutLength, &Returned);
            }
            break;

        case FltQueryKindVolumeInstance:
            Status = FltEnumerateInstanceInformationByVolumeName(&Names[1], Request->Index,
                                                                 Request->InformationClass,
                                                                 Output, OutLength, &Returned);
            break;

        case FltQueryKindInstance:
            Status = FltGetFilterFromName(&Names[0], &Filter);
            if (NT_SUCCESS(Status))
            {
                Status = FltGetVolumeFromName(Filter, &Names[1], &Volume);
            }
            if (NT_SUCCESS(Status))
            {
                Status = FltpQueryInstanceByName(Filter, Volume, &Names[2],
                                                 Request->InformationClass,
                                                 Output, OutLength, &Returned);
            }
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    if (Volume != NULL)
    {
        ExReleaseRundownProtection(&Volume->Base.RundownRef);
    }
    if (Filter != NULL)
    {
        ExReleaseRundownProtection(&Filter->Base.RundownRef);
    }

    if (NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = Returned;
    }
    else if (Status == STATUS_BUFFER_TOO_SMALL && OutLength >= sizeof(ULONG))
    {
        /* Private warning pair: the needed size travels as a ULONG in the output. */
        *(PULONG)Output = Returned;
        Irp->IoStatus.Information = sizeof(ULONG);
        Status = STATUS_BUFFER_OVERFLOW;
    }

Done:
    ExFreePoolWithTag(Request, FLT_TAG_GENERAL);
    return Status;
}

static
NTSTATUS
FltpAttachDetach(
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ BOOLEAN Attach)
{
    ULONG InLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    PFLT_ATTACH_REQUEST Request;
    PFLT_FILTER Filter = NULL;
    PFLT_VOLUME Volume = NULL;
    UNICODE_STRING Names[4];
    ULONG Header = FIELD_OFFSET(FLT_ATTACH_REQUEST, Strings);
    ULONG Total;
    PUCHAR Cursor;
    USHORT Lengths[4];
    ULONG Index;
    NTSTATUS Status;

    if (Irp->AssociatedIrp.SystemBuffer == NULL || InLength < Header)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (!SeSinglePrivilegeCheck(SeExports->SeLoadDriverPrivilege, Irp->RequestorMode))
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }

    Request = ExAllocatePoolWithTag(PagedPool, InLength, FLT_TAG_GENERAL);
    if (Request == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Request, Irp->AssociatedIrp.SystemBuffer, InLength);

    Lengths[0] = Request->FilterLength;
    Lengths[1] = Request->VolumeLength;
    Lengths[2] = Request->InstanceLength;
    Lengths[3] = Request->AltitudeLength;
    Total = Header;
    for (Index = 0; Index < 4; Index++)
    {
        if (Lengths[Index] & 1)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }
        Total += Lengths[Index];
    }
    if (InLength < Total || Lengths[0] == 0 || Lengths[1] == 0)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Cursor = (PUCHAR)Request + Header;
    for (Index = 0; Index < 4; Index++)
    {
        Names[Index].Buffer = Lengths[Index] ? (PWCHAR)Cursor : NULL;
        Names[Index].Length = Names[Index].MaximumLength = Lengths[Index];
        Cursor += Lengths[Index];
    }

    Status = FltGetFilterFromName(&Names[0], &Filter);
    if (NT_SUCCESS(Status))
    {
        Status = FltGetVolumeFromName(Filter, &Names[1], &Volume);
    }
    if (NT_SUCCESS(Status))
    {
        PCUNICODE_STRING Instance = Lengths[2] ? &Names[2] : NULL;

        if (!Attach)
        {
            Status = FltDetachVolume(Filter, Volume, Instance);
        }
        else if (Lengths[3] != 0)
        {
            Status = FltAttachVolumeAtAltitude(Filter, Volume, &Names[3], Instance, NULL);
        }
        else
        {
            Status = FltAttachVolume(Filter, Volume, Instance, NULL);
        }
    }

    if (Volume != NULL)
    {
        ExReleaseRundownProtection(&Volume->Base.RundownRef);
    }
    if (Filter != NULL)
    {
        ExReleaseRundownProtection(&Filter->Base.RundownRef);
    }

Done:
    ExFreePoolWithTag(Request, FLT_TAG_GENERAL);
    return Status;
}

NTSTATUS
NTAPI
FltpControlDispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Information = 0;

    switch (Stack->MajorFunction)
    {
        case IRP_MJ_CREATE:
        case IRP_MJ_CLEANUP:
        case IRP_MJ_CLOSE:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MJ_DEVICE_CONTROL:
            switch (Stack->Parameters.DeviceIoControl.IoControlCode)
            {
                case IOCTL_FILTER_LOAD:
                    Status = FltpLoadUnload(Irp, Stack, TRUE);
                    break;

                case IOCTL_FILTER_UNLOAD:
                    Status = FltpLoadUnload(Irp, Stack, FALSE);
                    break;

                case IOCTL_FILTER_FIND_FIRST:
                case IOCTL_FILTER_FIND_NEXT:
                    Status = FltpQuery(Irp, Stack, FALSE);
                    break;

                case IOCTL_FILTER_GET_INFO:
                    Status = FltpQuery(Irp, Stack, TRUE);
                    break;

                case IOCTL_FILTER_ATTATCH:
                    Status = FltpAttachDetach(Irp, Stack, TRUE);
                    break;

                case IOCTL_FILTER_DETATCH:
                    Status = FltpAttachDetach(Irp, Stack, FALSE);
                    break;

                default:
                    Status = STATUS_INVALID_DEVICE_REQUEST;
                    break;
            }
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING RoutineName = RTL_CONSTANT_STRING(L"IoIs32bitProcess");
    NTSTATUS Status;
    ULONG Index;

    RtlZeroMemory(&FltGlobals, sizeof(FltGlobals));
    FltGlobals.Is32bitProcess = MmGetSystemRoutineAddress(&RoutineName);
    ExInitializeResourceLite(&FltGlobals.Lock);
    InitializeListHead(&FltGlobals.FilterList);
    InitializeListHead(&FltGlobals.VolumeList);
    InitializeListHead(&FltGlobals.TransactionContextList);
    InitializeListHead(&FltGlobals.TransactionList);
    ExInitializeFastMutex(&FltGlobals.TransactionLock);
    KeInitializeGuardedMutex(&FltGlobals.TransactionCreateLock);
    ExInitializeFastMutex(&FltGlobals.AttachLock);
    FltpInitializeLock(&FltGlobals.ContextLock);
    FltpInitializeLock(&FltGlobals.NameLock);
    KeInitializeSpinLock(&FltGlobals.GeneratedLock);

    Status = FltpDuplicateString(&FltGlobals.ServiceKey, RegistryPath);
    if (!NT_SUCCESS(Status))
    {
        goto Fail;
    }

    Status = FltpCreateNamedDevice(DriverObject,
                                   L"\\FileSystem\\Filters\\FltMgr",
                                   L"\\DosDevices\\FltMgr",
                                   TRUE,
                                   &FltGlobals.ControlDevice);
    if (!NT_SUCCESS(Status))
    {
        goto Fail;
    }

    Status = FltpCreateNamedDevice(DriverObject,
                                   L"\\FileSystem\\Filters\\FltMgrMsg",
                                   L"\\DosDevices\\FltMgrMsg",
                                   FALSE,
                                   &FltGlobals.MessageDevice);
    if (!NT_SUCCESS(Status))
    {
        goto Fail;
    }

    Status = FltpInitializePorts(DriverObject);
    if (!NT_SUCCESS(Status))
    {
        goto Fail;
    }

    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; Index++)
    {
        DriverObject->MajorFunction[Index] = FltpDispatch;
    }

    FltpInitializeFastIo(DriverObject);

    Status = FltpRegisterFsFilterCallbacks(DriverObject);
    if (!NT_SUCCESS(Status))
    {
        goto Fail;
    }

    FltGlobals.DriverObject = DriverObject;

    Status = FltpInitializeVolumes(DriverObject);
    if (!NT_SUCCESS(Status))
    {
        FltGlobals.DriverObject = NULL;
        goto Fail;
    }

    return STATUS_SUCCESS;

Fail:
    if (FltGlobals.MessageDevice != NULL)
    {
        UNICODE_STRING Link = RTL_CONSTANT_STRING(L"\\DosDevices\\FltMgrMsg");
        IoDeleteSymbolicLink(&Link);
        IoDeleteDevice(FltGlobals.MessageDevice);
    }
    if (FltGlobals.ControlDevice != NULL)
    {
        UNICODE_STRING Link = RTL_CONSTANT_STRING(L"\\DosDevices\\FltMgr");
        IoDeleteSymbolicLink(&Link);
        IoDeleteDevice(FltGlobals.ControlDevice);
    }
    FltpFreeString(&FltGlobals.ServiceKey);
    ExDeleteResourceLite(&FltGlobals.Lock);
    return Status;
}
