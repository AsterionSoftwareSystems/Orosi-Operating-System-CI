/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Which handles a program can open to the System process
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>

#define SE_DEBUG_PRIVILEGE_VALUE 20

static ACCESS_MASK GrantedAccess(HANDLE Handle)
{
    OBJECT_BASIC_INFORMATION Info;
    NTSTATUS Status;

    Status = NtQueryObject(Handle, ObjectBasicInformation, &Info, sizeof(Info), NULL);
    ok(NT_SUCCESS(Status), "NtQueryObject failed with 0x%lx\n", Status);
    return NT_SUCCESS(Status) ? Info.GrantedAccess : 0;
}

/* Opens through OpenProcess and through NtOpenProcess, which Windows answers alike. An open that
   succeeds is granted exactly the access asked for, never more and never a subset. */
static void TestOpen(const char *Name, DWORD Pid, DWORD Access, BOOL Opens, DWORD Error)
{
    OBJECT_ATTRIBUTES Attributes;
    CLIENT_ID ClientId;
    HANDLE Process;
    NTSTATUS Status;

    SetLastError(0xdeadbeef);
    Process = OpenProcess(Access, FALSE, Pid);
    if (Opens)
    {
        ok(Process != NULL, "%s: OpenProcess(0x%lx, %lu) failed with %lu\n", Name, Access, Pid, GetLastError());
        if (Process)
            ok(GrantedAccess(Process) == Access, "%s: OpenProcess(0x%lx, %lu) granted 0x%lx\n",
               Name, Access, Pid, GrantedAccess(Process));
    }
    else
    {
        ok(Process == NULL, "%s: OpenProcess(0x%lx, %lu) opened a handle\n", Name, Access, Pid);
        ok(GetLastError() == Error, "%s: OpenProcess(0x%lx, %lu) error %lu, expected %lu\n",
           Name, Access, Pid, GetLastError(), Error);
    }
    if (Process) CloseHandle(Process);

    if (Pid == 0)
        return;
    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    ClientId.UniqueProcess = UlongToHandle(Pid);
    ClientId.UniqueThread = NULL;
    Process = NULL;
    Status = NtOpenProcess(&Process, Access, &Attributes, &ClientId);
    if (Opens)
    {
        ok(Status == STATUS_SUCCESS, "%s: NtOpenProcess(0x%lx, %lu) returned 0x%lx\n", Name, Access, Pid, Status);
        if (NT_SUCCESS(Status))
            ok(GrantedAccess(Process) == Access, "%s: NtOpenProcess(0x%lx, %lu) granted 0x%lx\n",
               Name, Access, Pid, GrantedAccess(Process));
    }
    else
    {
        ok(Status == STATUS_ACCESS_DENIED, "%s: NtOpenProcess(0x%lx, %lu) returned 0x%lx, expected "
           "STATUS_ACCESS_DENIED\n", Name, Access, Pid, Status);
    }
    if (NT_SUCCESS(Status) && Process) NtClose(Process);
}

/* As on Windows 11 26100, for an elevated administrator with and without SeDebugPrivilege (the two
   answer alike): process 4 opens for SYNCHRONIZE, PROCESS_QUERY_LIMITED_INFORMATION or both, and for
   nothing else. MAXIMUM_ALLOWED is refused rather than cut down to that set, and so is a generic
   right that maps beyond it. Process 0 is not a process that can be opened. */
static void TestSystemProcess(const char *Name)
{
    TestOpen(Name, 4, SYNCHRONIZE, TRUE, 0);
    TestOpen(Name, 4, PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0);
    TestOpen(Name, 4, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, TRUE, 0);
    TestOpen(Name, 4, MAXIMUM_ALLOWED, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_SET_LIMITED_INFORMATION, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_SUSPEND_RESUME, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, READ_CONTROL, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_VM_READ, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_DUP_HANDLE, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, GENERIC_READ, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_ALL_ACCESS, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_TERMINATE, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_QUERY_INFORMATION, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 0, PROCESS_TERMINATE, FALSE, ERROR_INVALID_PARAMETER);
}

START_TEST(OpenSystemProcess)
{
    BOOLEAN Was;
    NTSTATUS Status;

    Status = RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE_VALUE, FALSE, FALSE, &Was);
    if (!NT_SUCCESS(Status))
    {
        skip("SeDebugPrivilege is not held (0x%lx); the test needs an elevated administrator\n", Status);
        return;
    }
    TestSystemProcess("without debug");
    RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE_VALUE, TRUE, FALSE, &Was);
    TestSystemProcess("with debug");
    RtlAdjustPrivilege(SE_DEBUG_PRIVILEGE_VALUE, Was, FALSE, &Was);
}
