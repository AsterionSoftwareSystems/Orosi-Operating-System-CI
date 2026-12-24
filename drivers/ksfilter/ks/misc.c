/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/ksfilter/ks/misc.c
 * PURPOSE:         KS Allocator functions
 * PROGRAMMER:      Johannes Anderwald
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

#define TAG_KS 'ssKK'

UCHAR KspNarrowStreamMarker;

BOOLEAN
KspIs32bitRequest(
    IN PIRP Irp)
{
#ifdef _WIN64
    return IoIs32bitProcess(Irp);
#else
    UNREFERENCED_PARAMETER(Irp);
    return FALSE;
#endif
}

static
VOID
KspNarrowStreamHeaders(
    PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    ULONG WideLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR Buffer = Irp->AssociatedIrp.SystemBuffer;
    ULONG WideOffset = 0, Offset = 0, Returned = 0;

    while (Buffer && WideLength - WideOffset >= sizeof(KSSTREAM_HEADER))
    {
        KSSTREAM_HEADER Wide = *(PKSSTREAM_HEADER)(Buffer + WideOffset);
        PKSSTREAM_HEADER32 Narrow = (PKSSTREAM_HEADER32)(Buffer + Offset);

        if (Wide.Size < sizeof(KSSTREAM_HEADER) || Wide.Size > WideLength - WideOffset)
            break;

        Narrow->Size = Wide.Size - (sizeof(KSSTREAM_HEADER) - sizeof(KSSTREAM_HEADER32));
        Narrow->TypeSpecificFlags = Wide.TypeSpecificFlags;
        Narrow->PresentationTime = Wide.PresentationTime;
        Narrow->Duration = Wide.Duration;
        Narrow->FrameExtent = Wide.FrameExtent;
        Narrow->DataUsed = Wide.DataUsed;
        Narrow->Data = PtrToUlong(Wide.Data);
        Narrow->OptionsFlags = Wide.OptionsFlags;
        RtlMoveMemory(Narrow + 1, Buffer + WideOffset + sizeof(KSSTREAM_HEADER), Wide.Size - sizeof(KSSTREAM_HEADER));

        WideOffset += Wide.Size;
        Offset += Narrow->Size;
        if (WideOffset <= Irp->IoStatus.Information)
            Returned = Offset;
    }

    Irp->IoStatus.Information = Returned;
    IoStack->Parameters.DeviceIoControl.OutputBufferLength = Offset;
}

VOID
CompleteRequest(
    PIRP Irp,
    CCHAR PriorityBoost)
{
    DPRINT("Completing IRP %p Status %x\n", Irp, Irp->IoStatus.Status);

    ASSERT(Irp->IoStatus.Status != STATUS_PENDING);

    if (Irp->Tail.Overlay.DriverContext[3] == &KspNarrowStreamMarker)
    {
        Irp->Tail.Overlay.DriverContext[3] = NULL;
        KspNarrowStreamHeaders(Irp);
    }

    IoCompleteRequest(Irp, PriorityBoost);
}

PVOID
AllocateItem(
    IN POOL_TYPE PoolType,
    IN SIZE_T NumberOfBytes)
{
    return ExAllocatePoolZero(PoolType, NumberOfBytes, TAG_KS);
}

VOID
FreeItem(
    IN PVOID Item)
{
    ExFreePoolWithTag(Item, TAG_KS);
}

