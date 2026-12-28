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
#define IOCTL_WFPIDENT_USER     5   /* in: WFPIDENT_USER_* case, out: NTSTATUS of the filter add */
#define IOCTL_WFPIDENT_HANDLE   6   /* out: WFPIDENT_HANDLE_RESULT */

/* A mode switch, to the current mode, sent on an engine handle by another identity than its opener */
typedef struct _WFPIDENT_HANDLE_RESULT
{
    LONG UserOpenedSystemSends;    /* opened by the test user, sent from a system thread */
    LONG SystemOpenedUserSends;    /* opened on a system thread, sent by the test user */
} WFPIDENT_HANDLE_RESULT, *PWFPIDENT_HANDLE_RESULT;

#define WFPIDENT_TCP_PORT 47361
#define WFPIDENT_UDP_PORT 47362
#define WFPIDENT_USER_TCP_PORT 47363
#define WFPIDENT_USER_UDP_PORT 47364
#define WFPIDENT_SHARED_PORT 47365
#define WFPIDENT_SHARED_SERVER_PORT 47366

/* A blocking filter with an ALE_USER_ID condition (replaces the previous one) */
#define WFPIDENT_USER_TCP_EVERYONE      0   /* Everyone granted: matches, connect blocked */
#define WFPIDENT_USER_TCP_STRANGER      1   /* an absent SID granted: no match */
#define WFPIDENT_USER_TCP_DENY_FIRST    2   /* Everyone denied, then granted: no match */
#define WFPIDENT_USER_TCP_NOT_STRANGER  3   /* NOT_EQUAL an absent SID: matches */
#define WFPIDENT_USER_UDP_EVERYONE      4   /* inbound datagrams of this user blocked */
#define WFPIDENT_USER_INVALID_SD        5   /* refused */
#define WFPIDENT_USER_RANGE_MATCH       6   /* refused */
#define WFPIDENT_USER_NONE              7   /* only removes the previous filter */
#define WFPIDENT_USER_REMOTE_USER       8   /* Everyone granted on ALE_REMOTE_USER_ID, which has no value: no match */
#define WFPIDENT_USER_REMOTE_AND_BLOCK  9   /* the same and a plain BLOCK beside it: blocked, in every mode */
#define WFPIDENT_USER_SD_ON_PORT        10  /* a descriptor compared with a port: refused */
#define WFPIDENT_USER_WINDOW            11  /* more absent-SID filters than one collection holds: no match */
#define WFPIDENT_USER_WINDOW_AND_BLOCK  12  /* the same and a plain BLOCK below them: blocked */
#define WFPIDENT_USER_FAILED_WINDOW     13  /* the same with Everyone granted, then a connection that has no
                                               identity is authorized: blocked */
#define WFPIDENT_USER_SD_SHAPES        14  /* descriptors near a valid one: each added exactly when valid */
#define WFPIDENT_USER_WINDOW_SWAP       15  /* the window and a plain BLOCK that a thread keeps moving from
                                               below it to above it and back, one commit at a time */
#define WFPIDENT_WINDOW_FILTERS         70
#define WFPIDENT_SWAP_CONNECTS          300
#define WFPIDENT_SD_SHAPES              2000

/* What a classification saw, one record per case */
#define WFPIDENT_TCP_CONNECT 0
#define WFPIDENT_TCP_ACCEPT  1
#define WFPIDENT_UDP_CONNECT 2
#define WFPIDENT_UDP_ACCEPT  3
#define WFPIDENT_SHARED_CONNECT 4   /* connect by a second process sharing the local TCP port */
#define WFPIDENT_TCP_ESTABLISHED 5  /* inbound FLOW_ESTABLISHED of each accepted connection */
#define WFPIDENT_CASES       6

#define WFPIDENT_ACCEPTS     3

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
    LONG OtherPid;              /* classifications whose process id differed from the first one */
} WFPIDENT_RECORD, *PWFPIDENT_RECORD;

#endif /* _KMTEST_WFP_IDENT_H_ */
