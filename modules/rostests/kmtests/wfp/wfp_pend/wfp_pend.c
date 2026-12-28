/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform pended classification test (callout driver)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <ndis.h>
#include <initguid.h>
#include <fwpsk.h>
#include <fwpmk.h>

#define NDEBUG
#include <debug.h>

#include "wfp_pend.h"

DEFINE_GUID(PEND_SUBLAYER, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x01);
DEFINE_GUID(PEND_CONNECT_CALLOUT, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x02);
DEFINE_GUID(PEND_ACCEPT_CALLOUT, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x03);
DEFINE_GUID(PEND_PROBE_CALLOUT, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x04);
DEFINE_GUID(PEND_LOW_SUBLAYER, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x05);
DEFINE_GUID(PEND_HIGH_SUBLAYER, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x06);
/* The Windows Firewall sublayer: the engine treats its filters as the firewall policy */
/* Above the firewall policy sublayer, which the firewall service adds at 0x8000 */
DEFINE_GUID(PEND_TOP_SUBLAYER, 0x4f2a8d61, 0x93c1, 0x4b7e, 0xa5, 0x20, 0x6e, 0x3d, 0x18, 0xb4, 0x7c, 0x07);
DEFINE_GUID(PEND_POLICY_SUBLAYER, 0xb3cdd441, 0xaf90, 0x41ba, 0xa7, 0x45, 0x7c, 0x60, 0x08, 0xff, 0x23, 0x01);

static KMT_MESSAGE_HANDLER TestMessageHandler;

static HANDLE EngineHandle;
static UINT32 ConnectCalloutId, AcceptCalloutId, ProbeCalloutId;
static UINT64 BlockFilterId, PermitFilterId, PolicyFilterId;
static UINT64 FilterWeight;     /* the weight of the next filter added, 0 = FWP_EMPTY */
static BOOLEAN FlagsAllSet;     /* the next filter's flags must all be set, not none of them */
static volatile LONG Mode;

/* What the callouts saw for the connection of the current mode */
static volatile LONG Classifies, Reauthorizations, MissingCompletionHandle;
static NTSTATUS AcquireStatus, PendStatus, BogusOperationStatus, BogusClassifyStatus;
static NTSTATUS NullOutStatus, ProbeAcquireStatus;
static volatile LONG InReauth;
static UINT64 PendedClassify;
static UINT64 PendedFilterId;
static HANDLE PendedOperation;
static UINT64 LastHandle;
static UINT64 LateHandle, LateFilterId;
static NTSTATUS LateStatus;

/* The worker completes a pended context after a delay, as a real callout would after asking
   its user-mode service */
