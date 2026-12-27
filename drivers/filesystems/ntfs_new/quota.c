/*
 * PROJECT:     Orosi NTFS file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IRP_MJ_QUERY_QUOTA and IRP_MJ_SET_QUOTA: the per-user entries of $Extend\$Quota
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntfspch.h"

#define NDEBUG

#ifdef ALLOC_PRAGMA
#pragma alloc_text(PAGE, NtfsFsdQueryQuota)
#pragma alloc_text(PAGE, NtfsFsdSetQuota)
#endif

/*
 * A $Q entry holds a quota record: version, flags, bytes charged, change time, threshold, limit,
 * the time the threshold was passed, then the SID of the user. Owner ids below 0x100 are the
 * volume's own (1 is the defaults entry); user entries start at 0x100.
 */
#define NTFS_QUOTA_FIRST_USER_ID       0x100
#define NTFS_QUOTA_RECORD_VERSION      2
#define NTFS_QUOTA_RECORD_FLAGS        0x04
#define NTFS_QUOTA_RECORD_USED         0x08
#define NTFS_QUOTA_RECORD_CHANGE_TIME  0x10
#define NTFS_QUOTA_RECORD_THRESHOLD    0x18
#define NTFS_QUOTA_RECORD_LIMIT        0x20
#define NTFS_QUOTA_RECORD_EXCEEDED     0x28
#define NTFS_QUOTA_RECORD_SID          0x30
#define NTFS_QUOTA_SID_MAX_LENGTH      68
#define NTFS_QUOTA_RECORD_MAX          (NTFS_QUOTA_RECORD_SID + NTFS_QUOTA_SID_MAX_LENGTH)
#define NTFS_QUOTA_FLAG_DEFAULT_LIMITS 0x00000001
#define NTFS_QUOTA_FLAG_ID_DELETED     0x00000004

/* The SID of a user record, or NULL when the record holds none that is whole */
static
PSID
NtfsQuotaRecordSid(
    _In_reads_bytes_(Length) PUCHAR Record,
    _In_ ULONG Length)
{
    PSID Sid = (PSID)(Record + NTFS_QUOTA_RECORD_SID);

    if (Length < NTFS_QUOTA_RECORD_SID + FIELD_OFFSET(SID, SubAuthority) ||
        Length - NTFS_QUOTA_RECORD_SID < RtlLengthRequiredSid(((PISID)Sid)->SubAuthorityCount) ||
        !RtlValidSid(Sid))
    {
        return NULL;
    }
    return Sid;
}

/* Reads the user record of one owner id; FALSE when there is no live one */
static
BOOLEAN
NtfsReadQuotaUser(
    _In_ PVolumeContextBlock VolCB,
    _In_ ULONG OwnerId,
    _Out_writes_bytes_(NTFS_QUOTA_RECORD_MAX) PUCHAR Record,
    _Out_ PULONG Length)
{
    ULONG Found;

    *Length = NTFS_QUOTA_RECORD_MAX;
    return NT_SUCCESS(NtfsVolumeNextQuotaEntry(VolCB->DiskVolume, OwnerId, TRUE, &Found, Record, Length)) &&
           Found == OwnerId && NtfsQuotaRecordSid(Record, *Length) &&
           !(*(PULONG)(Record + NTFS_QUOTA_RECORD_FLAGS) & NTFS_QUOTA_FLAG_ID_DELETED);
}

