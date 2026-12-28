/*
 * PROJECT:     LiberNT NetIO driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WFP boot-time filters: load the boot-time store before tcpip binds
 *              (M3-WFP-BFE-DESIGN s3.3, s7 boundary 5, s14 A3-A5)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

/* The layer and condition keys of the synthetic set */
#include <initguid.h>
#include "wfp.h"
#include <drivers/wfp/wfpioctl.h>

#define NDEBUG
#include <reactos/debug.h>

/* The store is administrator-readable registry written only by the BFE service, read here
 * before any service runs: it is untrusted input. A bad value is skipped with an event and the
 * boot always continues. The rules (bounds, and what a missing or unusable store gives) are in
 * the pend crate (boot.rs); this file does the registry I/O and adds the filters. */

typedef struct _WFP_BOOT_STATE
{
    ULONG Store;
    ULONG Values;
    ULONG Admitted;
    ULONG Refused;
    ULONG Total;
} WFP_BOOT_STATE, *PWFP_BOOT_STATE;
C_ASSERT(sizeof(WFP_BOOT_STATE) == 20);

#define WFP_STORE_ABSENT      0
#define WFP_STORE_PRESENT     1
#define WFP_STORE_UNREADABLE  2

#define WFP_BOOT_REG_BINARY   3
#define WFP_BOOT_VERSION      1
#define WFP_BOOT_MAX_VALUE    (64 * 1024)
#define WFP_BOOT_MAX_VALUES   1024
#define WFP_BOOT_MAX_TOTAL    (4 * 1024 * 1024)

#ifndef WFP_PEND_NO_RUST
INT32 __cdecl wfp_boot_begin(PWFP_BOOT_STATE State, ULONG Store, ULONG HasVersion, ULONG Version);
INT32 __cdecl wfp_boot_check_value(PWFP_BOOT_STATE State, ULONG Type, ULONG Length);
INT32 __cdecl wfp_boot_check_filter(PWFP_BOOT_STATE State, const UCHAR *Data, ULONG Length);
VOID __cdecl wfp_boot_add_failed(PWFP_BOOT_STATE State);
VOID __cdecl wfp_boot_read_failed(PWFP_BOOT_STATE State);
ULONG __cdecl wfp_boot_outcome(const WFP_BOOT_STATE *State, ULONG Armed);
#else
/* Builds without the crate: the same rules (boot.rs is the reference). The filter itself is
 * checked by the C decoder when it is added, so a refusal there counts through add_failed. */
static INT32 wfp_boot_begin(PWFP_BOOT_STATE State, ULONG Store, ULONG HasVersion, ULONG Version)
{
    RtlZeroMemory(State, sizeof(*State));
    State->Store = Store == WFP_STORE_ABSENT ? WFP_STORE_ABSENT :
                   (Store == WFP_STORE_PRESENT && HasVersion && Version == WFP_BOOT_VERSION) ?
                   WFP_STORE_PRESENT : WFP_STORE_UNREADABLE;
    return STATUS_SUCCESS;
}
static INT32 wfp_boot_check_value(PWFP_BOOT_STATE State, ULONG Type, ULONG Length)
{
    if (State->Store != WFP_STORE_PRESENT)
        return STATUS_INVALID_PARAMETER;
    if (State->Values >= WFP_BOOT_MAX_VALUES)
        return STATUS_QUOTA_EXCEEDED;
    State->Values++;
    if (Type != WFP_BOOT_REG_BINARY || Length > WFP_BOOT_MAX_VALUE || Length > WFP_BOOT_MAX_TOTAL - State->Total)
    {
        State->Refused++;
        return Type != WFP_BOOT_REG_BINARY ? STATUS_OBJECT_TYPE_MISMATCH :
               Length > WFP_BOOT_MAX_VALUE ? STATUS_INVALID_BUFFER_SIZE : STATUS_QUOTA_EXCEEDED;
    }
    State->Total += Length;
    return STATUS_SUCCESS;
}
static VOID wfp_boot_read_failed(PWFP_BOOT_STATE State)
{
    if (State->Store == WFP_STORE_PRESENT && State->Values == 0)
        State->Store = WFP_STORE_UNREADABLE;
}
static INT32 wfp_boot_check_filter(PWFP_BOOT_STATE State, const UCHAR *Data, ULONG Length)
{
    UNREFERENCED_PARAMETER(Data);
    if (Length < FIELD_OFFSET(WFP_IOCTL_FILTER, Conditions))
    {
        State->Refused++;
        return STATUS_INVALID_PARAMETER;
    }
    State->Admitted++;
    return STATUS_SUCCESS;
}
static VOID wfp_boot_add_failed(PWFP_BOOT_STATE State)
{
    if (State->Admitted != 0)
    {
        State->Admitted--;
        State->Refused++;
    }
}
static ULONG wfp_boot_outcome(const WFP_BOOT_STATE *State, ULONG Armed)
{
    BOOLEAN Unusable;

    if (State->Store == WFP_STORE_ABSENT)
        return WFP_BOOT_NOTHING;
    Unusable = State->Store != WFP_STORE_PRESENT || (State->Values != 0 && State->Admitted == 0);
    return !Unusable ? WFP_BOOT_KEEP : Armed ? WFP_BOOT_SYNTHETIC : WFP_BOOT_NOTHING;
}
#endif