/* Copies from the memory of the caller */
NTSTATUS
KspReadRequest(
    IN PIRP Irp,
    OUT PVOID Target,
    IN const VOID *Source,
    IN ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Irp->RequestorMode == KernelMode)
    {
        RtlCopyMemory(Target, Source, Length);
        return STATUS_SUCCESS;
    }

    _SEH2_TRY
    {
        ProbeForRead(Source, Length, sizeof(UCHAR));
        RtlCopyMemory(Target, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
KspWriteResult(
    IN PIRP Irp,
    OUT PVOID Target,
    IN const VOID *Source,
    IN ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Irp->RequestorMode == KernelMode)
    {
        RtlCopyMemory(Target, Source, Length);
        return STATUS_SUCCESS;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Target, Length, sizeof(UCHAR));
        RtlCopyMemory(Target, Source, Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
KspProbeResult(
    IN PIRP Irp,
    IN PVOID Target,
    IN ULONG Length)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Irp->RequestorMode == KernelMode)
        return STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForWrite(Target, Length, sizeof(UCHAR));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/* The I/O manager frees the buffer when the request is completed */
NTSTATUS
KspAllocateRequestBuffer(
    IN PIRP Irp,
    IN ULONG Length)
{
    PVOID Buffer = AllocateItem(NonPagedPool, Length);

    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    KspFreeRequestBuffer(Irp);
    Irp->AssociatedIrp.SystemBuffer = Buffer;
    Irp->Flags |= IRP_DEALLOCATE_BUFFER | IRP_BUFFERED_IO;
    return STATUS_SUCCESS;
}

VOID
KspFreeRequestBuffer(
    IN PIRP Irp)
{
    if (Irp->AssociatedIrp.SystemBuffer && (Irp->Flags & IRP_DEALLOCATE_BUFFER))
        ExFreePool(Irp->AssociatedIrp.SystemBuffer);

    Irp->AssociatedIrp.SystemBuffer = NULL;
    Irp->Flags &= ~(IRP_DEALLOCATE_BUFFER | IRP_BUFFERED_IO | IRP_INPUT_OPERATION);
}

NTSTATUS
KspCopyCreateRequest(
    IN PIRP Irp,
    IN LPWSTR ObjectClass,
    IN OUT PULONG Size,
    OUT PVOID * Result)
{
    PIO_STACK_LOCATION IoStack;
    SIZE_T ObjectLength, ParametersLength;
    PVOID Buffer;

    /* get current irp stack */
    IoStack = IoGetCurrentIrpStackLocation(Irp);

    /* get object class length */
    ObjectLength = (wcslen(ObjectClass) + 1) * sizeof(WCHAR);

    /* check for minium length requirement */
    if (ObjectLength  + *Size > IoStack->FileObject->FileName.MaximumLength)
        return STATUS_UNSUCCESSFUL;

    /* extract parameters length */
    ParametersLength = IoStack->FileObject->FileName.MaximumLength - ObjectLength;

    /* allocate buffer */
    Buffer = AllocateItem(NonPagedPool, ParametersLength);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* copy parameters */
    RtlMoveMemory(Buffer, &IoStack->FileObject->FileName.Buffer[ObjectLength / sizeof(WCHAR)], ParametersLength);

    /* store result */
    *Result = Buffer;
    *Size = (ULONG)ParametersLength;

    return STATUS_SUCCESS;
}

/*
    @implemented
*/
KSDDKAPI
PVOID
NTAPI
KsGetObjectFromFileObject(
    IN PFILE_OBJECT FileObject)
{
    PKSIOBJECT_HEADER ObjectHeader;

    /* get object header */
    ObjectHeader = (PKSIOBJECT_HEADER)FileObject->FsContext2;

    /* return associated object */
    return ObjectHeader->ObjectType;
}

/*
    @implemented
*/
KSDDKAPI
KSOBJECTTYPE
NTAPI
KsGetObjectTypeFromFileObject(
    IN PFILE_OBJECT FileObject)
{
    PKSIOBJECT_HEADER ObjectHeader;

    /* get object header */
    ObjectHeader = (PKSIOBJECT_HEADER)FileObject->FsContext2;
    /* return type */
    return ObjectHeader->Type;
}

/*
    @implemented
*/
KSOBJECTTYPE
NTAPI
KsGetObjectTypeFromIrp(
    IN PIRP  Irp)
{
    PKSIOBJECT_HEADER ObjectHeader;
    PIO_STACK_LOCATION IoStack;

    /* get current irp stack */
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    /* get object header */
    ObjectHeader = (PKSIOBJECT_HEADER)IoStack->FileObject->FsContext2;
    /* return type */
    return ObjectHeader->Type;
}

/*
    @implemented
*/
PUNKNOWN
NTAPI
KsGetOuterUnknown(
    IN PVOID  Object)
{
    PKSBASIC_HEADER BasicHeader = (PKSBASIC_HEADER)((ULONG_PTR)Object - sizeof(KSBASIC_HEADER));

    /* sanity check */
    ASSERT(BasicHeader->Type == KsObjectTypeDevice || BasicHeader->Type == KsObjectTypeFilterFactory ||
           BasicHeader->Type == KsObjectTypeFilter || BasicHeader->Type == KsObjectTypePin);

    /* return objects outer unknown */
    return BasicHeader->OuterUnknown;
}

/*
    @implemented
*/
KSDDKAPI
PVOID
NTAPI
KsGetParent(
    IN PVOID Object)
{
    PKSBASIC_HEADER BasicHeader = (PKSBASIC_HEADER)((ULONG_PTR)Object - sizeof(KSBASIC_HEADER));
    /* sanity check */
    ASSERT(BasicHeader->Parent.KsDevice != NULL);
    /* return object type */
    return (PVOID)BasicHeader->Parent.KsDevice;
}
