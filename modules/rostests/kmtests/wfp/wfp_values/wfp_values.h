/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform classification value probe, shared definitions
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef _KMTEST_WFP_VALUES_H_
#define _KMTEST_WFP_VALUES_H_

#define IOCTL_WFPVALUES_SETUP    1
#define IOCTL_WFPVALUES_ARM      2   /* in: process id to record (0 stops recording) */
#define IOCTL_WFPVALUES_QUERY    3   /* out: WFPVALUES_LOG */
#define IOCTL_WFPVALUES_TEARDOWN 4

#define WFPVALUES_PORT_BASE 47371

#define WFPVALUES_MAX_VALUES  64
#define WFPVALUES_MAX_ENTRIES 24

/* One incoming value: its type, and the number itself or the size of byte data */
typedef struct _WFPVALUES_VALUE
{
    ULONG Type;
    ULONG Reserved;
    ULONG64 Value;
} WFPVALUES_VALUE;

typedef struct _WFPVALUES_ENTRY
{
    ULONG LayerId;
    ULONG ValueCount;
    ULONG Irql;
    ULONG Reserved;
    WFPVALUES_VALUE Values[WFPVALUES_MAX_VALUES];
} WFPVALUES_ENTRY;

typedef struct _WFPVALUES_LOG
{
    ULONG Count;            /* entries recorded, may exceed WFPVALUES_MAX_ENTRIES */
    ULONG Reserved;
    WFPVALUES_ENTRY Entries[WFPVALUES_MAX_ENTRIES];
} WFPVALUES_LOG, *PWFPVALUES_LOG;

#endif /* _KMTEST_WFP_VALUES_H_ */
