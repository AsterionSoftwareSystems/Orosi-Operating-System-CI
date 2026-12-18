/*
 * gpupdate - force a Group Policy refresh. Local GPO only.
 * Signals a policy refresh through userenv's RefreshPolicy/RefreshPolicyEx, which
 * the gpsvc Group Policy Client service and the userenv user-policy watcher act
 * on (read Registry.pol -> registry).
 * Clean-room from the public gpupdate CLI + userenv RefreshPolicy contracts; no
 * Microsoft, ReactOS or Wine code. See dll/win32/gpedit/NODERIV-gpedit.md.
 *
 * Usage: gpupdate [/target:{computer|user}] [/force] [/wait:<value>]
 *          [/logoff] [/boot]
 *
 * /wait:<value>  Seconds to wait for each scope's applied event (0 skips the
 *                wait, -1 waits indefinitely; the default is 600). The events
 *                are created here before the refresh is signalled and set by
 *                gpsvc / the user-policy watcher after applying.
 * /logoff /boot  Accepted for script compatibility. A local Group Policy
 *                refresh has no client-side extension that requires a logoff
 *                or a restart (Windows: "no effect if there are no extensions
 *                called that require" one), so neither action is taken.
 */

#include <windows.h>
#include <userenv.h>
#include <stdio.h>

#define EVENT_MACHINE_APPLIED L"Global\\userenv: Machine Group Policy has been applied"
#define EVENT_USER_APPLIED    L"userenv: User Group Policy has been applied"

#define DEFAULT_WAIT_SECONDS 600
/* keep waitSeconds * 1000 below INFINITE so the multiplication cannot alias it */
#define MAX_WAIT_SECONDS     4000000

static int EqualsI(const WCHAR *a, const WCHAR *b)
{
    return _wcsicmp(a, b) == 0;
}

