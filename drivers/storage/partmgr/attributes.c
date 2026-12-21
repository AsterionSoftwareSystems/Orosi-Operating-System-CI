/*
 * PROJECT:     LiberNT Partition Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Disk attribute validation and persistent settings
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "partmgr.h"

C_ASSERT(sizeof(GET_DISK_ATTRIBUTES) == 16);
C_ASSERT(sizeof(SET_DISK_ATTRIBUTES) == 40);

NTSTATUS
PartMgrValidateDiskAttributes(
    _In_reads_bytes_(Length) const SET_DISK_ATTRIBUTES *Attributes,
    _In_ ULONG Length)
{
    static const GUID NoOwner = {0};
    static const GUID OwnerOne = {1, 0, 0, {0}};

    if (Length < sizeof(*Attributes))
        return STATUS_INFO_LENGTH_MISMATCH;
    if (Attributes->Version != sizeof(*Attributes))
        return STATUS_INVALID_PARAMETER;
    if (Attributes->Reserved1[0] || Attributes->Reserved1[1])
        return STATUS_INVALID_PARAMETER;
    /* Native treats any non-zero Persist as TRUE */
    if (!IsEqualGUID(&Attributes->Owner, &NoOwner) &&
        !IsEqualGUID(&Attributes->Owner, &OwnerOne))
        return STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}

static
CODE_SEG("PAGE")
NTSTATUS
PartMgrOpenAttributesKey(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ BOOLEAN Create,
    _Out_ PHANDLE Key)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Partmgr");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE DeviceKey;
    NTSTATUS Status;

    PAGED_CODE();

    Status = IoOpenDeviceRegistryKey(FdoExtension->PhysicalDiskDO,
                                    PLUGPLAY_REGKEY_DEVICE,
                                    Create ? KEY_CREATE_SUB_KEY : KEY_READ,
                                    &DeviceKey);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&ObjectAttributes, &Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               DeviceKey, NULL);
    if (Create)
        Status = ZwCreateKey(Key, KEY_QUERY_VALUE | KEY_SET_VALUE,
                             &ObjectAttributes, 0, NULL,
                             REG_OPTION_NON_VOLATILE, NULL);
    else
        Status = ZwOpenKey(Key, KEY_QUERY_VALUE, &ObjectAttributes);
    ZwClose(DeviceKey);
    return Status;
}

CODE_SEG("PAGE")
NTSTATUS
PartMgrReadDiskAttributes(
    _In_ PFDO_EXTENSION FdoExtension,
    _Out_ PULONG Attributes)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Attributes");
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Information;
        UCHAR Bytes[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    } Buffer;
    HANDLE Key;
    ULONG Length;
    NTSTATUS Status;

    PAGED_CODE();

    *Attributes = 0;
    Status = PartMgrOpenAttributesKey(FdoExtension, FALSE, &Key);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryValueKey(Key, &Name, KeyValuePartialInformation,
                              &Buffer, sizeof(Buffer), &Length);
    ZwClose(Key);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_SUCCESS;
    /* A value larger than a DWORD does not fit the buffer: it is malformed, not unreadable */
    if (Status == STATUS_BUFFER_OVERFLOW)
        return STATUS_OBJECT_TYPE_MISMATCH;
    if (!NT_SUCCESS(Status))
        return Status;
    if (Buffer.Information.Type != REG_DWORD ||
        Buffer.Information.DataLength != sizeof(*Attributes))
        return STATUS_OBJECT_TYPE_MISMATCH;
    RtlCopyMemory(Attributes, Buffer.Information.Data, sizeof(*Attributes));
    return STATUS_SUCCESS;
}

CODE_SEG("PAGE")
NTSTATUS
PartMgrWriteDiskAttributes(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ ULONG Attributes)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Attributes");
    HANDLE Key;
    NTSTATUS Status;

    PAGED_CODE();

    Status = PartMgrOpenAttributesKey(FdoExtension, TRUE, &Key);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwSetValueKey(Key, &Name, 0, REG_DWORD, &Attributes, sizeof(Attributes));
    ZwClose(Key);
    return Status;
}

