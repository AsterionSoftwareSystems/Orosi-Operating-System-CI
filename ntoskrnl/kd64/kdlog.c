/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Write the kernel debug print log to the boot volume
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <ntoskrnl.h>
#include <ntdddisk.h>
#define NDEBUG
#include <debug.h>
#include <reactos/drivers/dumpstor.h>

#define KDP_BOOT_LOG_CHUNK_SIZE (64 * 1024)
#define KDP_BOOT_LOG_POLL_MS 250
#define KDP_BOOT_LOG_RESERVE_SIZE (128 * 1024)
#define KDP_BOOT_LOG_STOP_TIMEOUT_MS 5000
#define KDP_BOOT_LOG_RAW_POLL_MS 500
#define KDP_BOOT_LOG_FINAL_TIMEOUT_MS 2000

typedef struct _KDP_BOOT_LOG_STATE
{
    ULONG64 Written;
    ULONG64 RingPosition;
    ULONG64 ReserveEnd;
    PRETRIEVAL_POINTERS_BUFFER Extents;
    UCHAR Tail[PAGE_SIZE];
} KDP_BOOT_LOG_STATE, *PKDP_BOOT_LOG_STATE;

static CHAR KdpBootLogName[128];
static CHAR KdpPreviousBootLogName[128];
static CHAR KdpBootLogBuffer[KDP_BOOT_LOG_CHUNK_SIZE];
static UCHAR KdpBootLogZeroes[KDP_BOOT_LOG_CHUNK_SIZE];
static ULONG64 KdpBootLogExtentBuffers[2][PAGE_SIZE / sizeof(ULONG64)];
static KDP_BOOT_LOG_STATE KdpBootLogStates[2];
static PKDP_BOOT_LOG_STATE volatile KdpBootLogPublished;
static HANDLE KdpBootLogHandle;
static PDEVICE_OBJECT KdpBootLogDevice;
static LARGE_INTEGER KdpBootLogPartitionOffset;
static ULONG KdpBootLogClusterSize;
static ULONG KdpBootLogSectorSize;
static PUCHAR KdpBootLogCrashBuffer;
static ROS_STORAGE_DUMP_INTERFACE KdpBootLogStorage;
static BOOLEAN KdpBootLogStorageReady;
static BOOLEAN KdpBootLogStoragePrepared;
static KEVENT KdpBootLogWake;
static KEVENT KdpBootLogStopped;
static volatile BOOLEAN KdpBootLogStopping;
static volatile BOOLEAN KdpBootLogRawRunning;
static PUCHAR KdpBootLogRawBuffer;
static KEVENT KdpBootLogRawWritten;

static ULONG64 KdpBootLogWritten;
static ULONG64 KdpBootLogPosition;
static ULONG64 KdpBootLogReserveEnd;
static PRETRIEVAL_POINTERS_BUFFER KdpBootLogExtents;
static UCHAR KdpBootLogTail[PAGE_SIZE];

static ULONG KdpBootLogFailedWrites;
static NTSTATUS KdpBootLogFailedStatus;
static ULONG64 KdpBootLogFailedBytes;

