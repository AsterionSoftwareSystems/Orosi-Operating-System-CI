/*
 * PROJECT:     ReactOS USB Port Driver
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     USBPort split transfer functions
 * COPYRIGHT:   Copyright 2017 Vadim Galyant <vgal@rambler.ru>
 */

#include "usbport.h"

#define NDEBUG
#include <debug.h>

static
VOID
USBPORT_BuildSplitSgList(IN PUSBPORT_TRANSFER Transfer,
                         IN PUSBPORT_TRANSFER SplitTransfer,
                         IN ULONG TransferOffset,
                         IN ULONG SplitLength,
                         IN OUT PULONG SgIdx,
                         IN OUT PULONG SgOffset)
{
    PUSBPORT_SCATTER_GATHER_ELEMENT Source;
    PUSBPORT_SCATTER_GATHER_ELEMENT Element;
    ULONG Offset;
    ULONG Length;

    SplitTransfer->SgList.SgElementCount = 0;

    for (Offset = 0; Offset < SplitLength; Offset += Length)
    {
        ASSERT(*SgIdx < Transfer->SgList.SgElementCount);

        Source = &Transfer->SgList.SgElement[*SgIdx];
        Element = &SplitTransfer->SgList.SgElement[SplitTransfer->SgList.SgElementCount++];
        Length = min(Source->SgTransferLength - *SgOffset, SplitLength - Offset);

        Element->SgOffset = Offset;
        Element->SgTransferLength = Length;
        Element->SgPhysicalAddress.QuadPart = Source->SgPhysicalAddress.QuadPart + *SgOffset;

        *SgOffset += Length;

        if (*SgOffset == Source->SgTransferLength)
        {
            ++*SgIdx;
            *SgOffset = 0;
        }
    }

    SplitTransfer->SgList.CurrentVa = Transfer->SgList.CurrentVa + TransferOffset;
    SplitTransfer->SgList.MappedSystemVa = (PVOID)((ULONG_PTR)Transfer->SgList.MappedSystemVa + TransferOffset);
}

static
USBD_STATUS
USBPORT_SplitBulkInterruptTransfer(IN PUSBPORT_ENDPOINT Endpoint,
                                   IN PUSBPORT_TRANSFER Transfer,
                                   IN PLIST_ENTRY List)
{
    PUSBPORT_TRANSFER SplitTransfer;
    ULONG TransferLength;
    ULONG MaxTransferSize;
    ULONG SplitLength;
    ULONG Offset;
    ULONG SgIdx = 0;
    ULONG SgOffset = 0;

    TransferLength = Transfer->TransferParameters.TransferBufferLength;
    MaxTransferSize = Endpoint->EndpointProperties.MaxTransferSize;
    MaxTransferSize -= MaxTransferSize % Endpoint->EndpointProperties.TotalMaxPacketSize;

    if (!MaxTransferSize)
        return USBD_STATUS_INVALID_PARAMETER;

    for (Offset = 0; Offset < TransferLength; Offset += SplitLength)
    {
        SplitTransfer = ExAllocatePoolWithTag(NonPagedPool,
                                              Transfer->FullTransferLength,
                                              USB_PORT_TAG);

        if (!SplitTransfer)
        {
            while (!IsListEmpty(List))
            {
                SplitTransfer = CONTAINING_RECORD(RemoveHeadList(List),
                                                  USBPORT_TRANSFER,
                                                  TransferLink);
                ExFreePoolWithTag(SplitTransfer, USB_PORT_TAG);
            }

            InitializeListHead(&Transfer->SplitTransfersList);
            return USBD_STATUS_INSUFFICIENT_RESOURCES;
        }

        RtlCopyMemory(SplitTransfer, Transfer, Transfer->FullTransferLength);
        USBPORT_InitializeMiniportTransfer(SplitTransfer);

        SplitLength = min(TransferLength - Offset, MaxTransferSize);

        SplitTransfer->Flags |= TRANSFER_FLAG_SPLITED;
        SplitTransfer->TransferParameters.IsTransferSplited = TRUE;
        SplitTransfer->TransferParameters.TransferBufferLength = SplitLength;

        USBPORT_BuildSplitSgList(Transfer,
                                 SplitTransfer,
                                 Offset,
                                 SplitLength,
                                 &SgIdx,
                                 &SgOffset);

        InsertTailList(List, &SplitTransfer->TransferLink);
        InsertTailList(&Transfer->SplitTransfersList, &SplitTransfer->SplitLink);
    }

    Transfer->Flags |= TRANSFER_FLAG_PARENT;
    return USBD_STATUS_SUCCESS;
}