static const GUID WfpBootSubLayerKey = WFP_BOOT_GUID(0);

/* The boot pseudo-session: a dynamic kernel session that owns the boot sublayer and the boot
 * filters, so closing it removes the whole boot set. Changed only under WfpBootMutex. */
static HANDLE WfpBootSession;
static KMUTEX WfpBootMutex;

#define WFP_MACHINE L"\\Registry\\Machine\\"
#define WFP_FIREWALL_POLICY WFP_MACHINE L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\"

static
NTSTATUS
WfpBootOpenKey(
    _In_opt_ HANDLE Root,
    _In_ PCWSTR Path,
    _Out_ PHANDLE Key)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, Root, NULL);
    return ZwOpenKey(Key, KEY_READ, &Attributes);
}

/* A REG_DWORD value; FALSE if it is missing or of another type */
static
BOOLEAN
WfpBootReadDword(
    _In_ HANDLE Key,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    UNICODE_STRING Name;
    ULONG Length;

    RtlInitUnicodeString(&Name, ValueName);
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, sizeof(Buffer), &Length)) ||
        Info->Type != REG_DWORD || Info->DataLength != sizeof(ULONG))
    {
        return FALSE;
    }
    *Value = *(ULONG UNALIGNED *)Info->Data;
    return TRUE;
}

/* The firewall is enabled in some profile. Only the SYSTEM hive is loaded when netio starts, so
 * Group Policy (SOFTWARE\Policies) is not seen here; it applies when BFE replaces the boot set. */
static
BOOLEAN
WfpBootArmed(VOID)
{
    static const PCWSTR Profiles[] =
    {
        WFP_FIREWALL_POLICY L"DomainProfile",
        WFP_FIREWALL_POLICY L"StandardProfile",
        WFP_FIREWALL_POLICY L"PublicProfile",
    };
    ULONG Index, Enabled;
    HANDLE Key;
    BOOLEAN Armed = FALSE;

    for (Index = 0; Index < RTL_NUMBER_OF(Profiles) && !Armed; Index++)
    {
        if (NT_SUCCESS(WfpBootOpenKey(NULL, Profiles[Index], &Key)))
        {
            Armed = WfpBootReadDword(Key, L"EnableFirewall", &Enabled) && Enabled == 1;
            ZwClose(Key);
        }
    }
    return Armed;
}

