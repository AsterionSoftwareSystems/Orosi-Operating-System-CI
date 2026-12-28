/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform endpoint identity test (callout driver)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <ndis.h>
#include <initguid.h>
#include <fwpsk.h>
#include <fwpmk.h>

#define NDEBUG
#include <debug.h>

#include <drivers/wfp/wfpioctl.h>
#include <drivers/wfp/wfpshim.h>
#include "wfp_ident.h"

DEFINE_GUID(IDENT_SUBLAYER, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x01);
DEFINE_GUID(IDENT_CONNECT_CALLOUT, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x02);
DEFINE_GUID(IDENT_ACCEPT_CALLOUT, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x03);
DEFINE_GUID(IDENT_ESTABLISHED_CALLOUT, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x07);

static KMT_MESSAGE_HANDLER TestMessageHandler;

static HANDLE EngineHandle;
static UINT32 ConnectCalloutId, AcceptCalloutId, EstablishedCalloutId;
static KSPIN_LOCK RecordLock;
static WFPIDENT_RECORD Records[WFPIDENT_CASES];
static UINT64 UserFilterId, PlainFilterId;
static UINT64 WindowIds[WFPIDENT_WINDOW_FILTERS];
static PETHREAD Swapper;
static volatile LONG SwapStop, Swaps;
static FWPM_FILTER0 SwapFilter;
static FWPM_FILTER_CONDITION0 SwapConditions[2];
static VOID StopSwapper(VOID);

static
VOID
Record(
    _In_ ULONG Case,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _In_ const FWP_VALUE0 *AppId)
{
    PWFPIDENT_RECORD Entry = &Records[Case];
    KIRQL Irql = KeGetCurrentIrql(), OldIrql;
    const WCHAR *Path;
    ULONG Chars, Skip;

    KeAcquireSpinLock(&RecordLock, &OldIrql);
    Entry->Hits++;
    if (Irql > Entry->Irql)
    {
        Entry->Irql = Irql;
    }
    if (FWPS_IS_METADATA_FIELD_PRESENT(Meta, FWPS_METADATA_FIELD_PROCESS_ID))
    {
        if (Entry->HavePid && Entry->Pid != Meta->processId)
        {
            Entry->OtherPid++;
        }
        Entry->HavePid = TRUE;
        Entry->Pid = Meta->processId;
    }
    if (FWPS_IS_METADATA_FIELD_PRESENT(Meta, FWPS_METADATA_FIELD_PROCESS_PATH) &&
        Meta->processPath != NULL && Meta->processPath->data != NULL)
    {
        Entry->HavePath = TRUE;
        Path = (const WCHAR *)Meta->processPath->data;
        Chars = Meta->processPath->size / sizeof(WCHAR);
        while (Chars != 0 && Path[Chars - 1] == UNICODE_NULL)
        {
            Chars--;
        }
        Skip = Chars > WFPIDENT_TAIL - 1 ? Chars - (WFPIDENT_TAIL - 1) : 0;
        RtlCopyMemory(Entry->PathTail, Path + Skip, (Chars - Skip) * sizeof(WCHAR));
        Entry->PathTail[Chars - Skip] = UNICODE_NULL;
    }
    if (AppId->type == FWP_BYTE_BLOB_TYPE && AppId->byteBlob != NULL)
    {
        Entry->HaveAppId = TRUE;
        Entry->AppIdMatchesPath = Entry->HavePath &&
                                  AppId->byteBlob->size == Meta->processPath->size &&
                                  RtlCompareMemory(AppId->byteBlob->data, Meta->processPath->data,
                                                   AppId->byteBlob->size) == AppId->byteBlob->size;
    }
    KeReleaseSpinLock(&RecordLock, OldIrql);
}

