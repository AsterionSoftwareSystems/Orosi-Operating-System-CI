/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform: which callouts a pended classification reaches (probe)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#pragma once

#define IOCTL_WFPWALK_SETUP     1   /* register the callouts, sublayers and filters */
#define IOCTL_WFPWALK_CASE      2   /* ULONG: WFPWALK_CASE_* for the next connection; clears the trace;
                                       optionally a second ULONG: the target process id */
#define IOCTL_WFPWALK_TRACE     3   /* out: WFPWALK_TRACE */
#define IOCTL_WFPWALK_TEARDOWN  4

#define WFPWALK_CASE_OPERATION  1   /* high callout: FwpsPendOperation0, FwpsCompleteOperation0 300 ms later */
#define WFPWALK_CASE_CLASSIFY   2   /* high callout: FwpsPendClassify0, FwpsCompleteClassify0 PERMIT 300 ms later */
#define WFPWALK_CASE_LOWER      3   /* as WFPWALK_CASE_OPERATION; below it mid tries FwpsPendOperation0 and low
                                       returns BLOCK, both on the first classification only */
#define WFPWALK_CASE_TWO_PENDS  4   /* high pends the operation and mid pends it again; the worker
                                       completes high's, then mid's 1.5 s later */

#define WFPWALK_CASE_UNREGISTER_MID 5 /* as WFPWALK_CASE_TWO_PENDS, but mid's callout is unregistered
                                         instead of completing its pend; the worker completes it 5 s
                                         later if it still can */
#define WFPWALK_CASE_UNREGISTER_HIGH 6 /* high pends the operation alone; the worker unregisters high's
                                          callout instead of completing, then completes the pend 5 s
                                          later if it still can */

/* At the redirect layers (the probe callouts there act instead of only recording; high permits) */
#define WFPWALK_CASE_REDIRECT_BLOCK      7  /* connect redirect returns BLOCK */
#define WFPWALK_CASE_REDIRECT_PEND       8  /* connect redirect pends the classify (FwpsPendClassify0);
                                               the worker completes it with PERMIT 300 ms later */
#define WFPWALK_CASE_REDIRECT_PEND_BLOCK 9  /* the same, completed with BLOCK */
#define WFPWALK_CASE_BIND_BLOCK          10 /* the client binds before connecting; bind redirect
                                               returns BLOCK */
#define WFPWALK_CASE_REDIRECT_WRITE      11 /* connect redirect changes the remote port to
                                               WFPWALK_REDIRECT_PORT, with a redirect handle */
#define WFPWALK_CASE_REDIRECT_HARD_BLOCK 12 /* a BLOCK filter that clears the action right, in a
                                               higher sublayer at connect redirect; below it the
                                               probe pends as in WFPWALK_CASE_REDIRECT_PEND */
#define WFPWALK_CASE_BIND_PEND           13 /* as WFPWALK_CASE_BIND_BLOCK, but bind redirect pends
                                               the classify; the worker completes it with PERMIT
                                               300 ms later */
/* Variants of WFPWALK_CASE_REDIRECT_WRITE */
#define WFPWALK_CASE_WRITE_SAME          14 /* the writable connect request is applied unchanged */
#define WFPWALK_CASE_WRITE_NO_HANDLE     15 /* the remote port is changed, no redirect handle */
#define WFPWALK_CASE_WRITE_PID           16 /* port, redirect handle and localRedirectTargetPID =
                                               the connecting process (it owns the listener) */
#define WFPWALK_CASE_WRITE_CONTEXT       17 /* port, redirect handle and a redirect context */
#define WFPWALK_CASE_WRITE_OTHER         18 /* port WFPWALK_OTHER_PORT, redirect handle and
                                               localRedirectTargetPID = a second process that
                                               listens on that port (given with the case) */
#define WFPWALK_CASE_WRITE_OTHER_PARENT  19 /* the same target process, but the port of this
                                               process's second listener (WFPWALK_REDIRECT_PORT) */
#define WFPWALK_CASE_WRITE_NO_RIGHT     20 /* as WFPWALK_CASE_WRITE_PID, below a hard BLOCK that
                                               clears the write right */
#define WFPWALK_CASE_WRITE_PID_CONTEXT  21 /* as WFPWALK_CASE_WRITE_PID, with a redirect context */
#define WFPWALK_CASE_WRITE_PENDED       22 /* the classify is pended; the worker acquires and applies
                                               (as WFPWALK_CASE_WRITE_PID), then completes it */
#define WFPWALK_IS_WRITE_CASE(c) ((c) == WFPWALK_CASE_REDIRECT_WRITE || \
                                  ((c) >= WFPWALK_CASE_WRITE_SAME && (c) <= WFPWALK_CASE_WRITE_PENDED))
#define WFPWALK_FIRST_REDIRECT_CASE      WFPWALK_CASE_REDIRECT_BLOCK

