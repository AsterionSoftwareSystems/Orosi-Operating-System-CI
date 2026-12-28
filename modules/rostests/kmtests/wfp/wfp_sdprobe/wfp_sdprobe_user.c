/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows Filtering Platform: security descriptors and access of management objects
 *              (probe). Prints the descriptor of the engine, the net events, a layer and of the
 *              provider, sublayer, callout and filters a session adds, and what a second session of
 *              the same user may do with them. It asserts nothing: it records what the system
 *              does, to compare with Windows. Runs on Windows; skipped where the WFP engine is
 *              this system's own device.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <sddl.h>
#include <initguid.h>
#include <fwpmu.h>

DEFINE_GUID(SDPROBE_PROVIDER, 0x5b7c2e14, 0x8d3f, 0x4a90, 0xb1, 0x6e, 0x27, 0x9c, 0x40, 0xd5, 0x13, 0x01);
DEFINE_GUID(SDPROBE_SUBLAYER, 0x5b7c2e14, 0x8d3f, 0x4a90, 0xb1, 0x6e, 0x27, 0x9c, 0x40, 0xd5, 0x13, 0x02);
DEFINE_GUID(SDPROBE_CALLOUT, 0x5b7c2e14, 0x8d3f, 0x4a90, 0xb1, 0x6e, 0x27, 0x9c, 0x40, 0xd5, 0x13, 0x03);
DEFINE_GUID(SDPROBE_FILTER, 0x5b7c2e14, 0x8d3f, 0x4a90, 0xb1, 0x6e, 0x27, 0x9c, 0x40, 0xd5, 0x13, 0x04);
DEFINE_GUID(SDPROBE_FILTER_SD, 0x5b7c2e14, 0x8d3f, 0x4a90, 0xb1, 0x6e, 0x27, 0x9c, 0x40, 0xd5, 0x13, 0x05);

#define SDPROBE_PORT 47391
#define SDPROBE_INFO (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION)

/* Not declared by this tree's fwpmu.h: resolved by name */
typedef DWORD (WINAPI *ENGINE_GET_SECURITY)(HANDLE, SECURITY_INFORMATION, PSID *, PSID *, PACL *, PACL *,
                                            PSECURITY_DESCRIPTOR *);
typedef DWORD (WINAPI *BY_KEY_GET_SECURITY)(HANDLE, const GUID *, SECURITY_INFORMATION, PSID *, PSID *, PACL *,
                                            PACL *, PSECURITY_DESCRIPTOR *);

static HMODULE Fwpuclnt;

static
VOID
PrintDescriptor(
    _In_ PCSTR What,
    _In_ DWORD Error,
    _In_opt_ PSECURITY_DESCRIPTOR Descriptor)
{
    LPWSTR Text = NULL;

    if (Error != ERROR_SUCCESS || Descriptor == NULL)
    {
        trace("WfpSdProbe %s: error 0x%lx\n", What, Error);
        return;
    }
    if (!ConvertSecurityDescriptorToStringSecurityDescriptorW(Descriptor, SDDL_REVISION_1, SDPROBE_INFO, &Text, NULL))
    {
        trace("WfpSdProbe %s: no SDDL, error %lu\n", What, GetLastError());
        return;
    }
    trace("WfpSdProbe %s: %ls\n", What, Text);
    LocalFree(Text);
}

static
VOID
PrintEngine(
    _In_ HANDLE Engine,
    _In_ PCSTR Export,
    _In_ PCSTR What)
{
    ENGINE_GET_SECURITY Get = (ENGINE_GET_SECURITY)GetProcAddress(Fwpuclnt, Export);
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PSID Owner = NULL, Group = NULL;
    PACL Dacl = NULL, Sacl = NULL;
    DWORD Error;

    if (Get == NULL)
    {
        trace("WfpSdProbe %s: %s not exported\n", What, Export);
        return;
    }
    Error = Get(Engine, SDPROBE_INFO, &Owner, &Group, &Dacl, &Sacl, &Descriptor);
    PrintDescriptor(What, Error, Descriptor);
    if (Error == ERROR_SUCCESS && Descriptor != NULL)
        FwpmFreeMemory0((void **)&Descriptor);
}