static
VOID
NTAPI
ConnectClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UINT8 Protocol = Values->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_PROTOCOL].value.uint8;
    UINT16 RemotePort = Values->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_REMOTE_PORT].value.uint16;
    ULONG Case;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    UNREFERENCED_PARAMETER(Out);

    if (Protocol != IPPROTO_TCP)
    {
        Case = WFPIDENT_UDP_CONNECT;
    }
    else
    {
        Case = RemotePort == WFPIDENT_SHARED_SERVER_PORT ? WFPIDENT_SHARED_CONNECT : WFPIDENT_TCP_CONNECT;
    }
    Record(Case, Meta, &Values->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_ALE_APP_ID].value);
}

static
VOID
NTAPI
AcceptClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Meta,
    _Inout_opt_ void *LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *Out)
{
    UINT8 Protocol = Values->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_IP_PROTOCOL].value.uint8;

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    UNREFERENCED_PARAMETER(Out);

    Record(Protocol == IPPROTO_TCP ? WFPIDENT_TCP_ACCEPT : WFPIDENT_UDP_ACCEPT,
           Meta, &Values->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_ALE_APP_ID].value);
}

static
VOID
NTAPI
EstablishedClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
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
    UNREFERENCED_PARAMETER(Out);

    Record(WFPIDENT_TCP_ESTABLISHED, Meta,
           &Values->incomingValue[FWPS_FIELD_ALE_FLOW_ESTABLISHED_V4_ALE_APP_ID].value);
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
    Management.displayData.name = L"LiberNT WFP identity test callout";
    Management.applicableLayer = *LayerKey;
    return FwpmCalloutAdd0(EngineHandle, &Management, NULL, NULL);
}

static
NTSTATUS
AddFilter(
    _In_ const GUID *LayerKey,
    _In_ const GUID *CalloutKey,
    _In_ UINT8 Protocol,
    _In_ const GUID *PortField,
    _In_ UINT16 Port)
{
    FWPM_FILTER_CONDITION0 Conditions[2];
    FWPM_FILTER0 Filter;

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.layerKey = *LayerKey;
    Filter.displayData.name = L"LiberNT WFP identity test filter";
    /* Observe only: the classification goes on to the other filters */
    Filter.action.type = FWP_ACTION_CALLOUT_INSPECTION;
    Filter.action.calloutKey = *CalloutKey;
    Filter.subLayerKey = IDENT_SUBLAYER;
    Filter.weight.type = FWP_EMPTY;
    Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT8;
    Conditions[0].conditionValue.uint8 = Protocol;
    Conditions[1].fieldKey = *PortField;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT16;
    Conditions[1].conditionValue.uint16 = Port;
    Filter.numFilterConditions = 2;
    Filter.filterCondition = Conditions;
    return FwpmFilterAdd0(EngineHandle, &Filter, NULL, NULL);
}

