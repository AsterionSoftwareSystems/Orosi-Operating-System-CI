/*
 * PROJECT:     ReactOS ATA Bus Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PATA crash-dump storage interface (polled, interrupt-free)
 * COPYRIGHT:   Copyright 2026 Leeway Development Works
 */

/* INCLUDES *******************************************************************/

#include "pciidex.h"
#include <reactos/drivers/dumpstor.h>
#include <reactos/drivers/dumpscsi.h>

#define PATA_DUMP_TRANSFER_LENGTH 0x10000
#define PATA_DUMP_RESET_POLL_ITERATIONS (2 * ROS_DUMP_POLL_ITERATIONS)

/* TYPES **********************************************************************/

typedef struct _PATA_DUMP_CONTEXT
{
    PCHANNEL_DATA_PATA ChanData;
    UCHAR DeviceSelect;
    BOOLEAN Lba48;
    BOOLEAN UseDma;
    ULONG SectorSize;
    PVOID DmaBuffer;
    ULONG DmaAddress;
} PATA_DUMP_CONTEXT, *PPATA_DUMP_CONTEXT;

/* PRIVATE FUNCTIONS **********************************************************/

static UCHAR
PataDumpReadStatus(
    _In_ PCHANNEL_DATA_PATA ChanData)
{
    return ATA_READ(ChanData->Regs.AlternateStatus, ChanData, MRES_CTRL);
}

