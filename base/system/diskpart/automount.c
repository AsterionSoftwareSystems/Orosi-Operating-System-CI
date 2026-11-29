/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/automount.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

#define NDEBUG
#include <debug.h>


EXIT_CODE
automount_main(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    BOOL bDisable = FALSE, bEnable = FALSE, bScrub = FALSE;
    INT i;
    BOOL State;
    NTSTATUS Status;

    DPRINT("Automount()\n");

    for (i = 1; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"disable") == 0)
        {
            /* set automount state */
            bDisable = TRUE;
        }
        else if (_wcsicmp(argv[i], L"enable") == 0)
        {
            /* set automount state */
            bEnable = TRUE;
        }
        else if (_wcsicmp(argv[i], L"scrub") == 0)
        {
            /* scrub automount */
            bScrub = TRUE;
        }
        else
        {
            ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
            return EXIT_CMD_ARG;
        }
    }

    DPRINT("bDisable %u\n", bDisable);
    DPRINT("bEnable  %u\n", bEnable);
    DPRINT("bScrub   %u\n", bScrub);

    if (bDisable && bEnable)
    {
        ConResPuts(StdErr, IDS_ERROR_INVALID_ARGS);
        return EXIT_CMD_ARG;
    }

    if ((bDisable == FALSE) && (bEnable == FALSE) && (bScrub == FALSE))
    {
        DPRINT("Show automount\n");
        Status = GetAutomountState(&State);
        if (!NT_SUCCESS(Status))
            return ReportNtError(Status);

        if (State)
            ConResPuts(StdOut, IDS_AUTOMOUNT_ENABLED);
        else
            ConResPuts(StdOut, IDS_AUTOMOUNT_DISABLED);
        ConPuts(StdOut, L"\n");
    }

    if (bDisable)
    {
        DPRINT("Disable automount\n");
        Status = SetAutomountState(FALSE);
        if (!NT_SUCCESS(Status))
            return ReportNtError(Status);

        ConResPuts(StdOut, IDS_AUTOMOUNT_DISABLED);
        ConPuts(StdOut, L"\n");
    }

    if (bEnable)
    {
        DPRINT("Enable automount\n");
        Status = SetAutomountState(TRUE);
        if (!NT_SUCCESS(Status))
            return ReportNtError(Status);

        ConResPuts(StdOut, IDS_AUTOMOUNT_ENABLED);
        ConPuts(StdOut, L"\n");
    }

    if (bScrub)
    {
        DPRINT("Scrub automount\n");
        Status = ScrubAutomount();
        if (!NT_SUCCESS(Status))
            return ReportNtError(Status);

        ConResPuts(StdOut, IDS_AUTOMOUNT_SCRUBBED);
        ConPuts(StdOut, L"\n");
    }

    return EXIT_SUCCESS;
}