static
VOID
TestSetup(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    FWPM_SUBLAYER0 SubLayer;
    FWPM_SESSION0 Session;
    NTSTATUS Status;

    KeInitializeSpinLock(&RecordLock);
    RtlZeroMemory(Records, sizeof(Records));

    RtlZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    Status = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
    {
        EngineHandle = NULL;
        return;
    }

    Status = FwpmTransactionBegin0(EngineHandle, 0);
    ok_eq_hex(Status, STATUS_SUCCESS);
    RtlZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = IDENT_SUBLAYER;
    SubLayer.displayData.name = L"LiberNT WFP identity test sublayer";
    SubLayer.weight = 0x200;
    Status = FwpmSubLayerAdd0(EngineHandle, &SubLayer, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &IDENT_CONNECT_CALLOUT, &FWPM_LAYER_ALE_AUTH_CONNECT_V4, ConnectClassify, &ConnectCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &IDENT_ACCEPT_CALLOUT, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, AcceptClassify, &AcceptCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &IDENT_CONNECT_CALLOUT, IPPROTO_TCP,
                       &FWPM_CONDITION_IP_REMOTE_PORT, WFPIDENT_TCP_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &IDENT_ESTABLISHED_CALLOUT, &FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4,
                        EstablishedClassify, &EstablishedCalloutId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    /* The local port is the listener's only on the accepted side */
    Status = AddFilter(&FWPM_LAYER_ALE_FLOW_ESTABLISHED_V4, &IDENT_ESTABLISHED_CALLOUT, IPPROTO_TCP,
                       &FWPM_CONDITION_IP_LOCAL_PORT, WFPIDENT_TCP_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &IDENT_ACCEPT_CALLOUT, IPPROTO_TCP,
                       &FWPM_CONDITION_IP_LOCAL_PORT, WFPIDENT_TCP_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &IDENT_CONNECT_CALLOUT, IPPROTO_TCP,
                       &FWPM_CONDITION_IP_REMOTE_PORT, WFPIDENT_SHARED_SERVER_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_CONNECT_V4, &IDENT_CONNECT_CALLOUT, IPPROTO_UDP,
                       &FWPM_CONDITION_IP_REMOTE_PORT, WFPIDENT_UDP_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &IDENT_ACCEPT_CALLOUT, IPPROTO_UDP,
                       &FWPM_CONDITION_IP_LOCAL_PORT, WFPIDENT_UDP_PORT);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = FwpmTransactionCommit0(EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static
VOID
TestTeardown(VOID)
{
    StopSwapper();
    UserFilterId = 0;
    PlainFilterId = 0;
    RtlZeroMemory(WindowIds, sizeof(WindowIds));
    if (EngineHandle != NULL)
    {
        FwpmEngineClose0(EngineHandle);
        EngineHandle = NULL;
    }
    if (ConnectCalloutId != 0)
    {
        FwpsCalloutUnregisterById0(ConnectCalloutId);
        ConnectCalloutId = 0;
    }
    if (AcceptCalloutId != 0)
    {
        FwpsCalloutUnregisterById0(AcceptCalloutId);
        AcceptCalloutId = 0;
    }
    if (EstablishedCalloutId != 0)
    {
        FwpsCalloutUnregisterById0(EstablishedCalloutId);
        EstablishedCalloutId = 0;
    }
}

typedef struct _ACE_SPEC
{
    BOOLEAN Deny;
    PSID Sid;
} ACE_SPEC;

/* An outbound connection whose identity could not be captured, authorized as tcpip does: every
   ALE_USER_ID condition fails its access check. The plain BLOCK below the full window of user
   filters must still be found, and it is enforced in either mode. */
static
VOID
AuthorizeWithoutIdentity(VOID)
{
    WFP_SHIM_FLOW Flow;

    RtlZeroMemory(&Flow, sizeof(Flow));
    Flow.EndpointId = 0x5746494400000001ULL;
    Flow.Outbound = TRUE;
    Flow.Loopback = TRUE;
    Flow.Protocol = IPPROTO_TCP;
    Flow.LocalAddress = Flow.RemoteAddress = 0x0100007F;
    Flow.LocalPort = 50000;
    Flow.RemotePort = WFPIDENT_USER_TCP_PORT;
    Flow.ProcessId = PsGetCurrentProcessId();
    Flow.Identity = NULL;
    ok(!WfpShimAuthorizeConnection(&Flow), "a BLOCK below a full window of failed identity checks was lost\n");
}

/* Moves the plain BLOCK from below the window to above it and back, each move one transaction
   that adds the BLOCK at its new place and deletes it at the old one: every committed state has
   exactly one BLOCK */
static
VOID
NTAPI
SwapRoutine(
    _In_ PVOID Context)
{
    UINT64 High = 2000, Low = 1, NewId;
    BOOLEAN ToHigh = TRUE;
    LARGE_INTEGER Delay;

    UNREFERENCED_PARAMETER(Context);

    Delay.QuadPart = 0;   /* only yields: as many commits as the system allows */
    SwapFilter.weight.type = FWP_UINT64;
    while (!SwapStop)
    {
        SwapFilter.weight.uint64 = ToHigh ? &High : &Low;
        NewId = 0;
        if (NT_SUCCESS(FwpmTransactionBegin0(EngineHandle, 0)))
        {
            if (NT_SUCCESS(FwpmFilterAdd0(EngineHandle, &SwapFilter, NULL, &NewId)) &&
                NT_SUCCESS(FwpmFilterDeleteById0(EngineHandle, PlainFilterId)) &&
                NT_SUCCESS(FwpmTransactionCommit0(EngineHandle)))
            {
                PlainFilterId = NewId;
                InterlockedIncrement(&Swaps);
                ToHigh = !ToHigh;
            }
            else
            {
                FwpmTransactionAbort0(EngineHandle);
            }
        }
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
VOID
StopSwapper(VOID)
{
    if (Swapper == NULL)
    {
        return;
    }
    InterlockedExchange(&SwapStop, 1);
    KeWaitForSingleObject(Swapper, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(Swapper);
    Swapper = NULL;
    trace("the BLOCK was moved %ld times\n", Swaps);
    ok(Swaps > 0, "the BLOCK was never moved\n");
}

static
NTSTATUS
StartSwapper(
    _In_ const FWPM_FILTER0 *Filter)
{
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Thread;
    NTSTATUS Status;

    SwapFilter = *Filter;
    RtlCopyMemory(SwapConditions, Filter->filterCondition, sizeof(SwapConditions));
    SwapFilter.filterCondition = SwapConditions;
    SwapFilter.numFilterConditions = 2;
    SwapStop = 0;
    Swaps = 0;
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, &Attributes, NULL, NULL, SwapRoutine, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Swapper, NULL);
        if (!NT_SUCCESS(Status))
        {
            /* Not waited for: it stops at the next round */
            InterlockedExchange(&SwapStop, 1);
            Swapper = NULL;
        }
        ZwClose(Thread);
    }
    return Status;
}

/* More user filters for an absent SID than one classification collects at once, then a
   plain BLOCK below them when asked: the BLOCK must still be found */
static
NTSTATUS
AddWindow(
    _Inout_ FWPM_FILTER0 *Filter,
    _In_ BOOLEAN AndBlock)
{
    UINT64 High = 1000, Low = 1;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    Filter->weight.type = FWP_UINT64;
    Filter->weight.uint64 = &High;
    for (Index = 0; Index < WFPIDENT_WINDOW_FILTERS && NT_SUCCESS(Status); Index++)
    {
        Status = FwpmFilterAdd0(EngineHandle, Filter, NULL, &WindowIds[Index]);
        if (!NT_SUCCESS(Status))
        {
            WindowIds[Index] = 0;
        }
    }
    if (NT_SUCCESS(Status) && AndBlock)
    {
        Filter->numFilterConditions = 2;
        Filter->weight.uint64 = &Low;
        Status = FwpmFilterAdd0(EngineHandle, Filter, NULL, &PlainFilterId);
        if (!NT_SUCCESS(Status))
        {
            PlainFilterId = 0;
        }
    }
    return Status;
}

static
ULONG
NextShape(
    _Inout_ PULONG64 Seed)
{
    *Seed ^= *Seed << 13;
    *Seed ^= *Seed >> 7;
    *Seed ^= *Seed << 17;
    return (ULONG)*Seed;
}

/* Descriptors one to three bytes away from the valid one in Sd, an eighth of them also cut
   short: the engine adds a filter with one exactly when RtlValidRelativeSecurityDescriptor
   accepts it */
static
NTSTATUS
AddSdShapes(
    _In_ const FWPM_FILTER0 *Filter,
    _Inout_ FWP_BYTE_BLOB *Sd)
{
    UCHAR Base[128];
    ULONG Size = Sd->size, Round, Count, Changes, Accepted = 0, Wrong = 0;
    ULONG64 Seed = 0x9E3779B97F4A7C15ULL;
    NTSTATUS Status, Expected;
    UINT64 Id;

    if (Size == 0 || Size > sizeof(Base))
    {
        return STATUS_INVALID_PARAMETER;
    }
    RtlCopyMemory(Base, Sd->data, Size);
    for (Round = 0; Round < WFPIDENT_SD_SHAPES; Round++)
    {
        RtlCopyMemory(Sd->data, Base, Size);
        Sd->size = Size;
        Changes = 1 + NextShape(&Seed) % 3;
        for (Count = 0; Count < Changes; Count++)
        {
            Sd->data[NextShape(&Seed) % Size] = (UINT8)NextShape(&Seed);
        }
        if (NextShape(&Seed) % 8 == 0)
        {
            Sd->size = NextShape(&Seed) % (Size + 1);
        }
        Expected = Sd->size >= sizeof(SECURITY_DESCRIPTOR_RELATIVE) &&
                   RtlValidRelativeSecurityDescriptor(Sd->data, Sd->size, 0) ? STATUS_SUCCESS :
                                                                                STATUS_INVALID_PARAMETER;
        Id = 0;
        Status = FwpmFilterAdd0(EngineHandle, Filter, NULL, &Id);
        if (Status != Expected && ++Wrong <= 5)
        {
            ok(FALSE, "descriptor shape %lu (%lu bytes): 0x%lx, expected 0x%lx\n", Round, Sd->size, Status, Expected);
        }
        if (NT_SUCCESS(Status))
        {
            Accepted++;
            ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, Id), STATUS_SUCCESS);
        }
    }
    ok_eq_ulong(Wrong, 0UL);
    ok(Accepted > 0 && Accepted < WFPIDENT_SD_SHAPES, "%lu of %lu descriptor shapes added\n", Accepted,
       (ULONG)WFPIDENT_SD_SHAPES);
    RtlCopyMemory(Sd->data, Base, Size);
    Sd->size = Size;
    return STATUS_SUCCESS;
}

/* A self-relative descriptor with only a DACL granting or denying FWP_ACTRL_MATCH_FILTER */
static
ULONG
BuildSd(
    _Out_writes_bytes_(Space) PUCHAR Buffer,
    _In_ ULONG Space,
    _In_reads_(Count) const ACE_SPEC *Aces,
    _In_ ULONG Count)
{
    PISECURITY_DESCRIPTOR_RELATIVE Sd = (PISECURITY_DESCRIPTOR_RELATIVE)Buffer;
    PACL Acl = (PACL)(Sd + 1);
    ULONG AclSize = sizeof(ACL), Index;

    for (Index = 0; Index < Count; Index++)
    {
        AclSize += sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG) + RtlLengthSid(Aces[Index].Sid);
    }
    if (sizeof(*Sd) + AclSize > Space)
    {
        return 0;
    }
    RtlZeroMemory(Buffer, sizeof(*Sd) + AclSize);
    Sd->Revision = SECURITY_DESCRIPTOR_REVISION;
    Sd->Control = SE_SELF_RELATIVE | SE_DACL_PRESENT;
    Sd->Dacl = sizeof(*Sd);
    ok_eq_hex(RtlCreateAcl(Acl, AclSize, ACL_REVISION), STATUS_SUCCESS);
    for (Index = 0; Index < Count; Index++)
    {
        if (Aces[Index].Deny)
        {
            ok_eq_hex(RtlAddAccessDeniedAce(Acl, ACL_REVISION, FWP_ACTRL_MATCH_FILTER, Aces[Index].Sid), STATUS_SUCCESS);
        }
        else
        {
            ok_eq_hex(RtlAddAccessAllowedAce(Acl, ACL_REVISION, FWP_ACTRL_MATCH_FILTER, Aces[Index].Sid), STATUS_SUCCESS);
        }
    }
    return sizeof(*Sd) + AclSize;
}

static
NTSTATUS
SetUserFilter(
    _In_ ULONG Case)
{
    static SID_IDENTIFIER_AUTHORITY WorldAuthority = SECURITY_WORLD_SID_AUTHORITY;
    static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    ULONG EveryoneBuffer[4], StrangerBuffer[8];
    PSID Everyone = (PSID)EveryoneBuffer, Stranger = (PSID)StrangerBuffer;
    ACE_SPEC Aces[2];
    UCHAR SdBuffer[128];
    FWP_BYTE_BLOB SdBlob;
    FWPM_FILTER_CONDITION0 Conditions[3];
    FWPM_FILTER0 Filter;
    ULONG AceCount = 1;
    NTSTATUS Status;
    ULONG Index;

    StopSwapper();
    for (Index = 0; Index < WFPIDENT_WINDOW_FILTERS; Index++)
    {
        if (WindowIds[Index] != 0)
        {
            ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, WindowIds[Index]), STATUS_SUCCESS);
            WindowIds[Index] = 0;
        }
    }
    if (UserFilterId != 0)
    {
        ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, UserFilterId), STATUS_SUCCESS);
        UserFilterId = 0;
    }
    if (PlainFilterId != 0)
    {
        ok_eq_hex(FwpmFilterDeleteById0(EngineHandle, PlainFilterId), STATUS_SUCCESS);
        PlainFilterId = 0;
    }
    if (Case == WFPIDENT_USER_NONE)
    {
        return STATUS_SUCCESS;
    }

    RtlInitializeSid(Everyone, &WorldAuthority, 1);
    *RtlSubAuthoritySid(Everyone, 0) = SECURITY_WORLD_RID;
    /* A domain account no test machine has */
    RtlInitializeSid(Stranger, &NtAuthority, 5);
    *RtlSubAuthoritySid(Stranger, 0) = SECURITY_NT_NON_UNIQUE;
    *RtlSubAuthoritySid(Stranger, 1) = 1111;
    *RtlSubAuthoritySid(Stranger, 2) = 2222;
    *RtlSubAuthoritySid(Stranger, 3) = 3333;
    *RtlSubAuthoritySid(Stranger, 4) = 4444;

    Aces[0].Deny = FALSE;
    Aces[0].Sid = Everyone;
    switch (Case)
    {
        case WFPIDENT_USER_TCP_STRANGER:
        case WFPIDENT_USER_TCP_NOT_STRANGER:
        case WFPIDENT_USER_WINDOW:
        case WFPIDENT_USER_WINDOW_AND_BLOCK:
        case WFPIDENT_USER_WINDOW_SWAP:
            Aces[0].Sid = Stranger;
            break;
        case WFPIDENT_USER_TCP_DENY_FIRST:
            Aces[0].Deny = TRUE;
            Aces[1].Deny = FALSE;
            Aces[1].Sid = Everyone;
            AceCount = 2;
            break;
    }
    SdBlob.size = BuildSd(SdBuffer, sizeof(SdBuffer), Aces, AceCount);
    SdBlob.data = SdBuffer;
    if (Case == WFPIDENT_USER_INVALID_SD)
    {
        /* Not a descriptor: the DACL offset points past the end */
        ((PISECURITY_DESCRIPTOR_RELATIVE)SdBuffer)->Dacl = sizeof(SdBuffer) * 2;
    }

    RtlZeroMemory(&Filter, sizeof(Filter));
    RtlZeroMemory(Conditions, sizeof(Conditions));
    Filter.displayData.name = L"LiberNT WFP identity test user filter";
    Filter.action.type = FWP_ACTION_BLOCK;
    Filter.subLayerKey = IDENT_SUBLAYER;
    Filter.weight.type = FWP_EMPTY;
    Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
    Conditions[0].matchType = FWP_MATCH_EQUAL;
    Conditions[0].conditionValue.type = FWP_UINT8;
    Conditions[1].matchType = FWP_MATCH_EQUAL;
    Conditions[1].conditionValue.type = FWP_UINT16;
    if (Case == WFPIDENT_USER_UDP_EVERYONE)
    {
        Filter.layerKey = FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4;
        Conditions[0].conditionValue.uint8 = IPPROTO_UDP;
        Conditions[1].fieldKey = FWPM_CONDITION_IP_LOCAL_PORT;
        Conditions[1].conditionValue.uint16 = WFPIDENT_USER_UDP_PORT;
    }
    else
    {
        Filter.layerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
        Conditions[0].conditionValue.uint8 = IPPROTO_TCP;
        Conditions[1].fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
        Conditions[1].conditionValue.uint16 = WFPIDENT_USER_TCP_PORT;
    }
    if (Case == WFPIDENT_USER_REMOTE_AND_BLOCK)
    {
        /* A BLOCK decided by a filter of no policy: never suppressed */
        Filter.numFilterConditions = 2;
        Filter.filterCondition = Conditions;
        Status = FwpmFilterAdd0(EngineHandle, &Filter, NULL, &PlainFilterId);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
        {
            PlainFilterId = 0;
        }
    }
    Conditions[2].fieldKey = (Case == WFPIDENT_USER_REMOTE_USER || Case == WFPIDENT_USER_REMOTE_AND_BLOCK) ?
                             FWPM_CONDITION_ALE_REMOTE_USER_ID :
                             Case == WFPIDENT_USER_SD_ON_PORT ? FWPM_CONDITION_IP_LOCAL_PORT :
                             FWPM_CONDITION_ALE_USER_ID;
    Conditions[2].matchType = Case == WFPIDENT_USER_TCP_NOT_STRANGER ? FWP_MATCH_NOT_EQUAL :
                              Case == WFPIDENT_USER_RANGE_MATCH ? FWP_MATCH_GREATER : FWP_MATCH_EQUAL;
    Conditions[2].conditionValue.type = FWP_SECURITY_DESCRIPTOR_TYPE;
    Conditions[2].conditionValue.sd = &SdBlob;
    Filter.numFilterConditions = 3;
    Filter.filterCondition = Conditions;
    if (Case == WFPIDENT_USER_WINDOW || Case == WFPIDENT_USER_WINDOW_AND_BLOCK)
    {
        return AddWindow(&Filter, Case == WFPIDENT_USER_WINDOW_AND_BLOCK);
    }
    if (Case == WFPIDENT_USER_WINDOW_SWAP)
    {
        Status = AddWindow(&Filter, TRUE);
        return NT_SUCCESS(Status) ? StartSwapper(&Filter) : Status;
    }
    if (Case == WFPIDENT_USER_SD_SHAPES)
    {
        return AddSdShapes(&Filter, &SdBlob);
    }
    if (Case == WFPIDENT_USER_FAILED_WINDOW)
    {
        Status = AddWindow(&Filter, TRUE);
        if (NT_SUCCESS(Status))
        {
            AuthorizeWithoutIdentity();
        }
        return Status;
    }

    Status = FwpmFilterAdd0(EngineHandle, &Filter, NULL, &UserFilterId);
    if (!NT_SUCCESS(Status))
    {
        UserFilterId = 0;
    }
    return Status;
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

    *DeviceName = L"WfpIdent";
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

