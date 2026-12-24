/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test for NtQueryEaFile
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

START_TEST(NtQueryEaFile)
{
    WCHAR TempPath[MAX_PATH], FileName[MAX_PATH];
    UCHAR SetBuffer[32], QueryBuffer[64], DummyList = 0;
    PFILE_FULL_EA_INFORMATION SetEa = (PFILE_FULL_EA_INFORMATION)SetBuffer;
    PFILE_FULL_EA_INFORMATION QueryEa = (PFILE_FULL_EA_INFORMATION)QueryBuffer;
    IO_STATUS_BLOCK IoStatusBlock;
    HANDLE File;
    NTSTATUS Status;
    ULONG SetLength;

    if (!GetTempPathW(ARRAYSIZE(TempPath), TempPath) ||
        !GetTempFileNameW(TempPath, L"ea", 0, FileName))
    {
        skip("Unable to create a temporary path: %lu\n", GetLastError());
        return;
    }

    File = CreateFileW(FileName,
                       GENERIC_READ | GENERIC_WRITE | FILE_READ_EA | FILE_WRITE_EA | DELETE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL,
                       OPEN_EXISTING,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                       NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        skip("Unable to open the temporary file: %lu\n", GetLastError());
        DeleteFileW(FileName);
        return;
    }

    RtlZeroMemory(SetBuffer, sizeof(SetBuffer));
    SetEa->EaNameLength = 4;
    SetEa->EaValueLength = 1;
    RtlCopyMemory(SetEa->EaName, "TEST", 5);
    SetEa->EaName[5] = 'X';
    SetLength = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) + 4 + 1 + 1;
    Status = NtSetEaFile(File, &IoStatusBlock, SetEa, SetLength);
    if (Status == STATUS_EAS_NOT_SUPPORTED)
    {
        skip("The temporary file system does not support extended attributes\n");
        CloseHandle(File);
        return;
    }
    ok_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        CloseHandle(File);
        return;
    }

    RtlFillMemory(QueryBuffer, sizeof(QueryBuffer), 0xCC);
    Status = NtQueryEaFile(File,
                           &IoStatusBlock,
                           QueryBuffer,
                           sizeof(QueryBuffer),
                           TRUE,
                           &DummyList,
                           0,
                           NULL,
                           TRUE);
    ok_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_size_t(IoStatusBlock.Information, SetLength);
        ok_int(QueryEa->EaNameLength, 4);
        ok_int(QueryEa->EaValueLength, 1);
        ok(!memcmp(QueryEa->EaName, "TEST", 5), "Unexpected EA name\n");
        ok(QueryEa->EaName[5] == 'X', "Unexpected EA value %02x\n", QueryEa->EaName[5]);
    }

    CloseHandle(File);
}
