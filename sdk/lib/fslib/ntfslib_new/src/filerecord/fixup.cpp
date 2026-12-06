/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NTFS filesystem driver
 * COPYRIGHT:   Copyright 2024 Carl Bialorucki <carl.bialorucki@reactos.org>
 *              Copyright 2024 Justin Miller <justin.miller@reactos.org>
 */

#include "ntfslib_new.h"
#include "ntfslib_new_internal.h"

/* NOTE: For more information, see: https://flatcap.github.io/linux-ntfs/ntfs/concepts/fixup.html
 *
 * Abbreviations used
 *     USA: Update Sequence Array
 *     USN: Update Sequence Number
 */

/*
 * Windows protects FILE and INDX records with a 512-byte update sequence
 * stride on every sector size (a 1024-byte FILE record on a 4Kn disk has
 * three USA entries). Older ntfslib formats used the sector size as the
 * stride on 4Kn; those records are still read, never written.
 */
#define NTFS_USA_STRIDE 512

static ULONG
FixupStride(_In_ PNTFSRecordHeader Header,
            _In_ ULONG RecordSize,
            _In_ ULONG BytesPerSector,
            _In_ BOOLEAN AllowLegacy)
{
    ULONG UsaSize = Header->SizeOfUpdateSequence * sizeof(USHORT);
    ULONG Stride = 0;

    if (RecordSize >= NTFS_USA_STRIDE &&
        (RecordSize % NTFS_USA_STRIDE) == 0 &&
        Header->SizeOfUpdateSequence == RecordSize / NTFS_USA_STRIDE + 1)
    {
        Stride = NTFS_USA_STRIDE;
    }
    else if (AllowLegacy &&
             BytesPerSector > NTFS_USA_STRIDE &&
             RecordSize >= BytesPerSector &&
             (RecordSize % BytesPerSector) == 0 &&
             Header->SizeOfUpdateSequence == RecordSize / BytesPerSector + 1)
    {
        Stride = BytesPerSector;
    }

    if (Stride == 0 ||
        Header->UpdateSequenceOffset > RecordSize ||
        UsaSize > RecordSize - Header->UpdateSequenceOffset)
    {
        return 0;
    }

    return Stride;
}

BOOLEAN
NtfsIsLegacyFixup(_In_ PNTFSRecordHeader Header,
                  _In_ ULONG RecordSize,
                  _In_ ULONG BytesPerSector)
{
    return FixupStride(Header, RecordSize, BytesPerSector, TRUE) > NTFS_USA_STRIDE;
}

NTSTATUS
NtfsApplyFixup(_Inout_ PNTFSRecordHeader Header,
               _In_ ULONG RecordSize,
               _In_ ULONG BytesPerSector)
{
    ULONG Stride = FixupStride(Header, RecordSize, BytesPerSector, TRUE);
    if (Stride == 0)
        return STATUS_FILE_CORRUPT_ERROR;

    PUSHORT Usa = reinterpret_cast<PUSHORT>(
        reinterpret_cast<PUCHAR>(Header) + Header->UpdateSequenceOffset);
    PUSHORT SectorTail = reinterpret_cast<PUSHORT>(
        reinterpret_cast<PUCHAR>(Header) +
        Stride - sizeof(USHORT));

    for (ULONG Index = 1;
         Index < Header->SizeOfUpdateSequence;
         Index++)
    {
        if (*SectorTail != Usa[0])
        {
            DPRINT1("Update-sequence mismatch: %u read, %u expected.\n",
                    *SectorTail,
                    Usa[0]);
            return STATUS_FILE_CORRUPT_ERROR;
        }

        *SectorTail = Usa[Index];
        SectorTail = reinterpret_cast<PUSHORT>(
            reinterpret_cast<PUCHAR>(SectorTail) + Stride);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NtfsCommitFixup(_Inout_ PNTFSRecordHeader Header,
                _In_ ULONG RecordSize,
                _In_ ULONG BytesPerSector)
{
    /* Writes always use the Windows stride; a legacy-stride record is refused. */
    if (FixupStride(Header, RecordSize, BytesPerSector, FALSE) != NTFS_USA_STRIDE)
        return STATUS_FILE_CORRUPT_ERROR;

    PUSHORT Usa = reinterpret_cast<PUSHORT>(
        reinterpret_cast<PUCHAR>(Header) + Header->UpdateSequenceOffset);
    PUSHORT SectorTail = reinterpret_cast<PUSHORT>(
        reinterpret_cast<PUCHAR>(Header) +
        NTFS_USA_STRIDE - sizeof(USHORT));

    Usa[0]++;
    if (Usa[0] == 0)
        Usa[0]++;

    for (ULONG Index = 1;
         Index < Header->SizeOfUpdateSequence;
         Index++)
    {
        Usa[Index] = *SectorTail;
        *SectorTail = Usa[0];
        SectorTail = reinterpret_cast<PUSHORT>(
            reinterpret_cast<PUCHAR>(SectorTail) + NTFS_USA_STRIDE);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
FileRecord::CommitFixup()
{
    return NtfsCommitFixup(&Header->Header,
                           Header->AllocatedSize,
                           DiskVolume->BytesPerSector);
}

NTSTATUS
FileRecord::ApplyFixup()
{
    return NtfsApplyFixup(&Header->Header,
                          Header->AllocatedSize,
                          DiskVolume->BytesPerSector);
}
