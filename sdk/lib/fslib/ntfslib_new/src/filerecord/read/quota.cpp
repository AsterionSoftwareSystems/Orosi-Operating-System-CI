/*
 * PROJECT:     Orosi NTFS library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reading the $Q and $O indexes of the volume's $Quota file
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntfslib_new.h"
#include "ntfslib_new_internal.h"

/* Called for every entry of a view index; returning FALSE ends the walk */
typedef BOOLEAN (*NtfsViewIndexVisitor)(_In_ PIndexEntry Entry, _Inout_ void* Context);

static NTSTATUS
NtfsVisitViewIndexNode(
    _In_ PIndexNodeHeader Header,
    _In_ ULONG HeaderBytes,
    _In_ NtfsViewIndexVisitor Visitor,
    _Inout_ void* Context,
    _Inout_ PBOOLEAN Stop)
{
    PUCHAR Base = reinterpret_cast<PUCHAR>(Header);

    if (HeaderBytes < sizeof(*Header) ||
        Header->IndexOffset < sizeof(*Header) ||
        Header->IndexOffset > Header->TotalIndexSize ||
        Header->TotalIndexSize > HeaderBytes)
    {
        return STATUS_FILE_CORRUPT_ERROR;
    }

    for (ULONG Offset = Header->IndexOffset; Offset < Header->TotalIndexSize;)
    {
        PIndexEntry Entry = reinterpret_cast<PIndexEntry>(Base + Offset);
        ULONG Remaining = Header->TotalIndexSize - Offset;

        if (Remaining < FIELD_OFFSET(IndexEntry, IndexStream) ||
            Entry->EntryLength < FIELD_OFFSET(IndexEntry, IndexStream) ||
            Entry->EntryLength > Remaining)
        {
            return STATUS_FILE_CORRUPT_ERROR;
        }
        if (Entry->Flags & INDEX_ENTRY_END)
            return STATUS_SUCCESS;
        if (FIELD_OFFSET(IndexEntry, IndexStream) + (ULONG)Entry->StreamLength > Entry->EntryLength ||
            (ULONG)Entry->Data.ViewIndex.DataOffset + Entry->Data.ViewIndex.DataLength > Entry->EntryLength)
        {
            return STATUS_FILE_CORRUPT_ERROR;
        }
        if (!Visitor(Entry, Context))
        {
            *Stop = TRUE;
            return STATUS_SUCCESS;
        }
        Offset += Entry->EntryLength;
    }
    return STATUS_FILE_CORRUPT_ERROR;
}

