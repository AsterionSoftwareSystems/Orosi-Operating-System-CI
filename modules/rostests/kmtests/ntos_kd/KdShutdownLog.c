/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The boot log of a shutdown reaches the power request
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <kmt_test.h>

#define LOG_WHOLE_BYTES (16 * 1024 * 1024)

static
NTSTATUS
GetPreviousBootLogName(
    _Out_ PUNICODE_STRING Name)
{
    UNICODE_STRING SystemRoot = RTL_CONSTANT_STRING(L"\\SystemRoot");
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Target;
    HANDLE Link;
    NTSTATUS Status;
    USHORT Index;

    InitializeObjectAttributes(&ObjectAttributes, &SystemRoot,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenSymbolicLinkObject(&Link, SYMBOLIC_LINK_QUERY, &ObjectAttributes);
    if (!NT_SUCCESS(Status)) return Status;

    Name->MaximumLength = 512 * sizeof(WCHAR);
    Name->Length = 0;
    Name->Buffer = ExAllocatePoolWithTag(PagedPool, Name->MaximumLength, 'LSmK');
    if (Name->Buffer == NULL)
    {
        ZwClose(Link);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Target = *Name;
    Target.MaximumLength -= 32 * sizeof(WCHAR);
    Status = ZwQuerySymbolicLinkObject(Link, &Target, NULL);
    ZwClose(Link);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Name->Buffer, 'LSmK');
        return Status;
    }

    for (Index = Target.Length / sizeof(WCHAR); Index > 0; Index--)
    {
        if (Target.Buffer[Index - 1] == L'\\') break;
    }

    Name->Length = Index * sizeof(WCHAR);
    return RtlAppendUnicodeToString(Name, L"lastboot.prev.log");
}

static
BOOLEAN
Contains(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _In_ PCSTR Text)
{
    SIZE_T TextLength = strlen(Text);
    ULONG Index;

    for (Index = 0; Index + TextLength <= Length; Index++)
    {
        if (RtlCompareMemory(Data + Index, Text, TextLength) == TextLength)
            return TRUE;
    }
    return FALSE;
}

START_TEST(KdShutdownLog)
{
    FILE_STANDARD_INFORMATION Standard;
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;
    LARGE_INTEGER Offset;
    PUCHAR Data = NULL;
    ULONG Length = 0, Nuls = 0, Index;
    HANDLE File;
    NTSTATUS Status;

    Status = GetPreviousBootLogName(&Name);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status)) return;

    InitializeObjectAttributes(&ObjectAttributes, &Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenFile(&File, FILE_READ_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (skip(NT_SUCCESS(Status), "%wZ not opened (0x%08lx)\n", &Name, Status))
    {
        ExFreePoolWithTag(Name.Buffer, 'LSmK');
        return;
    }

    Status = ZwQueryInformationFile(File, &IoStatus, &Standard, sizeof(Standard), FileStandardInformation);
    if (NT_SUCCESS(Status) && (Standard.EndOfFile.QuadPart == 0 || Standard.EndOfFile.QuadPart > LOG_WHOLE_BYTES))
        Status = STATUS_BUFFER_TOO_SMALL;
    if (NT_SUCCESS(Status))
    {
        Data = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Standard.EndOfFile.QuadPart, 'LSmK');
        Status = Data ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(Status))
    {
        Offset.QuadPart = 0;
        Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Data,
                            (ULONG)Standard.EndOfFile.QuadPart, &Offset, NULL);
        Length = NT_SUCCESS(Status) ? (ULONG)IoStatus.Information : 0;
    }
    ZwClose(File);
    ok_eq_hex(Status, STATUS_SUCCESS);

    /* Only a previous boot that went through a shutdown says anything here */
    if (NT_SUCCESS(Status) && !skip(Contains(Data, Length, "HAL shutting down"),
                                    "%wZ is not from a boot that shut down\n", &Name))
    {
        ok(Contains(Data, Length, "I/O manager shutting down in phase 1"),
           "%wZ stops before the last I/O shutdown notification\n", &Name);
        ok(Contains(Data, Length, "Taking the system down"),
           "%wZ stops before the power request\n", &Name);

        for (Index = 0; Index < Length; Index++)
            Nuls += (Data[Index] == 0);
        ok_eq_ulong(Nuls, 0UL);
        ok(Length != 0 && Data[Length - 1] == '\n', "%wZ does not end with a full line\n", &Name);
    }

    if (Data != NULL) ExFreePoolWithTag(Data, 'LSmK');
    ExFreePoolWithTag(Name.Buffer, 'LSmK');
}
