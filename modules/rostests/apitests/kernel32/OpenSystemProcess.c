/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Which handles a program can open to the System process
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"

#define SE_DEBUG_PRIVILEGE_VALUE 20

static void TestOpen(const char *Name, DWORD Pid, DWORD Access, BOOL Opens, DWORD Error)
{
    HANDLE Process;

    SetLastError(0xdeadbeef);
    Process = OpenProcess(Access, FALSE, Pid);
    if (Opens)
    {
        ok(Process != NULL, "%s: OpenProcess(0x%lx, %lu) failed with %lu\n", Name, Access, Pid, GetLastError());
    }
    else
    {
        ok(Process == NULL, "%s: OpenProcess(0x%lx, %lu) opened a handle\n", Name, Access, Pid);
        ok(GetLastError() == Error, "%s: OpenProcess(0x%lx, %lu) error %lu, expected %lu\n",
           Name, Access, Pid, GetLastError(), Error);
    }
    if (Process) CloseHandle(Process);
}

/* As on Windows 11 26100, for an elevated administrator with and without SeDebugPrivilege: process 4
   can be opened only for limited queries, and process 0 is not a process that can be opened */
static void TestSystemProcess(const char *Name)
{
    TestOpen(Name, 4, PROCESS_TERMINATE, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_QUERY_INFORMATION, FALSE, ERROR_ACCESS_DENIED);
    TestOpen(Name, 4, PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0);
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
