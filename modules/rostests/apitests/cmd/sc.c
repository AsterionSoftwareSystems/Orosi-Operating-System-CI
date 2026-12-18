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
    DWORD Size = 0, Read, Waited;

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
    if (!CreateProcessA(NULL, CommandLine, NULL, NULL, TRUE, DETACHED_PROCESS, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CommandLine, GetLastError());
        CloseHandle(hRead);
        CloseHandle(hWrite);
        return FALSE;
    }
    CloseHandle(hWrite);
    /* Poll so a hung sc.exe is killed and named instead of hanging the test; keep draining a full buffer */
    for (Waited = 0;;)
    {
        char Discard[4096];
        DWORD Room = (DWORD)(sizeof(s_Run.Text) - 1 - Size), Available = 0;
        BOOL Exited;

        if (PeekNamedPipe(hRead, NULL, 0, NULL, &Available, NULL) && Available)
        {
            if (Room != 0)
            {
                if (!ReadFile(hRead, s_Run.Text + Size, min(Room, Available), &Read, NULL))
                    break;
                Size += Read;
            }
            else if (!ReadFile(hRead, Discard, min((DWORD)sizeof(Discard), Available), &Read, NULL))
                break;
            continue;
        }
        Exited = WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0;
        if (Exited && (!PeekNamedPipe(hRead, NULL, 0, NULL, &Available, NULL) || !Available))
            break;
        if (!Exited && (Waited += 50) >= 30000)
        {
            ok(0, "sc %s did not exit within 30 s; output so far: %.300s\n", Args, s_Run.Text);
            TerminateProcess(pi.hProcess, 0xDEAD);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    CloseHandle(hRead);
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
    ok(Has("[SC] QueryServiceConfig2 SUCCESS") && Has("RESET_PERIOD (in seconds)    : 0") && !Has("FAILURE_ACTIONS"),
       "qfailure: %s\n", s_Run.Text);

    /* Win11 reads numbers leniently: no digits give 0, trailing text is ignored */
    RunSc("failure " TEST_SERVICE " reset= abc actions= restart/5x");
    ok(Has("ChangeServiceConfig2 SUCCESS"), "lenient failure numbers: %s\n", s_Run.Text);
    RunSc("qfailure " TEST_SERVICE);
    ok(Has("RESET_PERIOD (in seconds)    : 0") && Has("RESTART -- Delay = 5 milliseconds."), "lenient qfailure: %s\n", s_Run.Text);

    RunSc("failureflag " TEST_SERVICE " 2");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER && Has("ChangeServiceConfig2 FAILED 87:"),
       "failureflag 2: exit %lu, %s\n", s_Run.ExitCode, s_Run.Text);
}

static void TestQuery(void)
{
    /* A buffer too small for every service: no crash, and the error is reported */
    RunSc("query type= service state= all bufsize= 64");
    ok(s_Run.ExitCode == ERROR_MORE_DATA && Has("[SC] EnumServicesStatus: more data, need "),
       "small bufsize: exit %lu, %s\n", s_Run.ExitCode, s_Run.Text);

    RunSc("query ri=");
    RunSc("query " TEST_SERVICE);
    ok(Has("SERVICE_NAME: " TEST_SERVICE " \r\n") && Has("STATE              : 1  STOPPED \r\n") && !Has("STOPPABLE") &&
       Has("WAIT_HINT          : 0x0\r\n"),
       "query: %s\n", s_Run.Text);

    RunSc("qc " TEST_SERVICE);
    ok(Has("TYPE               : 10  WIN32_OWN_PROCESS \r\n"), "qc type: %s\n", s_Run.Text);
    RunSc("qdescription " TEST_SERVICE);
    ok(Has("\r\nDESCRIPTION:  "), "qdescription: %s\n", s_Run.Text);
    RunSc("getdisplayname " TEST_SERVICE);
    ok(Has("[SC] GetServiceDisplayName SUCCESS\r\nName = " TEST_SERVICE), "getdisplayname: %s\n", s_Run.Text);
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
        ok(Has("D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;CCLCSWLOCRRC;;;IU)(A;;CCLCSWLOCRRC;;;SU)S:(AU;FA;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;WD)"), "sdshow: %s\n", s_Run.Text);
        CloseServiceHandle(hService);
    }

    RunSc("delete " TEST_SERVICE);
    ok(Has("DeleteService SUCCESS"), "delete: %s\n", s_Run.Text);
    RunSc("query " TEST_SERVICE);
    ok(s_Run.ExitCode == ERROR_SERVICE_DOES_NOT_EXIST &&
       Has("[SC] EnumQueryServicesStatus:OpenService FAILED 1060:\r\n\r\n") && Has(".\r\n\r\n") && !Has("\r\r"),
       "query deleted: exit %lu, %s\n", s_Run.ExitCode, s_Run.Text);
    CloseServiceHandle(hManager);
}
