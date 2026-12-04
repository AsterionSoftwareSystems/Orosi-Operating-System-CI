/*
 * PROJECT:     Orosi kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Synthetic storage-stack tests for FsRtlGetSectorSizeInformation
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <kmt_test.h>
#include <ntdddisk.h>
#include <ntddstor.h>

typedef struct _SECTOR_FIXTURE
{
    STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR Alignment;
    PARTITION_INFORMATION_EX Partition;
    ULONG AlignmentLength;
    ULONG GeometrySectorSize;
    NTSTATUS AlignmentStatus;
    NTSTATUS PartitionStatus;
    NTSTATUS GeometryStatus;
    NTSTATUS SeekStatus;
    NTSTATUS TrimStatus;
    BOOLEAN Pending;
    PDEVICE_OBJECT Base;
    PDEVICE_OBJECT Filter;
    ULONG BaseQueries;
    ULONG FilterQueries;
    ULONG PendingQueries;
} SECTOR_FIXTURE, *PSECTOR_FIXTURE;

typedef struct _PENDING_QUERY
{
    PIO_WORKITEM WorkItem;
    PIRP Irp;
} PENDING_QUERY, *PPENDING_QUERY;

static PDRIVER_OBJECT FixtureDriver;
static volatile LONG FixtureRunning;

static
VOID
NTAPI
CompleteQuery(IN PDEVICE_OBJECT DeviceObject, IN PVOID Context)
{
    PPENDING_QUERY Query = Context;
    PIRP Irp = Query->Irp;

    UNREFERENCED_PARAMETER(DeviceObject);
    IoFreeWorkItem(Query->WorkItem);
    ExFreePoolWithTag(Query, 'qStF');
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static
NTSTATUS
QueryDevice(IN PDEVICE_OBJECT DeviceObject,
            IN PIRP Irp,
            IN PIO_STACK_LOCATION Stack)
{
    PSECTOR_FIXTURE Fixture = *(PSECTOR_FIXTURE *)DeviceObject->DeviceExtension;
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG Length = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    PVOID Reply = NULL;
    ULONG ReplyLength = 0;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    DEVICE_SEEK_PENALTY_DESCRIPTOR Seek = {0};
    DEVICE_TRIM_DESCRIPTOR Trim = {0};
    DISK_GEOMETRY_EX Geometry = {0};

    if (DeviceObject == Fixture->Filter)
        ++Fixture->FilterQueries;
    else
        ++Fixture->BaseQueries;

    if (Code == IOCTL_STORAGE_QUERY_PROPERTY && Buffer != NULL &&
        Stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(STORAGE_PROPERTY_QUERY))
    {
        PSTORAGE_PROPERTY_QUERY Query = Buffer;

        if (Query->QueryType == PropertyStandardQuery)
        {
            switch (Query->PropertyId)
            {
                case StorageAccessAlignmentProperty:
                    Status = Fixture->AlignmentStatus;
                    Reply = &Fixture->Alignment;
                    ReplyLength = Fixture->AlignmentLength;
                    break;
                case StorageDeviceSeekPenaltyProperty:
                    Seek.Version = Seek.Size = sizeof(Seek);
                    Seek.IncursSeekPenalty = FALSE;
                    Status = Fixture->SeekStatus;
                    Reply = &Seek;
                    ReplyLength = sizeof(Seek);
                    break;
                case StorageDeviceTrimProperty:
                    Trim.Version = Trim.Size = sizeof(Trim);
                    Trim.TrimEnabled = TRUE;
                    Status = Fixture->TrimStatus;
                    Reply = &Trim;
                    ReplyLength = sizeof(Trim);
                    break;
                default:
                    break;
            }
        }
    }
    else if (Code == IOCTL_DISK_GET_PARTITION_INFO_EX)
    {
        Status = Fixture->PartitionStatus;
        Reply = &Fixture->Partition;
        ReplyLength = sizeof(Fixture->Partition);
    }
    else if (Code == IOCTL_DISK_GET_DRIVE_GEOMETRY_EX)
    {
        Geometry.Geometry.BytesPerSector = Fixture->GeometrySectorSize;
        Status = Fixture->GeometryStatus;
        Reply = &Geometry;
        ReplyLength = FIELD_OFFSET(DISK_GEOMETRY_EX, Data);
    }

    Irp->IoStatus.Information = 0;
    if (NT_SUCCESS(Status))
    {
        if (Buffer == NULL || Length < ReplyLength)
            Status = STATUS_BUFFER_TOO_SMALL;
        else
        {
            RtlCopyMemory(Buffer, Reply, ReplyLength);
            Irp->IoStatus.Information = ReplyLength;
        }
    }
    Irp->IoStatus.Status = Status;

    if (Fixture->Pending)
    {
        PPENDING_QUERY Query = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Query), 'qStF');

        if (Query != NULL)
        {
            Query->WorkItem = IoAllocateWorkItem(DeviceObject);
            if (Query->WorkItem != NULL)
            {
                Query->Irp = Irp;
                ++Fixture->PendingQueries;
                IoMarkIrpPending(Irp);
                IoQueueWorkItem(Query->WorkItem, CompleteQuery, DelayedWorkQueue, Query);
                return STATUS_PENDING;
            }
            ExFreePoolWithTag(Query, 'qStF');
        }
        Status = STATUS_INSUFFICIENT_RESOURCES;
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
    }

    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
VOID
RunCase(IN ULONG Index)
{
    static const char *Names[] =
    {
        "512n", "512e", "4Kn", "disk-offset", "partition-offset", "offsets-cancel",
        "not-supported", "invalid-device-request", "CD-no-media", "verify-required",
        "short-descriptor", "short-version", "short-size", "non-power-of-two",
        "physical-smaller", "partition-failure", "negative-partition", "bad-disk-offset",
        "seek-failure", "trim-failure", "pending", "geometry-fallback",
        "geometry-unavailable", "invalid-device-sector", "large-partition-offset",
        "512e-jumper-LBA63"
    };
    PSECTOR_FIXTURE Fixture;
    FILE_FS_SECTOR_SIZE_INFORMATION Expected = {512, 4096, 4096, 512, 15, 0, 0};
    struct
    {
        ULONG Before;
        FILE_FS_SECTOR_SIZE_INFORMATION Info;
        ULONG After;
    } Output;
    NTSTATUS Status;
    USHORT DeviceSectorSize = 512;
    BOOLEAN Unknown = FALSE;
    BOOLEAN BaseHandler = FALSE;
    BOOLEAN FilterHandler = FALSE;
    BOOLEAN Attached = FALSE;

    trace("Sector fixture %lu: %s\n", Index, Names[Index]);
    Fixture = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Fixture), 'gStF');
    if (skip(Fixture != NULL, "No fixture allocation\n"))
        return;
    RtlZeroMemory(Fixture, sizeof(*Fixture));
    Fixture->Alignment.Version = Fixture->Alignment.Size = sizeof(Fixture->Alignment);
    Fixture->Alignment.BytesPerLogicalSector = 512;
    Fixture->Alignment.BytesPerPhysicalSector = 4096;
    Fixture->AlignmentLength = sizeof(Fixture->Alignment);
    Fixture->GeometrySectorSize = 512;
    Fixture->Partition.PartitionStyle = PARTITION_STYLE_GPT;
    Fixture->Partition.StartingOffset.QuadPart = 1048576;

    switch (Index)
    {
        case 0:
            Fixture->Alignment.BytesPerPhysicalSector = 512;
            Expected.PhysicalBytesPerSectorForAtomicity = Expected.PhysicalBytesPerSectorForPerformance = 512;
            break;
        case 2:
            DeviceSectorSize = 4096;
            Fixture->Alignment.BytesPerLogicalSector = 4096;
            Expected.LogicalBytesPerSector = Expected.FileSystemEffectivePhysicalBytesPerSectorForAtomicity = 4096;
            break;
        case 3:
            Fixture->Alignment.BytesOffsetForSectorAlignment = 512;
            Expected.ByteOffsetForSectorAlignment = Expected.ByteOffsetForPartitionAlignment = 512;
            Expected.Flags = 12;
            break;
        case 4:
            Fixture->Partition.StartingOffset.QuadPart += 512;
            Expected.ByteOffsetForPartitionAlignment = 512;
            Expected.Flags = 13;
            break;
        case 5:
            Fixture->Alignment.BytesOffsetForSectorAlignment = 512;
            Fixture->Partition.StartingOffset.QuadPart += 3584;
            Expected.ByteOffsetForSectorAlignment = 512;
            Expected.Flags = 14;
            break;
        case 6: Fixture->AlignmentStatus = STATUS_NOT_SUPPORTED; Unknown = TRUE; break;
        case 7: Fixture->AlignmentStatus = STATUS_INVALID_DEVICE_REQUEST; Unknown = TRUE; break;
        case 8: Fixture->AlignmentStatus = STATUS_NO_MEDIA_IN_DEVICE; Unknown = TRUE; break;
        case 9: Fixture->AlignmentStatus = STATUS_VERIFY_REQUIRED; Unknown = TRUE; break;
        case 10: Fixture->AlignmentLength = sizeof(STORAGE_DESCRIPTOR_HEADER); Unknown = TRUE; break;
        case 11: Fixture->Alignment.Version = sizeof(STORAGE_DESCRIPTOR_HEADER); Unknown = TRUE; break;
        case 12: Fixture->Alignment.Size = sizeof(STORAGE_DESCRIPTOR_HEADER); Unknown = TRUE; break;
        case 13: Fixture->Alignment.BytesPerPhysicalSector = 3072; Unknown = TRUE; break;
        case 14:
            DeviceSectorSize = 4096;
            Fixture->Alignment.BytesPerLogicalSector = 4096;
            Fixture->Alignment.BytesPerPhysicalSector = 512;
            Expected.LogicalBytesPerSector = Expected.FileSystemEffectivePhysicalBytesPerSectorForAtomicity = 4096;
            Unknown = TRUE;
            break;
        case 15:
            Fixture->PartitionStatus = STATUS_DEVICE_NOT_READY;
            Expected.ByteOffsetForPartitionAlignment = SSINFO_OFFSET_UNKNOWN;
            Expected.Flags = 13;
            break;
        case 16:
            Fixture->Partition.StartingOffset.QuadPart = -512;
            Expected.ByteOffsetForPartitionAlignment = SSINFO_OFFSET_UNKNOWN;
            Expected.Flags = 13;
            break;
        case 17: Fixture->Alignment.BytesOffsetForSectorAlignment = 4096; Unknown = TRUE; break;
        case 18: Fixture->SeekStatus = STATUS_NOT_SUPPORTED; Expected.Flags = 11; break;
        case 19: Fixture->TrimStatus = STATUS_NOT_SUPPORTED; Expected.Flags = 7; break;
        case 20: Fixture->Pending = TRUE; break;
        case 21: DeviceSectorSize = 0; break;
        case 22:
            DeviceSectorSize = 0;
            Fixture->GeometryStatus = STATUS_NO_MEDIA_IN_DEVICE;
            Fixture->AlignmentStatus = STATUS_NO_MEDIA_IN_DEVICE;
            Unknown = TRUE;
            break;
        case 23: DeviceSectorSize = 768; break;
        case 24:
            Fixture->Partition.StartingOffset.QuadPart = 0x7ffffffffffffe00LL;
            Fixture->Alignment.BytesOffsetForSectorAlignment = 512;
            Expected.ByteOffsetForSectorAlignment = 512;
            Expected.Flags = 14;
            break;
        case 25:
            Fixture->Partition.StartingOffset.QuadPart = 32256;
            Fixture->Alignment.BytesOffsetForSectorAlignment = 512;
            Expected.ByteOffsetForSectorAlignment = 512;
            Expected.Flags = 14;
            break;
        default: break;
    }
    if (Unknown)
    {
        Expected.PhysicalBytesPerSectorForAtomicity = Expected.LogicalBytesPerSector;
        Expected.PhysicalBytesPerSectorForPerformance = Expected.LogicalBytesPerSector;
        Expected.ByteOffsetForSectorAlignment = Expected.ByteOffsetForPartitionAlignment = SSINFO_OFFSET_UNKNOWN;
        Expected.Flags = 12;
    }

    Status = IoCreateDevice(FixtureDriver, sizeof(Fixture), NULL,
                            Index == 8 ? FILE_DEVICE_CD_ROM : FILE_DEVICE_DISK,
                            0, FALSE, &Fixture->Base);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;
    *(PSECTOR_FIXTURE *)Fixture->Base->DeviceExtension = Fixture;
    Fixture->Base->SectorSize = DeviceSectorSize;
    Status = IoCreateDevice(FixtureDriver, sizeof(Fixture), NULL,
                            Fixture->Base->DeviceType, 0, FALSE, &Fixture->Filter);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;
    *(PSECTOR_FIXTURE *)Fixture->Filter->DeviceExtension = Fixture;
    Fixture->Filter->SectorSize = DeviceSectorSize;
    Status = KmtRegisterIrpHandler(IRP_MJ_DEVICE_CONTROL, Fixture->Base, QueryDevice);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;
    BaseHandler = TRUE;
    Status = KmtRegisterIrpHandler(IRP_MJ_DEVICE_CONTROL, Fixture->Filter, QueryDevice);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        goto Exit;
    FilterHandler = TRUE;
    Attached = IoAttachDeviceToDeviceStack(Fixture->Filter, Fixture->Base) != NULL;
    ok(Attached, "Cannot attach synthetic filter\n");
    if (!Attached)
        goto Exit;
    Fixture->Base->Flags &= ~DO_DEVICE_INITIALIZING;
    Fixture->Filter->Flags &= ~DO_DEVICE_INITIALIZING;

    RtlFillMemory(&Output, sizeof(Output), 0xa5);
    Status = FsRtlGetSectorSizeInformation(Fixture->Base, &Output.Info);
    ok_eq_hex(Status, STATUS_SUCCESS);
    trace("Geometry %lu/%lu/%lu/%lu flags=%lx offsets=%lu/%lu\n",
          Output.Info.LogicalBytesPerSector, Output.Info.PhysicalBytesPerSectorForAtomicity,
          Output.Info.PhysicalBytesPerSectorForPerformance,
          Output.Info.FileSystemEffectivePhysicalBytesPerSectorForAtomicity,
          Output.Info.Flags, Output.Info.ByteOffsetForSectorAlignment,
          Output.Info.ByteOffsetForPartitionAlignment);
    ok_eq_ulong(Output.Info.LogicalBytesPerSector, Expected.LogicalBytesPerSector);
    ok_eq_ulong(Output.Info.PhysicalBytesPerSectorForAtomicity, Expected.PhysicalBytesPerSectorForAtomicity);
    ok_eq_ulong(Output.Info.PhysicalBytesPerSectorForPerformance, Expected.PhysicalBytesPerSectorForPerformance);
    ok_eq_ulong(Output.Info.FileSystemEffectivePhysicalBytesPerSectorForAtomicity, Expected.FileSystemEffectivePhysicalBytesPerSectorForAtomicity);
    ok_eq_hex(Output.Info.Flags, Expected.Flags);
    ok_eq_ulong(Output.Info.ByteOffsetForSectorAlignment, Expected.ByteOffsetForSectorAlignment);
    ok_eq_ulong(Output.Info.ByteOffsetForPartitionAlignment, Expected.ByteOffsetForPartitionAlignment);
    ok_eq_hex(Output.Before, 0xa5a5a5a5);
    ok_eq_hex(Output.After, 0xa5a5a5a5);
    ok_eq_ulong(Fixture->BaseQueries, 0);
    ok(Fixture->FilterQueries != 0, "Attached storage filter was bypassed\n");
    if (Fixture->Pending)
        ok_eq_ulong(Fixture->PendingQueries, Fixture->FilterQueries);
    ok_irql(PASSIVE_LEVEL);

Exit:
    if (Attached)
        IoDetachDevice(Fixture->Base);
    if (FilterHandler)
        KmtUnregisterIrpHandler(IRP_MJ_DEVICE_CONTROL, Fixture->Filter, QueryDevice);
    if (BaseHandler)
        KmtUnregisterIrpHandler(IRP_MJ_DEVICE_CONTROL, Fixture->Base, QueryDevice);
    if (Fixture->Filter != NULL)
        IoDeleteDevice(Fixture->Filter);
    if (Fixture->Base != NULL)
        IoDeleteDevice(Fixture->Base);
    ExFreePoolWithTag(Fixture, 'gStF');
}

static
NTSTATUS
RunFixtures(IN PDEVICE_OBJECT DeviceObject,
            IN ULONG ControlCode,
            IN PVOID Buffer,
            IN SIZE_T InLength,
            IN OUT PSIZE_T OutLength)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Buffer);
    if (ControlCode != 1 || InLength != 0)
        return STATUS_INVALID_PARAMETER;
    *OutLength = 0;
    if (InterlockedCompareExchange(&FixtureRunning, 1, 0) != 0)
        return STATUS_DEVICE_BUSY;
    for (Index = 0; Index < 26; ++Index)
        RunCase(Index);
    InterlockedExchange(&FixtureRunning, 0);
    return STATUS_SUCCESS;
}

NTSTATUS
TestEntry(IN PDRIVER_OBJECT DriverObject,
          IN PCUNICODE_STRING RegistryPath,
          OUT PCWSTR *DeviceName,
          IN OUT INT *Flags)
{
    UNREFERENCED_PARAMETER(RegistryPath);
    UNREFERENCED_PARAMETER(Flags);
    FixtureDriver = DriverObject;
    *DeviceName = L"FsRtlSectorInfo";
    return KmtRegisterMessageHandler(1, NULL, RunFixtures);
}

VOID
TestUnload(IN PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    ok_eq_long(FixtureRunning, 0);
}
