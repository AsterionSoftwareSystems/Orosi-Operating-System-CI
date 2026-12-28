/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform: which callouts a pended classification reaches (probe
 *              callout driver). Three sublayers at ALE_AUTH_CONNECT_V4: the highest one's callout
 *              pends the first classification; the two below only record what they see.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <ndis.h>
#include <initguid.h>
#include <fwpsk.h>
#include <fwpmk.h>

#define NDEBUG
#include <debug.h>

#include "wfp_walk.h"

DEFINE_GUID(WALK_HIGH_SUBLAYER, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x01);
DEFINE_GUID(WALK_MID_SUBLAYER, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x02);
DEFINE_GUID(WALK_LOW_SUBLAYER, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x03);
DEFINE_GUID(WALK_HIGH_CALLOUT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x04);
DEFINE_GUID(WALK_MID_CALLOUT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x05);
DEFINE_GUID(WALK_LOW_CALLOUT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x06);
DEFINE_GUID(WALK_CTX_LISTEN, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x07);
DEFINE_GUID(WALK_CTX_ACCEPT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x08);
DEFINE_GUID(WALK_CTX_ASSIGN, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x09);
DEFINE_GUID(WALK_CTX_CONNECT_REDIRECT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0a);
DEFINE_GUID(WALK_CTX_BIND_REDIRECT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0b);
DEFINE_GUID(WALK_CTX_UDP_CONNECT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0c);
DEFINE_GUID(WALK_CTX_UDP_ACCEPT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0d);
DEFINE_GUID(WALK_CTX_REDIRECTED, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0e);
DEFINE_GUID(WALK_CTX_BIND_ASSIGN, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x10);
DEFINE_GUID(WALK_CTX_OTHER_CONNECT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x11);
DEFINE_GUID(WALK_CTX_REDIRECT_ACCEPT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x12);
DEFINE_GUID(WALK_CTX_OTHER_ACCEPT, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x13);
DEFINE_GUID(WALK_PROVIDER, 0x7d1e3b52, 0x40a9, 0x4c61, 0x9e, 0x2b, 0x11, 0x5f, 0x83, 0xc4, 0x6a, 0x0f);

C_ASSERT(WFPWALK_LAYER_TCP_RECV_ACCEPT == FWPS_LAYER_ALE_AUTH_RECV_ACCEPT_V4);
C_ASSERT(WFPWALK_LAYER_RESOURCE_ASSIGNMENT == FWPS_LAYER_ALE_RESOURCE_ASSIGNMENT_V4);
C_ASSERT(WFPWALK_LAYER_LISTEN == FWPS_LAYER_ALE_AUTH_LISTEN_V4);
C_ASSERT(WFPWALK_LAYER_CONNECT == FWPS_LAYER_ALE_AUTH_CONNECT_V4);

static KMT_MESSAGE_HANDLER TestMessageHandler;

static HANDLE EngineHandle;
static UINT32 CalloutIds[15];
static HANDLE RedirectHandle;
/* A second redirect handle that redirects nothing: what the state says to another redirector */
static HANDLE OtherRedirectHandle;
/* The redirect context applied in this case, NULL = none */
static PVOID AppliedContext;
/* WFPWALK_CASE_WRITE_PENDED: the filter and process of the pended classify */
static UINT64 PendedFilterId;
static UINT64 PendedProcessId;
static UINT64 HardBlockId;
static volatile LONG Case;
static volatile LONG TargetPid; /* WFPWALK_CASE_WRITE_OTHER*: the second process */
static volatile LONG Pended;    /* the high callout pended once for this connection */

static KSPIN_LOCK TraceLock;
static WFPWALK_TRACE Trace;

/* What the worker completes */
static HANDLE PendedOperation;
static HANDLE LowerOperation;   /* if mid could pend the operation too */
static UINT64 PendedClassify;
static PETHREAD Worker;
static KEVENT WorkerWake;
static volatile LONG WorkerStop;
static volatile LONG WorkPending;

static
VOID
Record(
    _In_ ULONG Which,
    _In_ ULONG LayerId,
    _In_ ULONG Flags,
    _In_ ULONG Result,
    _In_ NTSTATUS Status)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&TraceLock, &OldIrql);
    if (Trace.Count < WFPWALK_MAX_EVENTS)
    {
        Trace.Events[Trace.Count].Which = Which;
        Trace.Events[Trace.Count].LayerId = LayerId;
        Trace.Events[Trace.Count].Flags = Flags;
        Trace.Events[Trace.Count].Reauthorize = (Flags & FWP_CONDITION_FLAG_IS_REAUTHORIZE) != 0;
        Trace.Events[Trace.Count].Result = Result;
        Trace.Events[Trace.Count].Status = Status;
        Trace.Count++;
    }
    KeReleaseSpinLock(&TraceLock, OldIrql);
}