static PETHREAD Worker;
static KEVENT WorkerWake;
static volatile LONG WorkerStop;
static volatile LONG WorkPending;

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

        /* Long enough that the waiting side attached, except where the test wants it early */
        Delay.QuadPart = (Mode == WFPPEND_MODE_RELEASE_FIRST || Mode == WFPPEND_MODE_REPEND_ALWAYS) ?
                         -10 * 10000LL : -300 * 10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);

        switch (Mode)
        {
            case WFPPEND_MODE_CLASSIFY_PERMIT:
            case WFPPEND_MODE_CLASSIFY_BLOCK:
            case WFPPEND_MODE_INBOUND_CLASSIFY:
            case WFPPEND_MODE_UDP:
            case WFPPEND_MODE_PEND_POLICY:
                RtlZeroMemory(&Out, sizeof(Out));
                Out.actionType = (Mode == WFPPEND_MODE_CLASSIFY_BLOCK) ? FWP_ACTION_BLOCK : FWP_ACTION_PERMIT;
                Out.rights = (Mode == WFPPEND_MODE_CLASSIFY_BLOCK) ? 0 : FWPS_RIGHT_ACTION_WRITE;
                FwpsCompleteClassify0(PendedClassify, 0, &Out);
                FwpsReleaseClassifyHandle0(PendedClassify);
                break;

            case WFPPEND_MODE_RELEASE_FIRST:
                /* The handle was released when pending: only the completion is left */
                RtlZeroMemory(&Out, sizeof(Out));
                Out.actionType = FWP_ACTION_PERMIT;
                Out.rights = FWPS_RIGHT_ACTION_WRITE;
                FwpsCompleteClassify0(PendedClassify, 0, &Out);
                break;

            case WFPPEND_MODE_OPERATION_REAUTH:
            case WFPPEND_MODE_INBOUND_OPERATION:
            case WFPPEND_MODE_REAUTH_CANCEL:
            case WFPPEND_MODE_REPEND_ALWAYS:
                FwpsCompleteOperation0(PendedOperation, NULL);
                break;

            case WFPPEND_MODE_PEND_SOFT:
            case WFPPEND_MODE_PEND_SOFT_PERMIT:
            case WFPPEND_MODE_PEND_SOFT_REPEND:
            case WFPPEND_MODE_PEND_INSPECT:
                /* No verdict: the engine is to reauthorize */
                FwpsCompleteClassify0(PendedClassify, 0, NULL);
                FwpsReleaseClassifyHandle0(PendedClassify);
                break;

            case WFPPEND_MODE_PEND_MIXED:
                if (PendedFilterId == BlockFilterId)
                {
                    RtlZeroMemory(&Out, sizeof(Out));
                    Out.actionType = FWP_ACTION_BLOCK;
                    Out.rights = 0;
                    FwpsCompleteClassify0(PendedClassify, 0, &Out);
                }
                else
                {
                    /* No verdict: the engine is to reauthorize */
                    FwpsCompleteClassify0(PendedClassify, 0, NULL);
                }
                FwpsReleaseClassifyHandle0(PendedClassify);
                break;

            case WFPPEND_MODE_PEND_LATE:
                /* classifyFn returned long ago: nobody would read this verdict */
                RtlZeroMemory(&Out, sizeof(Out));
                LateStatus = FwpsPendClassify0(LateHandle, LateFilterId, 0, &Out);
                if (NT_SUCCESS(LateStatus))
                {
                    Out.actionType = FWP_ACTION_PERMIT;
                    Out.rights = FWPS_RIGHT_ACTION_WRITE;
                    FwpsCompleteClassify0(LateHandle, 0, &Out);
                }
                FwpsReleaseClassifyHandle0(LateHandle);
                break;
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
UINT32
Flags(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ ULONG Field)
{
    if (Field >= In->valueCount || In->incomingValue[Field].value.type != FWP_UINT32)
    {
        return 0;
    }
    return In->incomingValue[Field].value.uint32;
}

static
VOID
PendClassify(
    _In_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out,
    _In_ BOOLEAN Complete)
{
    FWPS_CLASSIFY_OUT0 Final;
    UINT64 Handle = 0;

    AcquireStatus = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
    if (!NT_SUCCESS(AcquireStatus))
    {
        Out->actionType = FWP_ACTION_BLOCK;
        return;
    }
    PendStatus = FwpsPendClassify0(Handle, Filter->filterId, 0, Out);
    if (!NT_SUCCESS(PendStatus))
    {
        FwpsReleaseClassifyHandle0(Handle);
        Out->actionType = FWP_ACTION_BLOCK;
        return;
    }
    Out->actionType = FWP_ACTION_BLOCK;
    Out->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
    PendedClassify = Handle;
    PendedFilterId = Filter->filterId;
    LastHandle = Handle;
    if (Mode == WFPPEND_MODE_RELEASE_FIRST)
    {
        /* Documented order: pending keeps the context, the handle may go now */
        FwpsReleaseClassifyHandle0(Handle);
    }
    else if (Mode == WFPPEND_MODE_COMPLETE_AT_ONCE)
    {
        /* Completed before the engine has even seen that it pended */
        RtlZeroMemory(&Final, sizeof(Final));
        Final.actionType = FWP_ACTION_PERMIT;
        Final.rights = FWPS_RIGHT_ACTION_WRITE;
        FwpsCompleteClassify0(Handle, 0, &Final);
        FwpsReleaseClassifyHandle0(Handle);
        return;
    }
    if (Complete)
    {
        InterlockedExchange(&WorkPending, 1);
        KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
    }
}

static
VOID
PendOperation(
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out,
    _In_ BOOLEAN Complete)
{
    HANDLE Context = NULL;

    if (!(Meta->currentMetadataValues & FWPS_METADATA_FIELD_COMPLETION_HANDLE))
    {
        InterlockedIncrement(&MissingCompletionHandle);
        Out->actionType = FWP_ACTION_BLOCK;
        return;
    }
    PendStatus = FwpsPendOperation0(Meta->completionHandle, &Context);
    if (!NT_SUCCESS(PendStatus))
    {
        Out->actionType = FWP_ACTION_BLOCK;
        return;
    }
    Out->actionType = FWP_ACTION_BLOCK;
    Out->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
    PendedOperation = Context;
    LastHandle = (UINT64)(ULONG_PTR)Context;
    if (Complete)
    {
        InterlockedExchange(&WorkPending, 1);
        KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
    }
}

/* Outbound UDP: the caller cannot wait, so pending must be refused (and the datagram go on) */
static
VOID
TryPendDatagram(
    _In_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UINT64 Handle = 0;

    Out->actionType = FWP_ACTION_PERMIT;
    AcquireStatus = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
    if (!NT_SUCCESS(AcquireStatus))
    {
        return;
    }
    NullOutStatus = FwpsPendClassify0(Handle, Filter->filterId, 0, NULL);
    PendStatus = FwpsPendClassify0(Handle, Filter->filterId, 0, Out);
    if (NT_SUCCESS(PendStatus))
    {
        /* Accepted although nobody can wait: complete it so nothing stays behind */
        PendedClassify = Handle;
        InterlockedExchange(&WorkPending, 1);
        KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
        return;
    }
    FwpsReleaseClassifyHandle0(Handle);
    Out->actionType = FWP_ACTION_PERMIT;
}

static
VOID
NTAPI
ConnectClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    FWPS_CLASSIFY_OUT0 Scratch;
    HANDLE Bogus;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(FlowContext);

    InterlockedIncrement(&Classifies);
    Out->actionType = FWP_ACTION_PERMIT;
    if (Flags(In, FWPS_FIELD_ALE_AUTH_CONNECT_V4_FLAGS) & FWP_CONDITION_FLAG_IS_REAUTHORIZE)
    {
        /* The reauthorization after FwpsCompleteOperation0: decide now */
        InterlockedIncrement(&Reauthorizations);
        if (Mode == WFPPEND_MODE_PEND_SOFT_REPEND && Reauthorizations == 1)
        {
            /* Pends once more: the higher filter matches no reauthorization, so the BLOCK in
               place now is another one */
            PendClassify(ClassifyContext, Filter, Out, TRUE);
            return;
        }
        if (Mode == WFPPEND_MODE_PEND_SOFT || Mode == WFPPEND_MODE_PEND_INSPECT ||
            Mode == WFPPEND_MODE_PEND_SOFT_REPEND)
        {
            /* No verdict now: only a BLOCK of the first classification could still decide */
            Out->actionType = FWP_ACTION_CONTINUE;
        }
        if (Mode == WFPPEND_MODE_REAUTH_CANCEL)
        {
            /* The connect is cancelled while this runs (no context is pended now); then pend
               again and never complete */
            LARGE_INTEGER Delay;

            InterlockedExchange(&InReauth, 1);
            Delay.QuadPart = -1000 * 10000LL;
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            InterlockedExchange(&InReauth, 0);
            PendOperation(Meta, Out, FALSE);
        }
        else if (Mode == WFPPEND_MODE_REPEND_ALWAYS)
        {
            PendOperation(Meta, Out, TRUE);
        }
        return;
    }

    switch (Mode)
    {
        case WFPPEND_MODE_CLASSIFY_PERMIT:
        case WFPPEND_MODE_CLASSIFY_BLOCK:
        case WFPPEND_MODE_RELEASE_FIRST:
        case WFPPEND_MODE_PEND_MIXED:
        case WFPPEND_MODE_PEND_POLICY:
            PendClassify(ClassifyContext, Filter, Out, TRUE);
            break;
        case WFPPEND_MODE_PEND_SOFT:
        case WFPPEND_MODE_PEND_SOFT_PERMIT:
        case WFPPEND_MODE_PEND_SOFT_REPEND:
            if (Filter->filterId == BlockFilterId)
            {
                /* A BLOCK that leaves the action right: a callout below may still permit */
                Out->actionType = FWP_ACTION_BLOCK;
                break;
            }
            PendClassify(ClassifyContext, Filter, Out, TRUE);
            break;
        case WFPPEND_MODE_PEND_INSPECT:
            if (Filter->filterId == BlockFilterId)
            {
                PendClassify(ClassifyContext, Filter, Out, TRUE);
                break;
            }
            Out->actionType = FWP_ACTION_BLOCK;
            break;
        case WFPPEND_MODE_COMPLETE_AT_ONCE:
            PendClassify(ClassifyContext, Filter, Out, FALSE);
            break;
        case WFPPEND_MODE_NEVER:
            PendClassify(ClassifyContext, Filter, Out, FALSE);
            break;
        case WFPPEND_MODE_OPERATION_REAUTH:
        case WFPPEND_MODE_REAUTH_CANCEL:
        case WFPPEND_MODE_REPEND_ALWAYS:
            PendOperation(Meta, Out, TRUE);
            break;
        case WFPPEND_MODE_UDP:
            TryPendDatagram(ClassifyContext, Filter, Out);
            break;
        case WFPPEND_MODE_PEND_LATE:
            AcquireStatus = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &LateHandle);
            if (NT_SUCCESS(AcquireStatus))
            {
                LateFilterId = Filter->filterId;
                InterlockedExchange(&WorkPending, 1);
                KeSetEvent(&WorkerWake, IO_NO_INCREMENT, FALSE);
            }
            break;
        case WFPPEND_MODE_ACQUIRE_TWICE:
        {
            UINT64 Handle = 0;

            /* Acquired and released without pending: the probe callout after us may acquire */
            AcquireStatus = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
            if (NT_SUCCESS(AcquireStatus))
            {
                FwpsReleaseClassifyHandle0(Handle);
            }
            break;
        }
        case WFPPEND_MODE_CANNOT_PEND:
            BogusOperationStatus = FwpsPendOperation0(NULL, &Bogus);
            RtlZeroMemory(&Scratch, sizeof(Scratch));
            BogusClassifyStatus = FwpsPendClassify0(0xDEAD0001ULL, Filter->filterId, 0, &Scratch);
            break;
    }
}

