/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Section views honor the LowestStartingAddress of MEM_ADDRESS_REQUIREMENTS
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

typedef NTSTATUS (NTAPI *PFN_NT_MAP_VIEW_OF_SECTION_EX)(HANDLE, HANDLE, PVOID *, PLARGE_INTEGER, PSIZE_T, ULONG, ULONG,
                                                         PMEM_EXTENDED_PARAMETER, ULONG);
typedef PVOID (WINAPI *PFN_MAP_VIEW_OF_FILE3)(HANDLE, HANDLE, PVOID, ULONG64, SIZE_T, ULONG, ULONG,
                                              PMEM_EXTENDED_PARAMETER, ULONG);

static PFN_NT_MAP_VIEW_OF_SECTION_EX pNtMapViewOfSectionEx;

static NTSTATUS
MapInRange(HANDLE Section, HANDLE Process, PVOID *Base, SIZE_T Size, ULONG_PTR Lowest, ULONG_PTR Highest)
{
    MEM_ADDRESS_REQUIREMENTS Requirements;
    MEM_EXTENDED_PARAMETER Parameter;
    LARGE_INTEGER Offset;

    RtlZeroMemory(&Requirements, sizeof(Requirements));
    RtlZeroMemory(&Parameter, sizeof(Parameter));
    Requirements.LowestStartingAddress = (PVOID)Lowest;
    Requirements.HighestEndingAddress = (PVOID)Highest;
    Parameter.Type = MemExtendedParameterAddressRequirements;
    Parameter.Pointer = &Requirements;
    Offset.QuadPart = 0;
    return pNtMapViewOfSectionEx(Section, Process, Base, &Offset, &Size, 0, PAGE_READWRITE, &Parameter, 1);
}

static VOID
TestRange(HANDLE Section, HANDLE Process, PCSTR Name)
{
    SYSTEM_INFO Info;
    NTSTATUS Status;
    PVOID Base, Blocker;
    SIZE_T Size;

    GetSystemInfo(&Info);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20000000, 0x2fffffff);
    ok(Status == STATUS_SUCCESS, "%s: range map status 0x%08lx\n", Name, Status);
    ok((ULONG_PTR)Base >= 0x20000000 && (ULONG_PTR)Base + 0x10000 <= 0x30000000,
       "%s: view %p outside [0x20000000, 0x30000000)\n", Name, Base);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(Process, Base);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20000000, 0);
    ok(Status == STATUS_SUCCESS, "%s: lower bound only status 0x%08lx\n", Name, Status);
    ok((ULONG_PTR)Base >= 0x20000000, "%s: view %p below 0x20000000\n", Name, Base);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(Process, Base);

    Blocker = VirtualAllocEx(Process, (PVOID)0x21000000, 0x10000, MEM_RESERVE, PAGE_NOACCESS);
    ok(Blocker == (PVOID)0x21000000, "%s: blocker at %p\n", Name, Blocker);
    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x21000000, 0x2fffffff);
    ok(Status == STATUS_SUCCESS, "%s: map past an occupied lower bound status 0x%08lx\n", Name, Status);
    ok((ULONG_PTR)Base >= 0x21010000 && (ULONG_PTR)Base + 0x10000 <= 0x30000000,
       "%s: view %p overlaps the blocker or leaves the range\n", Name, Base);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(Process, Base);
    if (Blocker)
    {
        Size = 0;
        Base = Blocker;
        NtFreeVirtualMemory(Process, &Base, &Size, MEM_RELEASE);
    }

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20001000, 0x2fffffff);
    ok(Status == STATUS_INVALID_PARAMETER, "%s: unaligned lower bound status 0x%08lx\n", Name, Status);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x30000000, 0x2fffffff);
    ok(Status == STATUS_INVALID_PARAMETER, "%s: lower bound above upper bound status 0x%08lx\n", Name, Status);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000,
                        ((ULONG_PTR)Info.lpMaximumApplicationAddress + 1) & ~(ULONG_PTR)0xffff, 0);
    ok(Status == STATUS_INVALID_PARAMETER, "%s: lower bound above user space status 0x%08lx\n", Name, Status);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20000000,
                        (ULONG_PTR)Info.lpMaximumApplicationAddress + 0x10000);
    ok(Status == STATUS_INVALID_PARAMETER, "%s: upper bound above user space status 0x%08lx\n", Name, Status);

    Base = (PVOID)0x20000000;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20000000, 0x2fffffff);
    ok(Status == STATUS_INVALID_PARAMETER, "%s: fixed base with a range status 0x%08lx\n", Name, Status);

    Base = NULL;
    Status = MapInRange(Section, Process, &Base, 0x10000, 0x20000000, 0x2000ffff);
    ok(Status == STATUS_SUCCESS, "%s: exact-fit range status 0x%08lx\n", Name, Status);
    ok(Base == (PVOID)0x20000000, "%s: exact-fit view at %p\n", Name, Base);
    if (NT_SUCCESS(Status))
        NtUnmapViewOfSection(Process, Base);
}