/* Visits every entry of a view index of $Extend\$Quota, in the root and in the allocation */
static NTSTATUS
NtfsVisitQuotaIndex(
    _In_ PVolume DiskVolume,
    _In_ PCWSTR IndexName,
    _In_ ULONG CollationRule,
    _In_ NtfsViewIndexVisitor Visitor,
    _Inout_ void* Context)
{
    WCHAR Path[] = L"\\$Extend\\$Quota";
    PFileRecord QuotaFile = NULL;
    PAttribute RootAttribute, AllocationAttribute, BitmapAttribute;
    PIndexRootEx IndexRoot;
    PUCHAR RecordData = NULL;
    BOOLEAN Stop = FALSE;
    ULONG IndexRecordSize;
    NTSTATUS Status;

    if (!DiskVolume || !DiskVolume->MFT)
        return STATUS_INVALID_PARAMETER;
    Status = DiskVolume->MFT->GetFileRecordFromQuery(Path, &QuotaFile);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND ||
        Status == STATUS_NOT_FOUND)
    {
        return STATUS_VOLUME_NOT_UPGRADED;
    }
    if (!NT_SUCCESS(Status))
        return Status;

    RootAttribute = QuotaFile->GetAttribute(TypeIndexRoot, const_cast<PWSTR>(IndexName));
    if (!RootAttribute || RootAttribute->IsNonResident ||
        RootAttribute->Resident.DataLength < FIELD_OFFSET(IndexRootEx, Header) + sizeof(IndexNodeHeader))
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Done;
    }
    IndexRoot = reinterpret_cast<PIndexRootEx>(GetResidentDataPointer(RootAttribute));
    IndexRecordSize = IndexRoot->BytesPerIndexRec;
    if (IndexRoot->AttributeType != 0 || IndexRoot->CollationRule != CollationRule)
    {
        Status = STATUS_FILE_CORRUPT_ERROR;
        goto Done;
    }
    Status = NtfsVisitViewIndexNode(&IndexRoot->Header,
                                    RootAttribute->Resident.DataLength - FIELD_OFFSET(IndexRootEx, Header),
                                    Visitor, Context, &Stop);
    if (!NT_SUCCESS(Status) || Stop)
        goto Done;

    AllocationAttribute = QuotaFile->GetAttribute(TypeIndexAllocation, const_cast<PWSTR>(IndexName));
    BitmapAttribute = QuotaFile->GetAttribute(TypeBitmap, const_cast<PWSTR>(IndexName));
    if (AllocationAttribute && BitmapAttribute)
    {
        ULONGLONG BitmapLength = GetAttributeDataSize(BitmapAttribute);
        ULONGLONG Records;

        if (IndexRecordSize < sizeof(IndexBuffer) || IndexRecordSize % DiskVolume->BytesPerSector != 0)
        {
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Done;
        }
        RecordData = new(PagedPool, TAG_NTFS) UCHAR[IndexRecordSize];
        if (!RecordData)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Done;
        }

        Records = GetAttributeDataSize(AllocationAttribute) / IndexRecordSize;
        for (ULONGLONG Record = 0; Record < Records && (Record >> 3) < BitmapLength && !Stop; Record++)
        {
            PIndexBuffer Node;
            UCHAR BitmapValue;
            ULONG Bytes = sizeof(BitmapValue);

            Status = QuotaFile->CopyData(BitmapAttribute, &BitmapValue, &Bytes, Record >> 3);
            if (!NT_SUCCESS(Status) || Bytes != 0)
            {
                if (NT_SUCCESS(Status))
                    Status = STATUS_FILE_CORRUPT_ERROR;
                goto Done;
            }
            if (!(BitmapValue & (1 << (Record & 7))))
                continue;

            Bytes = IndexRecordSize;
            Status = QuotaFile->CopyData(AllocationAttribute, RecordData, &Bytes, Record * IndexRecordSize);
            if (!NT_SUCCESS(Status) || Bytes != 0)
            {
                if (NT_SUCCESS(Status))
                    Status = STATUS_END_OF_FILE;
                goto Done;
            }
            Node = reinterpret_cast<PIndexBuffer>(RecordData);
            Status = NtfsApplyFixup(&Node->RecordHeader, IndexRecordSize, DiskVolume->BytesPerSector);
            if (!NT_SUCCESS(Status) || RtlCompareMemory(Node->RecordHeader.TypeID, "INDX", 4) != 4)
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto Done;
            }
            Status = NtfsVisitViewIndexNode(&Node->IndexHeader,
                                            IndexRecordSize - FIELD_OFFSET(IndexBuffer, IndexHeader),
                                            Visitor, Context, &Stop);
            if (!NT_SUCCESS(Status))
                goto Done;
        }
    }

Done:
    delete[] RecordData;
    delete QuotaFile;
    return Status;
}

typedef struct NtfsNextQuotaSearch
{
    ULONG Start;
    BOOLEAN Inclusive;
    BOOLEAN Found;
    ULONG Best;
    PUCHAR Data;
    ULONG Capacity;
    ULONG DataLength;
} NtfsNextQuotaSearch;