/* Appends one FILE_QUOTA_INFORMATION; FALSE when it does not fit */
static
BOOLEAN
NtfsAppendQuotaInformation(
    _Out_writes_bytes_(Capacity) PUCHAR Output,
    _In_ ULONG Capacity,
    _Inout_ PULONG Written,
    _Inout_ PFILE_QUOTA_INFORMATION *Last,
    _In_reads_bytes_(Length) PUCHAR Record,
    _In_ ULONG Length)
{
    PSID Sid = NtfsQuotaRecordSid(Record, Length);
    ULONG SidLength = RtlLengthSid(Sid);
    ULONG Size = ALIGN_UP_BY(FIELD_OFFSET(FILE_QUOTA_INFORMATION, Sid) + SidLength, sizeof(LONGLONG));
    ULONG Start = ALIGN_UP_BY(*Written, sizeof(LONGLONG));
    PFILE_QUOTA_INFORMATION Info;

    /* The last entry needs only its own bytes, not the padding after them */
    if (Start > Capacity || FIELD_OFFSET(FILE_QUOTA_INFORMATION, Sid) + SidLength > Capacity - Start)
        return FALSE;
    Info = (PFILE_QUOTA_INFORMATION)(Output + Start);
    RtlZeroMemory(Info, min(Size, Capacity - Start));
    Info->SidLength = SidLength;
    Info->ChangeTime.QuadPart = *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_CHANGE_TIME);
    Info->QuotaUsed.QuadPart = *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_USED);
    Info->QuotaThreshold.QuadPart = *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_THRESHOLD);
    Info->QuotaLimit.QuadPart = *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_LIMIT);
    RtlCopyMemory(&Info->Sid, Sid, SidLength);
    if (*Last)
        (*Last)->NextEntryOffset = (ULONG)((PUCHAR)Info - (PUCHAR)*Last);
    *Last = Info;
    *Written = Start + FIELD_OFFSET(FILE_QUOTA_INFORMATION, Sid) + SidLength;
    return TRUE;
}

/*
 * Answers either the SIDs of a list, in its order, or the entries in owner id order from the
 * handle's cursor (or from StartSid). SIDs without an entry are left out.
 */
static
NTSTATUS
NtfsQueryQuota(
    _In_ PVolumeContextBlock VolCB,
    _In_ PFileContextBlock FileCB,
    _In_ PIO_STACK_LOCATION IrpSp,
    _Out_writes_bytes_(IrpSp->Parameters.QueryQuota.Length) PUCHAR Output,
    _Out_ PULONG Written,
    _Inout_updates_bytes_(NTFS_QUOTA_RECORD_MAX) PUCHAR Record)
{
    ULONG Capacity = IrpSp->Parameters.QueryQuota.Length, Length, OwnerId, Next;
    PUCHAR List = (PUCHAR)IrpSp->Parameters.QueryQuota.SidList;
    ULONG ListLength = IrpSp->Parameters.QueryQuota.SidListLength;
    BOOLEAN Single = BooleanFlagOn(IrpSp->Flags, SL_RETURN_SINGLE_ENTRY);
    PFILE_QUOTA_INFORMATION Last = NULL;
    ULONG Count = 0;
    NTSTATUS Status;

    *Written = 0;
    if (List)
    {
        ULONG Offset = 0;

        for (;;)
        {
            PFILE_GET_QUOTA_INFORMATION Get = (PFILE_GET_QUOTA_INFORMATION)(List + Offset);

            if (ListLength - Offset < FIELD_OFFSET(FILE_GET_QUOTA_INFORMATION, Sid) ||
                Get->SidLength > ListLength - Offset - FIELD_OFFSET(FILE_GET_QUOTA_INFORMATION, Sid) ||
                Get->SidLength < FIELD_OFFSET(SID, SubAuthority) || !RtlValidSid(&Get->Sid) ||
                RtlLengthSid(&Get->Sid) != Get->SidLength)
            {
                return STATUS_QUOTA_LIST_INCONSISTENT;
            }
            if (NT_SUCCESS(NtfsVolumeLookupQuotaOwner(VolCB->DiskVolume, &Get->Sid, Get->SidLength, &OwnerId)) &&
                NtfsReadQuotaUser(VolCB, OwnerId, Record, &Length))
            {
                if (!NtfsAppendQuotaInformation(Output, Capacity, Written, &Last, Record, Length))
                    return Count ? STATUS_BUFFER_OVERFLOW : STATUS_BUFFER_TOO_SMALL;
                Count++;
                if (Single)
                    break;
            }
            if (!Get->NextEntryOffset)
                break;
            if (Get->NextEntryOffset > ListLength - Offset || (Get->NextEntryOffset & 3))
                return STATUS_QUOTA_LIST_INCONSISTENT;
            Offset += Get->NextEntryOffset;
        }
        return Count ? STATUS_SUCCESS : STATUS_NO_MORE_ENTRIES;
    }

    /* Where the scan goes on: a start SID, a restart, or the handle's cursor */
    if (IrpSp->Parameters.QueryQuota.StartSid)
    {
        PSID StartSid = IrpSp->Parameters.QueryQuota.StartSid;

        Status = NtfsVolumeLookupQuotaOwner(VolCB->DiskVolume, StartSid, RtlLengthSid(StartSid), &Next);
        if (!NT_SUCCESS(Status))
            return Status == STATUS_NOT_FOUND ? STATUS_NO_MORE_ENTRIES : Status;
    }
    else if (BooleanFlagOn(IrpSp->Flags, SL_RESTART_SCAN) || !FileCB->QuotaScanStarted)
    {
        Next = NTFS_QUOTA_FIRST_USER_ID;
    }
    else
    {
        Next = FileCB->QuotaNextOwnerId;
    }
    FileCB->QuotaScanStarted = TRUE;

    for (;;)
    {
        Length = NTFS_QUOTA_RECORD_MAX;
        Status = NtfsVolumeNextQuotaEntry(VolCB->DiskVolume, max(Next, (ULONG)NTFS_QUOTA_FIRST_USER_ID), TRUE,
                                          &OwnerId, Record, &Length);
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
            return Status;
        /* A record longer than any SID allows is not a user entry and is passed over */
        if (Status != STATUS_BUFFER_OVERFLOW && NtfsQuotaRecordSid(Record, Length) &&
            !(*(PULONG)(Record + NTFS_QUOTA_RECORD_FLAGS) & NTFS_QUOTA_FLAG_ID_DELETED))
        {
            if (!NtfsAppendQuotaInformation(Output, Capacity, Written, &Last, Record, Length))
            {
                FileCB->QuotaNextOwnerId = OwnerId;
                return Count ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
            }
            Count++;
        }
        if (OwnerId == MAXULONG)
        {
            Next = MAXULONG;
            break;
        }
        Next = OwnerId + 1;
        if (Single && Count)
            break;
    }
    FileCB->QuotaNextOwnerId = Next;
    return Count ? STATUS_SUCCESS : STATUS_NO_MORE_ENTRIES;
}