static
ULONG
Flags(
    _In_ const FWPS_INCOMING_VALUES0 *In)
{
    if (FWPS_FIELD_ALE_AUTH_CONNECT_V4_FLAGS >= In->valueCount ||
        In->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_FLAGS].value.type != FWP_UINT32)
    {
        return 0;
    }
    return In->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_FLAGS].value.uint32;
}

static
VOID
NTAPI
WorkerRoutine(
    _In_ PVOID Context)
{
    LARGE_INTEGER Delay;
    FWPS_CLASSIFY_OUT0 Out;

    UNREFERENCED_PARAMETER(Context);

    for (;;)
    {
        KeWaitForSingleObject(&WorkerWake, Executive, KernelMode, FALSE, NULL);
        if (WorkerStop)
        {
            break;
        }
        if (!InterlockedExchange(&WorkPending, 0))
        {
            continue;
        }
        Delay.QuadPart = -300 * 10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        if (Case == WFPWALK_CASE_UNREGISTER_HIGH)
        {
            NTSTATUS Status = FwpsCalloutUnregisterById0(CalloutIds[0]);

            /* Does unregistering the callout end its pend (flags 0x2 with the unregister status),
               or does the connection wait for the late completion (flags 0x3) */
            Record(WFPWALK_COMPLETION, 0, 2, 0, Status);
            if (NT_SUCCESS(Status))
            {
                CalloutIds[0] = 0;
            }
            Delay.QuadPart = -5000 * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            Record(WFPWALK_COMPLETION, 0, 3, 0, STATUS_SUCCESS);
            FwpsCompleteOperation0(PendedOperation, NULL);
        }
        else if (Case != WFPWALK_CASE_CLASSIFY && Case != WFPWALK_CASE_REDIRECT_PEND &&
                 Case != WFPWALK_CASE_REDIRECT_PEND_BLOCK && Case != WFPWALK_CASE_REDIRECT_HARD_BLOCK &&
                 Case != WFPWALK_CASE_BIND_PEND && Case != WFPWALK_CASE_WRITE_PENDED)
        {
            Record(WFPWALK_COMPLETION, 0, 0, 0, STATUS_SUCCESS);
            FwpsCompleteOperation0(PendedOperation, NULL);
            if (LowerOperation != NULL && Case == WFPWALK_CASE_UNREGISTER_MID)
            {
                NTSTATUS Status;

                /* Does unregistering the callout end its pend (a completion line with flags 0x2
                   and the unregister status), or does the connection wait for it */
                Delay.QuadPart = -300 * 10000LL;
                KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                Status = FwpsCalloutUnregisterById0(CalloutIds[1]);
                Record(WFPWALK_COMPLETION, 0, 2, 0, Status);
                if (NT_SUCCESS(Status))
                {
                    CalloutIds[1] = 0;
                }
                Delay.QuadPart = -5000 * 10000LL;
                KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                Record(WFPWALK_COMPLETION, 0, 3, 0, STATUS_SUCCESS);
            }
            if (LowerOperation != NULL)
            {
                if (Case == WFPWALK_CASE_TWO_PENDS)
                {
                    /* Does the connection wait for this one too */
                    Delay.QuadPart = -1500 * 10000LL;
                    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                    Record(WFPWALK_COMPLETION, 0, 1, 0, STATUS_SUCCESS);
                }
                FwpsCompleteOperation0(LowerOperation, NULL);
                LowerOperation = NULL;
            }
        }
        else
        {
            RtlZeroMemory(&Out, sizeof(Out));
            if (Case == WFPWALK_CASE_WRITE_PENDED)
            {
                PVOID Writable = NULL;
                ULONG Applied = 0;
                NTSTATUS WriteStatus;

                /* The redirect, from here after the pend */
                WriteStatus = FwpsAcquireWritableLayerDataPointer0(PendedClassify, PendedFilterId, 0, &Writable, &Out);
                if (NT_SUCCESS(WriteStatus) && Writable != NULL)
                {
                    FWPS_CONNECT_REQUEST0 *Request = Writable;

                    ((SOCKADDR_IN *)&Request->remoteAddressAndPort)->sin_port = RtlUshortByteSwap(WFPWALK_REDIRECT_PORT);
                    Request->localRedirectHandle = RedirectHandle;
                    Request->localRedirectTargetPID = (DWORD)PendedProcessId;
                    FwpsApplyModifiedLayerData0(PendedClassify, Writable, 0);
                    Applied = 1;
                }
                Record(WFPWALK_CONTEXT, FWPS_LAYER_ALE_CONNECT_REDIRECT_V4, Applied, WFPWALK_RESULT_WRITABLE,
                       WriteStatus);
            }
            Out.actionType = Case == WFPWALK_CASE_REDIRECT_PEND_BLOCK ? FWP_ACTION_BLOCK : FWP_ACTION_PERMIT;
            Out.rights = Case == WFPWALK_CASE_WRITE_PENDED ? 0 : FWPS_RIGHT_ACTION_WRITE;
            Record(WFPWALK_COMPLETION, 0, 0, Out.actionType, STATUS_SUCCESS);
            FwpsCompleteClassify0(PendedClassify, 0, &Out);
            FwpsReleaseClassifyHandle0(PendedClassify);
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
NTAPI
HighClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    ULONG Field = Flags(In);
    NTSTATUS Status;
    HANDLE Operation = NULL;
    UINT64 Handle = 0;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(FlowContext);

    /* Called again (reauthorized, or classified again after the completion), or a redirect
       case: permit */
    if (Case >= WFPWALK_FIRST_REDIRECT_CASE || InterlockedCompareExchange(&Pended, 1, 0) != 0)
    {
        Out->actionType = FWP_ACTION_PERMIT;
        Record(WFPWALK_HIGH, In->layerId, Field, FWP_ACTION_PERMIT, STATUS_SUCCESS);
        return;
    }

    if (Case != WFPWALK_CASE_CLASSIFY)
    {
        Status = (Meta->currentMetadataValues & FWPS_METADATA_FIELD_COMPLETION_HANDLE) ?
                 FwpsPendOperation0(Meta->completionHandle, &Operation) : STATUS_NOT_FOUND;
        PendedOperation = Operation;
    }
    else
    {
        Status = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
        Record(WFPWALK_HIGH, In->layerId, ClassifyContext != NULL, WFPWALK_RESULT_ACQUIRE, Status);
        if (NT_SUCCESS(Status))
        {
            Status = FwpsPendClassify0(Handle, Filter->filterId, 0, Out);
            if (!NT_SUCCESS(Status))
            {
                FwpsReleaseClassifyHandle0(Handle);
            }
        }
        PendedClassify = Handle;
    }
    if (!NT_SUCCESS(Status))
    {
        Out->actionType = FWP_ACTION_PERMIT;
        Record(WFPWALK_HIGH, In->layerId, Field, FWP_ACTION_PERMIT, Status);
        return;
    }
    Out->actionType = FWP_ACTION_BLOCK;
    Out->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
    Record(WFPWALK_HIGH, In->layerId, Field, WFPWALK_RESULT_PENDED, Status);
    InterlockedExchange(&WorkPending, 1);
    KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
}

static
VOID
Recorder(
    _In_ ULONG Which,
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    Out->actionType = FWP_ACTION_PERMIT;
    Record(Which, In->layerId, Flags(In), FWP_ACTION_PERMIT, STATUS_SUCCESS);
}

static
VOID
NTAPI
MidClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    HANDLE Operation = NULL;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    if ((Case == WFPWALK_CASE_LOWER || Case == WFPWALK_CASE_TWO_PENDS || Case == WFPWALK_CASE_UNREGISTER_MID) &&
        !(Flags(In) & FWP_CONDITION_FLAG_IS_REAUTHORIZE))
    {
        /* Below a pended operation: may it be pended again */
        Status = (Meta->currentMetadataValues & FWPS_METADATA_FIELD_COMPLETION_HANDLE) ?
                 FwpsPendOperation0(Meta->completionHandle, &Operation) : STATUS_NOT_FOUND;
        if (NT_SUCCESS(Status))
        {
            LowerOperation = Operation;
        }
        Record(WFPWALK_MID, In->layerId, Flags(In), WFPWALK_RESULT_LOWER_PEND, Status);
    }
    Recorder(WFPWALK_MID, In, Out);
}

static
VOID
NTAPI
LowClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UNREFERENCED_PARAMETER(Meta);
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    if (Case == WFPWALK_CASE_LOWER && !(Flags(In) & FWP_CONDITION_FLAG_IS_REAUTHORIZE))
    {
        /* Below a pended operation: is a BLOCK of the first classification kept */
        Out->actionType = FWP_ACTION_BLOCK;
        Record(WFPWALK_LOW, In->layerId, Flags(In), FWP_ACTION_BLOCK, STATUS_SUCCESS);
        return;
    }
    Recorder(WFPWALK_LOW, In, Out);
}