/* Engine handles for the mode switch, opened and used from different identities */
typedef struct _HANDLE_WORK
{
    BOOLEAN Open;      /* TRUE: open Handle; FALSE: send a mode switch on Handle */
    HANDLE Handle;
    NTSTATUS Status;
} HANDLE_WORK, *PHANDLE_WORK;

static
NTSTATUS
OpenEngineHandle(
    _Out_ PHANDLE Handle)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(WFP_ENGINE_DEVICE_NAME);
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    return ZwCreateFile(Handle, GENERIC_READ | GENERIC_WRITE, &Attributes, &Iosb, NULL,
                        FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, FILE_NON_DIRECTORY_FILE, NULL, 0);
}

/* Switch to the mode already in force, so a success changes nothing */
static
NTSTATUS
ResendMode(
    _In_ HANDLE Handle)
{
    IO_STATUS_BLOCK Iosb;
    WFP_IOCTL_SET_MODE Set;
    ULONG Mode = 0;
    NTSTATUS Status;

    Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, IOCTL_WFP_GET_MODE,
                                   NULL, 0, &Mode, sizeof(Mode));
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    RtlZeroMemory(&Set, sizeof(Set));
    Set.Mode = Mode;
    return ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb, IOCTL_WFP_SET_MODE,
                                 &Set, sizeof(Set), NULL, 0);
}