/* Opens the boot session and adds the boot sublayer */
static
NTSTATUS
WfpBootOpenSession(VOID)
{
    FWPM_SESSION0 Session;
    FWPM_SUBLAYER0 SubLayer;
    NTSTATUS Status;

    if (WfpBootSession != NULL)
    {
        return STATUS_SUCCESS;
    }
    RtlZeroMemory(&Session, sizeof(Session));
    Session.flags = FWPM_SESSION_FLAG_DYNAMIC;
    Status = FwpmEngineOpen0(NULL, 0, NULL, &Session, &WfpBootSession);
    if (!NT_SUCCESS(Status))
    {
        WfpBootSession = NULL;
        return Status;
    }
    RtlZeroMemory(&SubLayer, sizeof(SubLayer));
    SubLayer.subLayerKey = WfpBootSubLayerKey;
    SubLayer.displayData.name = L"Boot-time filters";
    SubLayer.weight = 0xFFFF;
    Status = FwpmSubLayerAdd0(WfpBootSession, &SubLayer, NULL);
    if (!NT_SUCCESS(Status))
    {
        FwpmEngineClose0(WfpBootSession);
        WfpBootSession = NULL;
    }
    return Status;
}

static
VOID
WfpBootSkip(
    _In_ ULONG Index,
    _In_ NTSTATUS Status)
{
    DPRINT1("WFP: boot-time store value %lu skipped: 0x%lx\n", Index, Status);
    WfpEmitBootEvent(Index, Status);
}

/* Reads and adds the filters of the Filters key */
static
VOID
WfpBootLoadFilters(
    _In_ HANDLE Filters,
    _Inout_ PWFP_BOOT_STATE State)
{
    KEY_VALUE_PARTIAL_INFORMATION Header;
    PKEY_VALUE_PARTIAL_INFORMATION Info = NULL;
    PWFP_IOCTL_FILTER Filter = NULL;
    ULONG Index, Length, InfoLength = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + WFP_BOOT_MAX_VALUE;
    NTSTATUS Status;
    UINT64 Id;

    /* One buffer for the largest value read, one 8-aligned copy for the decoder */
    Info = ExAllocatePoolWithTag(PagedPool, InfoLength, WFP_TAG);
    Filter = ExAllocatePoolWithTag(PagedPool, WFP_BOOT_MAX_VALUE, WFP_TAG);
    for (Index = 0; Info != NULL && Filter != NULL; Index++)
    {
        /* The type and size first: a value is read only if the rules let it through */
        Status = ZwEnumerateValueKey(Filters, Index, KeyValuePartialInformation, &Header, sizeof(Header), &Length);
        if (Status == STATUS_NO_MORE_ENTRIES)
        {
            break;
        }
        if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
        {
            WfpBootSkip(Index, Status);
            wfp_boot_read_failed(State);
            break;
        }
        Status = wfp_boot_check_value(State, Header.Type, Header.DataLength);
        if (Status == STATUS_QUOTA_EXCEEDED)
        {
            WfpBootSkip(Index, Status);
            break;
        }
        if (!NT_SUCCESS(Status))
        {
            WfpBootSkip(Index, Status);
            continue;
        }

        Status = ZwEnumerateValueKey(Filters, Index, KeyValuePartialInformation, Info, InfoLength, &Length);
        if (NT_SUCCESS(Status) && (Info->Type != Header.Type || Info->DataLength != Header.DataLength))
        {
            /* Changed between the two reads */
            Status = STATUS_DATA_ERROR;
        }
        if (NT_SUCCESS(Status))
        {
            RtlCopyMemory(Filter, Info->Data, Info->DataLength);
            Status = wfp_boot_check_filter(State, (const UCHAR *)Filter, Info->DataLength);
            if (NT_SUCCESS(Status))
            {
                Filter->Flags |= FWPM_FILTER_FLAG_BOOTTIME;
                Status = WfpAddFilter(WfpBootSession, Filter, Info->DataLength, &Id);
                if (!NT_SUCCESS(Status))
                {
                    wfp_boot_add_failed(State);
                }
            }
        }
        else
        {
            /* Counted as refused: the decoder refuses an empty request */
            (VOID)wfp_boot_check_filter(State, (const UCHAR *)Filter, 0);
        }
        if (!NT_SUCCESS(Status))
        {
            WfpBootSkip(Index, Status);
        }
    }
    if (Info == NULL || Filter == NULL)
    {
        WfpBootSkip(Index, STATUS_INSUFFICIENT_RESOURCES);
        wfp_boot_read_failed(State);
    }
    if (Info != NULL)
    {
        ExFreePoolWithTag(Info, WFP_TAG);
    }
    if (Filter != NULL)
    {
        ExFreePoolWithTag(Filter, WFP_TAG);
    }
}

