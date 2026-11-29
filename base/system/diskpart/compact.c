/*
 * PROJECT:         ReactOS DiskPart
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/system/diskpart/compact.c
 * PURPOSE:         Manages all the partitions of the OS in an interactive way.
 * PROGRAMMERS:     Lee Schroeder
 */

#include "diskpart.h"

EXIT_CODE
compact_main(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    /* Not implemented yet: report the VDS error instead of a fake success */
    return ReportNotSupported();
}
