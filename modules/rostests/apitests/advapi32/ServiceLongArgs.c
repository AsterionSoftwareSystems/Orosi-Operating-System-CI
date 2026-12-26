/*
 * PROJECT:     Orosi API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the arguments of StartService
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define SPECIFIC_BASE 1000

static const struct
{
    DWORD Count;
    DWORD Length;
    DWORD Error;
} Cases[] =
{
    { 1, 10, ERROR_SUCCESS },
    { 1, 200, ERROR_SUCCESS },
    { 1, 300, ERROR_SUCCESS },
    { 6, 80, ERROR_SUCCESS },
    { 5, 259, ERROR_SUCCESS },
    { 200, 20, ERROR_SUCCESS },
    { 100, 1000, ERROR_SUCCESS },
    { 1, 1023, ERROR_SUCCESS },
    { 1, 1024, RPC_X_BAD_STUB_DATA },
    { 3, 1500, RPC_X_BAD_STUB_DATA },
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
TestCase(SC_HANDLE Service, DWORD Case, BOOL Unicode)
{
    DWORD Count = Cases[Case].Count, Length = Cases[Case].Length, Error, i, j;
    SERVICE_STATUS Status = { 0 };
    PCSTR *VectorA;
    PCWSTR *Vector;
    PWSTR Text;
    PSTR TextA;
    WCHAR Index[12];
    CHAR IndexA[12];
    BOOL Result;

    Vector = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(*Vector));
    VectorA = HeapAlloc(GetProcessHeap(), 0, (Count + 1) * sizeof(*VectorA));
    Text = HeapAlloc(GetProcessHeap(), 0, Count * (Length + 1) * sizeof(WCHAR));
    TextA = HeapAlloc(GetProcessHeap(), 0, Count * (Length + 1));
    if (Vector == NULL || VectorA == NULL || Text == NULL || TextA == NULL)
    {
        skip("No memory\n");
        goto Done;
    }

    StringCbPrintfW(Index, sizeof(Index), L"%lu", Case);
    StringCbPrintfA(IndexA, sizeof(IndexA), "%lu", Case);
    Vector[0] = Index;
    VectorA[0] = IndexA;
    for (i = 0; i < Count; i++)
    {
        PWSTR Argument = Text + i * (Length + 1);
        PSTR ArgumentA = TextA + i * (Length + 1);

        for (j = 0; j < Length; j++)
        {
            Argument[j] = ExpectedChar(i, j);
            ArgumentA[j] = (CHAR)Argument[j];
        }
        Argument[Length] = UNICODE_NULL;
        ArgumentA[Length] = ANSI_NULL;
        Vector[i + 1] = Argument;
        VectorA[i + 1] = ArgumentA;
    }

    SetLastError(0xdeadbeef);
    Result = Unicode ? StartServiceW(Service, Count + 1, Vector) : StartServiceA(Service, Count + 1, VectorA);
    Error = Result ? ERROR_SUCCESS : GetLastError();
    ok(Error == Cases[Case].Error, "%lu x %lu, %d: error %lu\n", Count, Length, Unicode, Error);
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
    if (TextA != NULL)
        HeapFree(GetProcessHeap(), 0, TextA);
    if (Vector != NULL)
        HeapFree(GetProcessHeap(), 0, Vector);
    if (VectorA != NULL)
        HeapFree(GetProcessHeap(), 0, VectorA);
}

static VOID
TestLists(SC_HANDLE Service)
{
    static PCWSTR Many[1025];
    static PCSTR ManyA[1025];
    DWORD i;

    SetLastError(0xdeadbeef);
    ok(!StartServiceW(Service, 1, NULL), "started\n");
    ok(GetLastError() == RPC_X_BAD_STUB_DATA, "error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!StartServiceA(Service, 1, NULL), "started\n");
    ok(GetLastError() == RPC_X_BAD_STUB_DATA, "error %lu\n", GetLastError());

    for (i = 0; i < _countof(Many); i++)
    {
        Many[i] = L"0";
        ManyA[i] = "0";
    }
    SetLastError(0xdeadbeef);
    ok(!StartServiceW(Service, _countof(Many), Many), "started\n");
    ok(GetLastError() == RPC_S_INVALID_BOUND, "error %lu\n", GetLastError());
    SetLastError(0xdeadbeef);
    ok(!StartServiceA(Service, _countof(ManyA), ManyA), "started\n");
    ok(GetLastError() == RPC_S_INVALID_BOUND, "error %lu\n", GetLastError());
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
        TestLists(Service);
        for (i = 0; i < _countof(Cases); i++)
        {
            TestCase(Service, i, TRUE);
            TestCase(Service, i, FALSE);
        }
        ok(DeleteService(Service), "DeleteService failed with %lu\n", GetLastError());
        CloseServiceHandle(Service);
    }
    CloseServiceHandle(Manager);
}
