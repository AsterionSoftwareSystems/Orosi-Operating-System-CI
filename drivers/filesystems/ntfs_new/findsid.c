/*
 * PROJECT:     Orosi NTFS file system driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FSCTL_FIND_FILES_BY_SID: names in a directory charged to a SID's quota owner id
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
#define NTFS_FIND_SID_RECORD_MAX   4096
#define NTFS_FIND_SID_RECORD_MASK  0x0000FFFFFFFFFFFFULL

/* Reads one in-use file record; FALSE when the record asked for is not the one returned */
static
BOOLEAN
NtfsFindSidReadRecord(
    _In_ PNtfsMasterFileTable Mft,
    _In_ ULONGLONG FileReference,
    _Out_writes_bytes_(NTFS_FIND_SID_RECORD_MAX) PUCHAR Record,
    _Out_ PULONG RecordLength)
{
    ULONGLONG Returned;

    *RecordLength = NTFS_FIND_SID_RECORD_MAX;
    return NT_SUCCESS(NtfsMasterFileTableReadFileRecord(Mft, FileReference & NTFS_FIND_SID_RECORD_MASK, &Returned,
                                                        Record, RecordLength)) &&
           (Returned & NTFS_FIND_SID_RECORD_MASK) == (FileReference & NTFS_FIND_SID_RECORD_MASK);
}

/* Finds a resident attribute of a type and name in a record; returns its value or NULL */
static
PUCHAR
NtfsFindSidResidentValue(
    _In_ PUCHAR Record,
    _In_ ULONG RecordLength,
    _In_ ULONG Type,
    _In_opt_ PCWSTR Name,
    _Out_ PULONG ValueLength)
{
    PFileRecordHeader Header = (PFileRecordHeader)Record;
    ULONG Offset = Header->AttributeOffset, NameChars = Name ? (ULONG)wcslen(Name) : 0;

    while (Offset <= RecordLength && RecordLength - Offset >= FIELD_OFFSET(Attribute, Resident))
    {
        PAttribute Attr = (PAttribute)(Record + Offset);

        if (Attr->AttributeType == ATTR_END || Attr->Length < 0x18 || Attr->Length > RecordLength - Offset)
            break;
        if (Attr->AttributeType == Type && !Attr->IsNonResident && Attr->NameLength == NameChars &&
            (ULONG)Attr->NameOffset + NameChars * sizeof(WCHAR) <= Attr->Length &&
            (ULONG)Attr->Resident.DataOffset + Attr->Resident.DataLength <= Attr->Length &&
            (!NameChars || !_wcsnicmp((PWCHAR)((PUCHAR)Attr + Attr->NameOffset), Name, NameChars)))
        {
            *ValueLength = Attr->Resident.DataLength;
            return (PUCHAR)Attr + Attr->Resident.DataOffset;
        }
        Offset += Attr->Length;
    }
    return NULL;
}

/*
 * Looks the SID up in the $O index of $Extend\$Quota and returns its owner id, as Windows does
 * before it searches. Entries are read from the index root, where the volumes we format keep them.
 */
static
BOOLEAN
NtfsFindSidLookupOwnerId(
    _In_ PNtfsMasterFileTable Mft,
    _In_ PSID Sid,
    _Out_writes_bytes_(NTFS_FIND_SID_RECORD_MAX) PUCHAR Record,
    _Out_ PULONG OwnerId)
{
    PNtfsFileRecord Quota = NULL;
    ULONGLONG Number;
    ULONG RecordLength, ValueLength, SidLength = RtlLengthSid(Sid), Offset, End;
    PUCHAR Root;

    if (!NT_SUCCESS(NtfsMasterFileTableGetFileRecordFromQuery(Mft, L"\\$Extend\\$Quota", &Quota)) || !Quota)
        return FALSE;
    Number = NtfsFileRecordGetNumber(Quota);
    NtfsFileRecordDestroy(Quota);
    if (!NtfsFindSidReadRecord(Mft, Number, Record, &RecordLength))
        return FALSE;
    Root = NtfsFindSidResidentValue(Record, RecordLength, TypeIndexRoot, L"$O", &ValueLength);
    /* INDEX_ROOT: 16 bytes, then the index header, whose offsets count from itself */
    if (!Root || ValueLength < 0x20)
        return FALSE;
    Offset = 0x10 + *(PULONG)(Root + 0x10);
    End = min(ValueLength, 0x10 + *(PULONG)(Root + 0x14));
    while (Offset + 0x10 <= End)
    {
        PUCHAR Entry = Root + Offset;
        USHORT DataOffset = *(PUSHORT)Entry, DataLength = *(PUSHORT)(Entry + 2);
        USHORT Length = *(PUSHORT)(Entry + 8), KeyLength = *(PUSHORT)(Entry + 10), Flags = *(PUSHORT)(Entry + 12);

        if ((Flags & 2) || Length < 0x10 || Length > End - Offset)
            break;
        if (KeyLength == SidLength && 0x10 + KeyLength <= Length && RtlEqualMemory(Entry + 0x10, Sid, SidLength) &&
            DataLength >= sizeof(ULONG) && (ULONG)DataOffset + DataLength <= Length)
        {
            *OwnerId = *(PULONG)(Entry + DataOffset);
            return TRUE;
        }
        Offset += Length;
    }
    return FALSE;
}

