/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Disk attribute SET contract on an explicitly selected disposable disk
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "precomp.h"
#include <winioctl.h>
#include <ntddstor.h>

typedef struct _TEST_DISK_ATTRIBUTES
{
    ULONG Version;
    UCHAR Persist;
    UCHAR Reserved1[3];
    ULONGLONG Attributes;
    ULONGLONG Mask;
    ULONG Reserved2[4];
} TEST_DISK_ATTRIBUTES;

C_ASSERT(sizeof(TEST_DISK_ATTRIBUTES) == 40);

static NTSTATUS
Control(HANDLE Handle, ULONG Code, PVOID Input, ULONG Length,
        PVOID Output, ULONG OutputLength, PULONG_PTR Information)
{
    IO_STATUS_BLOCK IoStatus = {0};
    NTSTATUS Status;

    Status = NtDeviceIoControlFile(Handle, NULL, NULL, NULL, &IoStatus,
                                   Code, Input, Length, Output, OutputLength);
    if (Status == STATUS_PENDING)
    {
        WaitForSingleObject(Handle, INFINITE);
        Status = IoStatus.Status;
    }
    *Information = IoStatus.Information;
    return Status;
}

static ULONGLONG
Query(HANDLE Handle)
{
    GET_DISK_ATTRIBUTES Attributes = {0};
    ULONG_PTR Information;
    NTSTATUS Status = Control(Handle, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0,
                              &Attributes, sizeof(Attributes), &Information);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Information == sizeof(Attributes), "GET information %Iu\n", (size_t)Information);
    return NT_SUCCESS(Status) ? Attributes.Attributes : ~(ULONGLONG)0;
}

static VOID
SetAndCheck(HANDLE Handle, TEST_DISK_ATTRIBUTES *Input, ULONG Length,
            NTSTATUS ExpectedStatus, ULONGLONG ExpectedAttributes)
{
    ULONG_PTR Information;
    NTSTATUS Status = Control(Handle, IOCTL_DISK_SET_DISK_ATTRIBUTES,
                              Input, Length, NULL, 0, &Information);
    ok_ntstatus(Status, ExpectedStatus);
    ok(Information == 0, "SET information %Iu\n", (size_t)Information);
    ok(Query(Handle) == ExpectedAttributes,
       "Unexpected attributes after version %lu length %lu mask %I64x\n",
       Input->Version, Length, Input->Mask);
}

