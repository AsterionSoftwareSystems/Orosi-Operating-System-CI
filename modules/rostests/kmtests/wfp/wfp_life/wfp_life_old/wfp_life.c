/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     What a connectionless endpoint's classification state costs over time
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <ndis.h>
#include <initguid.h>
#include <fwpsk.h>
#include <fwpmk.h>

#define NDEBUG
#include <debug.h>

#include "wfp_life.h"
#include "../wfp_testmode.h"

#define AF_INET 2
#define REMOTE_SLOTS 8

DEFINE_GUID(TEST_SUBLAYER, 0x3a51c7d2, 0x6b84, 0x4f19, 0xa2, 0x7d, 0x18, 0x5e, 0x93, 0x0c, 0x44, 0x01);
DEFINE_GUID(TEST_DATAGRAM_CALLOUT, 0x3a51c7d2, 0x6b84, 0x4f19, 0xa2, 0x7d, 0x18, 0x5e, 0x93, 0x0c, 0x44, 0x02);
DEFINE_GUID(TEST_CONNECT_CALLOUT, 0x3a51c7d2, 0x6b84, 0x4f19, 0xa2, 0x7d, 0x18, 0x5e, 0x93, 0x0c, 0x44, 0x03);
DEFINE_GUID(TEST_ACCEPT_CALLOUT, 0x3a51c7d2, 0x6b84, 0x4f19, 0xa2, 0x7d, 0x18, 0x5e, 0x93, 0x0c, 0x44, 0x04);

/* One layer's tally. The interval is what tells a cached authorisation from one taken for every
   datagram: a state entry that lives shows as a single classification with a long silence after
   it, and no state at all shows as one classification per datagram. */
typedef struct _LAYER_TALLY
{
    volatile LONG Count;
    LARGE_INTEGER First;
    LARGE_INTEGER Last;
    ULONG Remotes[REMOTE_SLOTS];
    volatile LONG RemoteCount;
} LAYER_TALLY, *PLAYER_TALLY;

static HANDLE EngineHandle;
static UINT32 CalloutIds[3];
static volatile LONG Armed;
static LAYER_TALLY Datagram;
static LAYER_TALLY Connect;
static LAYER_TALLY Accept;

static
VOID
Tally(
    _Inout_ PLAYER_TALLY Layer,
    _In_ ULONG Remote)
{
    LARGE_INTEGER Now;
    LONG Index, Slots;

    if (InterlockedCompareExchange(&Armed, 1, 1) != 1)
    {
        return;
    }

    KeQuerySystemTime(&Now);
    if (InterlockedIncrement(&Layer->Count) == 1)
    {
        Layer->First = Now;
    }
    Layer->Last = Now;

    /* How many different peers the layer was entered for, which is what says whether state is
       kept per destination or per endpoint. */
    Slots = InterlockedCompareExchange(&Layer->RemoteCount, 0, 0);
    for (Index = 0; Index < Slots && Index < REMOTE_SLOTS; Index++)
    {
        if (Layer->Remotes[Index] == Remote)
        {
            return;
        }
    }
    if (Slots < REMOTE_SLOTS)
    {
        Layer->Remotes[Slots] = Remote;
        InterlockedIncrement(&Layer->RemoteCount);
    }
}

static
VOID
NTAPI
DatagramClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Metadata,
    _Inout_opt_ PVOID LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *ClassifyOut)
{
    UNREFERENCED_PARAMETER(Metadata);
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);

    Tally(&Datagram,
          Values->incomingValue[FWPS_FIELD_DATAGRAM_DATA_V4_IP_REMOTE_ADDRESS].value.uint32);
    ClassifyOut->actionType = FWP_ACTION_CONTINUE;
}

static
VOID
NTAPI
ConnectClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Metadata,
    _Inout_opt_ PVOID LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *ClassifyOut)
{
    UNREFERENCED_PARAMETER(Metadata);
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);

    Tally(&Connect,
          Values->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_IP_REMOTE_ADDRESS].value.uint32);
    ClassifyOut->actionType = FWP_ACTION_PERMIT;
}

