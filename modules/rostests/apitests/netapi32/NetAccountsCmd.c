/*
 * PROJECT:     LiberNT netapi32.dll API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     net accounts: the lockout options, value parsing, exit codes and the level 3 policy they set
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <lm.h>
#include <strsafe.h>

typedef struct _NET_RUN
{
    DWORD ExitCode;
    CHAR Out[4096];
    CHAR Err[4096];
} NET_RUN;

static
VOID
ReadAll(HANDLE Pipe, PCHAR Buffer, DWORD Size)
{
    DWORD Total = 0, Read;

    while (Total + 1 < Size && ReadFile(Pipe, Buffer + Total, Size - 1 - Total, &Read, NULL) && Read != 0)
        Total += Read;
    Buffer[Total] = 0;
}

/* Runs "net.exe accounts <Args>" with its own stdout and stderr; the output is small enough for the pipes */
static
BOOL
RunNet(PCWSTR Args, NET_RUN *Run)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    HANDLE OutRead, OutWrite, ErrRead, ErrWrite;
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    WCHAR System[MAX_PATH], Command[512];
    BOOL Started;

    ZeroMemory(Run, sizeof(*Run));
    Run->ExitCode = 0xdeadbeef;
    GetSystemDirectoryW(System, ARRAYSIZE(System));
    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\\net.exe\" accounts %s", System, Args);
    if (!CreatePipe(&OutRead, &OutWrite, &Inherit, 0) || !CreatePipe(&ErrRead, &ErrWrite, &Inherit, 0))
        return FALSE;
    SetHandleInformation(OutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ErrRead, HANDLE_FLAG_INHERIT, 0);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = OutWrite;
    Startup.hStdError = ErrWrite;
    Started = CreateProcessW(NULL, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process);
    CloseHandle(OutWrite);
    CloseHandle(ErrWrite);
    if (Started)
    {
        ReadAll(OutRead, Run->Out, sizeof(Run->Out));
        ReadAll(ErrRead, Run->Err, sizeof(Run->Err));
        WaitForSingleObject(Process.hProcess, 30000);
        GetExitCodeProcess(Process.hProcess, &Run->ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }
    CloseHandle(OutRead);
    CloseHandle(ErrRead);
    ok(Started, "net accounts %ls did not start (%lu)\n", Args, GetLastError());
    return Started;
}

/* A refused value: exit code 2, nothing on stdout, the option name and the HELPMSG 3952 hint on stderr */
static
VOID
ExpectInvalid(PCWSTR Args, PCSTR Option)
{
    NET_RUN Run;

    if (!RunNet(Args, &Run))
        return;
    ok(Run.ExitCode == 2, "net accounts %ls exited with %lu, expected 2\n", Args, Run.ExitCode);
    ok(Run.Out[0] == 0, "net accounts %ls wrote to stdout: %s\n", Args, Run.Out);
    ok(strstr(Run.Err, Option) != NULL, "net accounts %ls: stderr does not name %s: %s\n", Args, Option, Run.Err);
    ok(strstr(Run.Err, "3952") != NULL, "net accounts %ls: stderr has no HELPMSG 3952 hint: %s\n", Args, Run.Err);
}

static
VOID
ExpectUsage(PCWSTR Args, PCSTR Hint, PCSTR Named)
{
    NET_RUN Run;

    if (!RunNet(Args, &Run))
        return;
    ok(Run.ExitCode == 1, "net accounts %ls exited with %lu, expected 1\n", Args, Run.ExitCode);
    ok(Run.Out[0] == 0, "net accounts %ls wrote to stdout: %s\n", Args, Run.Out);
    ok(strstr(Run.Err, Hint) != NULL, "net accounts %ls: stderr has no HELPMSG %s hint: %s\n", Args, Hint, Run.Err);
    ok(strstr(Run.Err, "NET ACCOUNTS") != NULL, "net accounts %ls: stderr has no syntax: %s\n", Args, Run.Err);
    if (Named != NULL)
        ok(strstr(Run.Err, Named) != NULL, "net accounts %ls: stderr does not name %s: %s\n", Args, Named, Run.Err);
}