static
VOID
PrintByKey(
    _In_ HANDLE Engine,
    _In_ PCSTR Export,
    _In_ const GUID *Key,
    _In_ PCSTR What)
{
    BY_KEY_GET_SECURITY Get = (BY_KEY_GET_SECURITY)GetProcAddress(Fwpuclnt, Export);
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PSID Owner = NULL, Group = NULL;
    PACL Dacl = NULL, Sacl = NULL;
    DWORD Error;

    if (Get == NULL)
    {
        trace("WfpSdProbe %s: %s not exported\n", What, Export);
        return;
    }
    Error = Get(Engine, Key, SDPROBE_INFO, &Owner, &Group, &Dacl, &Sacl, &Descriptor);
    PrintDescriptor(What, Error, Descriptor);
    if (Error == ERROR_SUCCESS && Descriptor != NULL)
        FwpmFreeMemory0((void **)&Descriptor);
}

static
DWORD
OpenEngine(
    _In_ BOOL Dynamic,
    _Out_ HANDLE *Engine)
{
    FWPM_SESSION0 Session;

    ZeroMemory(&Session, sizeof(Session));
    Session.flags = Dynamic ? FWPM_SESSION_FLAG_DYNAMIC : 0;
    return FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, Engine);
}

static
DWORD
AddFilter(
    _In_ HANDLE Engine,
    _In_ const GUID *Key,
    _In_opt_ PSECURITY_DESCRIPTOR Descriptor)
{
    FWPM_FILTER_CONDITION0 Condition;
    FWPM_FILTER0 Filter;

    ZeroMemory(&Filter, sizeof(Filter));
    ZeroMemory(&Condition, sizeof(Condition));
    Filter.filterKey = *Key;
    Filter.displayData.name = L"LiberNT WFP security probe filter";
    Filter.layerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Filter.subLayerKey = SDPROBE_SUBLAYER;
    Filter.weight.type = FWP_EMPTY;
    Filter.action.type = FWP_ACTION_PERMIT;
    Condition.fieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    Condition.matchType = FWP_MATCH_EQUAL;
    Condition.conditionValue.type = FWP_UINT16;
    Condition.conditionValue.uint16 = SDPROBE_PORT;
    Filter.numFilterConditions = 1;
    Filter.filterCondition = &Condition;
    return FwpmFilterAdd0(Engine, &Filter, Descriptor, NULL);
}