/* Whether the connection is redirected, as the metadata of this classification tells */
static
VOID
RecordRedirectState(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta)
{
    HANDLE Records = NULL;
    PVOID Context = NULL;
    FWPS_CONNECTION_REDIRECT_STATE State = FWPS_CONNECTION_NOT_REDIRECTED;

    if ((Meta->currentMetadataValues & FWPS_METADATA_FIELD_REDIRECT_RECORD_HANDLE) != 0)
    {
        Records = Meta->redirectRecords;
    }
    if (Records != NULL && RedirectHandle != NULL)
    {
        State = FwpsQueryConnectionRedirectState0(Records, RedirectHandle, &Context);
    }
    Record(WFPWALK_CONTEXT, In->layerId, (ULONG)State, WFPWALK_RESULT_STATE, Records != NULL);
    if (Records != NULL && OtherRedirectHandle != NULL)
    {
        PVOID OtherContext = NULL;
        FWPS_CONNECTION_REDIRECT_STATE OtherState;

        OtherState = FwpsQueryConnectionRedirectState0(Records, OtherRedirectHandle, &OtherContext);
        Record(WFPWALK_CONTEXT, In->layerId, (ULONG)OtherState, WFPWALK_RESULT_STATE_OTHER,
               (Context != NULL ? 1 : 0) | (Context != NULL && Context == AppliedContext ? 2 : 0));
    }
}

