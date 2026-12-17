/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for sc.exe on a scratch service: create, config depend=, failure actions, query, qc, sdshow, delete
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_SERVICE "OrosiScApiTest"

typedef struct _SC_RUN
{
    char Text[65536];
    DWORD ExitCode;
} SC_RUN;

static SC_RUN s_Run;

static BOOL RunSc(const char *Args)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE hRead, hWrite;
    char CommandLine[1024];
    DWORD Size = 0, Read;

    memset(&s_Run, 0, sizeof(s_Run));
    if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        return FALSE;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    _snprintf(CommandLine, sizeof(CommandLine) - 1, "sc.exe %s", Args);
    CommandLine[sizeof(CommandLine) - 1] = 0;
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return FALSE;
    }
    CloseHandle(hWrite);
    while (Size < sizeof(s_Run.Text) - 1 &&
           ReadFile(hRead, s_Run.Text + Size, (DWORD)(sizeof(s_Run.Text) - 1 - Size), &Read, NULL) && Read)
        Size += Read;
    CloseHandle(hRead);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &s_Run.ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    s_Run.Text[Size] = 0;

    /* An exception status as exit code means sc.exe crashed */
    ok(s_Run.ExitCode < 0xC0000000, "sc %s crashed with 0x%08lx\n", Args, s_Run.ExitCode);
    return TRUE;
}

static BOOL Has(const char *Needle)
{
    return strstr(s_Run.Text, Needle) != NULL;
}

static void TestDependencies(SC_HANDLE hService)
{
    BYTE Buffer[8192];
    LPQUERY_SERVICE_CONFIGA Config = (LPQUERY_SERVICE_CONFIGA)Buffer;
    DWORD Needed;
    const char *p;

    RunSc("config " TEST_SERVICE " depend= Tcpip/Afd");
    ok(Has("ChangeServiceConfig SUCCESS"), "config depend=: %s\n", s_Run.Text);

    /* The SCM must have received a split, double-NUL list */
    if (!QueryServiceConfigA(hService, Config, sizeof(Buffer), &Needed))
    {
        ok(0, "QueryServiceConfigA failed with %lu\n", GetLastError());
        return;
    }
    p = Config->lpDependencies;
    ok(p && !_stricmp(p, "Tcpip"), "first dependency %s\n", p ? p : "(null)");
    if (p && *p)
    {
        p += strlen(p) + 1;
        ok(!_stricmp(p, "Afd"), "second dependency %s\n", p);
        p += strlen(p) + 1;
        ok(*p == 0, "dependency list not terminated after two names: %s\n", p);
    }

    RunSc("qc " TEST_SERVICE);
    ok(Has("QueryServiceConfig SUCCESS") && Has("Tcpip"), "qc: %s\n", s_Run.Text);

    RunSc("config " TEST_SERVICE " depend= /");
    ok(Has("ChangeServiceConfig SUCCESS"), "clear depend=: %s\n", s_Run.Text);
}

static void TestFailureActions(SC_HANDLE hService)
{
    BYTE Buffer[4096];
    LPSERVICE_FAILURE_ACTIONSA Actions = (LPSERVICE_FAILURE_ACTIONSA)Buffer;
    DWORD Needed;

    /* An odd token count: the last action has no delay */
    RunSc("failure " TEST_SERVICE " reset= 60 actions= restart/5000/run");
    ok(Has("ChangeServiceConfig2 SUCCESS"), "failure odd actions: %s\n", s_Run.Text);
    if (QueryServiceConfig2A(hService, SERVICE_CONFIG_FAILURE_ACTIONS, Buffer, sizeof(Buffer), &Needed))
    {
        ok(Actions->dwResetPeriod == 60, "reset period %lu\n", Actions->dwResetPeriod);
        ok(Actions->cActions >= 1, "%lu actions\n", Actions->cActions);
        if (Actions->cActions >= 1)
            ok(Actions->lpsaActions[0].Type == SC_ACTION_RESTART && Actions->lpsaActions[0].Delay == 5000,
               "action 0: type %u delay %lu\n", Actions->lpsaActions[0].Type, Actions->lpsaActions[0].Delay);
    }
    else
        ok(0, "QueryServiceConfig2A failed with %lu\n", GetLastError());

    RunSc("failure " TEST_SERVICE " reset= 0 actions= reboot");
    ok(s_Run.ExitCode < 0xC0000000, "single action token crashed\n");

    RunSc("qfailure " TEST_SERVICE);
    ok(Has("QueryServiceConfig2 SUCCESS"), "qfailure: %s\n", s_Run.Text);
}

static void TestQuery(void)
{
    /* A buffer too small for every service: no crash, and the error is reported */
    RunSc("query type= service state= all bufsize= 64");
    ok(s_Run.ExitCode != 0, "small bufsize: exit %lu\n", s_Run.ExitCode);

    RunSc("query ri=");
    RunSc("query " TEST_SERVICE);
    ok(Has(TEST_SERVICE) && Has("STOPPED"), "query: %s\n", s_Run.Text);
}

START_TEST(sc)
{
    SC_HANDLE hManager, hService;

    hManager = OpenSCManagerA(NULL, NULL, SC_MANAGER_CREATE_SERVICE);
    if (hManager == NULL)
    {
        skip("cannot open the SCM to create services (%lu)\n", GetLastError());
        return;
    }

    RunSc("delete " TEST_SERVICE);
    RunSc("create " TEST_SERVICE " binPath= \"%SystemRoot%\\system32\\cmd.exe\" start= demand");
    ok(Has("CreateService SUCCESS"), "create: %s\n", s_Run.Text);
    hService = OpenServiceA(hManager, TEST_SERVICE, SERVICE_QUERY_CONFIG);
    ok(hService != NULL, "OpenServiceA failed with %lu\n", GetLastError());
    if (hService != NULL)
    {
        TestDependencies(hService);
        TestFailureActions(hService);
        TestQuery();

        RunSc("sdshow " TEST_SERVICE);
        ok(Has("D:"), "sdshow: %s\n", s_Run.Text);
        CloseServiceHandle(hService);
    }

    RunSc("delete " TEST_SERVICE);
    ok(Has("DeleteService SUCCESS"), "delete: %s\n", s_Run.Text);
    CloseServiceHandle(hManager);
}
