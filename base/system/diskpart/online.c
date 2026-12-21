/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/online.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

/* ONLINE DISK clears the OFFLINE attribute of the selected disk */
EXIT_CODE
online_main(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    NTSTATUS Status;

    if (argc < 2)
    {
        ConResPuts(StdOut, IDS_HELP_ONLINE);
        return EXIT_SUCCESS;
    }

    /* ONLINE VOLUME needs a volume manager */
    if (_wcsicmp(argv[1], L"disk") != 0)
        return ReportNotSupported();

    if (CurrentDisk == NULL)
    {
        ConResPuts(StdOut, IDS_SELECT_NO_DISK);
        return EXIT_CMD_ARG;
    }

    Status = SetDiskOffline(CurrentDisk->DiskNumber, FALSE);
    if (!NT_SUCCESS(Status))
        return ReportNtError(Status);

    ConResPuts(StdOut, IDS_ONLINE_DISK_SUCCESS);
    RescanKeepingDisk(CurrentDisk->DiskNumber);
    return EXIT_SUCCESS;
}