#define WFPWALK_SERVER_PORT     47361
#define WFPWALK_UDP_PORT        47362   /* a datagram to it: the contexts at the UDP ALE layers */
#define WFPWALK_BIND_PORT       47363   /* WFPWALK_CASE_BIND_BLOCK: the client binds to it */
#define WFPWALK_BIND_PEND_PORT  47365   /* WFPWALK_CASE_BIND_PEND: the client binds to it */
#define WFPWALK_REDIRECT_PORT   47364   /* WFPWALK_CASE_REDIRECT_WRITE: a second listener */
#define WFPWALK_OTHER_PORT      47366   /* WFPWALK_CASE_WRITE_OTHER: the listener of a second process */
#define WFPWALK_CHILD_READY     L"WfpWalkChildReady" /* event the second process sets once it listens */

#define WFPWALK_HIGH            1   /* the pending callout, highest sublayer */
#define WFPWALK_MID             2   /* recorder, middle sublayer */
#define WFPWALK_LOW             3   /* recorder, lowest sublayer */
#define WFPWALK_COMPLETION      4   /* not a callout: the worker completed the pended context */
#define WFPWALK_CONTEXT         5   /* inspection callout at another ALE layer: records the context */

#define WFPWALK_RESULT_PENDED   0x1000  /* the high callout pended (absorbed) */
#define WFPWALK_RESULT_ACQUIRE  0x2000  /* FwpsAcquireClassifyHandle0 was called: Flags is 1 when the
                                           classify context was not NULL, Status its result */

#define WFPWALK_RESULT_CONTEXT  0x3000  /* WFPWALK_CONTEXT was called: Flags is 1 when the classify
                                           context was not NULL */
#define WFPWALK_RESULT_LOWER_PEND 0x4000  /* mid called FwpsPendOperation0 below the pended one: Status */
#define WFPWALK_RESULT_REDIRECT   0x5000  /* a probe callout at a redirect layer acted: Flags is the
                                             action returned (FWP_ACTION_*, or 0 when it pended), Status
                                             the result of FwpsPendClassify0 */
#define WFPWALK_RESULT_BIND       0x6000  /* the client's bind (WFPWALK_CASE_BIND_BLOCK): Status is its
                                             Winsock error */
#define WFPWALK_RESULT_RIGHTS     0x7000  /* the probe at connect redirect, on entry: Flags is
                                             classifyOut->rights */
#define WFPWALK_RESULT_WRITABLE   0x8000  /* FwpsAcquireWritableLayerDataPointer0: Status; Flags is 1
                                             when the modified data was applied */
#define WFPWALK_RESULT_STATE      0x9000  /* FwpsQueryConnectionRedirectState0: Flags is the state,
                                             Status 1 when the metadata gave redirect records */
#define WFPWALK_RESULT_PORT       0xB000  /* the write cases, at ALE_AUTH_CONNECT and ALE_AUTH_RECV_ACCEPT:
                                             Flags is the remote (connect) or local (accept) port */
#define WFPWALK_RESULT_STATE_OTHER 0xC000 /* the redirect state for a second redirect handle of this
                                             driver: Flags is the state; Status bit 0: the query with
                                             the first handle gave a context, bit 1: the applied one */
#define WFPWALK_RESULT_HARD_BLOCK 0xA000  /* the hard BLOCK filter of WFPWALK_CASE_REDIRECT_HARD_BLOCK
                                             was added: Status */
#define WFPWALK_LAYER_RESOURCE_ASSIGNMENT 36   /* FWPS_LAYER_ALE_RESOURCE_ASSIGNMENT_V4 */
#define WFPWALK_LAYER_LISTEN        40   /* FWPS_LAYER_ALE_AUTH_LISTEN_V4 */
#define WFPWALK_LAYER_TCP_RECV_ACCEPT 44   /* FWPS_LAYER_ALE_AUTH_RECV_ACCEPT_V4 */
#define WFPWALK_LAYER_CONNECT       48   /* FWPS_LAYER_ALE_AUTH_CONNECT_V4 */
#define WFPWALK_LAYER_CONNECT_REDIRECT 66 /* FWPS_LAYER_ALE_CONNECT_REDIRECT_V4 */
#define WFPWALK_LAYER_BIND_REDIRECT 68 /* FWPS_LAYER_ALE_BIND_REDIRECT_V4 */

#ifndef STATUS_FWP_NULL_POINTER
#define STATUS_FWP_NULL_POINTER ((LONG)0xC022001CL)
#endif

#define WFPWALK_MAX_EVENTS      32

typedef struct _WFPWALK_EVENT
{
    ULONG Which;        /* WFPWALK_HIGH .. WFPWALK_COMPLETION */
    ULONG LayerId;      /* FWPS layer of the classification */
    ULONG Flags;        /* FWPS_FIELD_ALE_AUTH_CONNECT_V4_FLAGS */
    ULONG Reauthorize;  /* FWP_CONDITION_FLAG_IS_REAUTHORIZE is set in Flags */
    ULONG Result;       /* FWP_ACTION_* returned, or WFPWALK_RESULT_PENDED */
    LONG Status;        /* pend or completion status */
} WFPWALK_EVENT;

typedef struct _WFPWALK_TRACE
{
    ULONG Count;
    WFPWALK_EVENT Events[WFPWALK_MAX_EVENTS];
} WFPWALK_TRACE;