static
VOID
NTAPI
AcceptClassify(
    _In_ const FWPS_INCOMING_VALUES0 *Values,
    _In_ const FWPS_INCOMING_METADATA_VALUES0 *Metadata,
    _Inout_opt_ PVOID LayerData,
    _In_opt_ const void *ClassifyContext,
    _In_ const FWPS_FILTER3 *Filter,
    _In_ UINT64 FlowContext,
    _Inout_ FWPS_CLASSIFY_OUT0 *ClassifyOut)
{
    UNREFERENCED_PARAMETER(Metadata);
    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);

    Tally(&Accept,
          Values->incomingValue[FWPS_FIELD_ALE_AUTH_RECV_ACCEPT_V4_IP_REMOTE_ADDRESS].value.uint32);
    ClassifyOut->actionType = FWP_ACTION_PERMIT;
}

static
NTSTATUS
NTAPI
TestNotify(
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
    _In_ FWPS_CALLOUT_CLASSIFY_FN3 ClassifyFn,
    _In_ FWP_ACTION_TYPE Action,
    _Out_ UINT32 *CalloutId)
{
    FWPS_CALLOUT3 Callout;
    FWPM_CALLOUT0 Management;
    FWPM_FILTER0 FilterAdd;
    NTSTATUS Status;

    RtlZeroMemory(&Callout, sizeof(Callout));
    Callout.calloutKey = *CalloutKey;
    Callout.classifyFn = ClassifyFn;
    Callout.notifyFn = TestNotify;
    Status = FwpsCalloutRegister3(DeviceObject, &Callout, CalloutId);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlZeroMemory(&Management, sizeof(Management));
    Management.calloutKey = *CalloutKey;
    Management.displayData.name = L"LiberNT WFP lifetime test callout";
    Management.displayData.description = L"LiberNT WFP lifetime test callout";
    Management.applicableLayer = *LayerKey;
    Status = FwpmCalloutAdd0(EngineHandle, &Management, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    RtlZeroMemory(&FilterAdd, sizeof(FilterAdd));
    FilterAdd.layerKey = *LayerKey;
    FilterAdd.displayData.name = L"LiberNT WFP lifetime test filter";
    FilterAdd.displayData.description = L"LiberNT WFP lifetime test filter";
    FilterAdd.action.type = Action;
    FilterAdd.action.calloutKey = *CalloutKey;
    FilterAdd.subLayerKey = TEST_SUBLAYER;
    FilterAdd.weight.type = FWP_EMPTY;
    return FwpmFilterAdd0(EngineHandle, &FilterAdd, NULL, NULL);
}

static
VOID
TestSetup(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    FWPM_SUBLAYER0 SubLayer;
    FWPM_SESSION0 Session;
    NTSTATUS Status;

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
    SubLayer.subLayerKey = TEST_SUBLAYER;
    SubLayer.displayData.name = L"LiberNT WFP lifetime test sublayer";
    SubLayer.displayData.description = L"LiberNT WFP lifetime test sublayer";
    SubLayer.weight = 0x100;
    Status = FwpmSubLayerAdd0(EngineHandle, &SubLayer, NULL);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Status = AddCallout(DeviceObject, &TEST_DATAGRAM_CALLOUT, &FWPM_LAYER_DATAGRAM_DATA_V4,
                        DatagramClassify, FWP_ACTION_CALLOUT_INSPECTION, &CalloutIds[0]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &TEST_CONNECT_CALLOUT, &FWPM_LAYER_ALE_AUTH_CONNECT_V4,
                        ConnectClassify, FWP_ACTION_CALLOUT_TERMINATING, &CalloutIds[1]);
    ok_eq_hex(Status, STATUS_SUCCESS);
    Status = AddCallout(DeviceObject, &TEST_ACCEPT_CALLOUT, &FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4,
                        AcceptClassify, FWP_ACTION_CALLOUT_TERMINATING, &CalloutIds[2]);
    ok_eq_hex(Status, STATUS_SUCCESS);

    Status = FwpmTransactionCommit0(EngineHandle);
    ok_eq_hex(Status, STATUS_SUCCESS);
}

static
VOID
Report(
    _In_ PCSTR Phase,
    _In_ PCSTR LayerName,
    _In_ const LAYER_TALLY *Layer)
{
    LONG Count = InterlockedCompareExchange((volatile LONG *)&Layer->Count, 0, 0);
    LONGLONG Span = Count > 1 ? (Layer->Last.QuadPart - Layer->First.QuadPart) / 10000 : 0;

    /* UNMEASURED on Windows: this run reports what the stack does rather than asking for a number,
       because what a connectionless endpoint's state costs over time, and how long it lives, has
       not been measured on Windows yet. The counts and the span between the first and the last
       classification are what that measurement will be compared against. */
    trace("%s %s: %ld classification(s) over %lld ms, %ld distinct peer(s)\n",
          Phase, LayerName, Count, Span,
          InterlockedCompareExchange((volatile LONG *)&Layer->RemoteCount, 0, 0));
}

static
VOID
CheckBurst(VOID)
{
    LONG Count = InterlockedCompareExchange(&Datagram.Count, 0, 0);

    Report("burst", "DATAGRAM_DATA_V4", &Datagram);
    Report("burst", "ALE_AUTH_CONNECT_V4", &Connect);
    Report("burst", "ALE_AUTH_RECV_ACCEPT_V4", &Accept);

    /* Whatever state the stack keeps, every datagram of a burst is data, and the datagram layer is
       where data is classified: the send and its arrival on the loopback each count. */
    ok(Count >= WFPLIFE_BURST, "a burst of %u datagrams was classified %ld time(s) at the "
       "datagram layer, expected at least one each\n", (ULONG)WFPLIFE_BURST, Count);
}

static
VOID
CheckIdle(VOID)
{
    Report("after idle", "DATAGRAM_DATA_V4", &Datagram);
    Report("after idle", "ALE_AUTH_CONNECT_V4", &Connect);
    Report("after idle", "ALE_AUTH_RECV_ACCEPT_V4", &Accept);
}

static
VOID
CheckGroups(VOID)
{
    Report("groups", "DATAGRAM_DATA_V4", &Datagram);
    Report("groups", "ALE_AUTH_CONNECT_V4", &Connect);

    /* Three destinations were used, and a layer entered for all three has seen three peers. How
       many of them get state of their own is the measurement this reports for. */
    ok(InterlockedCompareExchange(&Datagram.RemoteCount, 0, 0) >= 1,
       "the datagram layer saw no peer at all for the group traffic\n");
}

static
VOID
TestTeardown(VOID)
{
    ULONG Index;

    if (EngineHandle != NULL)
    {
        FwpmEngineClose0(EngineHandle);
        EngineHandle = NULL;
    }
    for (Index = 0; Index < RTL_NUMBER_OF(CalloutIds); Index++)
    {
        if (CalloutIds[Index] != 0)
        {
            ok_eq_hex(FwpsCalloutUnregisterById0(CalloutIds[Index]), STATUS_SUCCESS);
            CalloutIds[Index] = 0;
        }
    }
}

static
NTSTATUS
TestMessageHandler(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ ULONG ControlCode,
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T InLength,
    _Inout_ PSIZE_T OutLength)
{
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(InLength);
    UNREFERENCED_PARAMETER(OutLength);

    switch (ControlCode)
    {
        case IOCTL_WFPLIFE_SETUP:
            TestSetup(DeviceObject);
            break;

        case IOCTL_WFPLIFE_ARM:
            RtlZeroMemory(&Datagram, sizeof(Datagram));
            RtlZeroMemory(&Connect, sizeof(Connect));
            RtlZeroMemory(&Accept, sizeof(Accept));
            InterlockedExchange(&Armed, 1);
            break;

        case IOCTL_WFPLIFE_BURST:
            CheckBurst();
            break;

        case IOCTL_WFPLIFE_IDLE:
            CheckIdle();
            break;

        case IOCTL_WFPLIFE_GROUPS:
            CheckGroups();
            InterlockedExchange(&Armed, 0);
            break;

        case IOCTL_WFPLIFE_TEARDOWN:
            TestTeardown();
            break;

        default:
            return STATUS_NOT_SUPPORTED;
    }

    return STATUS_SUCCESS;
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

    *DeviceName = L"WfpLife";
    /* a callout driver is not firewall policy: its verdicts hold while the mode is Off */
    ok_eq_hex(WfpTestSetMode(0), STATUS_SUCCESS);
    KmtRegisterMessageHandler(0, NULL, TestMessageHandler);
    return STATUS_SUCCESS;
}

VOID
TestUnload(
    IN PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();

    UNREFERENCED_PARAMETER(DriverObject);

    (VOID)WfpTestSetMode(0);
}