static NTSTATUS KdpBootLogAppend(_In_reads_bytes_(Length) PCHAR Data, _In_ ULONG Length)
{
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Offset;
    ULONG Keep;
    NTSTATUS Status;

    /* The handle is closed at shutdown (KdShutdownBootLog) before the file
     * system marks the volume clean. Never append after that: a late write
     * would re-dirty the just-cleaned volume. Output still goes to the
     * debugger/serial through the normal KD path. */
    if (KdpBootLogHandle == NULL)
        return STATUS_INVALID_HANDLE;

    Offset.QuadPart = KdpBootLogWritten;
    Status = ZwWriteFile(KdpBootLogHandle, NULL, NULL, NULL, &IoStatus, Data, Length, &Offset, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    KdpBootLogWritten += Length;
    if (KdpBootLogSectorSize != 0)
    {
        Keep = (ULONG)(KdpBootLogWritten % KdpBootLogSectorSize);
        if (Keep <= Length)
            RtlCopyMemory(KdpBootLogTail, Data + Length - Keep, Keep);
        else
            RtlCopyMemory(KdpBootLogTail + Keep - Length, Data, Length);
    }

    return STATUS_SUCCESS;
}

/* The current log is worth more than the previous one when the volume is full. */
static BOOLEAN KdpDropPreviousBootLog(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    ANSI_STRING AnsiName;
    UNICODE_STRING FileName;
    NTSTATUS Status;
    PAGED_CODE();

    if (KdpPreviousBootLogName[0] == '\0')
        return FALSE;

    RtlInitAnsiString(&AnsiName, KdpPreviousBootLogName);
    Status = RtlAnsiStringToUnicodeString(&FileName, &AnsiName, TRUE);
    KdpPreviousBootLogName[0] = '\0';
    if (!NT_SUCCESS(Status))
        return FALSE;

    InitializeObjectAttributes(&ObjectAttributes, &FileName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwDeleteFile(&ObjectAttributes);
    RtlFreeUnicodeString(&FileName);
    return NT_SUCCESS(Status);
}

/* One line reports failed writes before the next text that gets through; LogBytes is the log output missing if this one fails. */
static VOID KdpBootLogWrite(_In_reads_bytes_(Length) PCHAR Data, _In_ ULONG Length, _In_ ULONG64 LogBytes)
{
    CHAR Notice[128];
    NTSTATUS Status = STATUS_SUCCESS;

    if (KdpBootLogFailedWrites != 0)
    {
        RtlStringCbPrintfA(Notice, sizeof(Notice), "\n[%lu writes to this log failed, last status 0x%08lx, %I64u bytes of log output were lost]\n",
                           KdpBootLogFailedWrites, KdpBootLogFailedStatus, KdpBootLogFailedBytes);
        Status = KdpBootLogAppend(Notice, (ULONG)strlen(Notice));
        if (NT_SUCCESS(Status))
        {
            KdpBootLogFailedWrites = 0;
            KdpBootLogFailedBytes = 0;
        }
    }

    if (Length == 0)
        return;

    if (NT_SUCCESS(Status))
        Status = KdpBootLogAppend(Data, Length);
    if (Status == STATUS_DISK_FULL && KdpDropPreviousBootLog())
        Status = KdpBootLogAppend(Data, Length);
    if (!NT_SUCCESS(Status))
    {
        KdpBootLogFailedWrites++;
        KdpBootLogFailedStatus = Status;
        KdpBootLogFailedBytes += LogBytes;
    }
}

static VOID KdpBootLogExtendReserve(VOID)
{
    STARTING_VCN_INPUT_BUFFER StartingVcn;
    PRETRIEVAL_POINTERS_BUFFER Extents;
    PKDP_BOOT_LOG_STATE Published;
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Offset;
    ULONG64 Target;
    ULONG Length;
    NTSTATUS Status;

    if (KdpBootLogReserveEnd < KdpBootLogWritten)
        KdpBootLogReserveEnd = KdpBootLogWritten;

    Target = KdpBootLogWritten + 2 * KDP_BOOT_LOG_RESERVE_SIZE + KdpBootLogClusterSize - 1;
    Target -= Target % KdpBootLogClusterSize;
    while (KdpBootLogReserveEnd < Target)
    {
        Length = (ULONG)min(Target - KdpBootLogReserveEnd, sizeof(KdpBootLogZeroes));
        Offset.QuadPart = KdpBootLogReserveEnd;
        Status = ZwWriteFile(KdpBootLogHandle, NULL, NULL, NULL, &IoStatus, KdpBootLogZeroes, Length, &Offset, NULL);
        if (!NT_SUCCESS(Status))
        {
            KdpBootLogExtents = NULL;
            return;
        }
        KdpBootLogReserveEnd += Length;
    }

    Published = KdpBootLogPublished;
    Extents = (PRETRIEVAL_POINTERS_BUFFER)KdpBootLogExtentBuffers[0];
    if ((Published != NULL) && (Published->Extents == Extents))
        Extents = (PRETRIEVAL_POINTERS_BUFFER)KdpBootLogExtentBuffers[1];

    StartingVcn.StartingVcn.QuadPart = 0;
    Status = ZwFsControlFile(KdpBootLogHandle, NULL, NULL, NULL, &IoStatus, FSCTL_GET_RETRIEVAL_POINTERS, &StartingVcn, sizeof(StartingVcn), Extents, sizeof(KdpBootLogExtentBuffers[0]));
    if (!NT_SUCCESS(Status) || (Status == STATUS_BUFFER_OVERFLOW) || (Extents->ExtentCount == 0) || (Extents->StartingVcn.QuadPart != 0))
    {
        KdpBootLogExtents = NULL;
        return;
    }

    KdpBootLogExtents = Extents;
}

static VOID KdpBootLogPublish(VOID)
{
    PKDP_BOOT_LOG_STATE State;

    if (KdpBootLogExtents == NULL)
    {
        InterlockedExchangePointer((PVOID volatile *)&KdpBootLogPublished, NULL);
        return;
    }

    State = (KdpBootLogPublished == &KdpBootLogStates[0]) ? &KdpBootLogStates[1] : &KdpBootLogStates[0];
    State->Written = KdpBootLogWritten;
    State->RingPosition = KdpBootLogPosition;
    State->ReserveEnd = KdpBootLogReserveEnd;
    State->Extents = KdpBootLogExtents;
    RtlCopyMemory(State->Tail, KdpBootLogTail, (ULONG)(KdpBootLogWritten % KdpBootLogSectorSize));
    InterlockedExchangePointer((PVOID volatile *)&KdpBootLogPublished, State);
}

static VOID KdpBootLogTrim(VOID)
{
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    IO_STATUS_BLOCK IoStatus;

    InterlockedExchangePointer((PVOID volatile *)&KdpBootLogPublished, NULL);
    EndOfFile.EndOfFile.QuadPart = KdpBootLogWritten;
    ZwSetInformationFile(KdpBootLogHandle, &IoStatus, &EndOfFile, sizeof(EndOfFile), FileEndOfFileInformation);
    KdpBootLogReserveEnd = KdpBootLogWritten;
}

static NTSTATUS KdpBootLogTranslate(_In_ PRETRIEVAL_POINTERS_BUFFER Extents, _In_ ULONG64 FileOffset, _In_ ULONG Length, _Out_ PULONG64 DiskByteOffset, _Out_ PULONG ContiguousLength);

/* Once the shutdown has closed the log, the output that follows goes straight to the clusters the
 * file keeps in reserve, through the partition. No file system metadata changes, so the volume the
 * file system has just marked clean stays clean. Each pass writes everything since the close. */
static NTSTATUS KdpBootLogWriteTailRaw(_In_ PKDP_BOOT_LOG_STATE State)
{
    PIO_STACK_LOCATION Stack;
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Offset;
    ULONG64 DiskByteOffset;
    ULONG64 Position;
    ULONG64 Lost;
    ULONG Prefix;
    ULONG Length;
    ULONG Total;
    ULONG Done;
    ULONG Chunk;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    if (State->ReserveEnd <= State->Written)
        return STATUS_DISK_FULL;

    Prefix = (ULONG)(State->Written % KdpBootLogSectorSize);
    RtlCopyMemory(KdpBootLogRawBuffer, State->Tail, Prefix);
    Position = State->RingPosition;
    Length = KdpCopyPrintBufferFrom(&Position, (PCHAR)KdpBootLogRawBuffer + Prefix, (ULONG)min(State->ReserveEnd - State->Written, KDP_BOOT_LOG_RESERVE_SIZE), &Lost);
    Total = ALIGN_UP_BY(Prefix + Length, KdpBootLogSectorSize);
    RtlZeroMemory(KdpBootLogRawBuffer + Prefix + Length, Total - Prefix - Length);

    for (Done = 0; Done < Total; Done += Chunk)
    {
        Status = KdpBootLogTranslate(State->Extents, State->Written - Prefix + Done, Total - Done, &DiskByteOffset, &Chunk);
        if (!NT_SUCCESS(Status))
            return Status;

        Offset.QuadPart = DiskByteOffset - KdpBootLogPartitionOffset.QuadPart;
        KeInitializeEvent(&Event, NotificationEvent, FALSE);
        Irp = IoBuildSynchronousFsdRequest(IRP_MJ_WRITE, KdpBootLogDevice, KdpBootLogRawBuffer + Done, Chunk, &Offset, &Event, &IoStatus);
        if (Irp == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        /* The disk may lose power next: the data must not wait in its cache */
        Stack = IoGetNextIrpStackLocation(Irp);
        Stack->Flags |= SL_WRITE_THROUGH | SL_OVERRIDE_VERIFY_VOLUME;
        Status = IoCallDriver(KdpBootLogDevice, Irp);
        if (Status == STATUS_PENDING)
        {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatus.Status;
        }
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/* Runs until the power goes off, or until the reserve is full */
static VOID KdpBootLogRawLoop(_In_ PKDP_BOOT_LOG_STATE State)
{
    LARGE_INTEGER Interval;
    NTSTATUS Status;
    BOOLEAN Reported = FALSE;

    Interval.QuadPart = -10000LL * KDP_BOOT_LOG_RAW_POLL_MS;
    for (;;)
    {
        KeWaitForSingleObject(&KdpBootLogWake, Executive, KernelMode, FALSE, &Interval);
        Status = KdpBootLogWriteTailRaw(State);
        KeSetEvent(&KdpBootLogRawWritten, IO_NO_INCREMENT, FALSE);
        if (Status == STATUS_DISK_FULL)
            return;
        if (!NT_SUCCESS(Status) && !Reported)
        {
            DPRINT1("KD: The boot log after the shutdown is not written (0x%08lx)\n", Status);
            Reported = TRUE;
        }
    }
}

static VOID NTAPI KdpBootLogThread(_In_ PVOID Context)
{
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Interval;
    CHAR Notice[96];
    ULONG64 ReserveEnd;
    ULONG64 Before;
    ULONG64 Lost;
    ULONG Length;
    BOOLEAN Dirty = FALSE;
    BOOLEAN Trimmed = FALSE;
    BOOLEAN First = TRUE;
    BOOLEAN Raw = FALSE;

    UNREFERENCED_PARAMETER(Context);

    Interval.QuadPart = -10000LL * KDP_BOOT_LOG_POLL_MS;
    for (;;)
    {
        Length = KdpCopyPrintBufferFrom(&KdpBootLogPosition, KdpBootLogBuffer, sizeof(KdpBootLogBuffer), &Lost);
        Dirty = Dirty || (Lost != 0) || (Length != 0);
        if (First)
        {
            /* The log opens after BootExecute, so KD output printed before the
             * open was buffered in the bounded KD print ring; if the ring
             * overflowed, this first drain reports how much was dropped (it is
             * still on the debugger/serial). One line, to serial. */
            if (Lost != 0)
                DPRINT1("KD: boot log opened late; %I64u bytes of earlier output were dropped before open (serial only)\n", Lost);
            First = FALSE;
        }
        if (Lost != 0)
        {
            RtlStringCbPrintfA(Notice, sizeof(Notice), "\n[%I64u bytes of log output were lost before they could be written]\n", Lost);
            KdpBootLogWrite(Notice, (ULONG)strlen(Notice), Lost);
        }

        if ((Length != 0) || (KdpBootLogFailedWrites != 0))
        {
            Before = KdpBootLogWritten;
            KdpBootLogWrite(KdpBootLogBuffer, Length, Length);
            Dirty = Dirty || (KdpBootLogWritten != Before);
        }

        if (KdpBootLogStopping)
        {
            if (!Trimmed)
            {
                /* With a place for the rest of the shutdown, the reserve stays: the next start
                   trims the zeroes the shutdown did not fill (KdpTrimPreviousBootLog) */
                Raw = (KdpBootLogDevice != NULL) && (KdpBootLogExtents != NULL) && (KdpBootLogRawBuffer != NULL) &&
                      (KdpBootLogReserveEnd > KdpBootLogWritten);
                if (!Raw && (KdpBootLogDevice != NULL))
                    KdpBootLogTrim();
                Trimmed = TRUE;
                Dirty = TRUE;
            }
        }
        else if (KdpBootLogDevice != NULL)
        {
            if ((KdpBootLogExtents == NULL) || (KdpBootLogWritten + KDP_BOOT_LOG_RESERVE_SIZE > KdpBootLogReserveEnd))
            {
                ReserveEnd = KdpBootLogReserveEnd;
                KdpBootLogExtendReserve();
                Dirty = Dirty || (KdpBootLogReserveEnd != ReserveEnd);
            }
        }

        if (Dirty && NT_SUCCESS(ZwFlushBuffersFile(KdpBootLogHandle, &IoStatus)))
            Dirty = FALSE;

        if (Trimmed)
        {
            /* Shutdown boundary reached: the pre-shutdown log is drained and the
             * file is trimmed to its final size. Signal the stopper and EXIT the
             * worker, so no shutdown-trailer output is appended after the file
             * system marks the volume clean (such a late append is exactly what
             * re-dirtied the volume in J30b). KdShutdownBootLog closes the handle
             * once this thread has terminated. */
            if (Raw && !Dirty)
            {
                KdpBootLogPublish();
                KeSetEvent(&KdpBootLogStopped, IO_NO_INCREMENT, FALSE);
                if (KdpBootLogPublished != NULL)
                {
                    KdpBootLogRawRunning = TRUE;
                    KdpBootLogRawLoop(KdpBootLogPublished);
                    KdpBootLogRawRunning = FALSE;
                }
            }
            KeSetEvent(&KdpBootLogStopped, IO_NO_INCREMENT, FALSE);
            PsTerminateSystemThread(STATUS_SUCCESS);
            return;
        }
        else if (!Dirty && (KdpBootLogDevice != NULL))
            KdpBootLogPublish();

        if (Length == sizeof(KdpBootLogBuffer))
            continue;

        KeWaitForSingleObject(&KdpBootLogWake, Executive, KernelMode, FALSE, &Interval);
    }
}

static NTSTATUS KdpBootLogQueryDevice(VOID)
{
    PARTITION_INFORMATION_EX PartitionInfo;
    FILE_FS_SIZE_INFORMATION SizeInfo;
    IO_STATUS_BLOCK IoStatus;
    PFILE_OBJECT FileObject;
    PDEVICE_OBJECT Device;
    KEVENT Event;
    PVPB Vpb;
    PIRP Irp;
    NTSTATUS Status;

    Status = ZwQueryVolumeInformationFile(KdpBootLogHandle, &IoStatus, &SizeInfo, sizeof(SizeInfo), FileFsSizeInformation);
    if (!NT_SUCCESS(Status))
        return Status;
    if ((SizeInfo.BytesPerSector == 0) || (SizeInfo.BytesPerSector > PAGE_SIZE) || (SizeInfo.SectorsPerAllocationUnit == 0))
        return STATUS_INVALID_DEVICE_STATE;

    Status = ObReferenceObjectByHandle(KdpBootLogHandle, 0, IoFileObjectType, KernelMode, (PVOID *)&FileObject, NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    Vpb = FileObject->Vpb;
    if ((Vpb == NULL) && (FileObject->DeviceObject != NULL))
        Vpb = FileObject->DeviceObject->Vpb;
    Device = (Vpb != NULL) ? Vpb->RealDevice : NULL;
    ObDereferenceObject(FileObject);
    if (Device == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_DISK_GET_PARTITION_INFO_EX, Device, NULL, 0, &PartitionInfo, sizeof(PartitionInfo), FALSE, &Event, &IoStatus);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    if (!NT_SUCCESS(Status))
        return Status;

    KdpBootLogCrashBuffer = MmAllocateNonCachedMemory(KDP_BOOT_LOG_RESERVE_SIZE + PAGE_SIZE);
    if (KdpBootLogCrashBuffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    KdpBootLogRawBuffer = ExAllocatePoolWithTag(NonPagedPool, KDP_BOOT_LOG_RESERVE_SIZE + PAGE_SIZE, TAG_KDBG);

    KdpBootLogPartitionOffset = PartitionInfo.StartingOffset;
    KdpBootLogSectorSize = SizeInfo.BytesPerSector;
    KdpBootLogClusterSize = SizeInfo.BytesPerSector * SizeInfo.SectorsPerAllocationUnit;
    KdpBootLogDevice = Device;

    RtlZeroMemory(&KdpBootLogStorage, sizeof(KdpBootLogStorage));
    KdpBootLogStorage.BytesPerSector = KdpBootLogSectorSize;
    KeClearEvent(&Event);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_REACTOS_STORAGE_GET_DUMP_INTERFACE, Device, &KdpBootLogStorage, sizeof(KdpBootLogStorage), &KdpBootLogStorage, sizeof(KdpBootLogStorage), FALSE, &Event, &IoStatus);
    if (Irp == NULL)
        return STATUS_SUCCESS;
    Status = IoCallDriver(Device, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    KdpBootLogStorageReady = NT_SUCCESS(Status) &&
                             (KdpBootLogStorage.Version == ROS_STORAGE_DUMP_INTERFACE_VERSION) &&
                             (KdpBootLogStorage.Size >= sizeof(KdpBootLogStorage)) &&
                             (KdpBootLogStorage.Context != NULL) &&
                             (KdpBootLogStorage.BytesPerSector == KdpBootLogSectorSize) &&
                             (KdpBootLogStorage.MaximumTransferLength >= KdpBootLogSectorSize) &&
                             (KdpBootLogStorage.Prepare != NULL) &&
                             (KdpBootLogStorage.WriteRoutine != NULL) &&
                             (KdpBootLogStorage.Flush != NULL);
    if (!KdpBootLogStorageReady)
        DPRINT1("KD: Boot log has no crash-time storage path of its own (0x%08lx)\n", Status);
    return STATUS_SUCCESS;
}

static NTSTATUS KdpBootLogTranslate(_In_ PRETRIEVAL_POINTERS_BUFFER Extents, _In_ ULONG64 FileOffset, _In_ ULONG Length, _Out_ PULONG64 DiskByteOffset, _Out_ PULONG ContiguousLength)
{
    ULONG64 Vcn;
    ULONG64 OffsetInCluster;
    ULONG64 RunStartVcn;
    ULONG64 RunEndVcn;
    ULONG Index;

    Vcn = FileOffset / KdpBootLogClusterSize;
    OffsetInCluster = FileOffset % KdpBootLogClusterSize;
    RunStartVcn = Extents->StartingVcn.QuadPart;
    for (Index = 0; Index < Extents->ExtentCount; Index++)
    {
        RunEndVcn = Extents->Extents[Index].NextVcn.QuadPart;
        if (Vcn < RunEndVcn)
        {
            if (Extents->Extents[Index].Lcn.QuadPart < 0)
                return STATUS_FILE_CORRUPT_ERROR;

            *DiskByteOffset = KdpBootLogPartitionOffset.QuadPart + ((ULONG64)Extents->Extents[Index].Lcn.QuadPart + Vcn - RunStartVcn) * KdpBootLogClusterSize + OffsetInCluster;
            *ContiguousLength = (ULONG)min((ULONG64)Length, (RunEndVcn - Vcn) * KdpBootLogClusterSize - OffsetInCluster);
            return STATUS_SUCCESS;
        }
        RunStartVcn = RunEndVcn;
    }

    return STATUS_END_OF_FILE;
}

NTSTATUS NTAPI KdpWriteBootLogAtCrash(_In_opt_ PROS_STORAGE_DUMP_INTERFACE Storage, _In_opt_ PFILE_OBJECT DumpFileObject)
{
    PKDP_BOOT_LOG_STATE State;
    PHYSICAL_ADDRESS PhysicalAddress;
    ULONG64 DiskByteOffset;
    ULONG64 SectorStart;
    ULONG64 Position;
    ULONG64 Lost;
    PVPB Vpb;
    ULONG Prefix;
    ULONG Length;
    ULONG Total;
    ULONG Done;
    ULONG Chunk;
    NTSTATUS Status;

    State = KdpBootLogPublished;
    if (State == NULL)
        return STATUS_NOT_FOUND;

    if (Storage == NULL)
    {
        if (!KdpBootLogStorageReady)
            return STATUS_NOT_SUPPORTED;
        Storage = &KdpBootLogStorage;
        if (!KdpBootLogStoragePrepared)
        {
            Status = Storage->Prepare(Storage->Context);
            if (!NT_SUCCESS(Status))
                return Status;
            KdpBootLogStoragePrepared = TRUE;
        }
    }
    else
    {
        if (DumpFileObject == NULL)
            return STATUS_NOT_FOUND;
        Vpb = DumpFileObject->Vpb;
        if ((Vpb == NULL) && (DumpFileObject->DeviceObject != NULL))
            Vpb = DumpFileObject->DeviceObject->Vpb;
        if ((Vpb == NULL) || (Vpb->RealDevice != KdpBootLogDevice) || (Storage->BytesPerSector != KdpBootLogSectorSize))
            return STATUS_NOT_SUPPORTED;
    }
    if (State->ReserveEnd <= State->Written)
        return STATUS_DISK_FULL;

    Prefix = (ULONG)(State->Written % KdpBootLogSectorSize);
    SectorStart = State->Written - Prefix;
    RtlCopyMemory(KdpBootLogCrashBuffer, State->Tail, Prefix);

    Position = State->RingPosition;
    Length = KdpCopyPrintBufferFrom(&Position, (PCHAR)KdpBootLogCrashBuffer + Prefix, (ULONG)min(State->ReserveEnd - State->Written, KDP_BOOT_LOG_RESERVE_SIZE), &Lost);
    Total = ALIGN_UP_BY(Prefix + Length, KdpBootLogSectorSize);
    RtlZeroMemory(KdpBootLogCrashBuffer + Prefix + Length, Total - Prefix - Length);

    for (Done = 0; Done < Total; Done += Chunk)
    {
        Status = KdpBootLogTranslate(State->Extents, SectorStart + Done, Total - Done, &DiskByteOffset, &Chunk);
        if (!NT_SUCCESS(Status))
            return Status;

        Chunk = min(Chunk, PAGE_SIZE - BYTE_OFFSET(KdpBootLogCrashBuffer + Done));
        Chunk = ALIGN_DOWN_BY(min(Chunk, Storage->MaximumTransferLength), KdpBootLogSectorSize);
        if (Chunk == 0)
            return STATUS_INVALID_DEVICE_STATE;

        PhysicalAddress = MmGetPhysicalAddress(KdpBootLogCrashBuffer + Done);
        Status = Storage->WriteRoutine(Storage->Context, DiskByteOffset, PhysicalAddress, Chunk);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return Storage->Flush(Storage->Context);
}

VOID NTAPI KdShutdownBootLog(VOID)
{
    LARGE_INTEGER Timeout;
    NTSTATUS Status;
    PAGED_CODE();

    if (KdpBootLogHandle == NULL)
        return;

    KdpBootLogStopping = TRUE;
    KeSetEvent(&KdpBootLogWake, IO_NO_INCREMENT, FALSE);
    Timeout.QuadPart = -10000LL * KDP_BOOT_LOG_STOP_TIMEOUT_MS;
    Status = KeWaitForSingleObject(&KdpBootLogStopped, Executive, KernelMode, FALSE, &Timeout);

    /* Close the boot-log handle before the I/O manager's phase-0 shutdown
     * notification marks the system volume clean, so nothing can append to the
     * file afterwards and re-dirty it. Only close once the writer has confirmed
     * it drained, trimmed and exited (STATUS_SUCCESS); if the bounded wait
     * elapsed the writer may still be running, so leave the handle rather than
     * close it out from under that thread. */
    if (Status == STATUS_SUCCESS)
    {
        ZwClose(KdpBootLogHandle);
        KdpBootLogHandle = NULL;
    }
    else
    {
        /* The writer did not confirm it stopped within the bounded wait, so the
         * handle is deliberately left open rather than closed under a possibly
         * still-running thread. That means this boot's shutdown trailer may
         * still append and re-dirty the volume; log it so a lab can tell this
         * path apart from the normal clean close. */
        DPRINT1("KD: Boot log writer did not stop in time (0x%08lx); handle left open, volume may re-dirty this shutdown\n",
                Status);
    }
}

/* Right before the power request: the second of two passes of the writer starts after this call, so a whole
   pass covers what was printed before it. Each wait is bounded in time. */
VOID NTAPI KdFlushBootLogAtShutdown(VOID)
{
    LARGE_INTEGER Timeout;
    ULONG Pass;
    PAGED_CODE();

    if (!KdpBootLogStopping || !KdpBootLogRawRunning)
        return;

    Timeout.QuadPart = -10000LL * KDP_BOOT_LOG_FINAL_TIMEOUT_MS;
    for (Pass = 0; Pass < 2; Pass++)
    {
        KeClearEvent(&KdpBootLogRawWritten);
        KeSetEvent(&KdpBootLogWake, IO_NO_INCREMENT, FALSE);
        if (KeWaitForSingleObject(&KdpBootLogRawWritten, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS)
            return;
    }
}

VOID NTAPI KdInitializeBootLog(_In_ PLOADER_PARAMETER_BLOCK LoaderBlock)
{
    PAGED_CODE();

    /*
     * Record the target path and prime the writer's control events, but DO NOT
     * open the file or start the writer here. This runs pre-smss, before the
     * BootExecute list (autochk) and before the paging file and registry hives
     * open. Opening lastboot.log this early would (1) keep a handle on the boot
     * volume that defeats autochk's FSCTL_LOCK_VOLUME (which needs the volume's
     * OpenHandleCount == 1) and (2) dirty the volume before autochk checks it,
     * so C: would be checked - and never cleared - on every boot. The open is
     * deferred to KdStartBootLog, called once the first paging file exists
     * (right after BootExecute). KD output buffers in the KD print ring and
     * still reaches the debugger/serial until then.
     */
    RtlStringCbPrintfA(KdpBootLogName, sizeof(KdpBootLogName), "\\ArcName\\%s\\lastboot.log", LoaderBlock->ArcBootDeviceName);
    RtlStringCbPrintfA(KdpPreviousBootLogName, sizeof(KdpPreviousBootLogName), "\\ArcName\\%s\\lastboot.prev.log", LoaderBlock->ArcBootDeviceName);
    KeInitializeEvent(&KdpBootLogWake, SynchronizationEvent, FALSE);
    KeInitializeEvent(&KdpBootLogStopped, NotificationEvent, FALSE);
    KeInitializeEvent(&KdpBootLogRawWritten, NotificationEvent, FALSE);
}

/* A boot that shut down or crashed leaves zeroes of its reserve after the text */
static VOID KdpTrimPreviousBootLog(_In_ HANDLE FileHandle)
{
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    FILE_STANDARD_INFORMATION Standard;
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Offset;
    ULONG64 End;
    ULONG64 Scanned = 0;
    ULONG Length;
    ULONG Index;
    PAGED_CODE();

    if (!NT_SUCCESS(ZwQueryInformationFile(FileHandle, &IoStatus, &Standard, sizeof(Standard), FileStandardInformation)))
        return;

    /* The writer thread is not running yet, so its buffer is free */
    End = Standard.EndOfFile.QuadPart;
    while ((End > 0) && (Scanned < 4 * KDP_BOOT_LOG_RESERVE_SIZE))
    {
        Length = (ULONG)min(End, sizeof(KdpBootLogBuffer));
        Offset.QuadPart = End - Length;
        if (!NT_SUCCESS(ZwReadFile(FileHandle, NULL, NULL, NULL, &IoStatus, KdpBootLogBuffer, Length, &Offset, NULL)) ||
            (IoStatus.Information != Length))
            break;
        for (Index = Length; (Index > 0) && (KdpBootLogBuffer[Index - 1] == 0); Index--);
        End -= Length - Index;
        Scanned += Length;
        if (Index != 0)
            break;
    }

    if (End != (ULONG64)Standard.EndOfFile.QuadPart)
    {
        EndOfFile.EndOfFile.QuadPart = End;
        ZwSetInformationFile(FileHandle, &IoStatus, &EndOfFile, sizeof(EndOfFile), FileEndOfFileInformation);
    }
}

static VOID KdpKeepPreviousBootLog(_In_ PUNICODE_STRING FileName)
{
    static const WCHAR PreviousName[] = L"lastboot.prev.log";
    UCHAR Buffer[FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + sizeof(PreviousName)];
    PFILE_RENAME_INFORMATION Rename = (PFILE_RENAME_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE FileHandle;
    NTSTATUS Status;
    PAGED_CODE();

    InitializeObjectAttributes(&ObjectAttributes, FileName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&FileHandle, DELETE | WRITE_DAC | FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return;

    /* An older version may have left the file readable for everyone */
    Status = ZwSetSecurityObject(FileHandle, DACL_SECURITY_INFORMATION, SeSystemFileSd);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(FileHandle);
        return;
    }

    /* Before the writer thread starts: the trim borrows its buffer */
    KdpTrimPreviousBootLog(FileHandle);

    RtlZeroMemory(Buffer, sizeof(Buffer));
    Rename->ReplaceIfExists = TRUE;
    Rename->FileNameLength = sizeof(PreviousName) - sizeof(WCHAR);
    RtlCopyMemory(Rename->FileName, PreviousName, Rename->FileNameLength);
    Status = ZwSetInformationFile(FileHandle, &IoStatus, Rename, sizeof(Buffer), FileRenameInformation);
    if (!NT_SUCCESS(Status))
        DPRINT1("KD: The previous boot log is not kept (0x%08lx)\n", Status);
    ZwClose(FileHandle);
}

VOID NTAPI KdStartBootLog(VOID)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    ANSI_STRING AnsiName;
    UNICODE_STRING FileName;
    IO_STATUS_BLOCK IoStatus;
    HANDLE ThreadHandle;
    KPRIORITY Priority;
    NTSTATUS Status;
    PAGED_CODE();

    /*
     * Called after BootExecute (from the first paging-file creation, next to
     * IoInitializeCrashDump). Open the boot log now that autochk has run and
     * could lock/clear the volume, and start the writer, whose first pass drains
     * the KD print ring that buffered the early-boot output. Runs once; a second
     * caller (another paging file) finds the handle already set and returns.
     */
    if (KdpBootLogHandle != NULL || KdpBootLogName[0] == '\0')
        return;

    RtlInitAnsiString(&AnsiName, KdpBootLogName);
    Status = RtlAnsiStringToUnicodeString(&FileName, &AnsiName, TRUE);
    if (!NT_SUCCESS(Status))
        return;

    /* Must stay before PsCreateSystemThread below: KdpTrimPreviousBootLog uses the writer's buffer */
    KdpKeepPreviousBootLog(&FileName);
    InitializeObjectAttributes(&ObjectAttributes, &FileName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, SeSystemFileSd);
    Status = ZwCreateFile(&KdpBootLogHandle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY | FILE_WRITE_THROUGH, NULL, 0);
    if (Status == STATUS_DISK_FULL && KdpDropPreviousBootLog())
        Status = ZwCreateFile(&KdpBootLogHandle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_SEQUENTIAL_ONLY | FILE_WRITE_THROUGH, NULL, 0);
    RtlFreeUnicodeString(&FileName);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("KD: Boot log %s not opened (0x%08lx)\n", KdpBootLogName, Status);
        KdpBootLogHandle = NULL;
        return;
    }

    Status = KdpBootLogQueryDevice();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("KD: Boot log %s is not saved at a crash (0x%08lx)\n", KdpBootLogName, Status);
        KdpBootLogDevice = NULL;
    }

    Status = PsCreateSystemThread(&ThreadHandle, THREAD_ALL_ACCESS, NULL, NULL, NULL, KdpBootLogThread, NULL);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("KD: Boot log writer not started (0x%08lx)\n", Status);
        ZwClose(KdpBootLogHandle);
        KdpBootLogHandle = NULL;
        return;
    }

    Priority = HIGH_PRIORITY;
    ZwSetInformationThread(ThreadHandle, ThreadPriority, &Priority, sizeof(Priority));
    ZwClose(ThreadHandle);
}