VOID
NTAPI
USBPORT_SplitTransfer(IN PDEVICE_OBJECT FdoDevice,
                      IN PUSBPORT_ENDPOINT Endpoint,
                      IN PUSBPORT_TRANSFER Transfer,
                      IN PLIST_ENTRY List)
{
    USBD_STATUS USBDStatus = USBD_STATUS_INVALID_PARAMETER;
    ULONG TransferType;

    DPRINT("USBPORT_SplitTransfer ... \n");

    InitializeListHead(List);
    InitializeListHead(&Transfer->SplitTransfersList);

    Transfer->USBDStatus = USBD_STATUS_SUCCESS;

    if (Transfer->TransferParameters.TransferBufferLength <=
        Endpoint->EndpointProperties.MaxTransferSize)
    {
        InsertTailList(List, &Transfer->TransferLink);
        return;
    }

    TransferType = Endpoint->EndpointProperties.TransferType;

    if (TransferType == USBPORT_TRANSFER_TYPE_BULK ||
        TransferType == USBPORT_TRANSFER_TYPE_INTERRUPT)
    {
        USBDStatus = USBPORT_SplitBulkInterruptTransfer(Endpoint,
                                                        Transfer,
                                                        List);
    }

    if (USBDStatus != USBD_STATUS_SUCCESS)
    {
        InsertTailList(List, &Transfer->TransferLink);
        USBPORT_QueueDoneTransfer(Transfer, USBDStatus, TRUE);
    }
}

VOID
NTAPI
USBPORT_DoneSplitTransfer(IN PUSBPORT_TRANSFER SplitTransfer)
{
    PUSBPORT_TRANSFER ParentTransfer;
    BOOLEAN IsLast;
    KIRQL OldIrql;

    DPRINT("USBPORT_DoneSplitTransfer: ... \n");

    ParentTransfer = SplitTransfer->ParentTransfer;

    KeAcquireSpinLock(&ParentTransfer->TransferSpinLock, &OldIrql);

    ParentTransfer->CompletedTransferLen += SplitTransfer->CompletedTransferLen;

    if (SplitTransfer->USBDStatus != USBD_STATUS_SUCCESS)
        ParentTransfer->USBDStatus = SplitTransfer->USBDStatus;

    RemoveEntryList(&SplitTransfer->SplitLink);
    IsLast = IsListEmpty(&ParentTransfer->SplitTransfersList);

    KeReleaseSpinLock(&ParentTransfer->TransferSpinLock, OldIrql);

    ExFreePoolWithTag(SplitTransfer, USB_PORT_TAG);

    if (IsLast)
        USBPORT_DoneTransfer(ParentTransfer);
}

VOID
NTAPI
USBPORT_CancelSplitTransfer(IN PUSBPORT_TRANSFER SplitTransfer)
{
    PUSBPORT_TRANSFER ParentTransfer;
    PUSBPORT_ENDPOINT Endpoint;
    BOOLEAN IsLast;
    KIRQL OldIrql;

    DPRINT("USBPORT_CancelSplitTransfer \n");

    Endpoint = SplitTransfer->Endpoint;
    ParentTransfer = SplitTransfer->ParentTransfer;

    KeAcquireSpinLock(&ParentTransfer->TransferSpinLock, &OldIrql);

    ParentTransfer->CompletedTransferLen += SplitTransfer->CompletedTransferLen;
    ParentTransfer->USBDStatus = USBD_STATUS_CANCELED;

    RemoveEntryList(&SplitTransfer->SplitLink);
    IsLast = IsListEmpty(&ParentTransfer->SplitTransfersList);

    KeReleaseSpinLock(&ParentTransfer->TransferSpinLock, OldIrql);

    ExFreePoolWithTag(SplitTransfer, USB_PORT_TAG);

    if (IsLast)
        InsertTailList(&Endpoint->CancelList, &ParentTransfer->TransferLink);
}