START_TEST(WfpSdProbe)
{
    HANDLE Engine = NULL, Other = NULL, Device;
    PSECURITY_DESCRIPTOR Restricted = NULL;
    FWPM_PROVIDER0 Provider;
    FWPM_SUBLAYER0 SubLayer;
    FWPM_CALLOUT0 Callout;
    DWORD Error;

    /* The probe is for Windows: there the engine is behind BFE, here it is this device */
    Device = CreateFileW(L"\\\\.\\WfpEngine", 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Device != INVALID_HANDLE_VALUE)
    {
        CloseHandle(Device);
        skip(FALSE, "a probe for Windows: this system has its own WFP engine device\n");
        return;
    }
    Fwpuclnt = GetModuleHandleW(L"fwpuclnt.dll");
    ok(Fwpuclnt != NULL, "fwpuclnt.dll is not loaded\n");
    if (Fwpuclnt == NULL)
        return;

    Error = OpenEngine(TRUE, &Engine);
    ok_eq_hex(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        return;

    /* What exists before this session adds anything */
    PrintEngine(Engine, "FwpmEngineGetSecurityInfo0", "engine");
    PrintEngine(Engine, "FwpmNetEventsGetSecurityInfo0", "net events");
    PrintByKey(Engine, "FwpmLayerGetSecurityInfoByKey0", &FWPM_LAYER_ALE_AUTH_CONNECT_V4, "layer ALE_AUTH_CONNECT_V4");

    /* Objects added with no descriptor: what the engine gives them */
    ZeroMemory(&Provider, sizeof(Provider));
    Provider.providerKey = SDPROBE_PROVIDER;
    Provider.displayData.name = L"LiberNT WFP security probe provider";
    trace("WfpSdProbe provider add: 0x%lx\n", FwpmProviderAdd0(Engine, &Provider, NULL));
    PrintByKey(Engine, "FwpmProviderGetSecurityInfoByKey0", &SDPROBE_PROVIDER, "provider");

    ZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = SDPROBE_SUBLAYER;
    SubLayer.displayData.name = L"LiberNT WFP security probe sublayer";
    SubLayer.weight = 0x100;
    trace("WfpSdProbe sublayer add: 0x%lx\n", FwpmSubLayerAdd0(Engine, &SubLayer, NULL));
    PrintByKey(Engine, "FwpmSubLayerGetSecurityInfoByKey0", &SDPROBE_SUBLAYER, "sublayer");

    ZeroMemory(&Callout, sizeof(Callout));
    Callout.calloutKey = SDPROBE_CALLOUT;
    Callout.displayData.name = L"LiberNT WFP security probe callout";
    Callout.applicableLayer = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    trace("WfpSdProbe callout add: 0x%lx\n", FwpmCalloutAdd0(Engine, &Callout, NULL, NULL));
    PrintByKey(Engine, "FwpmCalloutGetSecurityInfoByKey0", &SDPROBE_CALLOUT, "callout");

    trace("WfpSdProbe filter add: 0x%lx\n", AddFilter(Engine, &SDPROBE_FILTER, NULL));
    PrintByKey(Engine, "FwpmFilterGetSecurityInfoByKey0", &SDPROBE_FILTER, "filter");

    /* A filter added with a descriptor of its own: SYSTEM only */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)", SDDL_REVISION_1, &Restricted, NULL))
    {
        trace("WfpSdProbe filter add with D:(A;;GA;;;SY): 0x%lx\n", AddFilter(Engine, &SDPROBE_FILTER_SD, Restricted));
        PrintByKey(Engine, "FwpmFilterGetSecurityInfoByKey0", &SDPROBE_FILTER_SD, "filter with descriptor");
        LocalFree(Restricted);
    }

    /* A second session of the same user and process, dynamic and not */
    Error = OpenEngine(FALSE, &Other);
    trace("WfpSdProbe second session open: 0x%lx\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        PrintByKey(Other, "FwpmFilterGetSecurityInfoByKey0", &SDPROBE_FILTER, "filter, seen by the second session");
        trace("WfpSdProbe second session deletes the first's filter: 0x%lx\n",
              FwpmFilterDeleteByKey0(Other, &SDPROBE_FILTER));
        trace("WfpSdProbe second session deletes the SYSTEM-only filter: 0x%lx\n",
              FwpmFilterDeleteByKey0(Other, &SDPROBE_FILTER_SD));
        trace("WfpSdProbe second session deletes the first's callout: 0x%lx\n",
              FwpmCalloutDeleteByKey0(Other, &SDPROBE_CALLOUT));
        FwpmEngineClose0(Other);
    }

    /* The first session deletes what is left; closing it would too (dynamic) */
    trace("WfpSdProbe owner deletes the SYSTEM-only filter: 0x%lx\n", FwpmFilterDeleteByKey0(Engine, &SDPROBE_FILTER_SD));
    FwpmFilterDeleteByKey0(Engine, &SDPROBE_FILTER);
    FwpmCalloutDeleteByKey0(Engine, &SDPROBE_CALLOUT);
    FwpmSubLayerDeleteByKey0(Engine, &SDPROBE_SUBLAYER);
    FwpmProviderDeleteByKey0(Engine, &SDPROBE_PROVIDER);
    FwpmEngineClose0(Engine);
}
