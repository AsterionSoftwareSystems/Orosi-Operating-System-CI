/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Disk attribute query buffer contract
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "precomp.h"
#include <winioctl.h>

C_ASSERT(sizeof(GET_DISK_ATTRIBUTES) == 16);

START_TEST(DiskAttributes)
{
    static const ULONG Sizes[] = {0, 1, 15, 16, 17, 32};
    union
    {
        GET_DISK_ATTRIBUTES Attributes;
        UCHAR Bytes[48];
    } Buffer;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\??\\PhysicalDrive0");
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE Handle;
    NTSTATUS Status;
    ULONG Index, Byte, Start;

    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, SYNCHRONIZE, &ObjectAttributes, &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        skip("Cannot open PhysicalDrive0 for query: 0x%08lx\n", Status);
        return;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Sizes); ++Index)
    {
        RtlFillMemory(&Buffer, sizeof(Buffer), 0xa5);
        RtlZeroMemory(&IoStatus, sizeof(IoStatus));
        Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &IoStatus,
                                       IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0,
                                       &Buffer, Sizes[Index]);
        if (Status == STATUS_PENDING)
        {
            WaitForSingleObject(Handle, INFINITE);
            Status = IoStatus.Status;
        }
        if (Sizes[Index] < sizeof(GET_DISK_ATTRIBUTES))
        {
            ok_ntstatus(Status, STATUS_BUFFER_TOO_SMALL);
            ok(IoStatus.Information == 0, "Length %lu: Information %Iu\n",
               Sizes[Index], (size_t)IoStatus.Information);
            Start = 0;
        }
        else
        {
            ok_ntstatus(Status, STATUS_SUCCESS);
            if (!NT_SUCCESS(Status))
                continue;
            ok(IoStatus.Information == sizeof(GET_DISK_ATTRIBUTES),
               "Length %lu: Information %Iu\n", Sizes[Index], (size_t)IoStatus.Information);
            ok(Buffer.Attributes.Version == sizeof(GET_DISK_ATTRIBUTES),
               "Version %lu\n", Buffer.Attributes.Version);
            ok(Buffer.Attributes.Reserved1 == 0, "Reserved1 %lu\n", Buffer.Attributes.Reserved1);
            trace("Attributes: %I64x\n", Buffer.Attributes.Attributes);
            Start = sizeof(GET_DISK_ATTRIBUTES);
        }
        for (Byte = Start; Byte < sizeof(Buffer); ++Byte)
            ok(Buffer.Bytes[Byte] == 0xa5, "Length %lu: byte %lu changed to %02x\n",
               Sizes[Index], Byte, Buffer.Bytes[Byte]);
    }

    NtClose(Handle);
}