_Function_class_(IRP_MJ_QUERY_QUOTA)
_Function_class_(DRIVER_DISPATCH)
NTSTATUS
NTAPI
NtfsFsdQueryQuota(_In_ PDEVICE_OBJECT VolumeDeviceObject,
                  _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp;
    PFileContextBlock FileCB;
    PVolumeContextBlock VolCB;
    PVOID Buffer;
    PUCHAR Record = NULL;
    ULONG Written = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (VolumeDeviceObject != NtfsDiskFileSystemDeviceObject)
        NtfsBindVolumeDisk((PVolumeContextBlock)VolumeDeviceObject->DeviceExtension);
    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    VolCB = (PVolumeContextBlock)VolumeDeviceObject->DeviceExtension;
    Irp->IoStatus.Information = 0;
    FileCB = IrpSp->FileObject ? NtfsGetFileContext(IrpSp->FileObject) : NULL;
    if (VolumeDeviceObject == NtfsDiskFileSystemDeviceObject || !FileCB || !VolCB || !VolCB->DiskVolume)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }
    /* The entries of every user are read through a handle on the volume opened for reading, as they are
     * set through one opened for writing */
    if (!FileCB->IsVolumeOpen ||
        (Irp->RequestorMode == UserMode && !(FileCB->DesiredAccess & FILE_READ_DATA)))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }
    Buffer = GetBuffer(Irp);
    if (IrpSp->Parameters.QueryQuota.Length && !Buffer)
    {
        Status = STATUS_INVALID_USER_BUFFER;
        goto Done;
    }
    Record = ExAllocatePoolWithTag(PagedPool, NTFS_QUOTA_RECORD_MAX, TAG_NTFS);
    if (!Record)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(NtfsGetMainResource(FileCB), TRUE);
    NtfsAcquireMetadata(VolCB);
    _SEH2_TRY
    {
        Status = NtfsQueryQuota(VolCB, FileCB, IrpSp, Buffer, &Written, Record);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        Written = 0;
    }
    _SEH2_END;
    NtfsReleaseMetadata(VolCB);
    ExReleaseResourceLite(NtfsGetMainResource(FileCB));
    KeLeaveCriticalRegion();