/* The synthetic boot set: inbound blocked, but for loopback and the DHCP clients. Returns the
 * number of filters added. */
static
ULONG
WfpBootAddSynthetic(VOID)
{
    static const struct
    {
        UCHAR Key;
        BOOLEAN V6;
        UINT8 Weight;
        FWP_ACTION_TYPE Action;
        UINT16 DhcpPort;   /* 0: none; else UDP local port */
        BOOLEAN Loopback;
    } Set[] =
    {
        { 1, FALSE, 0, FWP_ACTION_BLOCK, 0, FALSE },
        { 2, TRUE, 0, FWP_ACTION_BLOCK, 0, FALSE },
        { 3, FALSE, 2, FWP_ACTION_PERMIT, 0, TRUE },
        { 4, TRUE, 2, FWP_ACTION_PERMIT, 0, TRUE },
        { 5, FALSE, 1, FWP_ACTION_PERMIT, 68, FALSE },
        { 6, TRUE, 1, FWP_ACTION_PERMIT, 546, FALSE },
    };
    FWPM_FILTER_CONDITION0 Conditions[2];
    FWPM_FILTER0 Filter;
    ULONG Index, Added = 0;
    GUID Key = WFP_BOOT_GUID(0);

    for (Index = 0; Index < RTL_NUMBER_OF(Set); Index++)
    {
        RtlZeroMemory(&Filter, sizeof(Filter));
        RtlZeroMemory(Conditions, sizeof(Conditions));
        Key.Data4[7] = Set[Index].Key;
        Filter.filterKey = Key;
        Filter.displayData.name = L"Boot-time filter";
        Filter.flags = FWPM_FILTER_FLAG_BOOTTIME;
        Filter.layerKey = Set[Index].V6 ? FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V6 : FWPM_LAYER_ALE_AUTH_RECV_ACCEPT_V4;
        Filter.subLayerKey = WfpBootSubLayerKey;
        Filter.weight.type = FWP_UINT8;
        Filter.weight.uint8 = Set[Index].Weight;
        Filter.action.type = Set[Index].Action;
        Filter.filterCondition = Conditions;
        if (Set[Index].Loopback)
        {
            Conditions[0].fieldKey = FWPM_CONDITION_FLAGS;
            Conditions[0].matchType = FWP_MATCH_FLAGS_ALL_SET;
            Conditions[0].conditionValue.type = FWP_UINT32;
            Conditions[0].conditionValue.uint32 = FWP_CONDITION_FLAG_IS_LOOPBACK;
            Filter.numFilterConditions = 1;
        }
        else if (Set[Index].DhcpPort != 0)
        {
            Conditions[0].fieldKey = FWPM_CONDITION_IP_PROTOCOL;
            Conditions[0].matchType = FWP_MATCH_EQUAL;
            Conditions[0].conditionValue.type = FWP_UINT8;
            Conditions[0].conditionValue.uint8 = 17; /* UDP */
            Conditions[1].fieldKey = FWPM_CONDITION_IP_LOCAL_PORT;
            Conditions[1].matchType = FWP_MATCH_EQUAL;
            Conditions[1].conditionValue.type = FWP_UINT16;
            Conditions[1].conditionValue.uint16 = Set[Index].DhcpPort;
            Filter.numFilterConditions = 2;
        }
        if (NT_SUCCESS(FwpmFilterAdd0(WfpBootSession, &Filter, NULL, NULL)))
        {
            Added++;
        }
        else
        {
            DPRINT1("WFP: synthetic boot-time filter %u not added\n", Set[Index].Key);
        }
    }
    return Added;
}