static
VOID
NTAPI
AcceptClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);

    Out->actionType = FWP_ACTION_PERMIT;
    if (Mode != WFPPEND_MODE_INBOUND_OPERATION && Mode != WFPPEND_MODE_INBOUND_CLASSIFY)
    {
        return;
    }
    InterlockedIncrement(&Classifies);
    if (Flags(In, FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_FLAGS) & FWP_CONDITION_FLAG_IS_REAUTHORIZE)
    {
        InterlockedIncrement(&Reauthorizations);
        return;
    }
    if (Mode == WFPPEND_MODE_INBOUND_CLASSIFY)
    {
        PendClassify(ClassifyContext, Filter, Out, TRUE);
        return;
    }
    PendOperation(Meta, Out, TRUE);
}

/* Inspection callout in a lower sublayer, called in the same classification after the connect
   callout */
static
VOID
NTAPI
ProbeClassify(
    _In_ const FWPS_INCOMING_VALUES0 *In,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UINT64 Handle = 0;

    UNREFERENCED_PARAMETER(In);
    UNREFERENCED_PARAMETER(Meta);
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    UNREFERENCED_PARAMETER(Out);

    if (Mode != WFPPEND_MODE_ACQUIRE_TWICE)
    {
        return;
    }
    ProbeAcquireStatus = FwpsAcquireClassifyHandle0((void *)ClassifyContext, 0, &Handle);
    if (NT_SUCCESS(ProbeAcquireStatus))
    {
        FwpsReleaseClassifyHandle0(Handle);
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
AddCallout(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ const GUID *CalloutKey,
    _In_ const GUID *LayerKey,
    _In_ FWPS_CALLOUT_CLASSIFY_FN3 Classify,
    _Out_ PUINT32 CalloutId)
{
    FWPM_CALLOUT0 Management;
    FWPS_CALLOUT3 Callout;
    NTSTATUS Status;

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
    Management.displayData.name = L"LiberNT WFP pend test callout";
    Management.applicableLayer = *LayerKey;
    return FwpmCalloutAdd0(EngineHandle, &Management, NULL, NULL);
}

static
NTSTATUS
AddFilterFlags(
    _In_ const GUID *LayerKey,
    _In_ const GUID *SubLayerKey,
    _In_ FWP_ACTION_TYPE Action,
    _In_opt_ const GUID *CalloutKey,
    _In_ UINT8 Protocol,
    _In_ const GUID *PortField,
    _In_ UINT16 Port,
    _In_ UINT32 NoneSetFlags,
    _Out_opt_ PUINT64 Id)
{
    FWPM_FILTER_CONDITION0 Conditions[3];
    FWPM_FILTER0 Filter;

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.layerKey = *LayerKey;
    Filter.displayData.name = L"LiberNT WFP pend test filter";
    Filter.action.type = Action;
    if (CalloutKey != NULL)
    {
        Filter.action.calloutKey = *CalloutKey;
        /* Once the callout is gone (unload phase) the port is reachable again */
        Filter.flags = FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED;
    }
    Filter.subLayerKey = *SubLayerKey;
    if (FilterWeight != 0)
    {
        Filter.weight.type = FWP_UINT64;
        Filter.weight.uint64 = &FilterWeight;
    }
    else
    {
        Filter.weight.type = FWP_EMPTY;
    }
    Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT8;
    Conditions[0].conditionValue.uint8 = Protocol;
    Conditions[1].fieldKey = *PortField;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT16;
    Conditions[1].conditionValue.uint16 = Port;
    Filter.numFilterConditions = 2;
    if (NoneSetFlags != 0)
    {
        Conditions[2].fieldKey = FWPM_CONDITION_FLAGS;
        Conditions[2].matchType = FlagsAllSet ? FWP_MATCH_FLAGS_ALL_SET : FWP_MATCH_FLAGS_NONE_SET;
        Conditions[2].conditionValue.type = FWP_UINT32;
        Conditions[2].conditionValue.uint32 = NoneSetFlags;
        Filter.numFilterConditions = 3;
    }
    Filter.filterCondition = Conditions;
    return FwpmFilterAdd0(EngineHandle, &Filter, NULL, Id);
}

static
NTSTATUS
AddFilterEx(
    _In_ const GUID *LayerKey,
    _In_ const GUID *SubLayerKey,
    _In_ FWP_ACTION_TYPE Action,
    _In_opt_ const GUID *CalloutKey,
    _In_ UINT8 Protocol,
    _In_ const GUID *PortField,
    _In_ UINT16 Port,
    _Out_opt_ PUINT64 Id)
{
    return AddFilterFlags(LayerKey, SubLayerKey, Action, CalloutKey, Protocol, PortField, Port, 0, Id);
}

static
NTSTATUS
AddFilter(
    _In_ const GUID *LayerKey,
    _In_ const GUID *CalloutKey,
    _In_ const GUID *PortField)
{
    return AddFilterEx(LayerKey, &PEND_SUBLAYER, FWP_ACTION_CALLOUT_TERMINATING, CalloutKey,
                       IPPROTO_TCP, PortField, WFPPEND_SERVER_PORT, NULL);
}

static
NTSTATUS
AddSubLayer(
    _In_ const GUID *Key,
    _In_ UINT16 Weight)
{
    FWPM_SUBLAYER0 SubLayer;

    RtlZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = *Key;
    SubLayer.displayData.name = L"LiberNT WFP pend test sublayer";
    SubLayer.weight = Weight;
    return FwpmSubLayerAdd0(EngineHandle, &SubLayer, NULL);
}

/* A static BLOCK for the server port, in a sublayer below or above the pending callout's */
static
VOID
SetBlock(
    _In_ ULONG Where)
{
    const GUID *SubLayer;
    FWP_ACTION_TYPE Action;

    if (BlockFilterId != 0)
    {
        ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, BlockFilterId), STATUS_SUCCESS);
        BlockFilterId = 0;
    }
    if (PermitFilterId != 0)
    {
        ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, PermitFilterId), STATUS_SUCCESS);
        PermitFilterId = 0;
    }
    if (PolicyFilterId != 0)
    {
        ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, PolicyFilterId), STATUS_SUCCESS);
        PolicyFilterId = 0;
    }
    if (Where == WFPPEND_BLOCK_NONE)
    {
        return;
    }
    switch (Where)
    {
        case WFPPEND_BLOCK_LOWER:
        case WFPPEND_BLOCK_LOWER_INITIAL:
        case WFPPEND_INSPECT_LOWER:
            SubLayer = &PEND_LOW_SUBLAYER;
            break;
        case WFPPEND_POLICY_HIGHER:
            SubLayer = &PEND_POLICY_SUBLAYER;
            break;
        case WFPPEND_BLOCK_TOP_POLICY:
        case WFPPEND_PEND_TOP_POLICY:
            SubLayer = &PEND_TOP_SUBLAYER;
            break;
        default:
            SubLayer = &PEND_HIGH_SUBLAYER;
            break;
    }
    /* In the firewall sublayer the firewall service's loopback PERMIT would decide first */
    FilterWeight = (Where == WFPPEND_POLICY_HIGHER) ? MAXUINT64 :
                   (Where == WFPPEND_PEND_HIGHER_INITIAL_PERMIT) ? 100 : 0;
    Action = (Where == WFPPEND_PEND_HIGHER_INITIAL || Where == WFPPEND_PEND_HIGHER ||
              Where == WFPPEND_PEND_HIGHER_INITIAL_PERMIT || Where == WFPPEND_PEND_TOP_POLICY ||
              Where == WFPPEND_PEND_HIGHER_POLICY_REAUTH) ?
             FWP_ACTION_CALLOUT_TERMINATING :
             (Where == WFPPEND_INSPECT_LOWER) ? FWP_ACTION_CALLOUT_INSPECTION : FWP_ACTION_BLOCK;
    ok_eq_hex(AddFilterFlags(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, SubLayer, Action,
                             Action == FWP_ACTION_BLOCK ? NULL : &PEND_CONNECT_CALLOUT,
                             IPPROTO_TCP, &FWPM_CONDITION_IP_REMOTE_PORT, WFPPEND_SERVER_PORT,
                             (Where == WFPPEND_BLOCK_LOWER_INITIAL || Where == WFPPEND_PEND_HIGHER_INITIAL ||
                              Where == WFPPEND_PEND_HIGHER_INITIAL_PERMIT || Where == WFPPEND_PEND_TOP_POLICY ||
                              Where == WFPPEND_PEND_HIGHER_POLICY_REAUTH) ?
                             FWP_CONDITION_FLAG_IS_REAUTHORIZE : 0,
                             &BlockFilterId), STATUS_SUCCESS);
    if (Where == WFPPEND_PEND_HIGHER_INITIAL_PERMIT)
    {
        /* Evaluated only after the callout filter above it, for every classification */
        FilterWeight = 1;
        ok_eq_hex(AddFilterEx(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, SubLayer, FWP_ACTION_PERMIT, NULL,
                              IPPROTO_TCP, &FWPM_CONDITION_IP_REMOTE_PORT, WFPPEND_SERVER_PORT,
                              &PermitFilterId), STATUS_SUCCESS);
    }
    if (Where == WFPPEND_BLOCK_TOP_POLICY || Where == WFPPEND_PEND_TOP_POLICY ||
        Where == WFPPEND_PEND_HIGHER_POLICY_REAUTH)
    {
        /* Above the firewall service's loopback PERMIT in its sublayer */
        FilterWeight = MAXUINT64;
        FlagsAllSet = TRUE;
        ok_eq_hex(AddFilterFlags(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &PEND_POLICY_SUBLAYER, FWP_ACTION_BLOCK, NULL,
                                 IPPROTO_TCP, &FWPM_CONDITION_IP_REMOTE_PORT, WFPPEND_SERVER_PORT,
                                 Where == WFPPEND_PEND_HIGHER_POLICY_REAUTH ? FWP_CONDITION_FLAG_IS_REAUTHORIZE : 0,
                                 &PolicyFilterId), STATUS_SUCCESS);
        FlagsAllSet = FALSE;
    }
    FilterWeight = 0;
}