static void PrintUsage(void)
{
    wprintf(L"Description:  Updates multiple Group Policy settings.
\n");
    wprintf(L"
\n");
    wprintf(L"Syntax:  Gpupdate [/Target:{Computer | User}] [/Force] [/Wait:<value>]
\n");
    wprintf(L"     [/Logoff] [/Boot] [/Sync] 
\n");
    wprintf(L"
\n");
    wprintf(L"Parameters:
\n");
    wprintf(L"
\n");
    wprintf(L"Value                      Description
\n");
    wprintf(L"/Target:{Computer | User}  Specifies that only User or only Computer
\n");
    wprintf(L"                            policy settings are updated. By default,
\n");
    wprintf(L"                            both User and Computer policy settings are
\n");
    wprintf(L"                            updated.
\n");
    wprintf(L"
\n");
    wprintf(L"/Force                     Reapplies all policy settings. By default,
\n");
    wprintf(L"                            only policy settings that have changed are
\n");
    wprintf(L"                            applied.
\n");
    wprintf(L"
\n");
    wprintf(L"/Wait:{value}              Sets the number of seconds to wait for policy
\n");
    wprintf(L"                            processing to finish. The default is 600
\n");
    wprintf(L"                            seconds. The value '0' means not to wait.
\n");
    wprintf(L"                            The value '-1' means to wait indefinitely.
\n");
    wprintf(L"                            When the time limit is exceeded, the command
\n");
    wprintf(L"                            prompt returns, but policy processing
\n");
    wprintf(L"                            continues.
\n");
    wprintf(L"
\n");
    wprintf(L"/Logoff                    Causes a logoff after the Group Policy settings
\n");
    wprintf(L"                            have been updated. This is required for
\n");
    wprintf(L"                            those Group Policy client-side extensions
\n");
    wprintf(L"                            that do not process policy on a background
\n");
    wprintf(L"                            update cycle but do process policy when a
\n");
    wprintf(L"                            user logs on. Examples include user-targeted
\n");
    wprintf(L"                            Software Installation and Folder Redirection.
\n");
    wprintf(L"                            This option has no effect if there are no
\n");
    wprintf(L"                            extensions called that require a logoff.
\n");
    wprintf(L"
\n");
    wprintf(L"/Boot                      Causes a computer restart after the Group Policy settings
\n");
    wprintf(L"                            are applied. This is required for those
\n");
    wprintf(L"                            Group Policy client-side extensions that do
\n");
    wprintf(L"                            not process policy on a background update cycle
\n");
    wprintf(L"                            but do process policy at computer startup.
\n");
    wprintf(L"                            Examples include computer-targeted Software
\n");
    wprintf(L"                            Installation. This option has no effect if
\n");
    wprintf(L"                            there are no extensions called that require
\n");
    wprintf(L"                            a restart.
\n");
    wprintf(L"
\n");
    wprintf(L"/Sync                      Causes the next foreground policy application to
\n");
    wprintf(L"                            be done synchronously. Foreground policy
\n");
    wprintf(L"                            applications occur at computer start up and user
\n");
    wprintf(L"                            logon. You can specify this for the user,
\n");
    wprintf(L"                            computer or both using the /Target parameter.
\n");
    wprintf(L"                            The /Force and /Wait parameters will be ignored
\n");
    wprintf(L"                            if specified.
\n");
    wprintf(L"
\n");

}

int wmain(int argc, WCHAR *argv[])
{
    BOOL doMachine = TRUE, doUser = TRUE, force = FALSE;
    BOOL logoff = FALSE, boot = FALSE, syncGiven = FALSE;
    LONG waitSeconds = DEFAULT_WAIT_SECONDS;
    HANDLE hMachineApplied = NULL, hUserApplied = NULL;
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
            if (end == argv[i] + 6)
                waitSeconds = 0; /* as on Windows: an unparseable value means do not wait */
            if (waitSeconds < -1)
                waitSeconds = -1;
            if (waitSeconds > MAX_WAIT_SECONDS)
                waitSeconds = MAX_WAIT_SECONDS;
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
            syncGiven = TRUE;
        }
        else if (EqualsI(argv[i], L"/?"))
        {
            PrintUsage();
            return -1; /* as on Windows 11 */
        }
        else
        {
            PrintUsage();
            return -1; /* as on Windows 11 for an unknown switch */
        }
    }

    if (syncGiven)
    {
        /* Observed on Windows 11 to signal both scopes and wait for the
           processing like a /wait; the persistent next-foreground-synchronous
           flag it also arms is not replicated - said aloud, not silent. */
        wprintf(L"gpupdate: /sync refreshes and waits here; arming the next foreground\n");
        wprintf(L"gpupdate: application as synchronous is not replicated (parity gap card).\n");
        doMachine = TRUE;
        doUser = TRUE;
        waitSeconds = DEFAULT_WAIT_SECONDS;
    }
    if (logoff && boot)
    {
        wprintf(L"gpupdate: /logoff and /boot cannot be used together.\n");
        return 1;
    }
    (void)logoff;
    (void)boot;

    /* Create the applied events BEFORE signalling so the producers find them;
     * ResetEvent guards against an earlier unobserved apply satisfying the wait.
     * The machine event is global; creation can be denied for a non-admin, in
     * which case that scope simply cannot be observed. */
    if (doMachine)
    {
        hMachineApplied = CreateEventW(NULL, FALSE, FALSE, EVENT_MACHINE_APPLIED);
        if (hMachineApplied)
            ResetEvent(hMachineApplied);
    }
    if (doUser)
    {
        hUserApplied = CreateEventW(NULL, FALSE, FALSE, EVENT_USER_APPLIED);
        if (hUserApplied)
            ResetEvent(hUserApplied);
    }

    wprintf(L"Updating policy...\n\n");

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
            if (hMachineApplied) CloseHandle(hMachineApplied);
            if (hUserApplied) CloseHandle(hUserApplied);
            return 1;
        }
    }

    if (waitSeconds == 0)
    {
        if (doMachine)
            wprintf(L"Computer Policy update has been successfully triggered.\n");
        if (doUser)
            wprintf(L"User Policy update has been successfully triggered.\n");
        if (hMachineApplied) CloseHandle(hMachineApplied);
        if (hUserApplied) CloseHandle(hUserApplied);
        return 0;
    }

    if (waitSeconds != 0)
    {
        DWORD timeoutMs = (waitSeconds < 0) ? INFINITE : (DWORD)waitSeconds * 1000;
        ULONGLONG deadline = 0;
        DWORD wanted = (doMachine && hMachineApplied ? 1 : 0) |
                       (doUser && hUserApplied ? 2 : 0);
        DWORD got = 0;
        HANDLE waits[2];
        DWORD n = 0;

        if (wanted & 1)
            waits[n++] = hMachineApplied;
        if (wanted & 2)
            waits[n++] = hUserApplied;

        if (doMachine && !hMachineApplied)
            wprintf(L"gpupdate: computer policy update could not be observed (event creation failed).\n");
        if (doUser && !hUserApplied)
            wprintf(L"gpupdate: user policy update could not be observed (event creation failed).\n");

        if (timeoutMs != INFINITE)
            deadline = GetTickCount64() + timeoutMs;

        while (n > 0 && got != wanted)
        {
            DWORD remaining = INFINITE;
            DWORD r;
            if (timeoutMs != INFINITE)
            {
                ULONGLONG now = GetTickCount64();
                remaining = (now >= deadline) ? 0 : (DWORD)(deadline - now);
            }
            r = WaitForMultipleObjects(n, waits, FALSE, remaining);
            if (r == WAIT_TIMEOUT)
                break;
            if (r >= WAIT_OBJECT_0 && r < WAIT_OBJECT_0 + n)
            {
                HANDLE hit = waits[r - WAIT_OBJECT_0];
                if (hit == hMachineApplied)
                    wprintf(L"Computer Policy update has completed successfully.\n");
                else
                    wprintf(L"User Policy update has completed successfully.\n");
                wprintf(L"\n");
                if (hit == hMachineApplied)
                    got |= 1;
                else
                    got |= 2;
                /* drop the satisfied handle so the next wait covers the rest */
                if (n == 2)
                {
                    waits[0] = (hit == hMachineApplied) ? hUserApplied : hMachineApplied;
                    n = 1;
                }
                else
                {
                    n = 0;
                }
            }
            else
            {
                break;
            }
        }

        if (got != wanted)
        {
            if ((wanted & 1) && !(got & 1))
                wprintf(L"gpupdate: computer policy processing did not complete in time.\n");
            if ((wanted & 2) && !(got & 2))
                wprintf(L"gpupdate: user policy processing did not complete in time.\n");
            if (hMachineApplied) CloseHandle(hMachineApplied);
            if (hUserApplied) CloseHandle(hUserApplied);
            return 1;
        }
    }

    if (hMachineApplied) CloseHandle(hMachineApplied);
    if (hUserApplied) CloseHandle(hUserApplied);
    return 0;
}