START_TEST(DiskAttributesSet)
{
    static const ULONG Lengths[] = {0, 1, 4, 8, 16, 24, 32, 39, 40, 41, 48, 64};
    static const ULONG Versions[] = {0, 1, 2, 8, 15, 16, 17, 24, 32, 39, 41, 44, 48, 64, 256, 0xffffffff};
    static const ULONGLONG Bits[] = {2, 4, 8, 0x10, 0x80000000, 0x100000000ULL, 0x8000000000000000ULL};
    static const ACCESS_MASK Accesses[] = {0, FILE_READ_DATA, FILE_WRITE_DATA};
    WCHAR Selected[8], Path[64];
    ULONG Count, Disk = 0, Index, Byte;
    HANDLE Handle, Limited;
    IO_STATUS_BLOCK IoStatus;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name;
    NTSTATUS Status;
    ULONG_PTR Information;
    STORAGE_PROPERTY_QUERY Property = {StorageDeviceProperty, PropertyStandardQuery};
    union
    {
        STORAGE_DEVICE_DESCRIPTOR Descriptor;
        UCHAR Bytes[1024];
    } Storage;
    union
    {
        TEST_DISK_ATTRIBUTES Attributes;
        UCHAR Bytes[64];
    } Input;
    ULONG Offset;
    PVOID Sector = NULL;
    BOOLEAN ReadSector = FALSE;
    LARGE_INTEGER RawOffset;
    DWORD BytesTransferred;
    BOOL Written;

    Count = GetEnvironmentVariableW(L"PARTMGR_DISK_ATTRIBUTES_DISK", Selected, RTL_NUMBER_OF(Selected));
    if (!Count || Count >= RTL_NUMBER_OF(Selected))
    {
        skip("Set PARTMGR_DISK_ATTRIBUTES_DISK to the number of a disposable ATTRTGT1/2 disk\n");
        return;
    }
    /* A disk was selected: every refusal from here on is a failure, never a silent pass */
    for (Index = 0; Index < Count; ++Index)
    {
        if (Selected[Index] < L'0' || Selected[Index] > L'9' || Disk > 99)
        {
            ok(FALSE, "PARTMGR_DISK_ATTRIBUTES_DISK must be one disk number, got '%S'\n", Selected);
            return;
        }
        Disk = Disk * 10 + Selected[Index] - L'0';
    }
    if (Disk == 0 || Disk > 99)
    {
        ok(FALSE, "Disk zero and numbers above 99 are never SET targets\n");
        return;
    }
    _snwprintf(Path, RTL_NUMBER_OF(Path), L"\\??\\PhysicalDrive%lu", Disk);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
                        &ObjectAttributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        ok(FALSE, "Cannot open selected disk: %08lx\n", Status);
        return;
    }
    RtlZeroMemory(&Storage, sizeof(Storage));
    Status = Control(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Property, sizeof(Property),
                      &Storage, sizeof(Storage), &Information);
    Offset = Storage.Descriptor.SerialNumberOffset;
    if (!NT_SUCCESS(Status) || Information < sizeof(Storage.Descriptor) ||
        Information > sizeof(Storage) || Offset < sizeof(Storage.Descriptor) ||
        Offset > Information - 9 ||
        (memcmp(Storage.Bytes + Offset, "ATTRTGT1", 8) != 0 &&
         memcmp(Storage.Bytes + Offset, "ATTRTGT2", 8) != 0) || Storage.Bytes[Offset + 8] != 0)
    {
        ok(FALSE, "Selected disk must have exact serial ATTRTGT1 or ATTRTGT2\n");
        NtClose(Handle);
        return;
    }
    if (Query(Handle) != 0)
    {
        ok(FALSE, "Disposable disk must start with zero runtime attributes\n");
        NtClose(Handle);
        return;
    }

    Sector = VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    RawOffset.QuadPart = 700 * 1024 * 1024;
    if (Sector && SetFilePointerEx(Handle, RawOffset, NULL, FILE_BEGIN))
        ReadSector = ReadFile(Handle, Sector, 512, &BytesTransferred, NULL) &&
                     BytesTransferred == 512;

    RtlZeroMemory(&Input, sizeof(Input));
    Input.Attributes.Version = sizeof(Input.Attributes);
    for (Index = 0; Index < RTL_NUMBER_OF(Lengths); ++Index)
        SetAndCheck(Handle, &Input.Attributes, Lengths[Index],
                    Lengths[Index] < 40 ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS, 0);
    for (Index = 0; Index < RTL_NUMBER_OF(Versions); ++Index)
    {
        Input.Attributes.Version = Versions[Index];
        SetAndCheck(Handle, &Input.Attributes, 40, STATUS_INVALID_PARAMETER, 0);
    }
    Input.Attributes.Version = 16;
    SetAndCheck(Handle, &Input.Attributes, 16, STATUS_INFO_LENGTH_MISMATCH, 0);
    Input.Attributes.Version = 40;
    Input.Attributes.Reserved1[0] = 1;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Reserved1[0] = 0;
    for (Byte = 1; Byte < 3; ++Byte)
    {
        Input.Attributes.Reserved1[Byte] = 1;
        Input.Attributes.Persist = 2;
        SetAndCheck(Handle, &Input.Attributes, 40, STATUS_INVALID_PARAMETER, 0);
        Input.Attributes.Reserved1[Byte] = 0;
    }
    /* Native accepts any non-zero Persist; mask 0 keeps these rows no-ops */
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Persist = 0xff;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Persist = 0;
    for (Index = 0; Index < RTL_NUMBER_OF(Bits); ++Index)
    {
        Input.Attributes.Mask = Bits[Index];
        Input.Attributes.Attributes = Bits[Index];
        SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, (ULONG)Bits[Index]);
        if (Bits[Index] == DISK_ATTRIBUTE_READ_ONLY)
        {
            Status = Control(Handle, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &Information);
            ok_ntstatus(Status, STATUS_MEDIA_WRITE_PROTECTED);
            if (ReadSector && Query(Handle) == DISK_ATTRIBUTE_READ_ONLY &&
                SetFilePointerEx(Handle, RawOffset, NULL, FILE_BEGIN))
            {
                SetLastError(0);
                Written = WriteFile(Handle, Sector, 512, &BytesTransferred, NULL);
                ok(!Written && GetLastError() == ERROR_WRITE_PROTECT,
                   "RO write returned %d error %lu\n", Written, GetLastError());
            }
            else
                skip("Raw RO write requires a readable disposable-disk sector and verified RO state\n");
        }
        Input.Attributes.Attributes = 0;
        SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    }
    Input.Attributes.Mask = 0;
    Input.Attributes.Attributes = ~(ULONGLONG)0;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    for (Index = 0; Index < RTL_NUMBER_OF(Accesses); ++Index)
    {
        Status = NtOpenFile(&Limited, Accesses[Index] | SYNCHRONIZE, &ObjectAttributes,
                            &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            FILE_SYNCHRONOUS_IO_NONALERT);
        ok_ntstatus(Status, STATUS_SUCCESS);
        if (NT_SUCCESS(Status))
        {
            SetAndCheck(Limited, &Input.Attributes, 40, STATUS_ACCESS_DENIED, 0);
            NtClose(Limited);
        }
    }
    Input.Attributes.Mask = ~(ULONGLONG)0;
    Input.Attributes.Attributes = 0;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Persist = 1;
    Input.Attributes.Mask = DISK_ATTRIBUTE_READ_ONLY;
    Input.Attributes.Attributes = DISK_ATTRIBUTE_READ_ONLY;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, DISK_ATTRIBUTE_READ_ONLY);
    Input.Attributes.Persist = 0;
    Input.Attributes.Attributes = 0;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Persist = 1;
    Input.Attributes.Mask = 0;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);
    Input.Attributes.Mask = DISK_ATTRIBUTE_READ_ONLY;
    SetAndCheck(Handle, &Input.Attributes, 40, STATUS_SUCCESS, 0);

    /* Last: native accepts a non-zero owner and latches the disk until it is re-enumerated */
    Input.Attributes.Persist = 0;
    Input.Attributes.Mask = 0;
    Input.Attributes.Reserved2[0] = 2;
    Status = Control(Handle, IOCTL_DISK_SET_DISK_ATTRIBUTES, &Input, 40, NULL, 0, &Information);
    todo_ros ok_ntstatus(Status, STATUS_SUCCESS);
    trace("Owner row done; re-enumerate the disk before running this test again\n");
    if (Sector)
        VirtualFree(Sector, 0, MEM_RELEASE);
    NtClose(Handle);
}