/* Loads the boot-time set from the store at Path (under HKLM), replacing the set a previous
 * load installed. Armed: the firewall is enabled. PASSIVE_LEVEL. */
NTSTATUS
WfpLoadBootSet(
    _In_ PCWSTR Path,
    _In_ BOOLEAN Armed,
    _Out_opt_ PWFP_IOCTL_BOOT_RESULT Result)
{
    WCHAR FullPath[160];
    WFP_BOOT_STATE State;
    HANDLE Store = NULL, Filters = NULL;
    ULONG StoreKind, Version = 0, Outcome, Loaded = 0;
    BOOLEAN HasVersion = FALSE;
    NTSTATUS Status;

    PAGED_CODE();

    Status = RtlStringCbPrintfW(FullPath, sizeof(FullPath), L"%s%s", WFP_MACHINE, Path);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    KeWaitForSingleObject(&WfpBootMutex, Executive, KernelMode, FALSE, NULL);

    /* The set of the previous load goes first, so loading the same store twice gives the same set */
    if (WfpBootSession != NULL)
    {
        FwpmEngineClose0(WfpBootSession);
        WfpBootSession = NULL;
    }

    Status = WfpBootOpenKey(NULL, FullPath, &Store);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        StoreKind = WFP_STORE_ABSENT;
    }
    else if (!NT_SUCCESS(Status))
    {
        StoreKind = WFP_STORE_UNREADABLE;
    }
    else
    {
        HasVersion = WfpBootReadDword(Store, L"Version", &Version);
        StoreKind = NT_SUCCESS(WfpBootOpenKey(Store, L"Filters", &Filters)) ? WFP_STORE_PRESENT : WFP_STORE_UNREADABLE;
    }
    (VOID)wfp_boot_begin(&State, StoreKind, HasVersion, Version);

    if (State.Store == WFP_STORE_PRESENT)
    {
        Status = WfpBootOpenSession();
        if (NT_SUCCESS(Status))
        {
            WfpBootLoadFilters(Filters, &State);
        }
        else
        {
            /* No session: nothing can be added, the store yields nothing */
            DPRINT1("WFP: boot-time session not opened: 0x%lx\n", Status);
            State.Store = WFP_STORE_UNREADABLE;
        }
    }
    if (State.Store != WFP_STORE_ABSENT && State.Store != WFP_STORE_PRESENT)
    {
        WfpBootSkip((ULONG)-1, STATUS_DATA_ERROR);
    }

    Outcome = wfp_boot_outcome(&State, Armed);
    if (Outcome == WFP_BOOT_KEEP)
    {
        Loaded = State.Admitted;
    }
    else if (Outcome == WFP_BOOT_SYNTHETIC && NT_SUCCESS(WfpBootOpenSession()))
    {
        Loaded = WfpBootAddSynthetic();
    }
    else if (Outcome == WFP_BOOT_NOTHING && WfpBootSession != NULL)
    {
        FwpmEngineClose0(WfpBootSession);
        WfpBootSession = NULL;
    }

    KeReleaseMutex(&WfpBootMutex, FALSE);

    if (Filters != NULL)
    {
        ZwClose(Filters);
    }
    if (Store != NULL)
    {
        ZwClose(Store);
    }
    if (Result != NULL)
    {
        Result->Outcome = Outcome;
        Result->Values = State.Values;
        Result->Admitted = State.Admitted;
        Result->Refused = State.Refused;
        Result->Loaded = Loaded;
    }
    return STATUS_SUCCESS;
}

/* DriverEntry, after the mode and the event ring: the boot-time set, before tcpip can bind */
VOID
WfpInitializeBoot(VOID)
{
    KeInitializeMutex(&WfpBootMutex, 0);
    (VOID)WfpLoadBootSet(WFP_BOOT_STORE_KEY, WfpBootArmed(), NULL);
}