CODE_SEG("PAGE")
NTSTATUS
PartMgrSetDiskAttributes(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION IoStack = IoGetCurrentIrpStackLocation(Irp);
    PSET_DISK_ATTRIBUTES Input = Irp->AssociatedIrp.SystemBuffer;
    ULONG Mask, Attributes, Persisted;
    BOOLEAN WasOffline = FALSE, WantOffline = FALSE;
    KIRQL OldIrql;
    NTSTATUS Status;

    PAGED_CODE();

    Irp->IoStatus.Information = 0;
    Status = IoValidateDeviceIoControlAccess(Irp, FILE_READ_ACCESS | FILE_WRITE_ACCESS);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = PartMgrValidateDiskAttributes(Input, IoStack->Parameters.DeviceIoControl.InputBufferLength);
    if (!NT_SUCCESS(Status))
        return Status;

    KeWaitForSingleObject(&FdoExtension->AttributesEvent, Executive, KernelMode, FALSE, NULL);
    if (FdoExtension->Removed || !FdoExtension->AttributesLoaded)
    {
        Status = FdoExtension->Removed ? STATUS_DEVICE_REMOVED : STATUS_DEVICE_NOT_READY;
        goto Done;
    }
    Mask = (ULONG)Input->AttributesMask;
    Attributes = ((ULONG)PartMgrGetDiskAttributes(FdoExtension) & ~Mask) |
                 ((ULONG)Input->Attributes & Mask);
    WasOffline = (PartMgrGetDiskAttributes(FdoExtension) & DISK_ATTRIBUTE_OFFLINE) != 0;
    WantOffline = (Attributes & DISK_ATTRIBUTE_OFFLINE) != 0;
    if (WantOffline && !WasOffline)
    {
        /* Windows refuses to offline the disk with the boot, system, paging, hibernation or dump volume */
        BOOLEAN SystemDisk;

        PartMgrAcquireLayoutLock(FdoExtension);
        SystemDisk = PartMgrIsSystemDisk(FdoExtension);
        PartMgrReleaseLayoutLock(FdoExtension);
        if (SystemDisk)
        {
            Status = STATUS_INVALID_DEVICE_REQUEST;
            goto Done;
        }
    }
    if (WasOffline && !WantOffline)
    {
        /* Coming online: a disk whose identity still clashes with an online disk gets a new one first */
        PartMgrAcquireLayoutLock(FdoExtension);
        Status = PartMgrDiskIdentityCollides(FdoExtension) ? PartMgrAssignNewDiskIdentity(FdoExtension)
                                                           : STATUS_SUCCESS;
        PartMgrReleaseLayoutLock(FdoExtension);
        if (!NT_SUCCESS(Status))
            goto Done;
    }
    if (Input->Persist && Mask)
    {
        Status = PartMgrReadDiskAttributes(FdoExtension, &Persisted);
        if (Status == STATUS_OBJECT_TYPE_MISMATCH)
        {
            /* Let a persistent SET repair a malformed stored value */
            ERR("Overwriting malformed stored disk attributes\n");
            Persisted = 0;
            Status = STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(Status))
            goto Done;
        Persisted = (Persisted & ~Mask) | ((ULONG)Input->Attributes & Mask);
        Status = PartMgrWriteDiskAttributes(FdoExtension, Persisted);
        if (!NT_SUCCESS(Status))
            goto Done;
    }
    KeAcquireSpinLock(&FdoExtension->AttributesLock, &OldIrql);
    FdoExtension->DiskAttributes = Attributes;
    if (!WantOffline)
        FdoExtension->OfflineReason = PARTMGR_OFFLINE_NONE;
    else if (!WasOffline)
        FdoExtension->OfflineReason = PARTMGR_OFFLINE_POLICY;
    KeReleaseSpinLock(&FdoExtension->AttributesLock, OldIrql);
    Status = STATUS_SUCCESS;
Done:
    KeSetEvent(&FdoExtension->AttributesEvent, IO_NO_INCREMENT, FALSE);
    /* The partitions of an offline disk are not exposed, so a transition re-enumerates the disk */
    if (NT_SUCCESS(Status) && (WasOffline != WantOffline))
        IoInvalidateDeviceRelations(FdoExtension->PhysicalDiskDO, BusRelations);
    return Status;
}