static
VOID
TestSetup(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    FWPM_SESSION0 Session;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Thread, Stale = NULL;
    NTSTATUS Status;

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

    RtlZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    /* A handle of a closed session, opened just before the session the test uses */
    Status = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &Stale);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (NT_SUCCESS(Status))
    {
        ok_eq_hex(FwpmEngineClose0(Stale), STATUS_SUCCESS);
    }
    Status = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        EngineHandle = NULL;
        return;
    }
    /* It stays invalid, also when the later session takes its place in memory */
    if (Stale != NULL)
    {
        ok(Stale != EngineHandle, "a closed engine handle was handed out again\n");
        Status = FwpmTransactionBegin0(Stale, 0);
        ok(!NT_SUCCESS(Status), "a closed engine handle began a transaction: 0x%lx\n", Status);
        if (NT_SUCCESS(Status))
        {
            FwpmTransactionAbort0(EngineHandle);
        }
    }

    Status = FwpmTransactionBegin0(EngineHandle, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_hex(AddSubLayer(&PEND_SUBLAYER, 0x200), STATUS_SUCCESS);
    ok_eq_hex(AddSubLayer(&PEND_LOW_SUBLAYER, 0x100), STATUS_SUCCESS);
    ok_eq_hex(AddSubLayer(&PEND_HIGH_SUBLAYER, 0x300), STATUS_SUCCESS);
    /* Above the pending callout's. The firewall service adds it where it runs. */
    ok_eq_hex(AddSubLayer(&PEND_TOP_SUBLAYER, 0xF000), STATUS_SUCCESS);
    Status = AddSubLayer(&PEND_POLICY_SUBLAYER, 0x280);
    ok(Status == STATUS_SUCCESS || Status == STATUS_FWP_ALREADY_EXISTS, "policy sublayer: 0x%lx\n", Status);
    Status = AddCallout(DeviceObject, &PEND_CONNECT_CALLOUT, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, ConnectClassify, &ConnectCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &PEND_ACCEPT_CALLOUT, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, AcceptClassify, &AcceptCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &PEND_CONNECT_CALLOUT, &FWPM_CONDITION_IP_REMOTE_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &PEND_ACCEPT_CALLOUT, &FWPM_CONDITION_IP_LOCAL_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilterEx(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &PEND_SUBLAYER, FWP_ACTION_CALLOUT_TERMINATING,
                         &PEND_CONNECT_CALLOUT, IPPROTO_UDP, &FWPM_CONDITION_IP_REMOTE_PORT,
                         WFPPEND_UDP_PORT, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &PEND_PROBE_CALLOUT, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, ProbeClassify, &ProbeCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilterEx(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &PEND_LOW_SUBLAYER, FWP_ACTION_CALLOUT_INSPECTION,
                         &PEND_PROBE_CALLOUT, IPPROTO_TCP, &FWPM_CONDITION_IP_REMOTE_PORT,
                         WFPPEND_SERVER_PORT, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = FwpmTransactionCommit0(EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static
VOID
SetMode(
    _In_ ULONG NewMode)
{
    Classifies = 0;
    Reauthorizations = 0;
    MissingCompletionHandle = 0;
    AcquireStatus = PendStatus = BogusOperationStatus = BogusClassifyStatus = STATUS_PENDING;
    NullOutStatus = ProbeAcquireStatus = LateStatus = STATUS_PENDING;
    InReauth = 0;
    PendedClassify = 0;
    PendedOperation = NULL;
    InterlockedExchange(&Mode, NewMode);
}

static
VOID
Check(
    _In_ ULONG Ran,
    _Out_opt_ PUINT64 Handle)
{
    switch (Ran)
    {
        case WFPPEND_MODE_CLASSIFY_PERMIT:
        case WFPPEND_MODE_CLASSIFY_BLOCK:
        case WFPPEND_MODE_NEVER:
        case WFPPEND_MODE_RELEASE_FIRST:
        case WFPPEND_MODE_COMPLETE_AT_ONCE:
        case WFPPEND_MODE_INBOUND_CLASSIFY:
            ok_eq_hex(AcquireStatus, STATUS_SUCCESS);
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            /* The completed verdict stands in for this callout: it is not asked again */
            ok_eq_long(Reauthorizations, 0L);
            ok(Classifies >= 1, "Classifies %ld\n", Classifies);
            break;
        case WFPPEND_MODE_PEND_SOFT:
        case WFPPEND_MODE_PEND_SOFT_PERMIT:
            /* Pended, then asked again as a reauthorization */
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            ok_eq_long(Reauthorizations, 1L);
            break;
        case WFPPEND_MODE_PEND_SOFT_REPEND:
            /* Pended, asked again as a reauthorization, pended again, asked again */
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            ok_eq_long(Reauthorizations, 2L);
            break;
        case WFPPEND_MODE_PEND_INSPECT:
            /* The inspection filter's pend under the BLOCK was given up: nothing reauthorized */
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            ok_eq_long(Reauthorizations, 0L);
            break;
        case WFPPEND_MODE_PEND_POLICY:
            /* Pended and completed although a policy BLOCK was above it */
            ok_eq_hex(AcquireStatus, STATUS_SUCCESS);
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            ok_eq_long(Reauthorizations, 0L);
            break;
        case WFPPEND_MODE_PEND_MIXED:
            /* The main filter's pend under a BLOCK it may not override was given up: nothing
               reauthorized the operation */
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            ok_eq_long(Reauthorizations, 0L);
            ok(Classifies >= 2, "Classifies %ld\n", Classifies);
            break;
        case WFPPEND_MODE_UDP:
            ok_eq_hex(AcquireStatus, STATUS_SUCCESS);
            ok_eq_hex(NullOutStatus, STATUS_INVALID_PARAMETER);
            ok_eq_hex(PendStatus, STATUS_FWP_CANNOT_PEND);
            break;
        case WFPPEND_MODE_REPEND_ALWAYS:
            /* The first classification and WFP_PEND_MAX_REPENDS (3) reauthorizations pended; the
               engine gives up at the next one */
            ok_eq_long(Reauthorizations, 4L);
            break;
        case WFPPEND_MODE_ACQUIRE_TWICE:
            ok_eq_hex(AcquireStatus, STATUS_SUCCESS);
            ok_eq_hex(ProbeAcquireStatus, STATUS_SUCCESS);
            break;
        case WFPPEND_MODE_PEND_LATE:
            ok_eq_hex(AcquireStatus, STATUS_SUCCESS);
            ok_eq_hex(LateStatus, STATUS_FWP_CANNOT_PEND);
            break;
        case WFPPEND_MODE_OPERATION_REAUTH:
        case WFPPEND_MODE_INBOUND_OPERATION:
            ok_eq_long(MissingCompletionHandle, 0L);
            ok_eq_hex(PendStatus, STATUS_SUCCESS);
            /* FwpsCompleteOperation0 makes the engine reauthorize, with the flag set */
            ok_eq_long(Reauthorizations, 1L);
            break;
        case WFPPEND_MODE_CANNOT_PEND:
            ok_eq_hex(BogusOperationStatus, STATUS_INVALID_PARAMETER);
            ok_eq_hex(BogusClassifyStatus, STATUS_INVALID_HANDLE);
            break;
    }
    if (Handle != NULL)
    {
        *Handle = LastHandle;
    }
}

static
VOID
LateCompletion(
    _In_ UINT64 Stale)
{
    FWPS_CLASSIFY_OUT0 Out;

    /* A context of a callout that was unloaded: completing and releasing it must change nothing */
    RtlZeroMemory(&Out, sizeof(Out));
    Out.actionType = FWP_ACTION_PERMIT;
    Out.rights = FWPS_RIGHT_ACTION_WRITE;
    FwpsCompleteClassify0(Stale, 0, &Out);
    FwpsReleaseClassifyHandle0(Stale);
    FwpsCompleteOperation0((HANDLE)(ULONG_PTR)Stale, NULL);
    ok(TRUE, "late completion of %I64x returned\n", Stale);
}

static
VOID
TestTeardown(VOID)
{
    NTSTATUS Status;

    if (EngineHandle != NULL)
    {
        Status = FwpmEngineClose0(EngineHandle);
        ok_eq_hex(Status, STATUS_SUCCESS);
        EngineHandle = NULL;
        /* Cancels whatever is still pended: the waiting connect fails closed */
        if (ConnectCalloutId != 0)
        {
            Status = FwpsCalloutUnregisterById0(ConnectCalloutId);
            ok_eq_hex(Status, STATUS_SUCCESS);
        }
        Status = FwpsCalloutUnregisterById0(AcceptCalloutId);
        ok_eq_hex(Status, STATUS_SUCCESS);
        Status = FwpsCalloutUnregisterById0(ProbeCalloutId);
        ok_eq_hex(Status, STATUS_SUCCESS);
        BlockFilterId = 0;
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

    *DeviceName = L"WfpPend";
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
    ULONG Value = 0;

    if (Buffer != NULL && InLength >= sizeof(ULONG))
    {
        Value = *(PULONG)Buffer;
    }

    switch (ControlCode)
    {
        case IOCTL_WFPPEND_SETUP:
            TestSetup(DeviceObject);
            break;
        case IOCTL_WFPPEND_MODE:
            SetMode(Value);
            break;
        case IOCTL_WFPPEND_CHECK:
            if (Buffer != NULL && *OutLength >= sizeof(UINT64))
            {
                Check(Value, (PUINT64)Buffer);
                *OutLength = sizeof(UINT64);
            }
            else
            {
                Check(Value, NULL);
                *OutLength = 0;
            }
            break;
        case IOCTL_WFPPEND_UNREGISTER:
            /* The connect callout goes away with a context still pended: it fails closed */
            ok_eq_hex(FwpsCalloutUnregisterById0(ConnectCalloutId), STATUS_SUCCESS);
            ConnectCalloutId = 0;
            break;
        case IOCTL_WFPPEND_LATE:
            if (Buffer == NULL || InLength < sizeof(UINT64))
            {
                return STATUS_INVALID_PARAMETER;
            }
            LateCompletion(*(PUINT64)Buffer);
            break;
        case IOCTL_WFPPEND_BLOCK:
            SetBlock(Value);
            break;
        case IOCTL_WFPPEND_IN_REAUTH:
            if (Buffer == NULL || *OutLength < sizeof(ULONG))
            {
                return STATUS_BUFFER_TOO_SMALL;
            }
            *(PULONG)Buffer = (ULONG)InReauth;
            *OutLength = sizeof(ULONG);
            break;
        case IOCTL_WFPPEND_TEARDOWN:
            TestTeardown();
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}