/* Inspection at another ALE layer of the same connection: whether a classify context is given */
static
VOID
NTAPI
ContextClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UINT64 Handle;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(FlowContext);
    Out->actionType = FWP_ACTION_CONTINUE;
    Record(WFPWALK_CONTEXT, In->layerId, ClassifyContext != NULL, WFPWALK_RESULT_CONTEXT, STATUS_SUCCESS);
    if (WFPWALK_IS_WRITE_CASE(Case))
    {
        if (In->layerId == FWPS_LAYER_ALE_AUTH_CONNECT_V4)
        {
            Record(WFPWALK_CONTEXT, In->layerId,
                   In->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_REMOTE_PORT].value.uint16,
                   WFPWALK_RESULT_PORT, STATUS_SUCCESS);
        }
        else if (In->layerId == FWPS_LAYER_ALE_AUTH_RECV_ACCEPT_V4)
        {
            Record(WFPWALK_CONTEXT, In->layerId,
                   In->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_IP_LOCAL_PORT].value.uint16,
                   WFPWALK_RESULT_PORT, STATUS_SUCCESS);
        }
        RecordRedirectState(In, Meta);
    }
    /* The redirect cases, once per connection: block, or pend the classify */
    if (Case >= WFPWALK_FIRST_REDIRECT_CASE &&
        ((In->layerId == FWPS_LAYER_ALE_CONNECT_REDIRECT_V4 && Case != WFPWALK_CASE_BIND_BLOCK &&
          Case != WFPWALK_CASE_BIND_PEND) ||
         (In->layerId == FWPS_LAYER_ALE_BIND_REDIRECT_V4 &&
          (Case == WFPWALK_CASE_BIND_BLOCK || Case == WFPWALK_CASE_BIND_PEND))) &&
        InterlockedCompareExchange(&Pended, 1, 0) == 0)
    {
        if (WFPWALK_IS_WRITE_CASE(Case) || Case == WFPWALK_CASE_REDIRECT_HARD_BLOCK)
        {
            Record(WFPWALK_CONTEXT, In->layerId, Out->rights, WFPWALK_RESULT_RIGHTS, STATUS_SUCCESS);
        }
        if (WFPWALK_IS_WRITE_CASE(Case) && Case != WFPWALK_CASE_WRITE_PENDED)
        {
            PVOID Writable = NULL;
            ULONG Applied = 0;

            /* Send the connection to the second listener, marked with this driver's redirect
               handle */
            Status = ClassifyContext != NULL ? FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle) :
                     STATUS_FWP_NULL_POINTER;
            if (NT_SUCCESS(Status))
            {
                Status = FwpsAcquireWritableLayerDataPointer0(Handle, Filter->filterId, 0, &Writable, Out);
                if (NT_SUCCESS(Status) && Writable != NULL)
                {
                    FWPS_CONNECT_REQUEST0 *Request = Writable;

                    if (Case != WFPWALK_CASE_WRITE_SAME)
                    {
                        ((SOCKADDR_IN *)&Request->remoteAddressAndPort)->sin_port =
                            RtlUshortByteSwap(Case == WFPWALK_CASE_WRITE_OTHER ? WFPWALK_OTHER_PORT :
                                              WFPWALK_REDIRECT_PORT);
                    }
                    if (Case != WFPWALK_CASE_WRITE_SAME && Case != WFPWALK_CASE_WRITE_NO_HANDLE)
                    {
                        Request->localRedirectHandle = RedirectHandle;
                    }
                    if ((Case == WFPWALK_CASE_WRITE_PID || Case == WFPWALK_CASE_WRITE_NO_RIGHT ||
                         Case == WFPWALK_CASE_WRITE_PID_CONTEXT) &&
                        (Meta->currentMetadataValues & FWPS_METADATA_FIELD_PROCESS_ID) != 0)
                    {
                        Request->localRedirectTargetPID = (DWORD)Meta->processId;
                    }
                    if (Case == WFPWALK_CASE_WRITE_OTHER || Case == WFPWALK_CASE_WRITE_OTHER_PARENT)
                    {
                        Request->localRedirectTargetPID = (DWORD)TargetPid;
                    }
                    if (Case == WFPWALK_CASE_WRITE_CONTEXT || Case == WFPWALK_CASE_WRITE_PID_CONTEXT)
                    {
                        /* Owned by WFP once applied */
                        PVOID RedirectContext = ExAllocatePoolWithTag(NonPagedPoolNx, 16, 'kWfW');

                        if (RedirectContext != NULL)
                        {
                            RtlZeroMemory(RedirectContext, 16);
                            Request->localRedirectContext = RedirectContext;
                            AppliedContext = RedirectContext;
                            Request->localRedirectContextSize = 16;
                        }
                    }
                    FwpsApplyModifiedLayerData0(Handle, Writable, 0);
                    Applied = 1;
                }
                FwpsReleaseClassifyHandle0(Handle);
            }
            Record(WFPWALK_CONTEXT, In->layerId, Applied, WFPWALK_RESULT_WRITABLE, Status);
            Out->actionType = FWP_ACTION_PERMIT;
            Out->rights &= ~FWPS_RIGHT_ACTION_WRITE;
            return;
        }
        if (Case == WFPWALK_CASE_REDIRECT_BLOCK || Case == WFPWALK_CASE_BIND_BLOCK)
        {
            Out->actionType = FWP_ACTION_BLOCK;
            Out->rights &= ~FWPS_RIGHT_ACTION_WRITE;
            Record(WFPWALK_CONTEXT, In->layerId, FWP_ACTION_BLOCK, WFPWALK_RESULT_REDIRECT, STATUS_SUCCESS);
            return;
        }
        Status = ClassifyContext != NULL ? FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle) :
                 STATUS_FWP_NULL_POINTER;
        if (NT_SUCCESS(Status))
        {
            Status = FwpsPendClassify0(Handle, Filter->filterId, 0, Out);
            if (!NT_SUCCESS(Status))
            {
                FwpsReleaseClassifyHandle0(Handle);
            }
        }
        if (NT_SUCCESS(Status))
        {
            PendedClassify = Handle;
            PendedFilterId = Filter->filterId;
            PendedProcessId = (Meta->currentMetadataValues & FWPS_METADATA_FIELD_PROCESS_ID) != 0 ?
                              Meta->processId : 0;
            Out->actionType = FWP_ACTION_BLOCK;
            Out->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
            Record(WFPWALK_CONTEXT, In->layerId, 0, WFPWALK_RESULT_REDIRECT, Status);
            InterlockedExchange(&WorkPending, 1);
            KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
        }
        else
        {
            Record(WFPWALK_CONTEXT, In->layerId, FWP_ACTION_CONTINUE, WFPWALK_RESULT_REDIRECT, Status);
        }
        return;
    }
    if (ClassifyContext != NULL)
    {
        /* Given a context, can a classify handle be taken from it */
        Status = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
        Record(WFPWALK_CONTEXT, In->layerId, 1, WFPWALK_RESULT_ACQUIRE, Status);
        if (NT_SUCCESS(Status))
        {
            FwpsReleaseClassifyHandle0(Handle);
        }
    }
}

