/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform endpoint identity test, shared definitions
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef _KMTEST_WFP_IDENT_H_
#define _KMTEST_WFP_IDENT_H_

#define IOCTL_WFPIDENT_SETUP    1
#define IOCTL_WFPIDENT_RESET    2
#define IOCTL_WFPIDENT_QUERY    3
#define IOCTL_WFPIDENT_TEARDOWN 4

#define WFPIDENT_TCP_PORT 47361
#define WFPIDENT_UDP_PORT 47362

/* What a classification saw, one record per case */
#define WFPIDENT_TCP_CONNECT 0
#define WFPIDENT_TCP_ACCEPT  1
#define WFPIDENT_UDP_CONNECT 2
#define WFPIDENT_UDP_ACCEPT  3
#define WFPIDENT_CASES       4

#define WFPIDENT_TAIL 40

typedef struct _WFPIDENT_RECORD
{
    LONG Hits;
    ULONG Irql;                 /* highest IRQL a classification of this case ran at */
    ULONG HavePid;
    ULONG HavePath;
    ULONG HaveAppId;            /* the ALE_APP_ID condition value was set */
    ULONG AppIdMatchesPath;
    ULONG64 Pid;
    WCHAR PathTail[WFPIDENT_TAIL];  /* last characters of the process path, NUL terminated */
} WFPIDENT_RECORD, *PWFPIDENT_RECORD;

#endif /* _KMTEST_WFP_IDENT_H_ */
