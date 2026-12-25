/*
 * PROJECT:     Orosi API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for services started with long argument lists
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define SPECIFIC_BASE 1000

static const struct
{
    DWORD Count;
    DWORD Length;
} Cases[] =
{
    { 1, 10 },
    { 1, 200 },
    { 1, 300 },
    { 6, 80 },
    { 5, 259 },
    { 3, 1500 },
    { 1, 9000 },
    { 200, 20 },
};

static WCHAR ServiceName[64];
static SERVICE_STATUS_HANDLE StatusHandle;

static WCHAR
ExpectedChar(DWORD Argument, DWORD Position)
{
    return (WCHAR)(L'a' + (Argument * 7 + Position) % 26);
}

static VOID
Report(DWORD State, DWORD Specific)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_OWN_PROCESS };

    Status.dwCurrentState = State;
    if (Specific != 0)
    {
        Status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        Status.dwServiceSpecificExitCode = Specific;
    }
    SetServiceStatus(StatusHandle, &Status);
}

static VOID WINAPI
Handler(DWORD Control)
{
}

/* Argument 1 is the index of the case, the others follow a pattern. The result goes back as exit code. */
static DWORD
CheckArguments(DWORD Count, PWSTR *Arguments)
{
    DWORD Case, i, j;

    if (Count < 2)
        return 1;
    Case = _wtoi(Arguments[1]);
    if (Case >= _countof(Cases))
        return 2;
    if (Count != Cases[Case].Count + 2)
        return 3;
    if (wcscmp(Arguments[0], ServiceName) != 0)
        return 4;
    for (i = 0; i < Cases[Case].Count; i++)
    {
        if (wcslen(Arguments[i + 2]) != Cases[Case].Length)
            return 5;
        for (j = 0; j < Cases[Case].Length; j++)
        {
            if (Arguments[i + 2][j] != ExpectedChar(i, j))
                return 6;
        }
    }
    return SPECIFIC_BASE + Case;
}

static VOID WINAPI
ServiceMain(DWORD Count, PWSTR *Arguments)
{
    StatusHandle = RegisterServiceCtrlHandlerW(ServiceName, Handler);
    if (StatusHandle == NULL)
        return;
    Report(SERVICE_RUNNING, 0);
    Report(SERVICE_STOPPED, CheckArguments(Count, Arguments));
}

static VOID
TestCase(SC_HANDLE Service, DWORD Case)
{
    DWORD Count = Cases[Case].Count, Length = Cases[Case].Length, i, j;
    SERVICE_STATUS Status = { 0 };
    PCWSTR *Vector;
    PWSTR Text;
    WCHAR Index[12];
    BOOL Result;

    Vector = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(*Vector));
    Text = HeapAlloc(GetProcessHeap(), 0, Count * (Length + 1) * sizeof(WCHAR));
    if (Vector == NULL || Text == NULL)
    {
        skip("No memory\n");
        goto Done;
    }

    StringCbPrintfW(Index, sizeof(Index), L"%lu", Case);
    Vector[0] = Index;
    for (i = 0; i < Count; i++)
    {
        PWSTR Argument = Text + i * (Length + 1);

        for (j = 0; j < Length; j++)
            Argument[j] = ExpectedChar(i, j);
        Argument[Length] = UNICODE_NULL;
        Vector[i + 1] = Argument;
    }

    Result = StartServiceW(Service, Count + 1, Vector);
    ok(Result, "%lu x %lu: StartServiceW failed with %lu\n", Count, Length, GetLastError());
    if (!Result)
        goto Done;

    for (i = 0; i < 100; i++)
    {
        if (!QueryServiceStatus(Service, &Status) || Status.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(50);
    }
    ok(Status.dwCurrentState == SERVICE_STOPPED, "%lu x %lu: state %lu\n", Count, Length, Status.dwCurrentState);
    ok(Status.dwWin32ExitCode == ERROR_SERVICE_SPECIFIC_ERROR, "%lu x %lu: exit code %lu\n",
       Count, Length, Status.dwWin32ExitCode);
    ok(Status.dwServiceSpecificExitCode == SPECIFIC_BASE + Case, "%lu x %lu: service answered %lu\n",
       Count, Length, Status.dwServiceSpecificExitCode);

Done:
    if (Text != NULL)
        HeapFree(GetProcessHeap(), 0, Text);
    if (Vector != NULL)
        HeapFree(GetProcessHeap(), 0, Vector);
}

START_TEST(ServiceLongArgs)
{
    SC_HANDLE Manager, Service;
    WCHAR Command[MAX_PATH + 100];
    char **argv;
    int argc;
    DWORD i;

    argc = winetest_get_mainargs(&argv);
    if (argc >= 3)
    {
        SERVICE_TABLE_ENTRYW Table[] = { { ServiceName, ServiceMain }, { NULL, NULL } };

        MultiByteToWideChar(CP_ACP, 0, argv[2], -1, ServiceName, _countof(ServiceName));
        StartServiceCtrlDispatcherW(Table);
        return;
    }

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (Manager == NULL)
    {
        skip("No access to the service manager: %lu\n", GetLastError());
        return;
    }

    StringCbPrintfW(ServiceName, sizeof(ServiceName), L"LongArgsTest%lu", GetTickCount());
    Command[0] = L'"';
    GetModuleFileNameW(NULL, Command + 1, MAX_PATH);
    StringCbCatW(Command, sizeof(Command), L"\" ServiceLongArgs ");
    StringCbCatW(Command, sizeof(Command), ServiceName);
    Service = CreateServiceW(Manager, ServiceName, ServiceName, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                             SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, Command, NULL, NULL, NULL, NULL, NULL);
    ok(Service != NULL, "CreateServiceW failed with %lu\n", GetLastError());
    if (Service != NULL)
    {
        for (i = 0; i < _countof(Cases); i++)
            TestCase(Service, i);
        ok(DeleteService(Service), "DeleteService failed with %lu\n", GetLastError());
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
}
