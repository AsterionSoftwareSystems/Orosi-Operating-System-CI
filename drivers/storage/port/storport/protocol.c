/*
 * PROJECT:     Orosi Storport Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Protocol-specific property queries (NVMe log pages)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

#define NDEBUG
#include <debug.h>

/* FUNCTIONS ******************************************************************/

#define NVME_ADMIN_GET_LOG_PAGE     0x02
#define NVME_NSID_ALL               0xFFFFFFFF
#define NVME_LOG_PAGE_MAX_LENGTH    0x1000
#define NVME_LOG_HEALTH             0x02
#define NVME_LOG_HEALTH_LENGTH      512
#define PROTOCOL_BUSY_RETRIES       10

C_ASSERT(StorageDeviceProtocolSpecificProperty == 50);

/* Sends one protocol command to the miniport and waits for it. */
static
NTSTATUS
PortSendProtocolCommandOnce(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _Inout_ PSTORAGE_PROTOCOL_COMMAND Command,
    _In_ ULONG CommandSize)
{
    SCSI_REQUEST_BLOCK Srb;
    IO_STATUS_BLOCK IoStatusBlock;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_SCSI_EXECUTE_NONE,
                                        PdoExtension->Device,
                                        NULL,
                                        0,
                                        NULL,
                                        0,
                                        TRUE,
                                        &Event,
                                        &IoStatusBlock);
    if (Irp == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* There is no MDL: the miniport reads the command and copies the data at the buffer's system address. */
    RtlZeroMemory(&Srb, sizeof(Srb));
    Srb.Length = sizeof(Srb);
    Srb.Function = SRB_FUNCTION_PROTOCOL_COMMAND;
    Srb.SrbFlags = SRB_FLAGS_DATA_IN | SRB_FLAGS_NO_QUEUE_FREEZE;
    Srb.TimeOutValue = Command->TimeOutValue;
    Srb.DataBuffer = Command;
    Srb.DataTransferLength = CommandSize;
    IoGetNextIrpStackLocation(Irp)->Parameters.Scsi.Srb = &Srb;

    if (IoCallDriver(PdoExtension->Device, Irp) == STATUS_PENDING)
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);

    if (SRB_STATUS(Srb.SrbStatus) == SRB_STATUS_BUSY)
        return STATUS_DEVICE_BUSY;
    if (SRB_STATUS(Srb.SrbStatus) == SRB_STATUS_INVALID_REQUEST)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (SRB_STATUS(Srb.SrbStatus) != SRB_STATUS_SUCCESS)
        return STATUS_IO_DEVICE_ERROR;
    return STATUS_SUCCESS;
}


