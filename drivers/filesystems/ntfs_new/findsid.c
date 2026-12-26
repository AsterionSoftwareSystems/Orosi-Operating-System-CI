/*
 * PROJECT:     Orosi NTFS file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FSCTL_FIND_FILES_BY_SID: names in a directory owned by a SID
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntfspch.h"
#include "findsid.h"

/* Layouts as documented for winioctl.h; private names so any SDK builds */
typedef struct _NTFS_FIND_BY_SID_OUTPUT
{
    ULONG NextEntryOffset;
    ULONG FileIndex;
    ULONG FileNameLength;
    WCHAR FileName[1];
} NTFS_FIND_BY_SID_OUTPUT, *PNTFS_FIND_BY_SID_OUTPUT;

#define NTFS_FIND_SID_INPUT_HEADER sizeof(ULONG)

/* TRUE when the record's owner is Sid */
static
BOOLEAN
NtfsFindSidOwnedBy(
    _In_ PNtfsMasterFileTable Mft,
    _In_ ULONGLONG FileReference,
    _In_ PSID Sid)
{
    PNtfsFileRecord File = NULL;
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PSID Owner = NULL;
    BOOLEAN Defaulted, Match = FALSE;

    if (!NT_SUCCESS(NtfsMasterFileTableGetFileRecordByReference(Mft, FileReference, &File)) || !File)
        return FALSE;
    if (NT_SUCCESS(NtfsReadRecordSecurityDescriptor(File, &Descriptor)) && Descriptor &&
        NT_SUCCESS(RtlGetOwnerSecurityDescriptor(Descriptor, &Owner, &Defaulted)) && Owner)
    {
        Match = RtlEqualSid(Owner, Sid);
    }
    if (Descriptor)
        ExFreePoolWithTag(Descriptor, TAG_NTFS);
    NtfsFileRecordDestroy(File);
    return Match;
}