/* Wait until no bit of Mask is set in the alternate status. */
static BOOLEAN
PataDumpWaitClear(
    _In_ PCHANNEL_DATA_PATA ChanData,
    _In_ UCHAR Mask,
    _In_ ULONG Limit)
{
    ULONG i;

    for (i = 0; i < Limit; i++)
    {
        if ((PataDumpReadStatus(ChanData) & Mask) == 0)
            return TRUE;
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

/* Wait until every bit of Mask is set; fails early on a non-busy error status. */
static BOOLEAN
PataDumpWaitSet(
    _In_ PCHANNEL_DATA_PATA ChanData,
    _In_ UCHAR Mask)
{
    ULONG i;
    UCHAR Status;

    for (i = 0; i < ROS_DUMP_POLL_ITERATIONS; i++)
    {
        Status = PataDumpReadStatus(ChanData);
        /* The other bits mean nothing while the device is busy */
        if (!(Status & IDE_STATUS_BUSY))
        {
            if (Status & IDE_STATUS_ERROR)
                return FALSE;
            if ((Status & Mask) == Mask)
                return TRUE;
        }
        KeStallExecutionProcessor(1);
    }
    return FALSE;
}

static NTSTATUS
PataDumpSelectDevice(
    _In_ PPATA_DUMP_CONTEXT DumpContext)
{
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;

    ATA_WRITE(ChanData->Regs.Device,
              (UCHAR)(DumpContext->DeviceSelect | IDE_LBA_MODE),
              ChanData,
              MRES_TF);
    KeStallExecutionProcessor(1);

    if (!PataDumpWaitClear(ChanData, IDE_STATUS_BUSY, ROS_DUMP_POLL_ITERATIONS))
        return STATUS_IO_TIMEOUT;

    /* An error bit still set here belongs to the command before this one */
    return STATUS_SUCCESS;
}

/* Get a device out of a command that does not end. It may lose its DMA mode. */
static VOID
PataDumpReset(
    _In_ PPATA_DUMP_CONTEXT DumpContext)
{
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;

    DumpContext->UseDma = FALSE;
    PataIssueSoftwareReset(ChanData);

    /* The status is valid 2 ms after the reset */
    KeStallExecutionProcessor(2000);
    PataDumpWaitClear(ChanData, IDE_STATUS_BUSY, PATA_DUMP_RESET_POLL_ITERATIONS);
    ATA_WRITE(ChanData->Regs.Control, IDE_DC_ALWAYS, ChanData, MRES_CTRL);
}

static NTSTATUS NTAPI
PataDumpPrepare(
    _In_ PVOID Context)
{
    PPATA_DUMP_CONTEXT DumpContext = Context;
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;
    BOOLEAN Idle;

    /* The crash may have come in the middle of a transfer, a device hangs when that is cut off */
    Idle = PataDumpWaitClear(ChanData, IDE_STATUS_BUSY | IDE_STATUS_DRQ, ROS_DUMP_POLL_ITERATIONS);
    if (ChanData->Regs.Dma != NULL)
        PciIdeDmaStop(ChanData);
    if (!Idle)
        PataDumpReset(DumpContext);

    return PataDumpSelectDevice(DumpContext);
}

/* Hand the bounce buffer to the bus master. The buffer may cross one 64 kB boundary. */
static VOID
PataDumpDmaPrepare(
    _In_ PPATA_DUMP_CONTEXT DumpContext,
    _In_ ULONG Length)
{
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;
    PPCIIDE_PRD_TABLE_ENTRY Entry = ChanData->PrdTable;
    ULONG Address = DumpContext->DmaAddress;
    ULONG Part;

    for (;;)
    {
        Part = min(Length, PCIIDE_PRD_LIMIT - (Address & (PCIIDE_PRD_LIMIT - 1)));
        Entry->Address = Address;
        Entry->Length = Part & PCIIDE_PRD_LENGTH_MASK;
        Address += Part;
        Length -= Part;
        if (Length == 0)
            break;
        Entry++;
    }
    Entry->Length |= PCIIDE_PRD_END_OF_TABLE;
    KeMemoryBarrier();

    ATA_WRITE(ChanData->Regs.Dma + PCIIDE_DMA_COMMAND, PCIIDE_DMA_COMMAND_STOP, ChanData, MRES_DMA);
    ATA_WRITE(ChanData->Regs.Dma + PCIIDE_DMA_STATUS,
              PCIIDE_DMA_STATUS_INTERRUPT | PCIIDE_DMA_STATUS_ERROR,
              ChanData,
              MRES_DMA);
    ATA_WRITE_ULONG((PULONG)(ChanData->Regs.Dma + PCIIDE_DMA_PRDT_PHYSICAL_ADDRESS),
                    ChanData->PrdTablePhysicalAddress,
                    ChanData,
                    MRES_DMA);
}

static VOID
PataDumpDmaStart(
    _In_ PCHANNEL_DATA_PATA ChanData)
{
    ATA_WRITE(ChanData->Regs.Dma + PCIIDE_DMA_COMMAND,
              PCIIDE_DMA_COMMAND_READ_FROM_SYSTEM_MEMORY | PCIIDE_DMA_COMMAND_START,
              ChanData,
              MRES_DMA);
}

/* Wait for the end of a DMA write. FALSE: the data may not be on the disk. */
static BOOLEAN
PataDumpDmaFinish(
    _In_ PPATA_DUMP_CONTEXT DumpContext)
{
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;
    BOOLEAN Done;
    UCHAR DmaStatus;

    KeStallExecutionProcessor(1);
    Done = PataDumpWaitClear(ChanData, IDE_STATUS_BUSY | IDE_STATUS_DRQ, ROS_DUMP_POLL_ITERATIONS);
    DmaStatus = ATA_READ(ChanData->Regs.Dma + PCIIDE_DMA_STATUS, ChanData, MRES_DMA);
    PciIdeDmaStop(ChanData);
    if (!Done)
    {
        PataDumpReset(DumpContext);
        return FALSE;
    }

    return !(DmaStatus & PCIIDE_DMA_STATUS_ERROR) &&
           !(PataDumpReadStatus(ChanData) & (IDE_STATUS_ERROR | IDE_STATUS_DEVICE_FAULT));
}

static NTSTATUS
PataDumpCopyToDmaBuffer(
    _In_ PPATA_DUMP_CONTEXT DumpContext,
    _In_ PHYSICAL_ADDRESS Pa,
    _In_ ULONG Length)
{
    PUCHAR Target = DumpContext->DmaBuffer;
    PVOID VirtualAddress;
    ULONG Part;

    while (Length != 0)
    {
        Part = min(Length, PAGE_SIZE - BYTE_OFFSET(Pa.LowPart));
        VirtualAddress = MmGetVirtualForPhysical(Pa);
        if (VirtualAddress == NULL)
            return STATUS_IO_DEVICE_ERROR;
        RtlCopyMemory(Target, VirtualAddress, Part);
        Target += Part;
        Pa.QuadPart += Part;
        Length -= Part;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
PataDumpWrite(
    _In_ PVOID Context,
    _In_ ULONG64 DiskByteOffset,
    _In_ PHYSICAL_ADDRESS Buffer,
    _In_ ULONG Length)
{
    PPATA_DUMP_CONTEXT DumpContext = Context;
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;
    ULONG64 BlockAddress;
    ULONG Remaining, ChunkSectors, Sector;
    PHYSICAL_ADDRESS Pa;
    UCHAR DeviceValue, Command;
    PVOID VirtualAddress;

    if ((Length == 0) || (Length > PATA_DUMP_TRANSFER_LENGTH) ||
        (((DiskByteOffset | Length) % DumpContext->SectorSize) != 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    BlockAddress = DiskByteOffset / DumpContext->SectorSize;
    Pa = Buffer;
    Remaining = Length;

    while (Remaining > 0)
    {
        ChunkSectors = (ULONG)min((ULONG64)(Remaining / DumpContext->SectorSize), 256);

        if (!NT_SUCCESS(PataDumpSelectDevice(DumpContext)))
            return STATUS_IO_TIMEOUT;

        if (DumpContext->UseDma)
        {
            NTSTATUS Status = PataDumpCopyToDmaBuffer(DumpContext, Pa, ChunkSectors * DumpContext->SectorSize);
            if (!NT_SUCCESS(Status))
                return Status;
            PataDumpDmaPrepare(DumpContext, ChunkSectors * DumpContext->SectorSize);
            Command = DumpContext->Lba48 ? IDE_COMMAND_WRITE_DMA_EXT : IDE_COMMAND_WRITE_DMA;
        }
        else
        {
            Command = DumpContext->Lba48 ? IDE_COMMAND_WRITE_EXT : IDE_COMMAND_WRITE;
        }

        /* 48-bit addressing writes the previous-content registers before the current ones. */
        if (DumpContext->Lba48)
        {
            ATA_WRITE(ChanData->Regs.SectorCount, (UCHAR)(ChunkSectors >> 8), ChanData, MRES_TF);
            ATA_WRITE(ChanData->Regs.LbaLow, (UCHAR)(BlockAddress >> 24), ChanData, MRES_TF);
            ATA_WRITE(ChanData->Regs.LbaMid, (UCHAR)(BlockAddress >> 32), ChanData, MRES_TF);
            ATA_WRITE(ChanData->Regs.LbaHigh, (UCHAR)(BlockAddress >> 40), ChanData, MRES_TF);
        }
        ATA_WRITE(ChanData->Regs.SectorCount, (UCHAR)ChunkSectors, ChanData, MRES_TF);
        ATA_WRITE(ChanData->Regs.LbaLow, (UCHAR)BlockAddress, ChanData, MRES_TF);
        ATA_WRITE(ChanData->Regs.LbaMid, (UCHAR)(BlockAddress >> 8), ChanData, MRES_TF);
        ATA_WRITE(ChanData->Regs.LbaHigh, (UCHAR)(BlockAddress >> 16), ChanData, MRES_TF);

        if (DumpContext->Lba48)
            DeviceValue = (UCHAR)((DumpContext->DeviceSelect | IDE_LBA_MODE) & 0xF0);
        else
            DeviceValue = (UCHAR)((DumpContext->DeviceSelect | IDE_LBA_MODE) | ((BlockAddress >> 24) & 0x0F));
        ATA_WRITE(ChanData->Regs.Device, DeviceValue, ChanData, MRES_TF);
        KeStallExecutionProcessor(1);

        if (DumpContext->UseDma)
        {
            if (ChanData->ChanInfo & CHANNEL_FLAG_DMA_BEFORE_CMD)
                PataDumpDmaStart(ChanData);
            ATA_WRITE(ChanData->Regs.Command, Command, ChanData, MRES_TF);
            if (!(ChanData->ChanInfo & CHANNEL_FLAG_DMA_BEFORE_CMD))
                PataDumpDmaStart(ChanData);

            if (!PataDumpDmaFinish(DumpContext))
            {
                /* Write the same sectors again without DMA */
                DumpContext->UseDma = FALSE;
                continue;
            }
            Pa.QuadPart += ChunkSectors * DumpContext->SectorSize;
            BlockAddress += ChunkSectors;
            Remaining -= ChunkSectors * DumpContext->SectorSize;
            continue;
        }

        ATA_WRITE(ChanData->Regs.Command, Command, ChanData, MRES_TF);

        for (Sector = 0; Sector < ChunkSectors; Sector++)
        {
            /* WRITE/WRITE_EXT assert DRQ once per sector, 400 ns after the last access at the earliest */
            KeStallExecutionProcessor(1);
            if (!PataDumpWaitSet(ChanData, IDE_STATUS_DRQ))
                return STATUS_IO_TIMEOUT;

            VirtualAddress = MmGetVirtualForPhysical(Pa);
            if (VirtualAddress == NULL)
                return STATUS_IO_DEVICE_ERROR;

            AtaWriteBlock16((PUSHORT)ChanData->Regs.Data,
                            (PUSHORT)VirtualAddress,
                            DumpContext->SectorSize / sizeof(USHORT),
                            ChanData->ChanInfo & CHANNEL_FLAG_MRES_TF);

            Pa.QuadPart += DumpContext->SectorSize;
        }

        KeStallExecutionProcessor(1);
        if (!PataDumpWaitClear(ChanData, IDE_STATUS_BUSY, ROS_DUMP_POLL_ITERATIONS))
            return STATUS_IO_TIMEOUT;

        if (PataDumpReadStatus(ChanData) & IDE_STATUS_ERROR)
            return STATUS_IO_DEVICE_ERROR;

        BlockAddress += ChunkSectors;
        Remaining -= ChunkSectors * DumpContext->SectorSize;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
PataDumpFlush(
    _In_ PVOID Context)
{
    PPATA_DUMP_CONTEXT DumpContext = Context;
    PCHANNEL_DATA_PATA ChanData = DumpContext->ChanData;
    NTSTATUS Status;

    Status = PataDumpSelectDevice(DumpContext);
    if (!NT_SUCCESS(Status))
        return Status;

    ATA_WRITE(ChanData->Regs.Command,
              DumpContext->Lba48 ? IDE_COMMAND_FLUSH_CACHE_EXT : IDE_COMMAND_FLUSH_CACHE,
              ChanData,
              MRES_TF);

    if (!PataDumpWaitClear(ChanData, IDE_STATUS_BUSY, ROS_DUMP_FLUSH_POLL_ITERATIONS))
        return STATUS_IO_TIMEOUT;

    if (PataDumpReadStatus(ChanData) & IDE_STATUS_ERROR)
        return STATUS_IO_DEVICE_ERROR;

    return STATUS_SUCCESS;
}

/* PUBLIC FUNCTIONS ***********************************************************/

NTSTATUS
PataChannelGetDumpInterface(
    _In_ PVOID ChannelContext,
    _In_ UCHAR DeviceSelect,
    _In_ BOOLEAN Lba48,
    _In_ BOOLEAN UseDma,
    _In_ ULONG SectorSize,
    _Inout_ PROS_STORAGE_DUMP_INTERFACE Interface)
{
    PCHANNEL_DATA_PATA ChanData = ChannelContext;
    PPATA_DUMP_CONTEXT DumpContext;
    ULONG DeviceNumber = (DeviceSelect >> 4) & 0x1;

    if (!RosDumpIsValidSectorSize(SectorSize))
        return STATUS_INVALID_PARAMETER;

    DumpContext = ChanData->DumpContexts[DeviceNumber];
    if (DumpContext == NULL)
    {
        DumpContext = ExAllocatePoolZero(NonPagedPool, sizeof(*DumpContext), TAG_PCIIDEX);
        if (DumpContext == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        DumpContext->ChanData = ChanData;
        DumpContext->SectorSize = SectorSize;
        ChanData->DumpContexts[DeviceNumber] = DumpContext;
    }
    else if (DumpContext->SectorSize != SectorSize)
    {
        return STATUS_INVALID_DEVICE_STATE;
    }

    DumpContext->DeviceSelect = DeviceSelect;
    DumpContext->Lba48 = Lba48;

    /* Memory for DMA has to be found now, a dump can not allocate any more */
    if (UseDma && (DumpContext->DmaBuffer == NULL) &&
        (ChanData->PrdTable != NULL) && (ChanData->PreparePrdTable == PciIdePreparePrdTable))
    {
        PHYSICAL_ADDRESS LogicalAddress;

        DumpContext->DmaBuffer = ChanData->DmaAdapter->DmaOperations->AllocateCommonBuffer(ChanData->DmaAdapter,
                                                                                           PATA_DUMP_TRANSFER_LENGTH,
                                                                                           &LogicalAddress,
                                                                                           TRUE);
        if (DumpContext->DmaBuffer != NULL)
            DumpContext->DmaAddress = LogicalAddress.LowPart;
    }
    DumpContext->UseDma = UseDma && (DumpContext->DmaBuffer != NULL);

    Interface->Version = ROS_STORAGE_DUMP_INTERFACE_VERSION;
    Interface->Size = sizeof(*Interface);
    Interface->Context = DumpContext;
    Interface->BytesPerSector = SectorSize;
    Interface->MaximumTransferLength = PATA_DUMP_TRANSFER_LENGTH;
    Interface->Prepare = PataDumpPrepare;
    Interface->WriteRoutine = PataDumpWrite;
    Interface->Flush = PataDumpFlush;
    return STATUS_SUCCESS;
}
