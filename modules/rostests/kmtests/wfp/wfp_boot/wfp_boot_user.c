/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WFP boot-time filters: the rules for the boot-time store, through the
 *              reload hook of test images (a release image must reject it). A reload replaces
 *              the boot set of the running system until the next boot: test images only.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <initguid.h>
#include <fwpmu.h>
#include <drivers/wfp/wfpioctl.h>

#define FILTER_BYTES FIELD_OFFSET(WFP_IOCTL_FILTER, Conditions)

#ifdef WFP_TEST_HOOKS
static const GUID BootSubLayer = WFP_BOOT_GUID(0);
static const GUID Good = { 0x5b0e7c41, 0x2f6d, 0x4a93, { 0x8e, 0x17, 0x6c, 0x3a, 0x90, 0xd2, 0x4f, 0x01 } };
#endif

static
DWORD
Reload(
    _In_ HANDLE Device,
    _In_ ULONG Armed,
    _Out_ PWFP_IOCTL_BOOT_RESULT Result)
{
    WFP_IOCTL_BOOT_RELOAD Request;
    DWORD Bytes = 0;

    ZeroMemory(&Request, sizeof(Request));
    Request.Armed = Armed;
    FillMemory(Result, sizeof(*Result), 0xCC);
    if (!DeviceIoControl(Device, IOCTL_WFP_TEST_BOOT_RELOAD, &Request, sizeof(Request),
                         Result, sizeof(*Result), &Bytes, NULL))
    {
        return GetLastError();
    }
    ok_eq_ulong(Bytes, (DWORD)sizeof(*Result));
    return ERROR_SUCCESS;
}

#ifdef WFP_TEST_HOOKS
static
VOID
CheckResult(
    _In_ HANDLE Device,
    _In_ ULONG Armed,
    _In_ ULONG Outcome,
    _In_ ULONG Values,
    _In_ ULONG Admitted,
    _In_ ULONG Loaded,
    _In_ int Line)
{
    WFP_IOCTL_BOOT_RESULT Result;
    DWORD Error = Reload(Device, Armed, &Result);

    ok(Error == ERROR_SUCCESS, "line %d: reload failed: %lu\n", Line, Error);
    if (Error != ERROR_SUCCESS)
        return;
    ok(Result.Outcome == Outcome, "line %d: outcome %lu, expected %lu\n", Line, Result.Outcome, Outcome);
    ok(Result.Values == Values && Result.Admitted == Admitted && Result.Refused == Values - Admitted,
       "line %d: values %lu admitted %lu refused %lu, expected %lu %lu %lu\n", Line, Result.Values,
       Result.Admitted, Result.Refused, Values, Admitted, Values - Admitted);
    ok(Result.Loaded == Loaded, "line %d: loaded %lu filters, expected %lu\n", Line, Result.Loaded, Loaded);
}

/* A filter with this key exists: adding another one with the same key from a test session fails */
static
BOOL
FilterExists(
    _In_ HANDLE Engine,
    _In_ const GUID *Key)
{
    FWPM_FILTER0 Filter;
    DWORD Error;

    ZeroMemory(&Filter, sizeof(Filter));
    Filter.filterKey = *Key;
    Filter.layerKey = FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4;
    Filter.action.type = FWP_ACTION_PERMIT;
    Filter.weight.type = FWP_EMPTY;
    Error = FwpmFilterAdd0(Engine, &Filter, NULL, NULL);
    if (Error == ERROR_SUCCESS)
    {
        ok_eq_hex(FwpmFilterDeleteByKey0(Engine, Key), ERROR_SUCCESS);
        return FALSE;
    }
    ok(Error == (DWORD)FWP_E_ALREADY_EXISTS, "probe add failed: 0x%lx\n", Error);
    return TRUE;
}