/* TRUE when $STANDARD_INFORMATION of the record charges it to OwnerId */
static
BOOLEAN
NtfsFindSidChargedTo(
    _In_ PNtfsMasterFileTable Mft,
    _In_ ULONGLONG FileReference,
    _In_ ULONG OwnerId,
    _Out_writes_bytes_(NTFS_FIND_SID_RECORD_MAX) PUCHAR Record)
{
    ULONG RecordLength, ValueLength;
    PUCHAR Standard;

    if (!NtfsFindSidReadRecord(Mft, FileReference, Record, &RecordLength))
        return FALSE;
    Standard = NtfsFindSidResidentValue(Record, RecordLength, TypeStandardInformation, NULL, &ValueLength);
    /* OwnerId sits at 0x30 in the version 3 layout; older records carry none */
    return Standard && ValueLength >= 0x34 && *(PULONG)(Standard + 0x30) == OwnerId;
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
    PUCHAR Staged = NULL, Record = NULL;
    PSID Sid = NULL;
    ULONG Restart = 0, SidLength, Index, Written = 0, Previous = 0, Found = 0, OwnerId = 0;
    BOOLEAN Full = FALSE, Locked = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    Irp->IoStatus.Information = 0;
    if (!VolCB || !VolCB->DiskVolume || !FileCB || FileCB->IsVolumeOpen || !FileCB->FileRec ||
        !(NtfsFileRecordGetHeader(FileCB->FileRec)->Flags & FR_IS_DIRECTORY))
    {
        return STATUS_INVALID_PARAMETER;
    }
    /* Windows 11 answers a missing or cut SID as a SID without a quota entry */
    if (!InputBuffer || InputLength < NTFS_FIND_SID_INPUT_HEADER + FIELD_OFFSET(SID, SubAuthority))
        return STATUS_NO_QUOTAS_FOR_ACCOUNT;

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
        Status = STATUS_NO_QUOTAS_FOR_ACCOUNT;
        goto Done;
    }
    Record = ExAllocatePoolWithTag(PagedPool, NTFS_FIND_SID_RECORD_MAX, TAG_NTFS);
    if (!Record)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }
    /* Files are matched by the owner id the quota index gives the SID */
    NtfsAcquireMetadata(VolCB);
    Locked = NtfsFindSidLookupOwnerId(NtfsVolumeGetMft(VolCB->DiskVolume), Sid, Record, &OwnerId);
    NtfsReleaseMetadata(VolCB);
    if (!Locked)
    {
        Status = STATUS_NO_QUOTAS_FOR_ACCOUNT;
        goto Done;
    }
    Locked = FALSE;
    if (!Output || OutputLength < FIELD_OFFSET(NTFS_FIND_BY_SID_OUTPUT, FileName))
    {
        Status = STATUS_BUFFER_TOO_SMALL;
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
        if (!NtfsFindSidChargedTo(Mft, Entry->FileReference, OwnerId, Record))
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
    if (Record)
        ExFreePoolWithTag(Record, TAG_NTFS);
    if (Sid)
        ExFreePoolWithTag(Sid, TAG_NTFS);
    return Status;
}
