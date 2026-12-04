/*
 * PROJECT:     Orosi crash test harness
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Loads crashtest.sys and asks it to stop the machine in a chosen way
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winioctl.h>
#include <winsvc.h>
#include "crashtest.h"

static const struct
{
    PCWSTR Name;
    ULONG Scenario;
    PCWSTR Description;
} Scenarios[] =
{
    { L"bugcheck",           CrashTestBugCheck,          L"KeBugCheckEx at PASSIVE_LEVEL" },
    { L"access-violation",   CrashTestAccessViolation,   L"invalid write from the driver" },
    { L"irql",               CrashTestIrql,              L"invalid read at DISPATCH_LEVEL" },
    { L"bugcheck-dispatch",  CrashTestBugCheckDispatch,  L"KeBugCheckEx at DISPATCH_LEVEL" },
    { L"bugcheck-high",      CrashTestBugCheckHigh,      L"KeBugCheckEx at HIGH_LEVEL" },
    { L"double-fault",       CrashTestDoubleFault,       L"kernel stack overflow" },
    { L"nested-callback",    CrashTestNestedCallback,    L"a bugcheck callback stops again" },
    { L"nested-dumpio",      CrashTestNestedDumpIo,      L"a dump I/O reason callback stops again" },
    { L"storage-completion", CrashTestStorageCompletion, L"stop from a disk read completion routine" },
};

static void Usage(void)
{
    ULONG i;

    wprintf(L"Usage: crashctl <scenario> [code p1 p2 p3 p4]   (lab virtual machines only)\n"
            L"       crashctl unload\n"
            L"The code and parameters are hexadecimal and apply to the KeBugCheckEx scenarios;\n"
            L"the default is 0xE2 MANUALLY_INITIATED_CRASH with parameters (scenario, 0x22, 0x33, 0x44).\n\n");
    for (i = 0; i < ARRAYSIZE(Scenarios); i++)
        wprintf(L"  %-20ls %ls\n", Scenarios[i].Name, Scenarios[i].Description);
}

static DWORD LoadDriver(void)
{
    WCHAR Path[MAX_PATH];
    PWSTR Slash;
    SC_HANDLE Manager, Service;
    DWORD Error = ERROR_SUCCESS;

    if (!GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path)))
        return GetLastError();
    Slash = wcsrchr(Path, L'\\');
    if (!Slash || (size_t)(Slash + 1 - Path) + wcslen(L"crashtest.sys") >= ARRAYSIZE(Path))
        return ERROR_BAD_PATHNAME;
    wcscpy(Slash + 1, L"crashtest.sys");

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    if (!Manager)
        return GetLastError();

    Service = CreateServiceW(Manager, CRASHTEST_SERVICE_NAME, CRASHTEST_SERVICE_NAME,
                             SERVICE_START | SERVICE_STOP | DELETE, SERVICE_KERNEL_DRIVER,
                             SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, Path,
                             NULL, NULL, NULL, NULL, NULL);
    if (!Service && GetLastError() == ERROR_SERVICE_EXISTS)
        Service = OpenServiceW(Manager, CRASHTEST_SERVICE_NAME, SERVICE_START | SERVICE_STOP | DELETE);
    if (!Service)
    {
        Error = GetLastError();
    }
    else
    {
        if (!StartServiceW(Service, 0, NULL) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
            Error = GetLastError();
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Error;
}

static DWORD UnloadDriver(void)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS Status;
    DWORD Error = ERROR_SUCCESS;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!Manager)
        return GetLastError();
    Service = OpenServiceW(Manager, CRASHTEST_SERVICE_NAME, SERVICE_STOP | DELETE);
    if (!Service)
    {
        Error = GetLastError();
    }
    else
    {
        ControlService(Service, SERVICE_CONTROL_STOP, &Status);
        if (!DeleteService(Service))
            Error = GetLastError();
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
    return Error;
}

int wmain(int argc, WCHAR **argv)
{
    CRASHTEST_REQUEST Request;
    HANDLE Device;
    DWORD Returned, Error;
    ULONG i;
    int Arg;

    if (argc == 2 && !_wcsicmp(argv[1], L"unload"))
    {
        Error = UnloadDriver();
        wprintf(L"crashctl: unload: %lu\n", Error);
        return Error ? 1 : 0;
    }
    if (argc != 2 && argc != 7)
    {
        Usage();
        return 2;
    }

    ZeroMemory(&Request, sizeof(Request));
    Request.Magic = CRASHTEST_MAGIC;
    for (i = 0; i < ARRAYSIZE(Scenarios); i++)
    {
        if (!_wcsicmp(argv[1], Scenarios[i].Name))
            Request.Scenario = Scenarios[i].Scenario;
    }
    if (!Request.Scenario)
    {
        Usage();
        return 2;
    }

    Request.Parameter[0] = Request.Scenario;
    Request.Parameter[1] = 0x22;
    Request.Parameter[2] = 0x33;
    Request.Parameter[3] = 0x44;
    if (argc == 7)
    {
        Request.BugCheckCode = wcstoul(argv[2], NULL, 16);
        for (Arg = 3; Arg < 7; Arg++)
            Request.Parameter[Arg - 3] = _wcstoui64(argv[Arg], NULL, 16);
    }

    Error = LoadDriver();
    if (Error)
    {
        wprintf(L"crashctl: cannot load crashtest.sys: %lu\n", Error);
        return 1;
    }

    Device = CreateFileW(CRASHTEST_USER_PATH, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Device == INVALID_HANDLE_VALUE)
    {
        wprintf(L"crashctl: cannot open the device: %lu\n", GetLastError());
        return 1;
    }

    wprintf(L"crashctl: scenario %ls\n", argv[1]);
    fflush(stdout);
    OutputDebugStringA("CRASHTEST: request sent\n");

    if (!DeviceIoControl(Device, IOCTL_CRASHTEST_RUN, &Request, sizeof(Request),
                         NULL, 0, &Returned, NULL))
    {
        wprintf(L"crashctl: the scenario did not stop the machine: %lu\n", GetLastError());
        CloseHandle(Device);
        return 1;
    }

    /* Only the storage scenario returns: the stop follows from the disk completion */
    wprintf(L"crashctl: request accepted, waiting for the stop\n");
    Sleep(30000);
    wprintf(L"crashctl: no stop after 30 seconds\n");
    CloseHandle(Device);
    return 1;
}
