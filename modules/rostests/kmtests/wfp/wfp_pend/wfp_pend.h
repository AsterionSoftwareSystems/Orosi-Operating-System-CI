/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform pended classification test declarations
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#ifndef _KMTEST_WFP_PEND_H_
#define _KMTEST_WFP_PEND_H_

#define IOCTL_WFPPEND_SETUP      1   /* register the callouts and the filters */
#define IOCTL_WFPPEND_MODE       2   /* ULONG: WFPPEND_MODE_* for the next connection */
#define IOCTL_WFPPEND_CHECK      3   /* ULONG: WFPPEND_MODE_* just run: check what the callout saw */
#define IOCTL_WFPPEND_UNREGISTER 4   /* unregister the connect callout with a context pended */
#define IOCTL_WFPPEND_LATE       5   /* complete and release the stale context (must be a no-op) */
#define IOCTL_WFPPEND_TEARDOWN   6
#define IOCTL_WFPPEND_BLOCK      7   /* ULONG: WFPPEND_BLOCK_* static BLOCK filter for the server port */
#define IOCTL_WFPPEND_IN_REAUTH  8   /* out ULONG: the connect callout is inside a reauthorization */
#define IOCTL_WFPPEND_ENFORCE    9   /* ULONG: the engine's enforcement mode, 0 Off or 1 On; out ULONG:
                                        1 if the firewall policy sublayer is the firewall service's */

#define WFPPEND_MODE_NONE              0
/* The ALE auth layers give no classify context (as Windows 11 26100): no FwpsPendClassify0 there */
#define WFPPEND_MODE_ACQUIRE_CONNECT   1  /* AUTH_CONNECT: FwpsAcquireClassifyHandle0 fails, the callout permits */
#define WFPPEND_MODE_OPERATION_GIVEN_UP 2 /* as WFPPEND_MODE_OPERATION_REAUTH, under a BLOCK of a higher
                                             sublayer: the engine gives the pend up, no reauthorization */
#define WFPPEND_MODE_OPERATION_REAUTH  3  /* FwpsPendOperation0, completed later; reauthorized */
#define WFPPEND_MODE_NEVER             4  /* FwpsPendOperation0, never completed by the callout */
#define WFPPEND_MODE_INBOUND_OPERATION 5  /* RECV_ACCEPT: FwpsPendOperation0, completed later */
#define WFPPEND_MODE_CANNOT_PEND       6  /* bad handles are refused */
#define WFPPEND_MODE_OPERATION_MANY    7  /* FwpsPendOperation0, completed 10 ms later; reauthorized */
#define WFPPEND_MODE_COMPLETE_AT_ONCE  8  /* FwpsPendOperation0, completed before the callout returns;
                                             reauthorized */
#define WFPPEND_MODE_UDP               9  /* outbound UDP: FwpsAcquireClassifyHandle0 fails, the callout permits */
#define WFPPEND_MODE_REAUTH_CANCEL     10 /* reauthorization takes 1 s, then pends for ever */
#define WFPPEND_MODE_REPEND_ALWAYS     11 /* every classification pends an operation, completed at once */
#define WFPPEND_MODE_ACQUIRE_TWICE     12 /* a second callout of the same classify tries to acquire a handle */
#define WFPPEND_MODE_ACQUIRE_ACCEPT    13 /* RECV_ACCEPT: FwpsAcquireClassifyHandle0 fails, the callout permits */
#define WFPPEND_MODE_PEND_SOFT         16 /* with WFPPEND_PEND_HIGHER_INITIAL: the higher filter returns BLOCK
                                             keeping the right; the main one pends the operation and then
                                             returns CONTINUE on the reauthorization */
#define WFPPEND_MODE_PEND_SOFT_PERMIT  17 /* the same, and the main one then permits */
#define WFPPEND_MODE_PEND_INSPECT      18 /* with WFPPEND_INSPECT_LOWER: the main filter returns BLOCK keeping
                                             the right, the inspection filter pends the operation;
                                             CONTINUE from both when reauthorized */
#define WFPPEND_MODE_PEND_POLICY       19 /* with WFPPEND_POLICY_HIGHER: pends the operation, then permits */
#define WFPPEND_MODE_PEND_SOFT_REPEND  20 /* as WFPPEND_MODE_PEND_SOFT, but the main one pends again on the
                                             first reauthorization and returns CONTINUE on the second */
#define WFPPEND_MODE_STANDING_TWICE    21 /* with WFPPEND_STANDING_*_POLICY: the main callout pends the
                                             operation on the first classification and the first
                                             reauthorization, then returns CONTINUE; the callout filters
                                             of the placement act per classification (see SetBlock) */
#define WFPPEND_MODE_STANDING_ONCE     22 /* as WFPPEND_MODE_STANDING_TWICE with one pend: P blocks on the
                                             first classification only, X permits on the reauthorization */

#define WFPPEND_BLOCK_NONE   0
#define WFPPEND_BLOCK_LOWER  1  /* in a sublayer below the pending callout's */
#define WFPPEND_BLOCK_HIGHER 2  /* in a sublayer above it */
#define WFPPEND_BLOCK_LOWER_INITIAL 3  /* below, and only for a classification that is not a reauthorization */
#define WFPPEND_PEND_HIGHER_INITIAL 4  /* no BLOCK: the pending callout also above, not for reauthorizations */
#define WFPPEND_INSPECT_LOWER       6  /* no BLOCK: the pending callout also below, as an inspection filter */
#define WFPPEND_POLICY_HIGHER       7  /* a BLOCK above, in the firewall policy sublayer */
#define WFPPEND_PEND_HIGHER_INITIAL_PERMIT 8  /* as WFPPEND_PEND_HIGHER_INITIAL, and a lighter PERMIT
                                               in the same sublayer */
#define WFPPEND_BLOCK_TOP_POLICY    9  /* a BLOCK above the firewall policy sublayer, and a policy BLOCK */
#define WFPPEND_PEND_TOP_POLICY     10 /* the pending callout above the firewall policy sublayer, not for
                                         reauthorizations, and a policy BLOCK */
#define WFPPEND_PEND_HIGHER_POLICY_REAUTH 11 /* as WFPPEND_PEND_HIGHER_INITIAL, and a policy BLOCK for
                                              reauthorizations only */
#define WFPPEND_STANDING_ABOVE_POLICY 12 /* K above the firewall policy sublayer: a BLOCK keeping the
                                            right, first classifications only. X between K and the
                                            policy sublayer: a static PERMIT for reauthorizations only.
                                            P in the policy sublayer: a BLOCK keeping the right in each
                                            classification the main callout pends, then CONTINUE (see
                                            the mode) */
#define WFPPEND_STANDING_BELOW_POLICY 13 /* as WFPPEND_STANDING_ABOVE_POLICY with K below the policy
                                            sublayer, and X a callout between them that permits on the
                                            second reauthorization only */

#define WFPPEND_PERMIT_LOWER        14 /* no BLOCK: a PERMIT in a sublayer below the pending callout's, which
                                         overrides a BLOCK the callout returns keeping the right */

#define WFPPEND_SERVER_PORT 47351
#define WFPPEND_UDP_PORT    47352

#endif
