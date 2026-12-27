/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WFP dynamic-session object ownership test
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * A dynamic session's objects are removed when the session closes, except a sublayer
 * still used by another session's filter, which stays. That sublayer must then belong
 * to no session: opening and closing later dynamic sessions must not remove it.
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <fwpmu.h>

/* {6f1a8d52-3c4e-4b7a-9e21-5d0c7b8a4f11} */
static const GUID WfpOwnerKeptSubLayer =
    { 0x6f1a8d52, 0x3c4e, 0x4b7a, { 0x9e, 0x21, 0x5d, 0x0c, 0x7b, 0x8a, 0x4f, 0x11 } };
/* {6f1a8d52-3c4e-4b7a-9e21-5d0c7b8a4f12} */
static const GUID WfpOwnerDroppedSubLayer =
    { 0x6f1a8d52, 0x3c4e, 0x4b7a, { 0x9e, 0x21, 0x5d, 0x0c, 0x7b, 0x8a, 0x4f, 0x12 } };

#define WFPOWNER_LATER_SESSIONS 32

static
HANDLE
OpenEngine(
    _In_ BOOL Dynamic)
{
    FWPM_SESSION0 Session;
    HANDLE Engine = NULL;
    DWORD Error;

    ZeroMemory(&Session, sizeof(Session));
    Session.flags = Dynamic ? FWPM_SESSION_FLAG_DYNAMIC : 0;
    Error = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &Engine);
    ok_eq_hex(Error, ERROR_SUCCESS);
    return Error == ERROR_SUCCESS ? Engine : NULL;
}

static
DWORD
AddSubLayer(
    _In_ HANDLE Engine,
    _In_ const GUID *Key)
{
    FWPM_SUBLAYER0 SubLayer;

    ZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = *Key;
    SubLayer.displayData.name = L"LiberNT WFP owner test sublayer";
    SubLayer.weight = 0x100;
    return FwpmSubLayerAdd0(Engine, &SubLayer, NULL);
}

static
DWORD
AddPermitFilter(
    _In_ HANDLE Engine,
    _In_ const GUID *SubLayerKey,
    _Out_ UINT64 *Id)
{
    FWPM_FILTER0 Filter;

    ZeroMemory(&Filter, sizeof(Filter));
    Filter.layerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Filter.subLayerKey = *SubLayerKey;
    Filter.displayData.name = L"LiberNT WFP owner test filter";
    Filter.action.type = FWP_ACTION_PERMIT;
    Filter.weight.type = FWP_EMPTY;
    return FwpmFilterAdd0(Engine, &Filter, NULL, Id);
}

START_TEST(WfpOwner)
{
    HANDLE Static, Dynamic;
    UINT64 FilterId = 0;
    DWORD Error;
    ULONG i;

    Static = OpenEngine(FALSE);
    if (Static == NULL)
        return;

    /* Control: a dynamic session's unused sublayer goes away with the session */
    Dynamic = OpenEngine(TRUE);
    if (Dynamic != NULL)
    {
        ok_eq_hex(AddSubLayer(Dynamic, &WfpOwnerDroppedSubLayer), ERROR_SUCCESS);
        ok_eq_hex(FwpmEngineClose0(Dynamic), ERROR_SUCCESS);
        ok_eq_hex(AddSubLayer(Static, &WfpOwnerDroppedSubLayer), ERROR_SUCCESS);
        ok_eq_hex(FwpmSubLayerDeleteByKey0(Static, &WfpOwnerDroppedSubLayer), ERROR_SUCCESS);
    }

    /* A dynamic session's sublayer in use by another session's filter outlives the session */
    Dynamic = OpenEngine(TRUE);
    if (Dynamic == NULL)
        goto Cleanup;
    ok_eq_hex(AddSubLayer(Dynamic, &WfpOwnerKeptSubLayer), ERROR_SUCCESS);
    Error = AddPermitFilter(Static, &WfpOwnerKeptSubLayer, &FilterId);
    ok_eq_hex(Error, ERROR_SUCCESS);
    ok_eq_hex(FwpmEngineClose0(Dynamic), ERROR_SUCCESS);
    if (Error == ERROR_SUCCESS)
    {
        ok_eq_hex(FwpmFilterDeleteById0(Static, FilterId), ERROR_SUCCESS);
    }

    /* Later dynamic sessions, which may reuse the closed session's memory, do not own it */
    for (i = 0; i < WFPOWNER_LATER_SESSIONS; i++)
    {
        Dynamic = OpenEngine(TRUE);
        if (Dynamic != NULL)
        {
            FwpmEngineClose0(Dynamic);
        }
    }
    ok_eq_hex(AddSubLayer(Static, &WfpOwnerKeptSubLayer), (DWORD)FWP_E_ALREADY_EXISTS);

Cleanup:
    /* It stays until it is deleted explicitly */
    ok_eq_hex(FwpmSubLayerDeleteByKey0(Static, &WfpOwnerKeptSubLayer), ERROR_SUCCESS);
    ok_eq_hex(FwpmSubLayerDeleteByKey0(Static, &WfpOwnerKeptSubLayer), (DWORD)FWP_E_SUBLAYER_NOT_FOUND);
    FwpmEngineClose0(Static);
}
