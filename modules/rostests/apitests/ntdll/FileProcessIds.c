/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for NtQueryInformationFile FileProcessIdsUsingFileInformation
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define ok_info(Iosb, Expected) ok((Iosb).Information == (Expected), "Information = %Iu, expected %Iu\n", (Iosb).Information, (ULONG_PTR)(Expected))

typedef struct _PIDS_BUFFER
{
    ULONG NumberOfProcessIdsInList;
    ULONG_PTR ProcessIdList[16];
} PIDS_BUFFER;

static NTSTATUS QueryPids(HANDLE hFile, PIDS_BUFFER *Pids, ULONG Length, PIO_STATUS_BLOCK Iosb)
{
    RtlFillMemory(Pids, sizeof(*Pids), 0xCC);
    Iosb->Status = 0xDEADBEEF;
    Iosb->Information = 0xDEADBEEF;
    return NtQueryInformationFile(hFile, Iosb, Pids, Length, FileProcessIdsUsingFileInformation);
}

static BOOLEAN ListHas(PIDS_BUFFER *Pids, ULONG_PTR Pid)
{
    ULONG i;
    for (i = 0; i < Pids->NumberOfProcessIdsInList && i < RTL_NUMBER_OF(Pids->ProcessIdList); i++)
        if (Pids->ProcessIdList[i] == Pid) return TRUE;
    return FALSE;
}

static HANDLE OpenTemp(PCWSTR Path, DWORD Access, DWORD Flags, BOOL Inherit)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, Inherit };
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &Sa, OPEN_ALWAYS, Flags, NULL);
}

/* kernel32 CreateFileW always adds FILE_READ_ATTRIBUTES, so open through NtOpenFile */
static HANDLE OpenSynchronizeOnly(PCWSTR Path)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (!RtlDosPathNameToNtPathName_U(Path, &Name, NULL, NULL))
        return NULL;
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, SYNCHRONIZE, &Attributes, &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_SYNCHRONOUS_IO_NONALERT);
    RtlFreeUnicodeString(&Name);
    return NT_SUCCESS(Status) ? Handle : NULL;
}