NTSTATUS
NtfsFindFilesBySid(
    _In_ PDEVICE_OBJECT VolumeDeviceObject,
    _In_ PIRP Irp,
    _In_ PIO_STACK_LOCATION IrpSp)
{
    PVolumeContextBlock VolCB = VolumeDeviceObject ? (PVolumeContextBlock)VolumeDeviceObject->DeviceExtension : NULL;
    PFileContextBlock FileCB = NtfsGetFileContext(IrpSp->FileObject);
    PVOID InputBuffer = IrpSp->Parameters.FileSystemControl.Type3InputBuffer;
    ULONG InputLength = IrpSp->Parameters.FileSystemControl.InputBufferLength;
    ULONG OutputLength = IrpSp->Parameters.FileSystemControl.OutputBufferLength;
    PUCHAR Output = Irp->UserBuffer;
    PNtfsDirectoryEntry Entry = NULL;
    PNtfsDirectory Directory = NULL;
    PNtfsMasterFileTable Mft;
    PUCHAR Staged = NULL;
    PSID Sid = NULL;
    ULONG Restart = 0, SidLength, Index, Written = 0, Previous = 0, Found = 0;
    BOOLEAN Full = FALSE, Locked = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    Irp->IoStatus.Information = 0;
    if (!VolCB || !VolCB->DiskVolume || !FileCB || FileCB->IsVolumeOpen || !FileCB->FileRec ||
        !(NtfsFileRecordGetHeader(FileCB->FileRec)->Flags & FR_IS_DIRECTORY))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (!InputBuffer || InputLength < NTFS_FIND_SID_INPUT_HEADER + FIELD_OFFSET(SID, SubAuthority))
        return STATUS_INVALID_PARAMETER;
    if (!Output || OutputLength < FIELD_OFFSET(NTFS_FIND_BY_SID_OUTPUT, FileName))
        return STATUS_BUFFER_TOO_SMALL;

    SidLength = InputLength - NTFS_FIND_SID_INPUT_HEADER;
    if (SidLength > SECURITY_MAX_SID_SIZE)
        SidLength = SECURITY_MAX_SID_SIZE;
    Sid = ExAllocatePoolWithTag(PagedPool, SidLength, TAG_NTFS);
    if (!Sid)
        return STATUS_INSUFFICIENT_RESOURCES;
    _SEH2_TRY
    {
        if (Irp->RequestorMode != KernelMode)
            ProbeForRead(InputBuffer, InputLength, sizeof(UCHAR));
        Restart = *(PULONG)InputBuffer;
        RtlCopyMemory(Sid, (PUCHAR)InputBuffer + NTFS_FIND_SID_INPUT_HEADER, SidLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Done;
    if (!RtlValidSid(Sid) || RtlLengthSid(Sid) > SidLength)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    /* Entries are staged and copied to the caller's buffer once the directory lock is dropped */
    Staged = ExAllocatePoolWithTag(PagedPool, min(OutputLength, 64 * 1024), TAG_NTFS);
    Entry = ExAllocatePoolWithTag(PagedPool, sizeof(*Entry), TAG_NTFS);
    Directory = NtfsDirectoryCreate(VolCB->DiskVolume);
    if (!Staged || !Entry || !Directory)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    OutputLength = min(OutputLength, 64 * 1024);

    if (Restart || !FileCB->FindSidStarted)
    {
        FileCB->FindSidNextEntry = 0;
        FileCB->FindSidStarted = TRUE;
    }

    NtfsAcquireMetadata(VolCB);
    Locked = TRUE;
    Mft = NtfsVolumeGetMft(VolCB->DiskVolume);
    Status = NtfsDirectoryLoadDirectory(Directory, FileCB->FileRec);
    for (Index = 0; NT_SUCCESS(Status); Index++)
    {
        ULONG Size;
        PNTFS_FIND_BY_SID_OUTPUT Out;

        Status = NtfsDirectoryReadNext(Directory, Index == 0, Entry);
        if (!NT_SUCCESS(Status))
            break;
        if (Index < FileCB->FindSidNextEntry)
            continue;
        if (!NtfsFindSidOwnedBy(Mft, Entry->FileReference, Sid))
        {
            FileCB->FindSidNextEntry = Index + 1;
            continue;
        }
        Size = ALIGN_UP_BY(FIELD_OFFSET(NTFS_FIND_BY_SID_OUTPUT, FileName) + Entry->NameLength * sizeof(WCHAR), 8);
        if (Written + FIELD_OFFSET(NTFS_FIND_BY_SID_OUTPUT, FileName) + Entry->NameLength * sizeof(WCHAR) > OutputLength)
        {
            Full = TRUE;
            break;
        }
        Out = (PNTFS_FIND_BY_SID_OUTPUT)(Staged + Written);
        Out->NextEntryOffset = 0;
        Out->FileIndex = (ULONG)(Entry->FileReference & 0xFFFFFFFFFFFFULL);
        Out->FileNameLength = Entry->NameLength * sizeof(WCHAR);
        RtlCopyMemory(Out->FileName, Entry->Name, Out->FileNameLength);
        if (Found)
            ((PNTFS_FIND_BY_SID_OUTPUT)(Staged + Previous))->NextEntryOffset = Written - Previous;
        Previous = Written;
        Written += Size;
        Found++;
        FileCB->FindSidNextEntry = Index + 1;
    }
    if (Locked)
        NtfsReleaseMetadata(VolCB);
    Locked = FALSE;

    if (Status == STATUS_NO_MORE_FILES || Full)
        Status = STATUS_SUCCESS;
    /* The last entry is not padded past the caller's buffer */
    if (Found)
        Written = min(Written, OutputLength);
    if (Full && !Found)
        Status = STATUS_BUFFER_TOO_SMALL;
    if (NT_SUCCESS(Status) && Written)
    {
        _SEH2_TRY
        {
            if (Irp->RequestorMode != KernelMode)
                ProbeForWrite(Output, Written, sizeof(UCHAR));
            RtlCopyMemory(Output, Staged, Written);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    if (NT_SUCCESS(Status))
        Irp->IoStatus.Information = Written;

Done:
    if (Directory)
        NtfsDirectoryDestroy(Directory);
    if (Entry)
        ExFreePoolWithTag(Entry, TAG_NTFS);
    if (Staged)
        ExFreePoolWithTag(Staged, TAG_NTFS);
    if (Sid)
        ExFreePoolWithTag(Sid, TAG_NTFS);
    return Status;
}
