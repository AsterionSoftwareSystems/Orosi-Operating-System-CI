/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test for IsProcessCritical
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

typedef BOOL (WINAPI *PFN_ISCRITICAL)(HANDLE, PBOOL);
typedef NTSTATUS (__cdecl *PFN_SETCRITICAL)(BOOLEAN, PBOOLEAN, BOOLEAN);
typedef NTSTATUS (NTAPI *PFN_PRIVILEGE)(ULONG, BOOLEAN, BOOLEAN, PBOOLEAN);

static PFN_ISCRITICAL pIsProcessCritical;

static
void
Check(HANDLE Process, BOOL Expected, DWORD ExpectedError, int Line)
{
    BOOL Ret, Critical = 0xdead;
    DWORD Error;

    SetLastError(0xdeadbeef);
    Ret = pIsProcessCritical(Process, &Critical);
    Error = GetLastError();
    ok(Ret == !ExpectedError, "line %d: returned %d, error %lu\n", Line, Ret, Error);
    ok(Error == (ExpectedError ? ExpectedError : 0xdeadbeef), "line %d: error %lu\n", Line, Error);
    ok(Critical == Expected, "line %d: critical %d\n", Line, Critical);
}
#define CHECK(Process, Expected, Error) Check(Process, Expected, Error, __LINE__)

static
void
CheckOwn(DWORD Access, BOOL Expected, DWORD ExpectedError, int Line)
{
    HANDLE Process = OpenProcess(Access, FALSE, GetCurrentProcessId());

    ok(Process != NULL, "line %d: OpenProcess %lu\n", Line, GetLastError());
    Check(Process, Expected, ExpectedError, Line);
    CloseHandle(Process);
}

START_TEST(IsProcessCritical)
{
    HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
    HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
    PFN_SETCRITICAL pSetCritical;
    PFN_PRIVILEGE pAdjustPrivilege;
    BOOLEAN Enabled, Old;

    pIsProcessCritical = (PFN_ISCRITICAL)GetProcAddress(Kernel32, "IsProcessCritical");
    ok(pIsProcessCritical != NULL, "kernel32 does not export IsProcessCritical\n");
    ok(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "IsProcessCritical") != NULL,
       "kernelbase does not export IsProcessCritical\n");
    if (!pIsProcessCritical)
        return;

    /* A refused call leaves the output alone */
    CHECK(GetCurrentProcess(), FALSE, 0);
    CHECK(NULL, 0xdead, ERROR_INVALID_HANDLE);
    CheckOwn(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0, __LINE__);
    CheckOwn(SYNCHRONIZE, 0xdead, ERROR_ACCESS_DENIED, __LINE__);

    pSetCritical = (PFN_SETCRITICAL)GetProcAddress(Ntdll, "RtlSetProcessIsCritical");
    pAdjustPrivilege = (PFN_PRIVILEGE)GetProcAddress(Ntdll, "RtlAdjustPrivilege");
    if (!NT_SUCCESS(pAdjustPrivilege(20 /* SeDebugPrivilege */, TRUE, FALSE, &Enabled)))
    {
        skip("No debug privilege\n");
        return;
    }
    if (NT_SUCCESS(pSetCritical(TRUE, &Old, FALSE)))
    {
        CheckOwn(PROCESS_QUERY_LIMITED_INFORMATION, TRUE, 0, __LINE__);
        pSetCritical(Old, NULL, FALSE);
        CHECK(GetCurrentProcess(), FALSE, 0);
    }
    else
    {
        skip("Cannot mark the process critical\n");
    }
    pAdjustPrivilege(20, Enabled, FALSE, &Old);
}
