/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Access rights that NtQueryVirtualMemory and WriteProcessMemory need on another process
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

static const struct
{
    ACCESS_MASK Access;
    BOOL Query;
    BOOL Write;
} Rights[] =
{
    { PROCESS_VM_OPERATION, FALSE, FALSE },
    { PROCESS_VM_READ, FALSE, FALSE },
    { PROCESS_VM_WRITE, FALSE, FALSE },
    { PROCESS_VM_OPERATION | PROCESS_VM_READ, FALSE, FALSE },
    { PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, FALSE },
    { PROCESS_DUP_HANDLE, FALSE, FALSE },
    { PROCESS_QUERY_LIMITED_INFORMATION, TRUE, FALSE },
    { PROCESS_QUERY_INFORMATION, TRUE, FALSE },
    { PROCESS_VM_OPERATION | PROCESS_VM_WRITE, TRUE, TRUE },
    { PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, TRUE, TRUE },
    { PROCESS_VM_WRITE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, TRUE },
    { PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION, TRUE, TRUE },
};

static VOID
Test_Rights(
    _In_ HANDLE Child,
    _In_ PVOID Memory,
    _In_ ULONG Index)
{
    static ULONG_PTR Buffer[4096];
    NTSTATUS Expected = Rights[Index].Query ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    ACCESS_MASK Access = Rights[Index].Access;
    PVOID Image = GetModuleHandleW(L"ntdll.dll");
    MEMORY_BASIC_INFORMATION Basic;
    ULONG Value = 0x12345678, Check = 0;
    NTSTATUS Status;
    HANDLE Process;
    BOOL Result;

    if (!DuplicateHandle(GetCurrentProcess(), Child, GetCurrentProcess(), &Process, Access, FALSE, 0))
    {
        skip("DuplicateHandle(0x%lx) failed with %lu\n", Access, GetLastError());
        return;
    }

    Status = NtQueryVirtualMemory(Process, Memory, MemoryBasicInformation, &Basic, sizeof(Basic), NULL);
    ok(Status == Expected, "0x%lx: basic returned 0x%lx\n", Access, Status);

    Status = NtQueryVirtualMemory(Process, NULL, MemoryWorkingSetList, Buffer, sizeof(Buffer), NULL);
    ok(Status == Expected || (Rights[Index].Query && Status == STATUS_INFO_LENGTH_MISMATCH),
       "0x%lx: working set returned 0x%lx\n", Access, Status);

    Status = NtQueryVirtualMemory(Process, Image, MemorySectionName, Buffer, sizeof(Buffer), NULL);
    ok(Status == Expected, "0x%lx: section name returned 0x%lx\n", Access, Status);

    Status = NtQueryVirtualMemory(Process, Memory, MemoryRegionInformation, Buffer, 4 * sizeof(ULONG_PTR), NULL);
    ok(Status == Expected, "0x%lx: region returned 0x%lx\n", Access, Status);

    Buffer[0] = (ULONG_PTR)Memory;
    Status = NtQueryVirtualMemory(Process, NULL, MemoryWorkingSetExList, Buffer, 2 * sizeof(ULONG_PTR), NULL);
    ok(Status == Expected, "0x%lx: extended working set returned 0x%lx\n", Access, Status);

    WriteProcessMemory(Child, Memory, &Check, sizeof(Check), NULL);
    SetLastError(0xdeadbeef);
    Result = WriteProcessMemory(Process, Memory, &Value, sizeof(Value), NULL);
    ok(Result == Rights[Index].Write, "0x%lx: WriteProcessMemory returned %d\n", Access, Result);
    if (!Result)
        ok(GetLastError() == ERROR_ACCESS_DENIED, "0x%lx: error %lu\n", Access, GetLastError());
    ReadProcessMemory(Child, Memory, &Check, sizeof(Check), NULL);
    ok(Check == (Rights[Index].Write ? Value : 0), "0x%lx: memory holds 0x%lx\n", Access, Check);

    CloseHandle(Process);
}

START_TEST(NtQueryVirtualMemory)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Path[MAX_PATH];
    PVOID Memory;
    ULONG i;

    GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
    if (!CreateProcessW(Path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }

    Memory = VirtualAllocEx(ProcessInfo.hProcess, NULL, PAGE_SIZE, MEM_COMMIT, PAGE_READWRITE);
    ok(Memory != NULL, "VirtualAllocEx failed with %lu\n", GetLastError());

    for (i = 0; Memory && i < RTL_NUMBER_OF(Rights); i++)
        Test_Rights(ProcessInfo.hProcess, Memory, i);

    TerminateProcess(ProcessInfo.hProcess, 0);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
}
