/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/offline.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

/* OFFLINE DISK sets the OFFLINE attribute of the selected disk; its volumes go away until it is onlined */
EXIT_CODE
offline_main(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    NTSTATUS Status;

    if (argc < 2)
    {
        ConResPuts(StdOut, IDS_HELP_OFFLINE);
        return EXIT_SUCCESS;
    }

    /* OFFLINE VOLUME needs a volume manager */
    if (_wcsicmp(argv[1], L"disk") != 0)
        return ReportNotSupported();

    if (CurrentDisk == NULL)
    {
        ConResPuts(StdOut, IDS_SELECT_NO_DISK);
        return EXIT_CMD_ARG;
    }

    Status = SetDiskOffline(CurrentDisk->DiskNumber, TRUE);
    if (!NT_SUCCESS(Status))
        return ReportNtError(Status);

    ConResPuts(StdOut, IDS_OFFLINE_DISK_SUCCESS);
    return EXIT_SUCCESS;
}