/* The start path retries a busy miniport only for SCSI requests, so do it here. */
static
NTSTATUS
PortSendProtocolCommand(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _Inout_ PSTORAGE_PROTOCOL_COMMAND Command,
    _In_ ULONG CommandSize)
{
    LARGE_INTEGER Delay;
    NTSTATUS Status;
    ULONG Retry;

    Delay.QuadPart = -10 * 1000 * 10;
    for (Retry = 0;; Retry++)
    {
        Status = PortSendProtocolCommandOnce(PdoExtension, Command, CommandSize);
        if (Status != STATUS_DEVICE_BUSY || Retry == PROTOCOL_BUSY_RETRIES)
            return Status;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
}


/* Answers a query for an NVMe log page. Input and output share the system buffer. */
NTSTATUS
PortQueryProtocolSpecificProperty(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PSTORAGE_PROPERTY_QUERY Query = Irp->AssociatedIrp.SystemBuffer;
    PSTORAGE_PROTOCOL_DATA_DESCRIPTOR Descriptor = Irp->AssociatedIrp.SystemBuffer;
    ULONG InputLength = IoStack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = IoStack->Parameters.DeviceIoControl.OutputBufferLength;
    STORAGE_PROTOCOL_DATA_SUBVALUE_GET_LOG_PAGE LogOptions;
    STORAGE_PROTOCOL_SPECIFIC_DATA Request;
    PSTORAGE_PROTOCOL_COMMAND Command;
    PULONG NvmeCommand;
    ULONG HeaderSize, CommandSize, DwordCount;
    NTSTATUS Status;

    /* The status codes below are the ones Windows 11 returns for the same requests. */
    if (InputLength < FIELD_OFFSET(STORAGE_PROPERTY_QUERY, AdditionalParameters) + sizeof(Request) ||
        OutputLength < sizeof(STORAGE_DESCRIPTOR_HEADER))
    {
        return STATUS_INVALID_PARAMETER;
    }
    RtlCopyMemory(&Request, Query->AdditionalParameters, sizeof(Request));

    if (OutputLength < sizeof(*Descriptor))
    {
        Descriptor->Version = sizeof(*Descriptor);
        Descriptor->Size = sizeof(*Descriptor);
        Irp->IoStatus.Information = sizeof(STORAGE_DESCRIPTOR_HEADER);
        return STATUS_SUCCESS;
    }

    HeaderSize = FIELD_OFFSET(STORAGE_PROTOCOL_DATA_DESCRIPTOR, ProtocolSpecificData);
    if (Request.ProtocolDataLength == 0 ||
        Request.ProtocolDataOffset > OutputLength - HeaderSize ||
        Request.ProtocolDataLength > OutputLength - HeaderSize - Request.ProtocolDataOffset)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Request.ProtocolType != ProtocolTypeNvme ||
        Request.DataType != NVMeDataTypeLogPage ||
        Request.ProtocolDataRequestValue > MAXUCHAR ||
        Request.ProtocolDataLength % sizeof(ULONG) != 0 ||
        Request.ProtocolDataOffset < sizeof(Request))
    {
        return STATUS_INVALID_DEVICE_REQUEST;
    }

    if (Request.ProtocolDataRequestValue == NVME_LOG_HEALTH)
        Request.ProtocolDataLength = min(Request.ProtocolDataLength, NVME_LOG_HEALTH_LENGTH);
    if (Request.ProtocolDataLength > NVME_LOG_PAGE_MAX_LENGTH)
        return STATUS_INVALID_DEVICE_REQUEST;

    C_ASSERT(FIELD_OFFSET(STORAGE_PROTOCOL_COMMAND, Command) == 80);
    CommandSize = FIELD_OFFSET(STORAGE_PROTOCOL_COMMAND, Command) +
                  STORAGE_PROTOCOL_COMMAND_LENGTH_NVME + Request.ProtocolDataLength;
    Command = ExAllocatePoolWithTag(NonPagedPool, CommandSize, TAG_SRB_CONTEXT);
    if (Command == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Command, CommandSize);
    Command->Version = STORAGE_PROTOCOL_STRUCTURE_VERSION;
    Command->Length = sizeof(*Command);
    Command->ProtocolType = ProtocolTypeNvme;
    Command->Flags = STORAGE_PROTOCOL_COMMAND_FLAG_ADAPTER_REQUEST;
    Command->CommandLength = STORAGE_PROTOCOL_COMMAND_LENGTH_NVME;
    Command->DataFromDeviceTransferLength = Request.ProtocolDataLength;
    Command->DataFromDeviceBufferOffset = CommandSize - Request.ProtocolDataLength;
    Command->TimeOutValue = 10;
    Command->CommandSpecific = STORAGE_PROTOCOL_SPECIFIC_NVME_ADMIN_COMMAND;

    /* Not every controller keeps log pages per namespace, so always ask for the whole controller. */
    DwordCount = Request.ProtocolDataLength / sizeof(ULONG) - 1;
    NvmeCommand = (PULONG)Command->Command;
    NvmeCommand[0] = NVME_ADMIN_GET_LOG_PAGE;
    NvmeCommand[1] = NVME_NSID_ALL;
    LogOptions.AsUlong = Request.ProtocolDataRequestSubValue4;
    NvmeCommand[10] = Request.ProtocolDataRequestValue |
                      (LogOptions.LogSpecificField << 8) |
                      (LogOptions.RetainAsynEvent << 15) |
                      (DwordCount << 16);
    NvmeCommand[11] = Request.ProtocolDataRequestSubValue3 << 16;
    NvmeCommand[12] = Request.ProtocolDataRequestSubValue;
    NvmeCommand[13] = Request.ProtocolDataRequestSubValue2;

    Status = PortSendProtocolCommand(PdoExtension, Command, CommandSize);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(Descriptor, HeaderSize + Request.ProtocolDataOffset);
        Descriptor->Version = sizeof(*Descriptor);
        Descriptor->Size = sizeof(*Descriptor);
        Request.FixedProtocolReturnData = Command->FixedProtocolReturnData;
        Descriptor->ProtocolSpecificData = Request;
        RtlCopyMemory((PUCHAR)&Descriptor->ProtocolSpecificData + Request.ProtocolDataOffset,
                      (PUCHAR)Command + Command->DataFromDeviceBufferOffset,
                      Request.ProtocolDataLength);
        Irp->IoStatus.Information = HeaderSize + Request.ProtocolDataOffset + Request.ProtocolDataLength;
    }
    ExFreePoolWithTag(Command, TAG_SRB_CONTEXT);

    return Status;
}
