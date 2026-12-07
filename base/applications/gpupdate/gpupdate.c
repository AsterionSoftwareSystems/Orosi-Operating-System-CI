/*
 * gpupdate - force a Group Policy refresh. Local GPO only.
 * Signals a policy refresh through userenv's RefreshPolicy/RefreshPolicyEx, which
 * the gpsvc Group Policy Client service acts on (reads Registry.pol -> registry).
 * Clean-room from the public gpupdate CLI + userenv RefreshPolicy contracts; no
 * Microsoft, ReactOS or Wine code. See dll/win32/gpedit/NODERIV-gpedit.md.
 *
 * Usage: gpupdate [/target:{computer|user}] [/force]
 */

#include <windows.h>
#include <userenv.h>
#include <stdio.h>

static int EqualsI(const WCHAR *a, const WCHAR *b)
{
    return _wcsicmp(a, b) == 0;
}

int wmain(int argc, WCHAR **argv)
{
    BOOL doMachine = TRUE;
    BOOL doUser = TRUE;
    BOOL force = FALSE;

    for (int i = 1; i < argc; ++i)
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
        else
        {
            wprintf(L"Usage: gpupdate [/target:{computer|user}] [/force]\n");
            return 1;
        }
    }

    BOOL ok = TRUE;
    /* RefreshPolicyEx(bMachine, RP_FORCE) forces a full reapply; RefreshPolicy
     * does the normal (changed-only) refresh. gpsvc picks up the signalled event. */
    if (doMachine)
        ok = (force ? RefreshPolicyEx(TRUE, RP_FORCE) : RefreshPolicy(TRUE)) && ok;
    if (doUser)
        ok = (force ? RefreshPolicyEx(FALSE, RP_FORCE) : RefreshPolicy(FALSE)) && ok;

    if (!ok)
    {
        wprintf(L"gpupdate: failed to signal a policy refresh (error %lu)\n", GetLastError());
        return 1;
    }
    wprintf(L"gpupdate: policy refresh requested (%ls%ls%ls).\n",
            doMachine ? L"computer" : L"", (doMachine && doUser) ? L"+" : L"",
            doUser ? L"user" : L"");
    return 0;
}
