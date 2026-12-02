/*
 * PROJECT:     LiberNT VMX Hypervisor Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     VHDX (Virtual Hard Disk v2) format structures and constants
 * COPYRIGHT:   Copyright 2026 Ahmed Arif
 *
 * Implements structures from [MS-VHDX] revision 8.0 (April 2024).
 * All on-disk structures use packed layout and little-endian byte order.
 */

#pragma once

/*
 * When VHDX_USER_MODE is defined (e.g. by vhdxtool.c), skip the kernel-mode
 * rosv.h include — the caller supplies windows.h and minimal NT type stubs.
 */
#ifndef VHDX_USER_MODE
#include <rosv/rosv.h>
#endif

/* Forward declarations */
typedef struct _ROSV_VM ROSV_VM, *PROSV_VM;

/* Readahead window size for demand-paged reads (256KB = 512 sectors) */
#define ROSV_VHDX_READAHEAD_BYTES       (256UL * 1024UL)
#define ROSV_VHDX_READAHEAD_SECTORS     (ROSV_VHDX_READAHEAD_BYTES / 512UL)

#include <vhdxfmt.h>

/* ========================================================================== */
/* Disk backend type                                                           */
/* ========================================================================== */

typedef enum _ROSV_DISK_BACKEND_TYPE {
    ROSV_DISK_BACKEND_RAW  = 0,         /* Flat raw disk image */
    ROSV_DISK_BACKEND_VHDX = 1          /* VHDX format */
} ROSV_DISK_BACKEND_TYPE;

/* ========================================================================== */
/* Runtime VHDX state (parsed from file)                                       */
/* ========================================================================== */

typedef struct _ROSV_VHDX_STATE {
    /* File mapping */
    PVOID       FileBase;               /* HVA of memory-mapped VHDX file */
    ULONG64     FileSize;               /* Total file size in bytes */

    /* Active header (the one with higher SequenceNumber) */
    ULONG       ActiveHeaderIndex;      /* 0 = Header1, 1 = Header2 */
    ULONG64     SequenceNumber;
    GUID        FileWriteGuid;
    GUID        DataWriteGuid;
    GUID        LogGuid;

    /* Log */
    ULONG64     LogOffset;              /* Byte offset in file */
    ULONG       LogLength;              /* Size in bytes */
    BOOLEAN     NeedsLogReplay;         /* TRUE if LogGuid != GUID_NULL */

    /* BAT region */
    PVOID       BatBase;                /* Pointer to BAT array start */
    ULONG64     BatOffset;              /* BAT region file offset */
    ULONG       BatLength;              /* BAT region length */
    ULONG       BatEntryCount;          /* Total entries (payload + SB interleaved) */

    /* Metadata region */
    PVOID       MetadataBase;           /* Pointer to metadata region start */
    ULONG64     MetadataOffset;         /* Metadata region file offset */
    ULONG       MetadataLength;

    /* Parsed metadata values */
    ULONG64     VirtualDiskSize;        /* Virtual disk size in bytes */
    ULONG       BlockSize;              /* Payload block size (1MB-256MB) */
    ULONG       LogicalSectorSize;      /* 512 or 4096 */
    ULONG       PhysicalSectorSize;     /* 512 or 4096 */
    GUID        VirtualDiskId;
    ULONG       DataBlocksCount;        /* ceil(VirtualDiskSize / BlockSize) */
    ULONG       ChunkRatio;             /* (2^23 * LogicalSectorSize) / BlockSize */

    /* Disk type flags */
    BOOLEAN     IsFixed;                /* LeaveBlocksAllocated */
    BOOLEAN     HasParent;              /* Differencing disk */

    /* Parent chain (differencing disks) */
    struct _ROSV_VHDX_STATE *Parent;    /* Parent VHDX state (NULL if no parent) */
    ULONG       ChainDepth;             /* Depth in parent chain */

    /* Dynamic allocation tracking */
    ULONG64     HighestAllocatedMB;     /* Highest FileOffsetMB in BAT + 1 */

    /* Readahead cache for demand-paged reads (ROSV_VHDX_READAHEAD_BYTES).
     * ReadaheadBuffer points at the aligned I/O window; ReadaheadBufferAlloc
     * preserves the original allocation for free. */
    PVOID       ReadaheadBufferAlloc;   /* Original NonPaged allocation */
    PVOID       ReadaheadBuffer;        /* Aligned cache window */
    ULONG64     ReadaheadStartSector;   /* First sector in the cached window */
    ULONG       ReadaheadSectorCount;   /* Valid sectors in the window */
    ULONG64     ReadaheadHits;          /* Cache hit count */
    ULONG64     ReadaheadMisses;        /* Cache miss / refill count */

    /* Statistics */
    ULONG64     BatLookups;
    ULONG64     BatMisses;              /* NOT_PRESENT / ZERO returns */
    ULONG64     BlockAllocations;
    ULONG64     DemandPagedReads;       /* Total demand-paged read batches */
    ULONG64     DemandPagedErrors;      /* Failed demand-paged reads */
} ROSV_VHDX_STATE, *PROSV_VHDX_STATE;