static
VOID
CheckSynthetic(
    _In_ HANDLE Engine,
    _In_ BOOL Present,
    _In_ int Line)
{
    static const GUID Keys[] =
    {
        WFP_BOOT_GUID(1), WFP_BOOT_GUID(2), WFP_BOOT_GUID(3),
        WFP_BOOT_GUID(4), WFP_BOOT_GUID(5), WFP_BOOT_GUID(6),
    };
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Keys); Index++)
    {
        ok(FilterExists(Engine, &Keys[Index]) == Present, "line %d: synthetic filter %lu %s\n", Line,
           Index + 1, Present ? "missing" : "present");
    }
}

#endif

static
VOID
DeleteStore(VOID)
{
    LSTATUS Error = RegDeleteTreeW(HKEY_LOCAL_MACHINE, WFP_BOOT_TEST_STORE_KEY);

    ok(Error == ERROR_SUCCESS || Error == ERROR_FILE_NOT_FOUND, "delete store: %ld\n", Error);
}

#ifdef WFP_TEST_HOOKS
/* A store with the given Version (none if Version is 0) and, if Filters, an empty Filters key */
static
VOID
CreateStore(
    _In_ DWORD Version,
    _In_ BOOL Filters)
{
    HKEY Key, Sub;

    DeleteStore();
    ok_eq_long(RegCreateKeyExW(HKEY_LOCAL_MACHINE, WFP_BOOT_TEST_STORE_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL,
                               &Key, NULL), ERROR_SUCCESS);
    if (Version != 0)
    {
        ok_eq_long(RegSetValueExW(Key, L"Version", 0, REG_DWORD, (const BYTE *)&Version, sizeof(Version)),
                   ERROR_SUCCESS);
    }
    if (Filters)
    {
        ok_eq_long(RegCreateKeyExW(Key, L"Filters", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Sub, NULL), ERROR_SUCCESS);
        RegCloseKey(Sub);
    }
    RegCloseKey(Key);
}

static
VOID
SetFilterValue(
    _In_ PCWSTR Name,
    _In_ DWORD Type,
    _In_opt_ const VOID *Data,
    _In_ DWORD Length)
{
    HKEY Key;

    ok_eq_long(RegOpenKeyExW(HKEY_LOCAL_MACHINE, WFP_BOOT_TEST_STORE_KEY L"\\Filters", 0, KEY_SET_VALUE, &Key),
               ERROR_SUCCESS);
    if (Data == NULL)
    {
        ok_eq_long(RegDeleteValueW(Key, Name), ERROR_SUCCESS);
    }
    else
    {
        ok_eq_long(RegSetValueExW(Key, Name, 0, Type, Data, Length), ERROR_SUCCESS);
    }
    RegCloseKey(Key);
}

