/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel-mode extended attribute requests on a file object
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* PRIVATE FUNCTIONS *********************************************************/

static
IO_COMPLETION_ROUTINE FsRtlpKernelEaComplete;

static
NTSTATUS
NTAPI
FsRtlpKernelEaComplete(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_reads_opt_(_Inexpressible_("varies")) PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);

    /* The caller reads the status out of the IRP and frees it itself */
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*
 * Build, send and wait for one EA request on a file object. The buffers come
 * from a kernel-mode caller and are already in system space, so they are
 * handed to the file system as the system buffer rather than copied.
 */
static
NTSTATUS
FsRtlpKernelEaRequest(
    _In_ PFILE_OBJECT FileObject,
    _In_ UCHAR MajorFunction,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _In_opt_ PVOID EaList,
    _In_ ULONG EaListLength,
    _In_opt_ PULONG EaIndex,
    _In_ UCHAR Flags,
    _Out_opt_ PULONG LengthReturned)
{
    PDEVICE_OBJECT DeviceObject;
    PIO_STACK_LOCATION Stack;
    BOOLEAN LockedFileObject = FALSE;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    PAGED_CODE();

    /*
     * A handle opened on the device itself never reached a file system, so
     * there is nothing to ask. Windows answers this before it touches the
     * caller's output, and the test checks that it is left alone.
     */
    if (FileObject->Flags & FO_DIRECT_DEVICE_OPEN)
        return STATUS_INVALID_DEVICE_REQUEST;

    DeviceObject = IoGetRelatedDeviceObject(FileObject);
    if (DeviceObject == NULL)
        return STATUS_INVALID_DEVICE_REQUEST;

    if (FileObject->Flags & FO_SYNCHRONOUS_IO)
    {
        Status = IopLockFileObject(FileObject, KernelMode);
        if (!NT_SUCCESS(Status))
            return Status;
        LockedFileObject = TRUE;
    }

    Irp = IoAllocateIrp(DeviceObject->StackSize, FALSE);
    if (Irp == NULL)
    {
        if (LockedFileObject)
            IopUnlockFileObject(FileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeEvent(&Event, NotificationEvent, FALSE);

    Irp->RequestorMode = KernelMode;
    Irp->Flags = IRP_SYNCHRONOUS_API;
    Irp->Tail.Overlay.Thread = PsGetCurrentThread();
    Irp->Tail.Overlay.OriginalFileObject = FileObject;

    /*
     * The buffer goes in UserBuffer and nowhere else. Measured on Windows 11
     * 26100.1742: both of these send the caller's own pointer as UserBuffer
     * with AssociatedIrp.SystemBuffer NULL and no MDL, for the query as well
     * as the set. Filling the system buffer too, which this did, is not what
     * a file system is given, and it is not harmless: a file system that
     * prefers the system buffer when one is there would take a path Windows
     * never sends it down. Nothing needs to be copied or mapped, because
     * RequestorMode is KernelMode and the buffer is already in system space.
     */
    Irp->UserBuffer = Buffer;

    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MajorFunction = MajorFunction;

    /*
     * A set is marked as a kernel call and a query is not. Measured in the
     * same run: IRP_MJ_SET_EA arrives with MinorFunction 4, IRP_MN_KERNEL_CALL,
     * while IRP_MJ_QUERY_EA arrives with 0, and ZwSetEaFile sends 0 as well.
     * The mark is the only thing that tells a file system this set came from
     * the kernel rather than through the system call, which is what lets it
     * hold the $Kernel. prefix against an ordinary caller.
     */
    if (MajorFunction == IRP_MJ_SET_EA)
        Stack->MinorFunction = IRP_MN_KERNEL_CALL;

    Stack->FileObject = FileObject;
    Stack->Flags = Flags;

    if (MajorFunction == IRP_MJ_QUERY_EA)
    {
        Stack->Parameters.QueryEa.Length = Length;
        Stack->Parameters.QueryEa.EaList = EaList;
        Stack->Parameters.QueryEa.EaListLength = EaListLength;
        Stack->Parameters.QueryEa.EaIndex = (EaIndex != NULL) ? *EaIndex : 0;
    }
    else
    {
        Stack->Parameters.SetEa.Length = Length;
    }

    IoSetCompletionRoutine(Irp,
                           FsRtlpKernelEaComplete,
                           &Event,
                           TRUE,
                           TRUE,
                           TRUE);

    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
    }

    Status = Irp->IoStatus.Status;
    if ((LengthReturned != NULL) && (MajorFunction == IRP_MJ_QUERY_EA) &&
        NT_SUCCESS(Status))
    {
        *LengthReturned = (ULONG)Irp->IoStatus.Information;
    }

    IoFreeIrp(Irp);

    if (LockedFileObject)
        IopUnlockFileObject(FileObject);

    return Status;
}

/* PUBLIC FUNCTIONS **********************************************************/

/*
 * These two carry no calling convention, because the header declares them
 * that way: they exist only on 64-bit Windows, where there is one. Saying
 * NTAPI here is a conflicting declaration when the kernel is built for i386.
 */

/*
 * @implemented
 */
NTSTATUS
FsRtlQueryKernelEaFile(
    _In_ PFILE_OBJECT FileObject,
    _Out_writes_bytes_to_(Length, *LengthReturned) PVOID ReturnedEaData,
    _In_ ULONG Length,
    _In_ BOOLEAN ReturnSingleEntry,
    _In_reads_bytes_opt_(EaListLength) PVOID EaList,
    _In_ ULONG EaListLength,
    _In_opt_ PULONG EaIndex,
    _In_ BOOLEAN RestartScan,
    _Out_opt_ PULONG LengthReturned)
{
    UCHAR Flags = 0;

    PAGED_CODE();

    if ((FileObject == NULL) || (ReturnedEaData == NULL) || (Length == 0))
        return STATUS_INVALID_PARAMETER;

    if (ReturnSingleEntry)
        Flags |= SL_RETURN_SINGLE_ENTRY;
    if (RestartScan)
        Flags |= SL_RESTART_SCAN;
    if (EaIndex != NULL)
        Flags |= SL_INDEX_SPECIFIED;

    return FsRtlpKernelEaRequest(FileObject,
                                 IRP_MJ_QUERY_EA,
                                 ReturnedEaData,
                                 Length,
                                 EaList,
                                 EaListLength,
                                 EaIndex,
                                 Flags,
                                 LengthReturned);
}

/*
 * @implemented
 */
NTSTATUS
FsRtlSetKernelEaFile(
    _In_ PFILE_OBJECT FileObject,
    _In_reads_bytes_(Length) PVOID EaBuffer,
    _In_ ULONG Length)
{
    PAGED_CODE();

    if ((FileObject == NULL) || (EaBuffer == NULL) || (Length == 0))
        return STATUS_INVALID_PARAMETER;

    return FsRtlpKernelEaRequest(FileObject,
                                 IRP_MJ_SET_EA,
                                 EaBuffer,
                                 Length,
                                 NULL,
                                 0,
                                 NULL,
                                 0,
                                 NULL);
}
