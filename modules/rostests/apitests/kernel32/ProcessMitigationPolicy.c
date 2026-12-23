/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test the one-way runtime mitigation policies of SetProcessMitigationPolicy
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"
#include <pseh/pseh2.h>

typedef BOOL (WINAPI *PFN_SET_THREAD_INFORMATION)(HANDLE, THREAD_INFORMATION_CLASS, PVOID, DWORD);

static const struct
{
    PROCESS_MITIGATION_POLICY Policy;
    PCSTR Name;
    DWORD FlagCount;
    DWORD Flags;
} Policies[] =
{
    { ProcessDynamicCodePolicy, "dynamic code", 4, 0x1 },
    { ProcessDynamicCodePolicy, "dynamic code with thread opt-out", 4, 0x3 },
    { ProcessStrictHandleCheckPolicy, "strict handle check", 2, 0x3 },
    { ProcessSystemCallDisablePolicy, "system call disable", 4, 0x1 },
    { ProcessSignaturePolicy, "signature", 5, 0x1 },
    { ProcessChildProcessPolicy, "child process", 3, 0x1 },
};

static DWORD
GetPolicy(PROCESS_MITIGATION_POLICY Policy)
{
    DWORD Value = 0xdeadbeef;

    ok(GetProcessMitigationPolicy(GetCurrentProcess(), Policy, &Value, sizeof(Value)),
       "GetProcessMitigationPolicy(%d) failed %lu\n", Policy, GetLastError());
    return Value;
}

static BOOL
SetPolicy(PROCESS_MITIGATION_POLICY Policy, DWORD Value)
{
    return SetProcessMitigationPolicy(Policy, &Value, sizeof(Value));
}

static void
TestDynamicCode(BOOL OptOut)
{
    PFN_SET_THREAD_INFORMATION pSetThreadInformation;
    DWORD Allow = 1;
    PVOID Memory;

    SetLastError(0xdeadbeef);
    Memory = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    ok(Memory == NULL, "executable memory allocated under ProhibitDynamicCode\n");
    ok(GetLastError() == ERROR_DYNAMIC_CODE_BLOCKED, "error %lu\n", GetLastError());
    if (Memory) VirtualFree(Memory, 0, MEM_RELEASE);

    pSetThreadInformation = (PFN_SET_THREAD_INFORMATION)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                       "SetThreadInformation");
    if (!pSetThreadInformation)
    {
        skip("SetThreadInformation unavailable\n");
        return;
    }
    SetLastError(0xdeadbeef);
    if (OptOut)
    {
        ok(pSetThreadInformation(GetCurrentThread(), ThreadDynamicCodePolicy, &Allow, sizeof(Allow)),
           "allowed thread opt-out failed %lu\n", GetLastError());
        Memory = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        ok(Memory != NULL, "no executable memory after an allowed opt-out, error %lu\n", GetLastError());
        if (Memory) VirtualFree(Memory, 0, MEM_RELEASE);
        return;
    }
    ok(!pSetThreadInformation(GetCurrentThread(), ThreadDynamicCodePolicy, &Allow, sizeof(Allow)),
       "thread opt-out succeeded although the process policy has no AllowThreadOptOut\n");
    trace("thread opt-out error %lu\n", GetLastError());
    Memory = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    ok(Memory == NULL, "executable memory allocated after an opt-out the process did not allow\n");
    if (Memory) VirtualFree(Memory, 0, MEM_RELEASE);
}