static
VOID
TestReload(
    _In_ HANDLE Device)
{
    FWPM_SESSION0 Session;
    HANDLE Engine = NULL;
    PWFP_IOCTL_FILTER Filter;
    BYTE Encoded[FILTER_BYTES + 8];
    PBYTE Large;
    DWORD Dword = 1;

    ZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    ok_eq_hex(FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, &Session, &Engine), ERROR_SUCCESS);
    if (Engine == NULL)
        return;

    /* No store is no policy: nothing is loaded, armed or not */
    CheckResult(Device, TRUE, WFP_BOOT_NOTHING, 0, 0, 0, __LINE__);
    CheckResult(Device, FALSE, WFP_BOOT_NOTHING, 0, 0, 0, __LINE__);
    CheckSynthetic(Engine, FALSE, __LINE__);

    /* A store of another version, or without its Version or its Filters, is unusable: the
       synthetic boot set if the firewall is enabled, else nothing. Each reload replaces the last. */
    CreateStore(2, TRUE);
    CheckResult(Device, TRUE, WFP_BOOT_SYNTHETIC, 0, 0, 6, __LINE__);
    CheckSynthetic(Engine, TRUE, __LINE__);
    CheckResult(Device, FALSE, WFP_BOOT_NOTHING, 0, 0, 0, __LINE__);
    CheckSynthetic(Engine, FALSE, __LINE__);
    CreateStore(0, TRUE);
    CheckResult(Device, TRUE, WFP_BOOT_SYNTHETIC, 0, 0, 6, __LINE__);
    CreateStore(1, FALSE);
    CheckResult(Device, TRUE, WFP_BOOT_SYNTHETIC, 0, 0, 6, __LINE__);

    /* An empty Filters key is an empty policy, not a damaged store */
    CreateStore(1, TRUE);
    CheckResult(Device, TRUE, WFP_BOOT_KEEP, 0, 0, 0, __LINE__);
    CheckSynthetic(Engine, FALSE, __LINE__);

    /* A good filter among bad values: the bad ones are skipped, the good one is loaded */
    ZeroMemory(Encoded, sizeof(Encoded));
    Filter = (PWFP_IOCTL_FILTER)Encoded;
    Filter->FilterKey = Good;
    Filter->LayerKey = FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4;
    Filter->SubLayerKey = BootSubLayer;
    Filter->ActionType = FWP_ACTION_PERMIT;
    Filter->WeightType = FWP_EMPTY;
    Large = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 64 * 1024 + 1);
    ok(Large != NULL, "out of memory\n");
    SetFilterValue(L"good", REG_BINARY, Encoded, FILTER_BYTES);
    SetFilterValue(L"dword", REG_DWORD, &Dword, sizeof(Dword));
    SetFilterValue(L"short", REG_BINARY, Encoded, 8);
    if (Large != NULL)
    {
        SetFilterValue(L"large", REG_BINARY, Large, 64 * 1024 + 1);
        HeapFree(GetProcessHeap(), 0, Large);
    }
    CheckResult(Device, TRUE, WFP_BOOT_KEEP, 4, 1, 1, __LINE__);
    ok(FilterExists(Engine, &Good), "the good filter was not loaded\n");
    CheckSynthetic(Engine, FALSE, __LINE__);

    /* Reloading the same store gives the same set: the filters of the last load go first */
    CheckResult(Device, TRUE, WFP_BOOT_KEEP, 4, 1, 1, __LINE__);
    ok(FilterExists(Engine, &Good), "the good filter is gone after a second reload\n");

    /* A store whose every value is refused is unusable */
    SetFilterValue(L"good", REG_BINARY, NULL, 0);
    CheckResult(Device, TRUE, WFP_BOOT_SYNTHETIC, 3, 0, 6, __LINE__);
    ok(!FilterExists(Engine, &Good), "the good filter is still loaded\n");
    CheckSynthetic(Engine, TRUE, __LINE__);

    /* A single value too large for the whole store is refused like any oversized value: the
       store is unusable, not an empty policy */
    CreateStore(1, TRUE);
    Large = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4 * 1024 * 1024 + 1);
    ok(Large != NULL, "out of memory\n");
    if (Large != NULL)
    {
        SetFilterValue(L"huge", REG_BINARY, Large, 4 * 1024 * 1024 + 1);
        HeapFree(GetProcessHeap(), 0, Large);
        CheckResult(Device, TRUE, WFP_BOOT_SYNTHETIC, 1, 0, 6, __LINE__);
        CheckSynthetic(Engine, TRUE, __LINE__);
    }

    /* No store again: the boot filters are all removed */
    DeleteStore();
    CheckResult(Device, TRUE, WFP_BOOT_NOTHING, 0, 0, 0, __LINE__);
    CheckSynthetic(Engine, FALSE, __LINE__);
    ok(!FilterExists(Engine, &Good), "the good filter is still loaded\n");

    FwpmEngineClose0(Engine);
}
#endif

START_TEST(WfpBoot)
{
    HANDLE Device;

    Device = CreateFileW(WFP_ENGINE_WIN32_NAME, FILE_READ_DATA | FILE_WRITE_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Device != INVALID_HANDLE_VALUE, "open failed: %lu\n", GetLastError());
    if (Device == INVALID_HANDLE_VALUE)
        return;
    DeleteStore();
#ifdef WFP_TEST_HOOKS
    TestReload(Device);
#else
    {
        WFP_IOCTL_BOOT_RESULT Result;

        /* An image built without the test hooks rejects the reload */
        ok_eq_ulong(Reload(Device, TRUE, &Result), (DWORD)ERROR_INVALID_FUNCTION);
    }
#endif
    CloseHandle(Device);
}
