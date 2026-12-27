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

#include "wfp_ident.h"

DEFINE_GUID(IDENT_SUBLAYER, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x01);
DEFINE_GUID(IDENT_CONNECT_CALLOUT, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x02);
DEFINE_GUID(IDENT_ACCEPT_CALLOUT, 0x6b1e3f42, 0x2d7a, 0x4c90, 0x8e, 0x15, 0x3a, 0x9c, 0x61, 0xd2, 0x47, 0x03);

static KMT_MESSAGE_HANDLER TestMessageHandler;

static HANDLE EngineHandle;
static UINT32 ConnectCalloutId, AcceptCalloutId;
static KSPIN_LOCK RecordLock;
static WFPIDENT_RECORD Records[WFPIDENT_CASES];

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

    UNREFERENCED_PARAMETER(LayerData);
    UNREFERENCED_PARAMETER(ClassifyContext);
    UNREFERENCED_PARAMETER(Filter);
    UNREFERENCED_PARAMETER(FlowContext);
    UNREFERENCED_PARAMETER(Out);

    Record(Protocol == IPPROTO_TCP ? WFPIDENT_TCP_CONNECT : WFPIDENT_UDP_CONNECT,
           Meta, &Values->incomingValue[FWPS_FIELD_ALE_AUTH_CONNECT_V4_ALE_APP_ID].value);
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
    Status = AddFilter(&FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4, &IDENT_ACCEPT_CALLOUT, IPPROTO_TCP,
                       &FWPM_CONDITION_IP_LOCAL_PORT, WFPIDENT_TCP_PORT);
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
        case IOCTL_WFPIDENT_TEARDOWN:
            TestTeardown();
            break;
        default:
            return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}