static
NTSTATUS
NTAPI
CalloutNotify(
    _In_ FWPS_CALLOUT_NOTIFY_TYPE NotifyType,
    _In_ const GUID *FilterKey,
    _Inout_ FWPS_FILTER3 *Filter)
{
    UNREFERENCED_PARAMETER(NotifyType);
    UNREFERENCED_PARAMETER(FilterKey);
    UNREFERENCED_PARAMETER(Filter);
    return STATUS_SUCCESS;
}

static
NTSTATUS
AddLevel(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ const GUID *SubLayerKey,
    _In_ UINT16 Weight,
    _In_ const GUID *CalloutKey,
    _In_ FWPS_CALLOUT_CLASSIFY_FN3 Classify,
    _Out_ PUINT32 CalloutId)
{
    FWPM_SUBLAYER0 SubLayer;
    FWPS_CALLOUT3 Callout;
    FWPM_CALLOUT0 Management;
    FWPM_FILTER_CONDITION0 Conditions[2];
    FWPM_FILTER0 Filter;
    NTSTATUS Status;

    RtlZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = *SubLayerKey;
    SubLayer.displayData.name = L"LiberNT WFP walk probe sublayer";
    SubLayer.weight = Weight;
    Status = FwpmSubLayerAdd0(EngineHandle, &SubLayer, NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlZeroMemory(&Callout, sizeof(Callout));
    Callout.calloutKey = *CalloutKey;
    Callout.classifyFn = Classify;
    Callout.notifyFn = CalloutNotify;
    Status = FwpsCalloutRegister3(DeviceObject, &Callout, CalloutId);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    RtlZeroMemory(&Management, sizeof(Management));
    Management.calloutKey = *CalloutKey;
    Management.displayData.name = L"LiberNT WFP walk probe callout";
    Management.applicableLayer = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Status = FwpmCalloutAdd0(EngineHandle, &Management, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.layerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Filter.subLayerKey = *SubLayerKey;
    Filter.displayData.name = L"LiberNT WFP walk probe filter";
    Filter.action.type = FWP_ACTION_CALLOUT_TERMINATING;
    Filter.action.calloutKey = *CalloutKey;
    Filter.flags = FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED;
    Filter.weight.type = FWP_EMPTY;
    Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT8;
    Conditions[0].conditionValue.uint8 = IPPROTO_TCP;
    Conditions[1].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT16;
    Conditions[1].conditionValue.uint16 = WFPWALK_SERVER_PORT;
    Filter.numFilterConditions = 2;
    Filter.filterCondition = Conditions;
    return FwpmFilterAdd0(EngineHandle, &Filter, NULL, NULL);
}

static
NTSTATUS
AddContextProbe(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ const GUID *LayerKey,
    _In_ const GUID *CalloutKey,
    _In_ UINT8 Protocol,
    _In_ BOOLEAN RemotePort,
    _Out_ PUINT32 CalloutId)
{
    FWPS_CALLOUT3 Callout;
    FWPM_CALLOUT0 Management;
    FWPM_FILTER_CONDITION0 Conditions[2];
    FWPM_FILTER0 Filter;
    NTSTATUS Status;

    RtlZeroMemory(&Callout, sizeof(Callout));
    Callout.calloutKey = *CalloutKey;
    Callout.classifyFn = ContextClassify;
    Callout.notifyFn = CalloutNotify;
    Status = FwpsCalloutRegister3(DeviceObject, &Callout, CalloutId);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    RtlZeroMemory(&Management, sizeof(Management));
    Management.calloutKey = *CalloutKey;
    Management.displayData.name = L"LiberNT WFP walk probe context callout";
    Management.applicableLayer = *LayerKey;
    Status = FwpmCalloutAdd0(EngineHandle, &Management, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.layerKey = *LayerKey;
    Filter.subLayerKey = WALK_LOW_SUBLAYER;
    Filter.displayData.name = L"LiberNT WFP walk probe context filter";
    Filter.action.type = FWP_ACTION_CALLOUT_INSPECTION;
    Filter.action.calloutKey = *CalloutKey;
    Filter.weight.type = FWP_EMPTY;
    /* ALE_AUTH_LISTEN has no protocol field: a listen is TCP. At BIND_REDIRECT the local port is
       the one the client binds to */
    Conditions[0].fieldKey = RemotePort ? FWPM_CONDITION_IP_REMOTE_PORT : FWPM_CONDITION_IP_LOCAL_PORT;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT16;
    Conditions[0].conditionValue.uint16 = Protocol == IPPROTO_UDP ? WFPWALK_UDP_PORT :
                                          (IsEqualGUID(CalloutKey, &WALK_CTX_REDIRECTED) ||
                                           IsEqualGUID(CalloutKey, &WALK_CTX_REDIRECT_ACCEPT)) ? WFPWALK_REDIRECT_PORT :
                                          (IsEqualGUID(CalloutKey, &WALK_CTX_OTHER_CONNECT) ||
                                           IsEqualGUID(CalloutKey, &WALK_CTX_OTHER_ACCEPT)) ? WFPWALK_OTHER_PORT :
                                          (IsEqualGUID(LayerKey, &FWPM_LAYER_ALE_BIND_REDIRECT_V4) ||
                                           IsEqualGUID(CalloutKey, &WALK_CTX_BIND_ASSIGN)) ?
                                          WFPWALK_BIND_PORT : WFPWALK_SERVER_PORT;
    Conditions[1].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT8;
    Conditions[1].conditionValue.uint8 = Protocol;
    Filter.numFilterConditions = Protocol != 0 ? 2 : 1;
    Filter.filterCondition = Conditions;
    Status = FwpmFilterAdd0(EngineHandle, &Filter, NULL, NULL);
    if (NT_SUCCESS(Status) && Conditions[0].conditionValue.uint16 == WFPWALK_BIND_PORT)
    {
        /* The bind pend case binds to its own port */
        Conditions[0].conditionValue.uint16 = WFPWALK_BIND_PEND_PORT;
        Status = FwpmFilterAdd0(EngineHandle, &Filter, NULL, NULL);
    }
    return Status;
}

/* WFPWALK_CASE_REDIRECT_HARD_BLOCK: a BLOCK that clears the action right, at connect redirect in
   the highest sublayer (the probe callout is in the lowest) */
static
NTSTATUS
AddHardBlock(VOID)
{
    FWPM_FILTER_CONDITION0 Conditions[2];
    FWPM_FILTER0 Filter;

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.layerKey = FWPM_LAYER_ALE_CONNECT_REDIRECT_V4;
    Filter.subLayerKey = WALK_HIGH_SUBLAYER;
    Filter.displayData.name = L"LiberNT WFP walk hard block";
    Filter.action.type = FWP_ACTION_BLOCK;
    Filter.flags = FWPM_FILTER_FLAG_CLEAR_ACTION_RIGHT;
    Filter.weight.type = FWP_EMPTY;
    Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT8;
    Conditions[0].conditionValue.uint8 = IPPROTO_TCP;
    Conditions[1].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT16;
    Conditions[1].conditionValue.uint16 = WFPWALK_SERVER_PORT;
    Filter.numFilterConditions = 2;
    Filter.filterCondition = Conditions;
    return FwpmFilterAdd0(EngineHandle, &Filter, NULL, &HardBlockId);
}

static
VOID
TestSetup(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    FWPM_SESSION0 Session;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Thread;
    NTSTATUS Status;

    KeInitializeSpinLock(&TraceLock);
    KeInitializeEvent(&WorkerWake, SynchronizationEvent, FALSE);
    WorkerStop = 0;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, WorkerRoutine, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Worker, NULL);
        ZwClose(Thread);
    }

    ok_eq_hex(FwpsRedirectHandleCreate0(&WALK_PROVIDER, 0, &RedirectHandle), STATUS_SUCCESS);
    ok_eq_hex(FwpsRedirectHandleCreate0(&WALK_PROVIDER, 0, &OtherRedirectHandle), STATUS_SUCCESS);

    RtlZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    Status = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        EngineHandle = NULL;
        return;
    }
    ok_eq_hex(FwpmTransactionBegin0(EngineHandle, 0), STATUS_SUCCESS);
    ok_eq_hex(AddLevel(DeviceObject, &WALK_HIGH_SUBLAYER, 0x7300, &WALK_HIGH_CALLOUT, HighClassify, &CalloutIds[0]), STATUS_SUCCESS);
    ok_eq_hex(AddLevel(DeviceObject, &WALK_MID_SUBLAYER, 0x7200, &WALK_MID_CALLOUT, MidClassify, &CalloutIds[1]), STATUS_SUCCESS);
    ok_eq_hex(AddLevel(DeviceObject, &WALK_LOW_SUBLAYER, 0x7100, &WALK_LOW_CALLOUT, LowClassify, &CalloutIds[2]), STATUS_SUCCESS);
    /* The server side of the same connection, at the layers that take a local port */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_LISTEN_V4, &WALK_CTX_LISTEN, 0, FALSE, &CalloutIds[3]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &WALK_CTX_ACCEPT, IPPROTO_TCP, FALSE, &CalloutIds[4]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_RESOURCE_ASSIGNMENT_V4, &WALK_CTX_ASSIGN, IPPROTO_TCP, FALSE, &CalloutIds[5]), STATUS_SUCCESS);
    /* The redirect layers: the client's connect, and the server's bind */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_CONNECT_REDIRECT_V4, &WALK_CTX_CONNECT_REDIRECT, IPPROTO_TCP, TRUE, &CalloutIds[6]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_BIND_REDIRECT_V4, &WALK_CTX_BIND_REDIRECT, 0, FALSE, &CalloutIds[7]), STATUS_SUCCESS);
    /* A datagram sent from one socket to another */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, &WALK_CTX_UDP_CONNECT, IPPROTO_UDP, TRUE, &CalloutIds[8]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &WALK_CTX_UDP_ACCEPT, IPPROTO_UDP, FALSE, &CalloutIds[9]), STATUS_SUCCESS);
    /* A connection redirected to the second listener, at ALE_AUTH_CONNECT */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, &WALK_CTX_REDIRECTED, IPPROTO_TCP, TRUE, &CalloutIds[10]), STATUS_SUCCESS);
    /* The client's bind to its fixed port, at resource assignment: in which order with bind
       redirect */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_RESOURCE_ASSIGNMENT_V4, &WALK_CTX_BIND_ASSIGN, IPPROTO_TCP, FALSE, &CalloutIds[11]), STATUS_SUCCESS);
    /* Where a redirected connection goes: ALE_AUTH_CONNECT to the second process's port, and the
       accept at the second listener and at the second process */
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, &WALK_CTX_OTHER_CONNECT, IPPROTO_TCP, TRUE, &CalloutIds[12]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &WALK_CTX_REDIRECT_ACCEPT, IPPROTO_TCP, FALSE, &CalloutIds[13]), STATUS_SUCCESS);
    ok_eq_hex(AddContextProbe(DeviceObject, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &WALK_CTX_OTHER_ACCEPT, IPPROTO_TCP, FALSE, &CalloutIds[14]), STATUS_SUCCESS);
    ok_eq_hex(FwpmTransactionCommit0(EngineHandle), STATUS_SUCCESS);
}