static void
TestStrictHandleCheck(void)
{
    NTSTATUS Code = STATUS_SUCCESS;
    BOOL Result = TRUE;

    _SEH2_TRY
    {
        Result = SetEvent((HANDLE)(ULONG_PTR)0x7FF4);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Code = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    ok(Code == STATUS_INVALID_HANDLE, "invalid handle use raised 0x%lx, result %d\n", Code, Result);
}

static void
TestChildProcess(void)
{
    WCHAR Application[MAX_PATH], CommandLine[MAX_PATH + 32];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;

    GetModuleFileNameW(NULL, Application, ARRAYSIZE(Application));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\" ProcessMitigationPolicy none", Application);
    SetLastError(0xdeadbeef);
    if (CreateProcessW(Application, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        ok(0, "child process created under NoChildProcessCreation\n");
        WaitForSingleObject(Process.hProcess, 5000);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
        return;
    }
    ok(GetLastError() == ERROR_CHILD_PROCESS_BLOCKED, "error %lu\n", GetLastError());
}

static void ExpectSetError(PROCESS_MITIGATION_POLICY Policy, DWORD Value, DWORD Error);

static void
TestDynamicCodeOnlyStricter(DWORD Flags)
{
    const PROCESS_MITIGATION_POLICY Policy = ProcessDynamicCodePolicy;

    ExpectSetError(Policy, 8, ERROR_ACCESS_DENIED);
    ExpectSetError(Policy, 5, ERROR_ACCESS_DENIED);
    ExpectSetError(Policy, 7, ERROR_ACCESS_DENIED);
    ok(SetPolicy(Policy, Flags | 8), "dynamic code 0x%lx failed %lu\n", Flags | 8, GetLastError());
    ok(GetPolicy(Policy) == Flags, "audit flag kept: 0x%lx\n", GetPolicy(Policy));
    ok(SetPolicy(Policy, 1), "dropping the exceptions failed %lu\n", GetLastError());
    ok(GetPolicy(Policy) == 1, "policy 0x%lx\n", GetPolicy(Policy));
    ExpectSetError(Policy, 3, ERROR_ACCESS_DENIED);
}

static void
TestPolicyChild(ULONG Index)
{
    PROCESS_MITIGATION_POLICY Policy = Policies[Index].Policy;
    DWORD Flags = Policies[Index].Flags;

    ok(GetPolicy(Policy) == 0, "%s policy set in a new process: 0x%lx\n", Policies[Index].Name, GetPolicy(Policy));

    SetLastError(0xdeadbeef);
    ok(!SetPolicy(Policy, 1UL << Policies[Index].FlagCount), "%s policy took an undefined flag\n", Policies[Index].Name);
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "%s undefined flag error %lu\n", Policies[Index].Name, GetLastError());
    ok(GetPolicy(Policy) == 0, "%s policy after an undefined flag: 0x%lx\n", Policies[Index].Name, GetPolicy(Policy));

    ok(SetPolicy(Policy, Flags), "%s policy 0x%lx failed %lu\n", Policies[Index].Name, Flags, GetLastError());
    ok(GetPolicy(Policy) == Flags, "%s policy reads 0x%lx, set 0x%lx\n", Policies[Index].Name, GetPolicy(Policy), Flags);

    ok(SetPolicy(Policy, Flags), "%s policy set again failed %lu\n", Policies[Index].Name, GetLastError());

    SetLastError(0xdeadbeef);
    ok(!SetPolicy(Policy, 0), "%s policy cleared\n", Policies[Index].Name);
    ok(GetLastError() == ERROR_ACCESS_DENIED, "%s clear error %lu\n", Policies[Index].Name, GetLastError());
    ok(GetPolicy(Policy) == Flags, "%s policy after a clear: 0x%lx\n", Policies[Index].Name, GetPolicy(Policy));

    if (Policy == ProcessDynamicCodePolicy)
    {
        ExpectSetError(Policy, 2, ERROR_INVALID_PARAMETER);
        ExpectSetError(Policy, 4, ERROR_INVALID_PARAMETER);
    }
    else if (Policy == ProcessChildProcessPolicy)
        ExpectSetError(Policy, 4, ERROR_INVALID_PARAMETER);
    else if (Policy == ProcessSystemCallDisablePolicy)
    {
        ok(SetPolicy(Policy, 0xd), "system call disable 0xd failed %lu\n", GetLastError());
        ok(GetPolicy(Policy) == 0xd, "system call disable reads 0x%lx\n", GetPolicy(Policy));
    }

    if (Policy == ProcessDynamicCodePolicy)
    {
        TestDynamicCode((Flags & 2) != 0);
        TestDynamicCodeOnlyStricter(Flags);
    }
    else if (Policy == ProcessStrictHandleCheckPolicy) TestStrictHandleCheck();
    else if (Policy == ProcessChildProcessPolicy) TestChildProcess();
}