static BOOLEAN
NtfsVisitNextQuota(_In_ PIndexEntry Entry, _Inout_ void* Context)
{
    NtfsNextQuotaSearch* Search = static_cast<NtfsNextQuotaSearch*>(Context);
    ULONG OwnerId;

    if (Entry->StreamLength != sizeof(ULONG))
        return TRUE;
    RtlCopyMemory(&OwnerId, Entry->IndexStream, sizeof(OwnerId));
    if ((OwnerId > Search->Start || (Search->Inclusive && OwnerId == Search->Start)) &&
        (!Search->Found || OwnerId < Search->Best))
    {
        Search->Found = TRUE;
        Search->Best = OwnerId;
        Search->DataLength = Entry->Data.ViewIndex.DataLength;
        RtlCopyMemory(Search->Data,
                      reinterpret_cast<PUCHAR>(Entry) + Entry->Data.ViewIndex.DataOffset,
                      min(Search->DataLength, Search->Capacity));
    }
    return TRUE;
}

/*
 * Finds the $Q entry with the lowest owner id after StartOwnerId (or at it, when Inclusive) and
 * copies its quota record. STATUS_BUFFER_OVERFLOW when the record is longer than the buffer.
 */
NTSTATUS
NtfsNextQuotaEntry(
    _In_ PVolume DiskVolume,
    _In_ ULONG StartOwnerId,
    _In_ BOOLEAN Inclusive,
    _Out_ PULONG OwnerId,
    _Out_writes_bytes_(*DataLength) PUCHAR Data,
    _Inout_ PULONG DataLength)
{
    NtfsNextQuotaSearch Search = { StartOwnerId, Inclusive, FALSE, 0, Data, *DataLength, 0 };
    NTSTATUS Status;

    Status = NtfsVisitQuotaIndex(DiskVolume, L"$Q", ATTRDEF_COLLATION_ULONG, NtfsVisitNextQuota, &Search);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Search.Found)
        return STATUS_NO_MORE_ENTRIES;
    *OwnerId = Search.Best;
    *DataLength = Search.DataLength;
    return Search.DataLength > Search.Capacity ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

typedef struct NtfsQuotaOwnerSearch
{
    const UCHAR* Sid;
    ULONG SidLength;
    BOOLEAN Found;
    ULONG OwnerId;
} NtfsQuotaOwnerSearch;

static BOOLEAN
NtfsVisitQuotaOwner(_In_ PIndexEntry Entry, _Inout_ void* Context)
{
    NtfsQuotaOwnerSearch* Search = static_cast<NtfsQuotaOwnerSearch*>(Context);

    if (Entry->StreamLength != Search->SidLength || Entry->Data.ViewIndex.DataLength < sizeof(ULONG) ||
        RtlCompareMemory(Entry->IndexStream, Search->Sid, Search->SidLength) != Search->SidLength)
    {
        return TRUE;
    }
    RtlCopyMemory(&Search->OwnerId,
                  reinterpret_cast<PUCHAR>(Entry) + Entry->Data.ViewIndex.DataOffset,
                  sizeof(ULONG));
    Search->Found = TRUE;
    return FALSE;
}

/* The owner id $O gives a SID; STATUS_NOT_FOUND when the SID has none */
NTSTATUS
NtfsLookupQuotaOwner(
    _In_ PVolume DiskVolume,
    _In_reads_bytes_(SidLength) const void* Sid,
    _In_ ULONG SidLength,
    _Out_ PULONG OwnerId)
{
    NtfsQuotaOwnerSearch Search = { static_cast<const UCHAR*>(Sid), SidLength, FALSE, 0 };
    NTSTATUS Status;

    if (!Sid || !SidLength || !OwnerId)
        return STATUS_INVALID_PARAMETER;
    Status = NtfsVisitQuotaIndex(DiskVolume, L"$O", ATTRDEF_COLLATION_SID, NtfsVisitQuotaOwner, &Search);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Search.Found)
        return STATUS_NOT_FOUND;
    *OwnerId = Search.OwnerId;
    return STATUS_SUCCESS;
}
