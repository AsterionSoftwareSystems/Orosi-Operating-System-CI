/*
 * PROJECT:         ReactOS Kernel
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            ntoskrnl/fsrtl/pnp.c
 * PURPOSE:         Manages PnP support routines for file system drivers.
 * PROGRAMMERS:     Pierre Schweitzer
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#include <ioevent.h>
#include <ntdddisk.h>
#include <ntddstor.h>
#define NDEBUG
#include <debug.h>

/* PUBLIC FUNCTIONS **********************************************************/

/*++
 * @name FsRtlNotifyVolumeEvent
 * @implemented
 *
 * Notifies system (and applications) that something changed on volume.
 * FSD should call it each time volume status changes.
 *
 * @param FileObject
 *        FileObject for the volume
 *
 * @param EventCode
 *        Event that occurs one the volume
 *
 * @return STATUS_SUCCESS if notification went well
 *
 * @remarks Only present in NT 5+.
 *
 *--*/
NTSTATUS
NTAPI
FsRtlNotifyVolumeEvent(IN PFILE_OBJECT FileObject,
                       IN ULONG EventCode)
{
    NTSTATUS Status;
    LPGUID Guid = NULL;
    PDEVICE_OBJECT DeviceObject = NULL;
    TARGET_DEVICE_CUSTOM_NOTIFICATION Notification;

    Status = IoGetRelatedTargetDevice(FileObject, &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = STATUS_INVALID_PARAMETER;

    Notification.Version = 1;
    Notification.Size = sizeof(TARGET_DEVICE_CUSTOM_NOTIFICATION);
    /* MSDN says that FileObject must be null
       when calling IoReportTargetDeviceChangeAsynchronous */
    Notification.FileObject = NULL;
    Notification.NameBufferOffset = -1;
    /* Find the good GUID associated with the event */
    switch (EventCode)
    {
        case FSRTL_VOLUME_DISMOUNT:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_DISMOUNT;
            break;
        }
        case FSRTL_VOLUME_DISMOUNT_FAILED:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_DISMOUNT_FAILED;
            break;
        }
        case FSRTL_VOLUME_LOCK:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_LOCK;
            break;
        }
        case FSRTL_VOLUME_LOCK_FAILED:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_LOCK_FAILED;
            break;
        }
        case FSRTL_VOLUME_MOUNT:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_MOUNT;
            break;
        }
        case FSRTL_VOLUME_UNLOCK:
        {
            Guid = (LPGUID)&GUID_IO_VOLUME_UNLOCK;
            break;
        }
    }
    if (Guid)
    {
        /* Copy GUID to notification structure and then report the change */
        RtlCopyMemory(&(Notification.Event), Guid, sizeof(GUID));

        if (EventCode == FSRTL_VOLUME_MOUNT)
        {
            IoReportTargetDeviceChangeAsynchronous(DeviceObject,
                                                   &Notification,
                                                   NULL,
                                                   NULL);
        }
        else
        {
            IoReportTargetDeviceChange(DeviceObject,
                                       &Notification);
        }

        Status = STATUS_SUCCESS;
    }
    ObDereferenceObject(DeviceObject);

    return Status;
}

/*
 * @implemented
 */