static void
ExpectSetError(PROCESS_MITIGATION_POLICY Policy, DWORD Value, DWORD Error)
{
    SetLastError(0xdeadbeef);
    ok(!SetPolicy(Policy, Value), "policy %d took 0x%lx\n", Policy, Value);
    ok(GetLastError() == Error, "policy %d value 0x%lx error %lu, expected %lu\n", Policy, Value, GetLastError(), Error);
}

static void
TestWin11Classes(void)
{
    DWORD Value;

    Value = GetPolicy((PROCESS_MITIGATION_POLICY)15);
    ok(Value == 0x100, "user shadow stack policy 0x%lx\n", Value);
    ok(GetPolicy((PROCESS_MITIGATION_POLICY)16) == 0, "redirection trust set in a new process\n");
    SetLastError(0xdeadbeef);
    ok(!GetProcessMitigationPolicy(GetCurrentProcess(), (PROCESS_MITIGATION_POLICY)17, &Value, sizeof(Value)),
       "user pointer auth policy reported on x86/x64\n");
    ok(GetLastError() == ERROR_NOT_SUPPORTED, "user pointer auth error %lu\n", GetLastError());
    ok(GetProcessMitigationPolicy(GetCurrentProcess(), (PROCESS_MITIGATION_POLICY)18, &Value, sizeof(Value)),
       "SEHOP policy failed %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!GetProcessMitigationPolicy(GetCurrentProcess(), (PROCESS_MITIGATION_POLICY)19, &Value, sizeof(Value)),
       "activation context trust policy reported\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "activation context trust error %lu\n", GetLastError());

    {
        ULONGLONG Mask[4] = { 1, 1, 1, 1 };
        ok(GetProcessMitigationPolicy(GetCurrentProcess(), ProcessMitigationOptionsMask, Mask, sizeof(Mask)),
           "options mask get failed %lu\n", GetLastError());
        ok(Mask[0] == 0x3333333333333303ULL, "options mask word 0 %I64x\n", Mask[0]);
        ok(Mask[1] == 0x0333333333333330ULL, "options mask word 1 %I64x\n", Mask[1]);
        ok(Mask[2] == 0 && Mask[3] == 0, "options mask tail %I64x %I64x\n", Mask[2], Mask[3]);
    }

    SetLastError(0xdeadbeef);
    ok(!SetProcessMitigationPolicy(ProcessMitigationOptionsMask, &Value, 16), "options mask set\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "options mask set error %lu\n", GetLastError());
    ExpectSetError(ProcessASLRPolicy, 0, ERROR_ACCESS_DENIED);
    ok(SetProcessMitigationPolicy(ProcessASLRPolicy, &(DWORD){1}, sizeof(DWORD)), "ASLR set 1 failed %lu\n", GetLastError());
    ExpectSetError(ProcessASLRPolicy, 2, ERROR_ACCESS_DENIED);
    ExpectSetError(ProcessASLRPolicy, 0x10, ERROR_INVALID_PARAMETER);
    ExpectSetError(ProcessSystemCallFilterPolicy, 0, ERROR_INVALID_PARAMETER);
    ExpectSetError(ProcessPayloadRestrictionPolicy, 0, ERROR_INVALID_PARAMETER);
    {
        DWORD Dep[2] = {0xcccccccc, 0xcccccccc}, DepSelf[2] = {0xdddddddd, 0xdddddddd};
        HANDLE Real = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId());

        ok(GetProcessMitigationPolicy(GetCurrentProcess(), ProcessDEPPolicy, Dep, sizeof(Dep)),
           "DEP pseudo read failed %lu\n", GetLastError());
        ok(Real != NULL && GetProcessMitigationPolicy(Real, ProcessDEPPolicy, DepSelf, sizeof(DepSelf)),
           "DEP real handle read failed %lu\n", GetLastError());
        ok(Dep[0] == DepSelf[0] && Dep[1] == DepSelf[1], "DEP self %lx/%lx vs %lx/%lx\n", Dep[0], Dep[1], DepSelf[0], DepSelf[1]);
        if (Real)
            CloseHandle(Real);
    }
    SetLastError(0xdeadbeef);
    ok(!GetProcessMitigationPolicy(GetCurrentProcess(), ProcessDEPPolicy, &Value, 1), "DEP policy read with a wrong size\n");
    ok(GetLastError() == ERROR_INVALID_PARAMETER, "DEP wrong size error %lu\n", GetLastError());
    ExpectSetError(ProcessControlFlowGuardPolicy, 0, ERROR_ACCESS_DENIED);
    ExpectSetError(ProcessControlFlowGuardPolicy, 1, ERROR_ACCESS_DENIED);
    ExpectSetError(ProcessControlFlowGuardPolicy, 8, ERROR_NOT_SUPPORTED);
    ExpectSetError(ProcessControlFlowGuardPolicy, 0x20, ERROR_INVALID_PARAMETER);
    ExpectSetError((PROCESS_MITIGATION_POLICY)15, 0, ERROR_ACCESS_DENIED);
    ExpectSetError((PROCESS_MITIGATION_POLICY)15, 1, ERROR_ACCESS_DENIED);
    ExpectSetError((PROCESS_MITIGATION_POLICY)15, 0x400, ERROR_INVALID_PARAMETER);
    ok(SetPolicy((PROCESS_MITIGATION_POLICY)15, 0x100), "unchanged user shadow stack policy refused %lu\n", GetLastError());
    ExpectSetError((PROCESS_MITIGATION_POLICY)16, 4, ERROR_INVALID_PARAMETER);
    ExpectSetError((PROCESS_MITIGATION_POLICY)17, 0, ERROR_INVALID_PARAMETER);
    ExpectSetError((PROCESS_MITIGATION_POLICY)18, 0, ERROR_INVALID_PARAMETER);
    ExpectSetError((PROCESS_MITIGATION_POLICY)19, 0, ERROR_INVALID_PARAMETER);

    ok(SetPolicy((PROCESS_MITIGATION_POLICY)16, 1), "EnforceRedirectionTrust failed %lu\n", GetLastError());
}

START_TEST(ProcessMitigationPolicy)
{
    WCHAR Application[MAX_PATH], CommandLine[MAX_PATH + 48];
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    DWORD Wait, Code;
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    ULONG Index;

    if (argc >= 3)
    {
        if (strcmp(argv[2], "none") && (Index = strtoul(argv[2], NULL, 10)) < ARRAYSIZE(Policies))
            TestPolicyChild(Index);
        return;
    }

    /* The policies cannot be lifted again, so each is set in a process of its own */
    GetModuleFileNameW(NULL, Application, ARRAYSIZE(Application));
    for (Index = 0; Index < ARRAYSIZE(Policies); Index++)
    {
        StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\" ProcessMitigationPolicy %lu", Application, Index);
        if (!CreateProcessW(Application, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process))
        {
            ok(0, "CreateProcess for the %s policy failed %lu\n", Policies[Index].Name, GetLastError());
            continue;
        }
        Wait = WaitForSingleObject(Process.hProcess, 10000);
        ok(Wait == WAIT_OBJECT_0, "%s child wait %lu\n", Policies[Index].Name, Wait);
        if (Wait != WAIT_OBJECT_0) TerminateProcess(Process.hProcess, 1);
        Code = 1;
        GetExitCodeProcess(Process.hProcess, &Code);
        ok(Code == 0, "%s child had %lu failures\n", Policies[Index].Name, Code);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }

    TestWin11Classes();
}
