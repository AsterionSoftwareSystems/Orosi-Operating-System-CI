/*
 * gpupdate - force a Group Policy refresh. Local GPO only.
 * Signals a policy refresh through userenv's RefreshPolicy/RefreshPolicyEx, which
 * the gpsvc Group Policy Client service acts on (reads Registry.pol -> registry).
 * Clean-room from the public gpupdate CLI + userenv RefreshPolicy contracts; no
 * Microsoft, ReactOS or Wine code. See dll/win32/gpedit/NODERIV-gpedit.md.
 *
 * Usage: gpupdate [/target:{computer|user}] [/force] [/wait:<value>]
 *          [/logoff] [/boot] [/sync]
 *
 * /wait and /sync map onto the applied events gpsvc and the userenv user-policy
 * watcher signal after applying (the user-side signal is produced by gppol's
 * watcher in this tree). /logoff and /boot perform the action after the refresh
 * has been applied, as on Windows 11.
 */

#include <windows.h>
#include <userenv.h>
#include <stdio.h>

#define EVENT_MACHINE_APPLIED L"Global\\userenv: Machine Group Policy has been applied"
#define EVENT_USER_APPLIED    L"userenv: User Group Policy has been applied"

static int EqualsI(const WCHAR *a, const WCHAR *b)
{
    return _wcsicmp(a, b) == 0;
}

static void PrintUsage(void)
{
    wprintf(L"Description:  Updates multiple Group Policy settings.\n\n");
    wprintf(L"Syntax:  gpupdate [/Target:{Computer | User}] [/Force] [/Wait:<value>]\n");
    wprintf(L"     [/Logoff] [/Boot] [/Sync]\n\n");
    wprintf(L"/Target:{Computer | User}  Specifies that only User or only Computer\n");
    wprintf(L"                            policy settings are updated. By default,\n");
    wprintf(L"                            both are updated.\n");
    wprintf(L"/Force                     Reapplies all policy settings. By default, only\n");
    wprintf(L"                            policy settings that have changed are applied.\n");
    wprintf(L"/Wait:{value}              Seconds to wait for policy processing to finish.\n");
    wprintf(L"                            0 does not wait, -1 waits indefinitely.\n");
    wprintf(L"/Logoff                    Logs off after the policy settings are applied;\n");
    wprintf(L"                            required by client-side extensions that only\n");
    wprintf(L"                            process policy at user logon.\n");
    wprintf(L"/Boot                       Restarts the computer after the policy settings\n");
    wprintf(L"                            are applied; required by extensions that only\n");
    wprintf(L"                            process policy at computer startup.\n");
    wprintf(L"/Sync                       Causes the next foreground policy application to\n");
    wprintf(L"                            be done synchronously; /Force and /Wait are\n");
    wprintf(L"                            ignored when /Sync is specified.\n");
}

/* Returns TRUE when the named applied event was signaled within the timeout. */
static BOOL WaitApplied(BOOL machine, DWORD timeoutMs)
{
    HANDLE ev = OpenEventW(SYNCHRONIZE, FALSE,
                           machine ? EVENT_MACHINE_APPLIED : EVENT_USER_APPLIED);
    DWORD r;

    if (!ev)
        return FALSE; /* nobody applied (or the watcher never started) */
    r = WaitForSingleObject(ev, timeoutMs);
    CloseHandle(ev);
    return r == WAIT_OBJECT_0;
}

int wmain(int argc, WCHAR **argv)
{
    BOOL doMachine = TRUE, doUser = TRUE, force = FALSE;
    BOOL logoff = FALSE, boot = FALSE, sync = FALSE;
    LONG waitSeconds = 0;
    BOOL haveWait = FALSE;
    int i;

    for (i = 1; i < argc; ++i)
    {
        if (EqualsI(argv[i], L"/force"))
        {
            force = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/target:", 8) == 0)
        {
            const WCHAR *t = argv[i] + 8;
            if (EqualsI(t, L"computer"))
            {
                doMachine = TRUE;
                doUser = FALSE;
            }
            else if (EqualsI(t, L"user"))
            {
                doMachine = FALSE;
                doUser = TRUE;
            }
            else
            {
                wprintf(L"gpupdate: unknown /target '%ls' (computer|user)\n", t);
                return 1;
            }
        }
        else if (_wcsnicmp(argv[i], L"/wait:", 6) == 0)
        {
            WCHAR *end;
            waitSeconds = wcstol(argv[i] + 6, &end, 10);
            if (*end != UNICODE_NULL || (waitSeconds < -1))
            {
                wprintf(L"gpupdate: invalid /wait value '%ls'\n", argv[i] + 6);
                return 1;
            }
            haveWait = TRUE;
        }
        else if (EqualsI(argv[i], L"/logoff"))
        {
            logoff = TRUE;
        }
        else if (EqualsI(argv[i], L"/boot"))
        {
            boot = TRUE;
        }
        else if (EqualsI(argv[i], L"/sync"))
        {
            sync = TRUE;
        }
        else if (EqualsI(argv[i], L"/?") || EqualsI(argv[i], L"/help"))
        {
            PrintUsage();
            return -1; /* as on Windows 11 */
        }
        else
        {
            PrintUsage();
            return 1;
        }
    }

    if (sync)
    {
        /* A synchronous foreground refresh: signal and wait for both scopes;
         * /Force and /Wait are ignored, as documented. */
        force = FALSE;
        doMachine = TRUE;
        doUser = TRUE;
        haveWait = TRUE;
        waitSeconds = -1;
    }

    {
        BOOL ok = TRUE;
        /* RefreshPolicyEx(bMachine, RP_FORCE) forces a full reapply; RefreshPolicy
         * does the normal (changed-only) refresh. gpsvc and the userenv watcher
         * act on the signalled events. */
        if (doMachine)
            ok = (force ? RefreshPolicyEx(TRUE, RP_FORCE) : RefreshPolicy(TRUE)) && ok;
        if (doUser)
            ok = (force ? RefreshPolicyEx(FALSE, RP_FORCE) : RefreshPolicy(FALSE)) && ok;

        if (!ok)
        {
            wprintf(L"gpupdate: failed to signal a policy refresh (error %lu)\n", GetLastError());
            return 1;
        }
        wprintf(L"Updating policy...\n");
    }

    if (haveWait && waitSeconds != 0)
    {
        DWORD timeoutMs = (waitSeconds < 0) ? INFINITE : (DWORD)waitSeconds * 1000;
        if (doMachine)
            WaitApplied(TRUE, timeoutMs);
        if (doUser)
            WaitApplied(FALSE, timeoutMs);
    }

    if (boot)
    {
        /* Restart after the computer scope has been refreshed. */
        if (!ExitWindowsEx(EWX_REBOOT | EWX_FORCE, SHTDN_REASON_MAJOR_OPERATINGSYSTEM |
                                                SHTDN_REASON_MINOR_SECURITYFIX |
                                                SHTDN_REASON_FLAG_PLANNED))
            wprintf(L"gpupdate: failed to restart the computer (error %lu)\n", GetLastError());
    }
    else if (logoff)
    {
        if (!ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER |
                                       SHTDN_REASON_FLAG_PLANNED))
            wprintf(L"gpupdate: failed to log off (error %lu)\n", GetLastError());
    }

    return 0;
}