static
VOID
TestTeardown(VOID)
{
    ULONG Index;

    if (EngineHandle != NULL)
    {
        ok_eq_hex(FwpmEngineClose0(EngineHandle), STATUS_SUCCESS);
        EngineHandle = NULL;
        HardBlockId = 0;
        for (Index = 0; Index < RTL_NUMBER_OF(CalloutIds); Index++)
        {
            if (CalloutIds[Index] != 0)
            {
                ok_eq_hex(FwpsCalloutUnregisterById0(CalloutIds[Index]), STATUS_SUCCESS);
                CalloutIds[Index] = 0;
            }
        }
    }
    if (RedirectHandle != NULL)
    {
        FwpsRedirectHandleDestroy0(RedirectHandle);
        RedirectHandle = NULL;
    }
    if (OtherRedirectHandle != NULL)
    {
        FwpsRedirectHandleDestroy0(OtherRedirectHandle);
        OtherRedirectHandle = NULL;
    }
    if (Worker != NULL)
    {
        WorkerStop = 1;
        KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Worker, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Worker);
        Worker = NULL;
    }
}

NTSTATUS
TestEntry(
    IN PDRIVER_OBJECT DriverObject,
    IN PCUNICODE_STRING RegistryPath,
    OUT PCWSTR *DeviceName,
    IN OUT INT *Flags)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);
    UNREFERENCED_PARAMETER(RegistryPath);
    UNREFERENCED_PARAMETER(Flags);

    *DeviceName = L"WfpWalk";
    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);
    return STATUS_SUCCESS;
}