Done:
    if (Record)
        ExFreePoolWithTag(Record, TAG_NTFS);
    Irp->IoStatus.Status = Status;
    if (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW)
        Irp->IoStatus.Information = Written;
    IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    return Status;
}

/* The next free owner id: one past the highest in use, users starting at 0x100 */
static
NTSTATUS
NtfsNextFreeQuotaOwnerId(
    _In_ PVolumeContextBlock VolCB,
    _Inout_updates_bytes_(NTFS_QUOTA_RECORD_MAX) PUCHAR Record,
    _Out_ PULONG OwnerId)
{
    ULONG Next = 0, Found, Length, Highest = NTFS_QUOTA_FIRST_USER_ID - 1;
    NTSTATUS Status;

    for (;;)
    {
        Length = NTFS_QUOTA_RECORD_MAX;
        Status = NtfsVolumeNextQuotaEntry(VolCB->DiskVolume, Next, TRUE, &Found, Record, &Length);
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
            return Status;
        Highest = max(Highest, Found);
        if (Found == MAXULONG)
            return STATUS_QUOTA_EXCEEDED;
        Next = Found + 1;
    }
    *OwnerId = Highest + 1;
    return STATUS_SUCCESS;
}

/* Sets threshold and limit of one user, giving the SID an owner id first when it has none */
static
NTSTATUS
NtfsSetQuotaUser(
    _In_ PVolumeContextBlock VolCB,
    _In_ PFILE_QUOTA_INFORMATION Info,
    _In_ LONGLONG Now,
    _Inout_updates_bytes_(NTFS_QUOTA_RECORD_MAX) PUCHAR Record)
{
    ULONG OwnerId, Length;
    NTSTATUS Status;

    Status = NtfsVolumeLookupQuotaOwner(VolCB->DiskVolume, &Info->Sid, Info->SidLength, &OwnerId);
    if (NT_SUCCESS(Status) && NtfsReadQuotaUser(VolCB, OwnerId, Record, &Length))
    {
        *(PULONG)(Record + NTFS_QUOTA_RECORD_FLAGS) &= ~NTFS_QUOTA_FLAG_DEFAULT_LIMITS;
    }
    else
    {
        if (Status == STATUS_NOT_FOUND)
        {
            Status = NtfsNextFreeQuotaOwnerId(VolCB, Record, &OwnerId);
            if (NT_SUCCESS(Status))
                Status = NtfsVolumeWriteQuotaOwner(VolCB->DiskVolume, &Info->Sid, Info->SidLength, OwnerId);
        }
        if (!NT_SUCCESS(Status))
            return Status;
        /* A new entry: nothing charged yet */
        Length = NTFS_QUOTA_RECORD_SID + Info->SidLength;
        RtlZeroMemory(Record, Length);
        *(PULONG)Record = NTFS_QUOTA_RECORD_VERSION;
        RtlCopyMemory(Record + NTFS_QUOTA_RECORD_SID, &Info->Sid, Info->SidLength);
    }
    *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_CHANGE_TIME) = Now;
    *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_THRESHOLD) = Info->QuotaThreshold.QuadPart;
    *(PLONGLONG)(Record + NTFS_QUOTA_RECORD_LIMIT) = Info->QuotaLimit.QuadPart;
    return NtfsVolumeWriteQuotaEntry(VolCB->DiskVolume, OwnerId, Record, Length);
}