START_TEST(FileProcessIds)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], SubDir[MAX_PATH], Exe[MAX_PATH], Other[MAX_PATH];
    PIDS_BUFFER Pids;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE hFile, hFile2, hWeak, hDir, hOther;
    ULONG_PTR Self = GetCurrentProcessId();
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    const ULONG Header = FIELD_OFFSET(PIDS_BUFFER, ProcessIdList);
    const ULONG One = Header + sizeof(ULONG_PTR);

    GetTempPathW(MAX_PATH, Dir);
    StringCchPrintfW(Path, MAX_PATH, L"%lsfpids_%lu.txt", Dir, GetCurrentProcessId());
    StringCchPrintfW(Other, MAX_PATH, L"%lsfpids_%lu_other.txt", Dir, GetCurrentProcessId());
    StringCchPrintfW(SubDir, MAX_PATH, L"%lsfpids_%lu_dir", Dir, GetCurrentProcessId());

    hFile = OpenTemp(Path, GENERIC_READ | GENERIC_WRITE, FILE_ATTRIBUTE_NORMAL, TRUE);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE) return;

    /* One handle in this process */
    Status = QueryPids(hFile, &Pids, sizeof(Pids), &Iosb);
    ok_hex(Status, STATUS_SUCCESS);
    ok_hex(Iosb.Status, STATUS_SUCCESS);
    ok_info(Iosb, One);
    ok_long(Pids.NumberOfProcessIdsInList, 1);
    ok(Pids.ProcessIdList[0] == Self, "ProcessIdList[0] = %Iu, expected %Iu\n", Pids.ProcessIdList[0], Self);

    /* Exactly room for one entry */
    Status = QueryPids(hFile, &Pids, One, &Iosb);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Pids.NumberOfProcessIdsInList, 1);

    /* Too short for the structure */
    Status = QueryPids(hFile, &Pids, sizeof(ULONG), &Iosb);
    ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);
    Status = QueryPids(hFile, &Pids, One - 1, &Iosb);
    ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);

    /* A second handle to the same file in this process is listed once */
    hFile2 = OpenTemp(Path, GENERIC_READ, FILE_ATTRIBUTE_NORMAL, FALSE);
    ok(hFile2 != INVALID_HANDLE_VALUE, "CreateFile failed: %lu\n", GetLastError());
    Status = QueryPids(hFile, &Pids, sizeof(Pids), &Iosb);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Pids.NumberOfProcessIdsInList, 1);
    ok_info(Iosb, One);

    /* Another file opened by this process does not appear */
    hOther = OpenTemp(Other, GENERIC_READ | GENERIC_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE);
    Status = QueryPids(hOther, &Pids, sizeof(Pids), &Iosb);
    ok_hex(Status, STATUS_SUCCESS);
    ok_long(Pids.NumberOfProcessIdsInList, 1);

    /* A handle without FILE_READ_ATTRIBUTES */
    hWeak = OpenSynchronizeOnly(Path);
    ok(hWeak != NULL, "NtOpenFile failed\n");
    if (hWeak != NULL)
    {
        Status = QueryPids(hWeak, &Pids, sizeof(Pids), &Iosb);
        ok_hex(Status, STATUS_ACCESS_DENIED);
        CloseHandle(hWeak);
    }

    /* A suspended child inherits the handle */
    GetModuleFileNameW(NULL, Exe, MAX_PATH);
    if (CreateProcessW(Exe, NULL, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &Si, &Pi))
    {
        Status = QueryPids(hFile, &Pids, sizeof(Pids), &Iosb);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Pids.NumberOfProcessIdsInList, 2);
        ok_info(Iosb, Header + 2 * sizeof(ULONG_PTR));
        ok(ListHas(&Pids, Self), "own process not listed\n");
        ok(ListHas(&Pids, Pi.dwProcessId), "child %lu not listed\n", Pi.dwProcessId);

        /* Room for one of the two */
        Status = QueryPids(hFile, &Pids, One, &Iosb);
        trace("one slot, two users: Status 0x%lx, Information %Iu, Count %lu\n",
              Status, Iosb.Information, Pids.NumberOfProcessIdsInList);
        ok_hex(Status, STATUS_INFO_LENGTH_MISMATCH);

        /* The other file is not shared with the child */
        Status = QueryPids(hOther, &Pids, sizeof(Pids), &Iosb);
        ok_long(Pids.NumberOfProcessIdsInList, 1);

        TerminateProcess(Pi.hProcess, 0);
        WaitForSingleObject(Pi.hProcess, 5000);
        CloseHandle(Pi.hThread);
        CloseHandle(Pi.hProcess);

        Status = QueryPids(hFile, &Pids, sizeof(Pids), &Iosb);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Pids.NumberOfProcessIdsInList, 1);
    }
    else
        skip("CreateProcess failed: %lu\n", GetLastError());

    /* Directories */
    CreateDirectoryW(SubDir, NULL);
    hDir = CreateFileW(SubDir, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(hDir != INVALID_HANDLE_VALUE, "open dir failed: %lu\n", GetLastError());
    if (hDir != INVALID_HANDLE_VALUE)
    {
        Status = QueryPids(hDir, &Pids, sizeof(Pids), &Iosb);
        ok_hex(Status, STATUS_SUCCESS);
        ok_long(Pids.NumberOfProcessIdsInList, 1);
        ok(Pids.ProcessIdList[0] == Self, "dir: ProcessIdList[0] = %Iu\n", Pids.ProcessIdList[0]);
        CloseHandle(hDir);
    }
    RemoveDirectoryW(SubDir);

    CloseHandle(hOther);
    CloseHandle(hFile2);
    CloseHandle(hFile);
    DeleteFileW(Other);
    DeleteFileW(Path);
}