static
VOID
NTAPI
HandleWorkThread(
    _In_ PVOID Context)
{
    PHANDLE_WORK Work = Context;

    Work->Status = Work->Open ? OpenEngineHandle(&Work->Handle) : ResendMode(Work->Handle);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
RunOnSystemThread(
    _Inout_ PHANDLE_WORK Work)
{
    PVOID ThreadObject;
    HANDLE Thread;
    NTSTATUS Status;

    Work->Status = STATUS_UNSUCCESSFUL;
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, HandleWorkThread, Work);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, &ThreadObject, NULL);
    ZwClose(Thread);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    KeWaitForSingleObject(ThreadObject, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(ThreadObject);
    return Work->Status;
}

/* Runs in the test user's thread */
static
VOID
TestHandleIdentity(
    _Out_ PWFPIDENT_HANDLE_RESULT Result)
{
    HANDLE_WORK Work;

    Result->UserOpenedSystemSends = Result->SystemOpenedUserSends = STATUS_UNSUCCESSFUL;

    Work.Open = FALSE;
    Result->UserOpenedSystemSends = OpenEngineHandle(&Work.Handle);
    if (NT_SUCCESS(Result->UserOpenedSystemSends))
    {
        Result->UserOpenedSystemSends = RunOnSystemThread(&Work);
        ZwClose(Work.Handle);
    }

    Work.Open = TRUE;
    Result->SystemOpenedUserSends = RunOnSystemThread(&Work);
    if (NT_SUCCESS(Result->SystemOpenedUserSends))
    {
        Result->SystemOpenedUserSends = ResendMode(Work.Handle);
        ZwClose(Work.Handle);
    }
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

    UNREFERENCED_PARAMETER(InLength);

    switch (ControlCode)
    {
        case IOCTL_WFPIDENT_SETUP:
            TestSetup(DeviceObject);
            break;
        case IOCTL_WFPIDENT_RESET:
            KeAcquireSpinLock(&RecordLock, &OldIrql);
            RtlZeroMemory(Records, sizeof(Records));
            KeReleaseSpinLock(&RecordLock, OldIrql);
            break;
        case IOCTL_WFPIDENT_QUERY:
            if (Buffer == NULL || *OutLength < sizeof(Records))
            {
                return STATUS_BUFFER_TOO_SMALL;
            }
            KeAcquireSpinLock(&RecordLock, &OldIrql);
            RtlCopyMemory(Buffer, Records, sizeof(Records));
            KeReleaseSpinLock(&RecordLock, OldIrql);
            *OutLength = sizeof(Records);
            break;
        case IOCTL_WFPIDENT_USER:
            if (Buffer == NULL || InLength < sizeof(ULONG) || *OutLength < sizeof(NTSTATUS))
            {
                return STATUS_INVALID_PARAMETER;
            }
            *(PNTSTATUS)Buffer = SetUserFilter(*(PULONG)Buffer);
            *OutLength = sizeof(NTSTATUS);
            break;
        case IOCTL_WFPIDENT_HANDLE:
            if (Buffer == NULL || *OutLength < sizeof(WFPIDENT_HANDLE_RESULT))
            {
                return STATUS_BUFFER_TOO_SMALL;
            }
            TestHandleIdentity(Buffer);
            *OutLength = sizeof(WFPIDENT_HANDLE_RESULT);
            break;
        case IOCTL_WFPIDENT_TEARDOWN:
            TestTeardown();
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}