/* ========================================================================== */
/* Function prototypes - vhdx_crc32c.c                                         */
/* ========================================================================== */

ULONG
RosvVhdxCrc32c(
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length);

BOOLEAN
RosvVhdxVerifyChecksum(
    _In_reads_bytes_(StructureSize) PVOID Structure,
    _In_ ULONG StructureSize,
    _In_ ULONG ChecksumOffset);

/* ========================================================================== */
/* Function prototypes - vhdx_parser.c                                         */
/* ========================================================================== */

NTSTATUS
RosvVhdxOpen(
    _Out_ PROSV_VHDX_STATE State,
    _In_ PVOID FileBase,
    _In_ ULONG64 FileSize);

VOID
RosvVhdxClose(
    _Inout_ PROSV_VHDX_STATE State);

BOOLEAN
RosvVhdxIsVhdx(
    _In_ PVOID FileBase,
    _In_ ULONG64 FileSize);

/* ========================================================================== */
/* Function prototypes - vhdx_bat.c                                            */
/* ========================================================================== */

NTSTATUS
RosvVhdxReadSectors(
    _In_ PROSV_VHDX_STATE State,
    _In_ ULONG64 SectorNumber,
    _In_ ULONG SectorCount,
    _Out_writes_bytes_(SectorCount * State->LogicalSectorSize) PVOID Buffer);

NTSTATUS
RosvVhdxWriteSectors(
    _Inout_ PROSV_VHDX_STATE State,
    _In_ ULONG64 SectorNumber,
    _In_ ULONG SectorCount,
    _In_reads_bytes_(SectorCount * State->LogicalSectorSize) PVOID Buffer);

NTSTATUS
RosvVhdxTranslateSector(
    _In_ PROSV_VHDX_STATE State,
    _In_ ULONG64 VirtualSector,
    _Out_ PULONG64 FileOffset,
    _Out_ PULONG BlockState);

/* ========================================================================== */
/* Function prototypes - vhdx_bat.c (demand-paged I/O)                         */
/* ========================================================================== */

NTSTATUS
RosvVhdxReadSectorsDemandPaged(
    _In_ PROSV_VHDX_STATE State,
    _In_ HANDLE FileHandle,
    _In_ ULONG64 SectorNumber,
    _In_ ULONG SectorCount,
    _Out_writes_bytes_(SectorCount * State->LogicalSectorSize) PVOID Buffer);

/* ========================================================================== */
/* Function prototypes - vhdx_log.c                                            */
/* ========================================================================== */

NTSTATUS
RosvVhdxLogReplay(
    _Inout_ PROSV_VHDX_STATE State);

BOOLEAN
RosvVhdxLogIsClean(
    _In_ PROSV_VHDX_STATE State);

/* ========================================================================== */
/* Function prototypes - vhdx_alloc.c                                          */
/* ========================================================================== */

NTSTATUS
RosvVhdxAllocateBlock(
    _Inout_ PROSV_VHDX_STATE State,
    _In_ ULONG BlockIndex,
    _Out_ PULONG64 FileOffsetMB);

NTSTATUS
RosvVhdxUpdateBatEntry(
    _Inout_ PROSV_VHDX_STATE State,
    _In_ ULONG BatIndex,
    _In_ ULONG64 NewEntry);

VOID
RosvVhdxScanBatForHighestOffset(
    _Inout_ PROSV_VHDX_STATE State);

/* ========================================================================== */
/* Function prototypes - vhdx_diff.c                                           */
/* ========================================================================== */

NTSTATUS
RosvVhdxOpenDiffChain(
    _Inout_ PROSV_VHDX_STATE Child);

NTSTATUS
RosvVhdxReadSectorsDiff(
    _In_ PROSV_VHDX_STATE State,
    _In_ ULONG64 SectorNumber,
    _In_ ULONG SectorCount,
    _Out_ PVOID Buffer);

BOOLEAN
RosvVhdxIsSectorPresent(
    _In_ PROSV_VHDX_STATE State,
    _In_ ULONG BlockIndex,
    _In_ ULONG SectorWithinBlock);

/* ========================================================================== */
/* GUID comparison helper                                                      */
/* ========================================================================== */

#ifndef RosvIsEqualGuid
#define RosvIsEqualGuid(a, b) \
    (RtlCompareMemory((a), (b), sizeof(GUID)) == sizeof(GUID))
#endif

#ifndef RosvIsNullGuid
static __inline BOOLEAN RosvIsNullGuid(_In_ const GUID *g)
{
    static const GUID NullGuid = { 0 };
    return RosvIsEqualGuid(g, &NullGuid);
}
#endif