/*
 * Sets the threshold and limit of each user in the list; the change time is the time of the set,
 * and the charged bytes stay those of the volume. Only a handle to the volume may set them.
 */
_Function_class_(IRP_MJ_SET_QUOTA)
_Function_class_(DRIVER_DISPATCH)
NTSTATUS
NTAPI
NtfsFsdSetQuota(_In_ PDEVICE_OBJECT VolumeDeviceObject,
                _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp;
    PFileContextBlock FileCB;
    PVolumeContextBlock VolCB;
    PUCHAR List, Record = NULL;
    ULONG ListLength, Offset;
    LARGE_INTEGER Now;
    NTSTATUS Status;

    PAGED_CODE();

    if (VolumeDeviceObject != NtfsDiskFileSystemDeviceObject)
        NtfsBindVolumeDisk((PVolumeContextBlock)VolumeDeviceObject->DeviceExtension);
    IrpSp = IoGetCurrentIrpStackLocation(Irp);
    VolCB = (PVolumeContextBlock)VolumeDeviceObject->DeviceExtension;
    Irp->IoStatus.Information = 0;
    FileCB = IrpSp->FileObject ? NtfsGetFileContext(IrpSp->FileObject) : NULL;
    List = Irp->AssociatedIrp.SystemBuffer;
    ListLength = IrpSp->Parameters.SetQuota.Length;
    if (VolumeDeviceObject == NtfsDiskFileSystemDeviceObject || !FileCB || !VolCB || !VolCB->DiskVolume ||
        !List || !ListLength)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }
    if (!FileCB->IsVolumeOpen ||
        (Irp->RequestorMode == UserMode && !(FileCB->DesiredAccess & FILE_WRITE_DATA)))
    {
        Status = STATUS_ACCESS_DENIED;
        goto Done;
    }
    if (NtfsVolumeIsReadOnly(VolCB->DiskVolume))
    {
        Status = STATUS_MEDIA_WRITE_PROTECTED;
        goto Done;
    }

    /* The whole list is checked before anything changes */
    for (Offset = 0; ; )
    {
        PFILE_QUOTA_INFORMATION Info = (PFILE_QUOTA_INFORMATION)(List + Offset);

        if (ListLength - Offset < FIELD_OFFSET(FILE_QUOTA_INFORMATION, Sid) ||
            Info->SidLength > ListLength - Offset - FIELD_OFFSET(FILE_QUOTA_INFORMATION, Sid) ||
            Info->SidLength < FIELD_OFFSET(SID, SubAuthority) || Info->SidLength > NTFS_QUOTA_SID_MAX_LENGTH ||
            !RtlValidSid(&Info->Sid) || RtlLengthSid(&Info->Sid) != Info->SidLength)
        {
            Status = STATUS_QUOTA_LIST_INCONSISTENT;
            goto Done;
        }
        if (!Info->NextEntryOffset)
            break;
        if (Info->NextEntryOffset > ListLength - Offset || (Info->NextEntryOffset & 7))
        {
            Status = STATUS_QUOTA_LIST_INCONSISTENT;
            goto Done;
        }
        Offset += Info->NextEntryOffset;
    }

    Record = ExAllocatePoolWithTag(PagedPool, NTFS_QUOTA_RECORD_MAX, TAG_NTFS);
    if (!Record)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    KeQuerySystemTime(&Now);
    KeEnterCriticalRegion();
    NtfsAcquireMetadata(VolCB);
    for (Offset = 0; ; )
    {
        PFILE_QUOTA_INFORMATION Info = (PFILE_QUOTA_INFORMATION)(List + Offset);

        Status = NtfsSetQuotaUser(VolCB, Info, Now.QuadPart, Record);
        if (!NT_SUCCESS(Status) || !Info->NextEntryOffset)
            break;
        Offset += Info->NextEntryOffset;
    }
    NtfsReleaseMetadata(VolCB);
    KeLeaveCriticalRegion();

Done:
    if (Record)
        ExFreePoolWithTag(Record, TAG_NTFS);
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_DISK_INCREMENT);
    return Status;
}