START_TEST(NetAccountsCmd)
{
    PUSER_MODALS_INFO_0 Saved0 = NULL, Check0 = NULL;
    PUSER_MODALS_INFO_3 Saved3 = NULL, Check3 = NULL;
    NET_API_STATUS Status;
    NET_RUN Run;
    BOOL Admin;

    /* Values, as Windows 11 26100 parses them: decimal digits only, the threshold in 16 bits, minutes that still
       fit in 32 bits as seconds */
    ExpectInvalid(L"/lockoutthreshold:abc", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:-1", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:+5", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:0x10", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:5x", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutthreshold:65536", "/LOCKOUTTHRESHOLD");
    ExpectInvalid(L"/lockoutduration:abc", "/LOCKOUTDURATION");
    ExpectInvalid(L"/lockoutduration:-1", "/LOCKOUTDURATION");
    ExpectInvalid(L"/lockoutduration:71582789", "/LOCKOUTDURATION");
    ExpectInvalid(L"/lockoutduration:4294967296", "/LOCKOUTDURATION");
    ExpectInvalid(L"/lockoutwindow:", "/LOCKOUTWINDOW");
    ExpectInvalid(L"/lockoutwindow:71582789", "/LOCKOUTWINDOW");
    ExpectInvalid(L"/maxpwage:abc", "/MAXPWAGE");
    ExpectInvalid(L"/maxpwage:1000", "/MAXPWAGE");
    ExpectInvalid(L"/minpwage:1000", "/MINPWAGE");
    ExpectInvalid(L"/uniquepw:25", "/UNIQUEPW");
    ExpectInvalid(L"/minpwlen:abc", "/MINPWLEN");
    ExpectInvalid(L"/forcelogoff:abc", "/FORCELOGOFF");

    /* An option without its value is 3505, an unknown one 3506 with its name in capitals; both exit with 1 */
    ExpectUsage(L"/lockoutthreshold", "3505", NULL);
    ExpectUsage(L"/lockoutduration", "3505", NULL);
    ExpectUsage(L"/lockoutwindow", "3505", NULL);
    ExpectUsage(L"/bogus", "3506", "/BOGUS");
    ExpectUsage(L"/bogus:1", "3506", "/BOGUS:1");

    /* The display lists the lockout policy and ends with the completion message */
    if (RunNet(L"", &Run))
    {
        ok(Run.ExitCode == 0, "net accounts exited with %lu\n", Run.ExitCode);
        ok(Run.Out[0] != 0, "net accounts printed nothing\n");
        ok(Run.Err[0] == 0, "net accounts wrote to stderr: %s\n", Run.Err);
    }

    Status = NetUserModalsGet(NULL, 0, (LPBYTE *)&Saved0);
    ok(Status == NERR_Success, "NetUserModalsGet(0) returned %lu\n", Status);
    Status = NetUserModalsGet(NULL, 3, (LPBYTE *)&Saved3);
    ok(Status == NERR_Success, "NetUserModalsGet(3) returned %lu\n", Status);
    if (Saved0 == NULL || Saved3 == NULL)
        goto cleanup;

    /* Whether this run may change the policy: writing back the current values tells */
    Admin = (NetUserModalsSet(NULL, 3, (LPBYTE)Saved3, NULL) == NERR_Success);
    if (!Admin)
    {
        /* A valid change that SAM refuses: "System error 5 has occurred." on stderr, exit code 2 */
        if (RunNet(L"/lockoutthreshold:7", &Run))
        {
            ok(Run.ExitCode == 2, "An unprivileged change exited with %lu, expected 2\n", Run.ExitCode);
            ok(strstr(Run.Err, "5") != NULL, "An unprivileged change did not report error 5: %s\n", Run.Err);
        }
        skip("Not an administrator: the rows that change the policy did not run\n");
        goto cleanup;
    }

    /* The three lockout options together go through level 3; leading zeros are digits too */
    if (RunNet(L"/lockoutthreshold:007 /lockoutduration:30 /lockoutwindow:15", &Run))
    {
        ok(Run.ExitCode == 0, "Setting the lockout policy exited with %lu: %s\n", Run.ExitCode, Run.Err);
        ok(Run.Err[0] == 0, "Setting the lockout policy wrote to stderr: %s\n", Run.Err);
        if (NetUserModalsGet(NULL, 3, (LPBYTE *)&Check3) == NERR_Success)
        {
            ok(Check3->usrmod3_lockout_threshold == 7, "lockout_threshold is %lu\n", Check3->usrmod3_lockout_threshold);
            ok(Check3->usrmod3_lockout_duration == 1800, "lockout_duration is %lu\n", Check3->usrmod3_lockout_duration);
            ok(Check3->usrmod3_lockout_observation_window == 900, "observation_window is %lu\n",
               Check3->usrmod3_lockout_observation_window);
            NetApiBufferFree(Check3);
            Check3 = NULL;
        }
    }

    /* One option alone changes only its own field */
    if (RunNet(L"/LOCKOUTTHRESHOLD:3", &Run))
    {
        ok(Run.ExitCode == 0, "Setting the threshold exited with %lu: %s\n", Run.ExitCode, Run.Err);
        if (NetUserModalsGet(NULL, 3, (LPBYTE *)&Check3) == NERR_Success)
        {
            ok(Check3->usrmod3_lockout_threshold == 3, "lockout_threshold is %lu\n", Check3->usrmod3_lockout_threshold);
            ok(Check3->usrmod3_lockout_duration == 1800, "lockout_duration changed to %lu\n", Check3->usrmod3_lockout_duration);
            NetApiBufferFree(Check3);
            Check3 = NULL;
        }
    }

    /* /MAXPWAGE:UNLIMITED means no expiry; a number is days */
    if (RunNet(L"/maxpwage:unlimited", &Run))
    {
        ok(Run.ExitCode == 0, "/maxpwage:unlimited exited with %lu: %s\n", Run.ExitCode, Run.Err);
        if (NetUserModalsGet(NULL, 0, (LPBYTE *)&Check0) == NERR_Success)
        {
            ok(Check0->usrmod0_max_passwd_age == TIMEQ_FOREVER, "max_passwd_age is %lu\n", Check0->usrmod0_max_passwd_age);
            NetApiBufferFree(Check0);
            Check0 = NULL;
        }
    }
    if (RunNet(L"/maxpwage:90", &Run))
    {
        ok(Run.ExitCode == 0, "/maxpwage:90 exited with %lu: %s\n", Run.ExitCode, Run.Err);
        if (NetUserModalsGet(NULL, 0, (LPBYTE *)&Check0) == NERR_Success)
        {
            ok(Check0->usrmod0_max_passwd_age == 90 * 86400, "max_passwd_age is %lu\n", Check0->usrmod0_max_passwd_age);
            NetApiBufferFree(Check0);
            Check0 = NULL;
        }
    }

    ok(NetUserModalsSet(NULL, 0, (LPBYTE)Saved0, NULL) == NERR_Success, "Restoring level 0 failed\n");
    ok(NetUserModalsSet(NULL, 3, (LPBYTE)Saved3, NULL) == NERR_Success, "Restoring level 3 failed\n");

cleanup:
    if (Saved3 != NULL)
        NetApiBufferFree(Saved3);
    if (Saved0 != NULL)
        NetApiBufferFree(Saved0);
}