static VOID
TestNearNtdll(HANDLE Process)
{
    PFN_MAP_VIEW_OF_FILE3 pMapViewOfFile3;
    MEM_ADDRESS_REQUIREMENTS Requirements;
    MEM_EXTENDED_PARAMETER Parameter;
    SYSTEM_INFO SystemInfo;
    ULONG_PTR Pivot, Lowest, Highest;
    HANDLE Mapping;
    PBYTE Local, Remote;
    BYTE Pattern[16], Back[16];
    SIZE_T Read;
    ULONG i;

    pMapViewOfFile3 = (PFN_MAP_VIEW_OF_FILE3)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "MapViewOfFile3");
    if (!pMapViewOfFile3)
    {
        skip("MapViewOfFile3 is not exported\n");
        return;
    }

    Pivot = (ULONG_PTR)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtMapViewOfSection");
    Lowest = Pivot > 0x7fff0000 ? ((Pivot - 0x7fff0000 + 0xffff) & ~(ULONG_PTR)0xffff) : 0x10000;
    Highest = ((Pivot + 0x7fff0000) & ~(ULONG_PTR)0xffff) - 1;
    /* An upper bound past user space is invalid: clamp it as Firefox does when ntdll loads high */
    GetSystemInfo(&SystemInfo);
    if (Highest > (ULONG_PTR)SystemInfo.lpMaximumApplicationAddress)
        Highest = (ULONG_PTR)SystemInfo.lpMaximumApplicationAddress;

    Mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READWRITE | SEC_RESERVE, 0, 0x10000, NULL);
    ok(Mapping != NULL, "CreateFileMappingW failed: %lu\n", GetLastError());
    if (!Mapping)
        return;
    Local = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, 0);
    ok(Local != NULL, "MapViewOfFile failed: %lu\n", GetLastError());

    RtlZeroMemory(&Requirements, sizeof(Requirements));
    RtlZeroMemory(&Parameter, sizeof(Parameter));
    Requirements.LowestStartingAddress = (PVOID)Lowest;
    Requirements.HighestEndingAddress = (PVOID)Highest;
    Parameter.Type = MemExtendedParameterAddressRequirements;
    Parameter.Pointer = &Requirements;
    SetLastError(0xdeadbeef);
    Remote = pMapViewOfFile3(Mapping, Process, NULL, 0, 0x10000, 0, PAGE_EXECUTE_READ, &Parameter, 1);
    ok(Remote != NULL, "MapViewOfFile3 near ntdll failed: %lu\n", GetLastError());
    ok((ULONG_PTR)Remote >= Lowest && (ULONG_PTR)Remote + 0x10000 - 1 <= Highest,
       "remote view %p outside [%p, %p]\n", Remote, (PVOID)Lowest, (PVOID)Highest);

    if (Local && Remote)
    {
        ok(VirtualAlloc(Local, 0x1000, MEM_COMMIT, PAGE_READWRITE) != NULL, "commit failed: %lu\n", GetLastError());
        for (i = 0; i < sizeof(Pattern); i++)
            Pattern[i] = (BYTE)(0xa5 ^ i);
        RtlCopyMemory(Local, Pattern, sizeof(Pattern));
        ok(ReadProcessMemory(Process, Remote, Back, sizeof(Back), &Read) && Read == sizeof(Back) &&
           !memcmp(Pattern, Back, sizeof(Back)), "the remote view does not see the committed bytes\n");
    }

    if (Remote)
        NtUnmapViewOfSection(Process, Remote);
    if (Local)
        UnmapViewOfFile(Local);
    CloseHandle(Mapping);
}

START_TEST(NtMapViewOfSectionEx_Range)
{
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Path[MAX_PATH];
    LARGE_INTEGER Size;
    HANDLE Section;
    NTSTATUS Status;

    pNtMapViewOfSectionEx = (PFN_NT_MAP_VIEW_OF_SECTION_EX)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                                           "NtMapViewOfSectionEx");
    if (!pNtMapViewOfSectionEx)
    {
        skip("NtMapViewOfSectionEx is not exported\n");
        return;
    }

    Size.QuadPart = 0x10000;
    Status = NtCreateSection(&Section, SECTION_ALL_ACCESS, NULL, &Size, PAGE_READWRITE, SEC_COMMIT, NULL);
    ok(Status == STATUS_SUCCESS, "NtCreateSection status 0x%08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    TestRange(Section, NtCurrentProcess(), "self");

    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (CreateProcessW(Path, NULL, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &ProcessInfo))
    {
        TestRange(Section, ProcessInfo.hProcess, "child");
        TestNearNtdll(ProcessInfo.hProcess);
        TerminateProcess(ProcessInfo.hProcess, 0);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
    else
    {
        ok(0, "CreateProcessW failed: %lu\n", GetLastError());
    }

    NtClose(Section);
}