VOID
TestUnload(
    IN PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    TestTeardown();
}

static
NTSTATUS
TestMessageHandler(
    IN PDEVICE_OBJECT DeviceObject,
    IN ULONG ControlCode,
    IN PVOID Buffer OPTIONAL,
    IN SIZE_T InLength,
    IN OUT PSIZE_T OutLength)
{
    KIRQL OldIrql;

    switch (ControlCode)
    {
        case IOCTL_WFPWALK_SETUP:
            TestSetup(DeviceObject);
            break;
        case IOCTL_WFPWALK_CASE:
            if (Buffer == NULL || InLength < sizeof(ULONG))
            {
                return STATUS_INVALID_PARAMETER;
            }
            KeAcquireSpinLock(&TraceLock, &OldIrql);
            Trace.Count = 0;
            KeReleaseSpinLock(&TraceLock, OldIrql);
            Pended = 0;
            InterlockedExchange(&TargetPid, InLength >= 2 * sizeof(ULONG) ? (LONG)((PULONG)Buffer)[1] : 0);
            InterlockedExchange(&Case, (LONG)*(PULONG)Buffer);
            AppliedContext = NULL;
            if (HardBlockId != 0)
            {
                ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, HardBlockId), STATUS_SUCCESS);
                HardBlockId = 0;
            }
            if ((Case == WFPWALK_CASE_REDIRECT_HARD_BLOCK || Case == WFPWALK_CASE_WRITE_NO_RIGHT) &&
                EngineHandle != NULL)
            {
                Record(WFPWALK_CONTEXT, FWPS_LAYER_ALE_CONNECT_REDIRECT_V4, 0, WFPWALK_RESULT_HARD_BLOCK,
                       AddHardBlock());
            }
            break;
        case IOCTL_WFPWALK_TRACE:
            if (Buffer == NULL || *OutLength < sizeof(WFPWALK_TRACE))
            {
                return STATUS_BUFFER_TOO_SMALL;
            }
            KeAcquireSpinLock(&TraceLock, &OldIrql);
            RtlCopyMemory(Buffer, &Trace, sizeof(Trace));
            KeReleaseSpinLock(&TraceLock, OldIrql);
            *OutLength = sizeof(WFPWALK_TRACE);
            break;
        case IOCTL_WFPWALK_TEARDOWN:
            TestTeardown();
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}