NTSTATUS
NTAPI
FsRtlNotifyVolumeEventEx(IN PFILE_OBJECT FileObject,
                       IN ULONG EventCode,
                       IN PTARGET_DEVICE_CUSTOM_NOTIFICATION Event)
{
    NTSTATUS Status;
    PDEVICE_OBJECT DeviceObject = NULL;

    if (Event == NULL || FileObject == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = IoGetRelatedTargetDevice(FileObject, &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    if (EventCode == FSRTL_VOLUME_MOUNT)
    {
        IoReportTargetDeviceChangeAsynchronous(DeviceObject,
                                               Event,
                                               NULL,
                                               NULL);
    }
    else
    {
        IoReportTargetDeviceChange(DeviceObject,
                                   Event);
    }

    ObDereferenceObject(DeviceObject);
    return STATUS_SUCCESS;
}

#if (NTDDI_VERSION >= NTDDI_WIN8)
static
NTSTATUS
FsRtlpQuerySectorDevice(
    IN PDEVICE_OBJECT DeviceObject,
    IN ULONG ControlCode,
    IN PVOID InputBuffer,
    IN ULONG InputLength,
    OUT PVOID OutputBuffer,
    IN ULONG OutputLength,
    IN ULONG MinimumLength)
{
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIRP Irp;
    NTSTATUS Status;

    RtlZeroMemory(OutputBuffer, OutputLength);
    IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoStatus.Information = 0;
    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(ControlCode,
                                       DeviceObject,
                                       InputBuffer,
                                       InputLength,
                                       OutputBuffer,
                                       OutputLength,
                                       FALSE,
                                       &Event,
                                       &IoStatus);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (NT_SUCCESS(Status) &&
        (IoStatus.Information < MinimumLength || IoStatus.Information > OutputLength))
    {
        Status = STATUS_INFO_LENGTH_MISMATCH;
    }

    return Status;
}

static
BOOLEAN
FsRtlpQuerySectorProperty(
    IN PDEVICE_OBJECT DeviceObject,
    IN STORAGE_PROPERTY_ID PropertyId,
    OUT PVOID Descriptor,
    IN ULONG Length)
{
    STORAGE_PROPERTY_QUERY Query = {0};
    PSTORAGE_DESCRIPTOR_HEADER Header = Descriptor;
    NTSTATUS Status;

    Query.PropertyId = PropertyId;
    Query.QueryType = PropertyStandardQuery;
    Status = FsRtlpQuerySectorDevice(DeviceObject,
                                    IOCTL_STORAGE_QUERY_PROPERTY,
                                    &Query,
                                    sizeof(Query),
                                    Descriptor,
                                    Length,
                                    Length);
    return NT_SUCCESS(Status) && Header->Version >= Length && Header->Size >= Length;
}

static
BOOLEAN
FsRtlpValidSectorSize(IN ULONG Size)
{
    return Size >= 512 && (Size & (Size - 1)) == 0;
}

VOID
NTAPI
FsRtlDismountComplete(IN PDEVICE_OBJECT DeviceObject,
                      IN NTSTATUS DismountStatus)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(DismountStatus);
}

/* May issue storage IRPs; do not hold a lock a storage-stack completion could need. */
NTSTATUS
NTAPI
FsRtlGetSectorSizeInformation(IN PDEVICE_OBJECT DeviceObject,
                              OUT PFILE_FS_SECTOR_SIZE_INFORMATION SectorSizeInfo)
{
    PDEVICE_OBJECT TargetDevice;
    STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR Alignment;
    DEVICE_SEEK_PENALTY_DESCRIPTOR SeekPenalty;
    DEVICE_TRIM_DESCRIPTOR Trim;
    PARTITION_INFORMATION_EX Partition;
    DISK_GEOMETRY_EX Geometry;
    NTSTATUS Status;
    ULONG SectorSize;
    ULONG PhysicalSize;
    ULONG PartitionOffset;

    PAGED_CODE();
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    TargetDevice = IoGetAttachedDeviceReference(DeviceObject);
    SectorSize = DeviceObject->SectorSize;
    if (!FsRtlpValidSectorSize(SectorSize))
    {
        SectorSize = 512;
        Status = FsRtlpQuerySectorDevice(TargetDevice,
                                        IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,
                                        NULL,
                                        0,
                                        &Geometry,
                                        sizeof(Geometry),
                                        FIELD_OFFSET(DISK_GEOMETRY_EX, Data));
        if (NT_SUCCESS(Status) && FsRtlpValidSectorSize(Geometry.Geometry.BytesPerSector))
            SectorSize = Geometry.Geometry.BytesPerSector;
    }

    RtlZeroMemory(SectorSizeInfo, sizeof(*SectorSizeInfo));
    SectorSizeInfo->LogicalBytesPerSector = SectorSize;
    SectorSizeInfo->PhysicalBytesPerSectorForAtomicity = SectorSize;
    SectorSizeInfo->PhysicalBytesPerSectorForPerformance = SectorSize;
    SectorSizeInfo->FileSystemEffectivePhysicalBytesPerSectorForAtomicity = SectorSize;
    SectorSizeInfo->ByteOffsetForSectorAlignment = SSINFO_OFFSET_UNKNOWN;
    SectorSizeInfo->ByteOffsetForPartitionAlignment = SSINFO_OFFSET_UNKNOWN;

    if (FsRtlpQuerySectorProperty(TargetDevice, StorageAccessAlignmentProperty,
                                 &Alignment, sizeof(Alignment)))
    {
        PhysicalSize = Alignment.BytesPerPhysicalSector;
        if (Alignment.BytesPerLogicalSector == SectorSize &&
            FsRtlpValidSectorSize(PhysicalSize) && PhysicalSize >= SectorSize &&
            PhysicalSize % SectorSize == 0 &&
            Alignment.BytesOffsetForSectorAlignment < PhysicalSize &&
            Alignment.BytesOffsetForSectorAlignment % SectorSize == 0)
        {
            SectorSizeInfo->PhysicalBytesPerSectorForAtomicity = PhysicalSize;
            SectorSizeInfo->PhysicalBytesPerSectorForPerformance = PhysicalSize;
            SectorSizeInfo->ByteOffsetForSectorAlignment = Alignment.BytesOffsetForSectorAlignment;
            if (Alignment.BytesOffsetForSectorAlignment == 0)
                SectorSizeInfo->Flags |= SSINFO_FLAGS_ALIGNED_DEVICE;

            Status = FsRtlpQuerySectorDevice(TargetDevice,
                                            IOCTL_DISK_GET_PARTITION_INFO_EX,
                                            NULL,
                                            0,
                                            &Partition,
                                            sizeof(Partition),
                                            sizeof(Partition));
            if (NT_SUCCESS(Status) && Partition.StartingOffset.QuadPart >= 0 &&
                (Partition.PartitionStyle == PARTITION_STYLE_MBR ||
                 Partition.PartitionStyle == PARTITION_STYLE_GPT) &&
                (ULONGLONG)Partition.StartingOffset.QuadPart % SectorSize == 0)
            {
                /* The disk offset is the offset of LBA 0 within its physical sector. */
                PartitionOffset = (ULONG)(((ULONGLONG)Partition.StartingOffset.QuadPart % PhysicalSize +
                                           Alignment.BytesOffsetForSectorAlignment) % PhysicalSize);
                SectorSizeInfo->ByteOffsetForPartitionAlignment = PartitionOffset;
                if (PartitionOffset == 0)
                    SectorSizeInfo->Flags |= SSINFO_FLAGS_PARTITION_ALIGNED_ON_DEVICE;
            }
        }
    }

    if (FsRtlpQuerySectorProperty(TargetDevice, StorageDeviceSeekPenaltyProperty,
                                 &SeekPenalty, sizeof(SeekPenalty)) &&
        !SeekPenalty.IncursSeekPenalty)
    {
        SectorSizeInfo->Flags |= SSINFO_FLAGS_NO_SEEK_PENALTY;
    }

    if (FsRtlpQuerySectorProperty(TargetDevice, StorageDeviceTrimProperty,
                                 &Trim, sizeof(Trim)) && Trim.TrimEnabled)
    {
        SectorSizeInfo->Flags |= SSINFO_FLAGS_TRIM_ENABLED;
    }

    ObDereferenceObject(TargetDevice);
    return STATUS_SUCCESS;
}
#endif
