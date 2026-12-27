/*
 * PROJECT:     Orosi NTFS library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Writing entries of the $Q and $O indexes of the volume's $Quota file
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntfslib_new.h"
#include "ntfslib_new_internal.h"

/* The defaults entry carries owner id 1 and a quota record without a SID */
#define NTFS_QUOTA_DEFAULTS_OWNER_ID    1
#define NTFS_QUOTA_RECORD_HEADER_LENGTH 48
#define NTFS_QUOTA_SID_MAX_LENGTH       68
#define NTFS_QUOTA_ENTRY_MAX_LENGTH \
    ALIGN_UP_BY(FIELD_OFFSET(IndexEntry, IndexStream) + NTFS_QUOTA_SID_MAX_LENGTH + \
                NTFS_QUOTA_RECORD_HEADER_LENGTH + NTFS_QUOTA_SID_MAX_LENGTH, sizeof(ULONGLONG))

static NTSTATUS
NtfsOpenQuotaFile(
    _In_ PVolume DiskVolume,
    _Out_ PFileRecord* QuotaFile)
{
    WCHAR Path[] = L"\\$Extend\\$Quota";
    NTSTATUS Status;

    *QuotaFile = NULL;
    if (!DiskVolume || !DiskVolume->MFT)
        return STATUS_INVALID_PARAMETER;
    Status = DiskVolume->MFT->GetFileRecordFromQuery(Path, QuotaFile);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND ||
        Status == STATUS_NOT_FOUND)
    {
        return STATUS_VOLUME_NOT_UPGRADED;
    }
    return Status;
}

/* Puts one view index entry, Key then Data, in place of the entry with the same key */
static NTSTATUS
NtfsReplaceQuotaIndexEntry(
    _In_ PVolume DiskVolume,
    _In_ PCWSTR IndexName,
    _In_ ULONG CollationRule,
    _In_reads_bytes_(KeyLength) const void* Key,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(DataLength) const void* Data,
    _In_ ULONG DataLength)
{
    UCHAR EntryData[NTFS_QUOTA_ENTRY_MAX_LENGTH];
    PIndexEntry Entry = reinterpret_cast<PIndexEntry>(EntryData);
    ULONG DataOffset = ALIGN_UP_BY(FIELD_OFFSET(IndexEntry, IndexStream) + KeyLength, sizeof(ULONG));
    ULONG EntryLength = ALIGN_UP_BY(DataOffset + DataLength, sizeof(ULONGLONG));
    PFileRecord QuotaFile = NULL;
    IndexSearchKey SearchKey;
    NTSTATUS Status;

    if (EntryLength > sizeof(EntryData))
        return STATUS_INVALID_PARAMETER;
    Status = NtfsOpenQuotaFile(DiskVolume, &QuotaFile);
    if (!NT_SUCCESS(Status))
        return Status;

    SearchKey.CollationRule = CollationRule;
    SearchKey.Name = NULL;
    SearchKey.Value = static_cast<const UCHAR*>(Key);
    SearchKey.ValueLength = KeyLength;
    SearchKey.CaseSensitive = FALSE;

    RtlZeroMemory(EntryData, EntryLength);
    Entry->Data.ViewIndex.DataOffset = (USHORT)DataOffset;
    Entry->Data.ViewIndex.DataLength = (USHORT)DataLength;
    Entry->EntryLength = (UINT16)EntryLength;
    Entry->StreamLength = (UINT16)KeyLength;
    RtlCopyMemory(Entry->IndexStream, Key, KeyLength);
    RtlCopyMemory(EntryData + DataOffset, Data, DataLength);

    /* The entry is replaced whole: the old one goes, wherever the index keeps it, then the new one is added */
    {
        Directory QuotaIndex(DiskVolume);

        Status = QuotaIndex.RemoveIndexEntry(QuotaFile, IndexName, 0, &SearchKey, 0);
        if (NT_SUCCESS(Status) || Status == STATUS_NOT_FOUND)
            Status = QuotaIndex.AddIndexEntry(QuotaFile, IndexName, 0, &SearchKey, Entry, EntryLength);
    }

    delete QuotaFile;
    return Status;
}

/* Replaces the $Q entry of an owner id with a quota record: 48 bytes, then the SID for a user entry */
NTSTATUS
NtfsWriteQuotaEntry(
    _In_ PVolume DiskVolume,
    _In_ ULONG OwnerId,
    _In_reads_bytes_(DataLength) const void* Data,
    _In_ ULONG DataLength)
{
    if (!Data || DataLength < NTFS_QUOTA_RECORD_HEADER_LENGTH ||
        DataLength > NTFS_QUOTA_RECORD_HEADER_LENGTH + NTFS_QUOTA_SID_MAX_LENGTH ||
        (OwnerId == NTFS_QUOTA_DEFAULTS_OWNER_ID) != (DataLength == NTFS_QUOTA_RECORD_HEADER_LENGTH))
    {
        return STATUS_INVALID_PARAMETER;
    }
    return NtfsReplaceQuotaIndexEntry(DiskVolume, L"$Q", ATTRDEF_COLLATION_ULONG,
                                      &OwnerId, sizeof(OwnerId), Data, DataLength);
}

NTSTATUS
NtfsWriteQuotaDefaults(
    _In_ PVolume DiskVolume,
    _In_reads_bytes_(DataLength) const void* Data,
    _In_ ULONG DataLength)
{
    if (DataLength != NTFS_QUOTA_RECORD_HEADER_LENGTH)
        return STATUS_INVALID_PARAMETER;
    return NtfsWriteQuotaEntry(DiskVolume, NTFS_QUOTA_DEFAULTS_OWNER_ID, Data, DataLength);
}

/* Maps a SID to its owner id in $O */
NTSTATUS
NtfsWriteQuotaOwner(
    _In_ PVolume DiskVolume,
    _In_reads_bytes_(SidLength) const void* Sid,
    _In_ ULONG SidLength,
    _In_ ULONG OwnerId)
{
    if (!Sid || SidLength < 8 || SidLength > NTFS_QUOTA_SID_MAX_LENGTH || (SidLength & 3))
        return STATUS_INVALID_PARAMETER;
    return NtfsReplaceQuotaIndexEntry(DiskVolume, L"$O", ATTRDEF_COLLATION_SID,
                                      Sid, SidLength, &OwnerId, sizeof(OwnerId));
}
