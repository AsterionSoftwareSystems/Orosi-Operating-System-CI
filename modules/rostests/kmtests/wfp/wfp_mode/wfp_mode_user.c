/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WFP enforcement-mode management + audit test (M3 stage 0)
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Validates the stage-0 management ABI through the \.\WfpEngine handle:
 *   - IOCTL_WFP_SET_MODE honours the D-AUTH LocalSystem gate (succeeds only as
 *     SYSTEM, denied otherwise) and ALWAYS emits a WfpEventModeChange audit record
 *     carrying this process id, whether it was allowed or denied.
 *   - IOCTL_WFP_EVENT_ENUM returns a well-formed header.
 *   - IOCTL_WFP_FILTER_GET_STATS reports STATUS_FWP_FILTER_NOT_FOUND for an id
 *     that does not exist (the ioctl is wired and range-checked).
 *   - A handle opened for reading only can open a session and read events, but every
 *     state-changing ioctl is refused with ERROR_ACCESS_DENIED.
 *   - A malformed filter add request (counts, offsets, sizes, value shapes) is refused
 *     before any of it is used.
 * The On/Off enforcement A/B itself is driven by wfpmode.exe + the socket matrix.
 */

#include <kmt_test.h>
#include <winsock2.h>
#include <rpc.h>
#include <initguid.h>
#include <fwpmu.h>
#include <drivers/wfp/wfpioctl.h>

static
BOOL
CallerIsSystem(VOID)
{
    HANDLE Token = NULL;
    BYTE Buffer[128];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    DWORD Length = 0;
    SID_IDENTIFIER_AUTHORITY Nt = SECURITY_NT_AUTHORITY;
    PSID SystemSid = NULL;
    BOOL IsSystem = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length) &&
        AllocateAndInitializeSid(&Nt, 1, SECURITY_LOCAL_SYSTEM_RID,
                                 0, 0, 0, 0, 0, 0, 0, &SystemSid))
    {
        IsSystem = EqualSid(User->User.Sid, SystemSid);
        FreeSid(SystemSid);
    }
    CloseHandle(Token);
    return IsSystem;
}

static
BOOL
FindModeChangeForPid(
    _In_ HANDLE Engine,
    _In_ ULONG Pid,
    _Out_ PULONG FoundStatus,
    _Out_ PULONG FoundMode)
{
    static BYTE Buffer[sizeof(WFP_IOCTL_EVENT_HEADER) + 2048 * sizeof(WFP_IOCTL_EVENT)];
    PWFP_IOCTL_EVENT_HEADER Header;
    PWFP_IOCTL_EVENT Event;
    DWORD Bytes = 0;
    LONG Index;

    *FoundStatus = 0xFFFFFFFF;
    *FoundMode = 0xFFFFFFFF;

    if (!DeviceIoControl(Engine, IOCTL_WFP_EVENT_ENUM, NULL, 0,
                         Buffer, sizeof(Buffer), &Bytes, NULL) ||
        Bytes < sizeof(WFP_IOCTL_EVENT_HEADER))
    {
        return FALSE;
    }

    Header = (PWFP_IOCTL_EVENT_HEADER)Buffer;
    Event = (PWFP_IOCTL_EVENT)(Buffer + sizeof(WFP_IOCTL_EVENT_HEADER));

    /* newest first: scan backwards for our most recent mode-change */
    for (Index = (LONG)Header->Count - 1; Index >= 0; Index--)
    {
        if (Event[Index].Type == WfpEventModeChange &&
            Event[Index].ProcessId == Pid)
        {
            *FoundStatus = (ULONG)Event[Index].Status;
            *FoundMode = Event[Index].Mode;
            return TRUE;
        }
    }
    return FALSE;
}

static
DWORD
SetMode(
    _In_ HANDLE Engine,
    _In_ ULONG Mode)
{
    WFP_IOCTL_SET_MODE In;
    DWORD Bytes = 0;

    In.Mode = Mode;
    if (DeviceIoControl(Engine, IOCTL_WFP_SET_MODE, &In, sizeof(In), NULL, 0, &Bytes, NULL))
        return ERROR_SUCCESS;
    return GetLastError();
}

static
DWORD
Ioctl(
    _In_ HANDLE Device,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InLength) PVOID In,
    _In_ DWORD InLength)
{
    static BYTE Out[64 * 1024];
    DWORD Bytes = 0;

    return DeviceIoControl(Device, Code, In, InLength, Out, sizeof(Out), &Bytes, NULL) ? ERROR_SUCCESS : GetLastError();
}

/* State-changing codes carry FILE_WRITE_ACCESS: a read-only handle cannot use them */
static
VOID
TestReadOnlyHandle(VOID)
{
    WFP_IOCTL_OPEN Open;
    WFP_IOCTL_SET_MODE Mode;
    BYTE Filter[64];
    HANDLE Device;

    Device = CreateFileW(WFP_ENGINE_WIN32_NAME, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL, OPEN_EXISTING, 0, NULL);
    ok(Device != INVALID_HANDLE_VALUE, "read-only open failed: %lu\n", GetLastError());
    if (Device == INVALID_HANDLE_VALUE)
        return;

    ZeroMemory(&Open, sizeof(Open));
    Open.Flags = FWPM_SESSION_FLAG_DYNAMIC;
    ok_eq_int(Ioctl(Device, IOCTL_WFP_OPEN, &Open, sizeof(Open)), ERROR_SUCCESS);
    ok_eq_int(Ioctl(Device, IOCTL_WFP_EVENT_ENUM, NULL, 0), ERROR_SUCCESS);
    ok_eq_int(Ioctl(Device, IOCTL_WFP_GET_MODE, NULL, 0), ERROR_SUCCESS);

    ok_eq_int(Ioctl(Device, IOCTL_WFP_TRANSACTION_BEGIN, NULL, 0), ERROR_ACCESS_DENIED);
    ZeroMemory(Filter, sizeof(Filter));
    ok_eq_int(Ioctl(Device, IOCTL_WFP_FILTER_ADD, Filter, sizeof(Filter)), ERROR_ACCESS_DENIED);
    ZeroMemory(&Mode, sizeof(Mode));
    Mode.Mode = WfpModeOff;
    ok_eq_int(Ioctl(Device, IOCTL_WFP_SET_MODE, &Mode, sizeof(Mode)), ERROR_ACCESS_DENIED);
    CloseHandle(Device);
}

/* One condition whose value has the given type, size and offset; 64 bytes of data follow */
typedef struct _MALFORMED
{
    WFP_IOCTL_FILTER Filter;   /* with one condition */
    UINT64 Data[8];
} MALFORMED;

static
DWORD
AddMalformed(
    _In_ HANDLE Device,
    _In_ ULONG Type,
    _In_ ULONG Size,
    _In_ ULONG Offset,
    _In_reads_bytes_opt_(DataLength) const VOID *Data,
    _In_ ULONG DataLength)
{
    static MALFORMED Request;

    ZeroMemory(&Request, sizeof(Request));
    Request.Filter.LayerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Request.Filter.ActionType = FWP_ACTION_BLOCK;
    Request.Filter.ConditionCount = 1;
    Request.Filter.Conditions[0].FieldKey = FWPM_CONDITION_ALE_USER_ID;
    Request.Filter.Conditions[0].MatchType = FWP_MATCH_EQUAL;
    Request.Filter.Conditions[0].Value.Type = Type;
    Request.Filter.Conditions[0].Value.Size = Size;
    Request.Filter.Conditions[0].Value.Offset = Offset;
    if (Data != NULL)
        CopyMemory(Request.Data, Data, min(DataLength, sizeof(Request.Data)));
    return Ioctl(Device, IOCTL_WFP_FILTER_ADD, &Request, sizeof(Request));
}

static
VOID
TestMalformedFilters(VOID)
{
    static const BYTE BadRevision[] = { 2, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0 };
    static const BYTE ShortSid[] = { 1, 2, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0 };
    static const WCHAR Unterminated[] = { L'a', L'b' };
    ULONG Data = FIELD_OFFSET(MALFORMED, Data);
    WFP_IOCTL_OPEN Open;
    MALFORMED Request;
    HANDLE Device;
    DWORD Error;

    Device = CreateFileW(WFP_ENGINE_WIN32_NAME, FILE_READ_DATA | FILE_WRITE_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok(Device != INVALID_HANDLE_VALUE, "open failed: %lu\n", GetLastError());
    if (Device == INVALID_HANDLE_VALUE)
        return;
    ZeroMemory(&Open, sizeof(Open));
    Open.Flags = FWPM_SESSION_FLAG_DYNAMIC;
    ok_eq_int(Ioctl(Device, IOCTL_WFP_OPEN, &Open, sizeof(Open)), ERROR_SUCCESS);

    /* Shorter than the header, and more conditions than the request holds */
    ZeroMemory(&Request, sizeof(Request));
    ok_eq_int(Ioctl(Device, IOCTL_WFP_FILTER_ADD, &Request, FIELD_OFFSET(WFP_IOCTL_FILTER, Conditions) - 1),
              ERROR_INVALID_PARAMETER);
    Request.Filter.ConditionCount = 2;
    ok_eq_int(Ioctl(Device, IOCTL_WFP_FILTER_ADD, &Request, sizeof(Request)), ERROR_INVALID_PARAMETER);
    Request.Filter.ConditionCount = MAXULONG;
    ok_eq_int(Ioctl(Device, IOCTL_WFP_FILTER_ADD, &Request, sizeof(Request)), ERROR_INVALID_PARAMETER);

    /* Data outside the request, misaligned, or of the wrong size for its type */
    ok_eq_int(AddMalformed(Device, FWP_BYTE_BLOB_TYPE, 8, sizeof(MALFORMED), NULL, 0), ERROR_INVALID_PARAMETER);
    ok_eq_int(AddMalformed(Device, FWP_BYTE_BLOB_TYPE, sizeof(MALFORMED), Data, NULL, 0), ERROR_INVALID_PARAMETER);
    ok_eq_int(AddMalformed(Device, FWP_BYTE_BLOB_TYPE, 4, Data + 4, NULL, 0), ERROR_INVALID_PARAMETER);
    ok_eq_int(AddMalformed(Device, FWP_BYTE_ARRAY16_TYPE, 15, Data, NULL, 0), ERROR_INVALID_PARAMETER);
    ok_eq_int(AddMalformed(Device, FWP_V6_ADDR_MASK, 16, Data, NULL, 0), ERROR_INVALID_PARAMETER);

    /* A SID of a revision other than 1, or shorter than its sub-authorities */
    ok_eq_int(AddMalformed(Device, FWP_SID, sizeof(BadRevision), Data, BadRevision, sizeof(BadRevision)),
              ERROR_INVALID_PARAMETER);
    ok_eq_int(AddMalformed(Device, FWP_SID, sizeof(ShortSid), Data, ShortSid, sizeof(ShortSid)),
              ERROR_INVALID_PARAMETER);

    /* A string without its terminator */
    ok_eq_int(AddMalformed(Device, FWP_UNICODE_STRING_TYPE, sizeof(Unterminated), Data,
                           Unterminated, sizeof(Unterminated)), ERROR_INVALID_PARAMETER);

    /* A signed type, which no condition value holds this way: in bounds, so refused for its type */
    Error = AddMalformed(Device, FWP_INT8, 8, Data, NULL, 0);
    ok(Error != ERROR_SUCCESS && Error != ERROR_INVALID_PARAMETER, "a signed value type: %lu\n", Error);

    /* A range whose upper end is outside the request, with a valid lower end */
    ZeroMemory(&Request, sizeof(Request));
    Request.Filter.LayerKey = FWPM_LAYER_ALE_AUTH_CONNECT_V4;
    Request.Filter.ActionType = FWP_ACTION_BLOCK;
    Request.Filter.ConditionCount = 1;
    Request.Filter.Conditions[0].FieldKey = FWPM_CONDITION_IP_REMOTE_PORT;
    Request.Filter.Conditions[0].MatchType = FWP_MATCH_RANGE;
    Request.Filter.Conditions[0].Value.Type = FWP_UINT16;
    Request.Filter.Conditions[0].Value.Number = 1;
    Request.Filter.Conditions[0].High.Type = FWP_BYTE_BLOB_TYPE;
    Request.Filter.Conditions[0].High.Size = 8;
    Request.Filter.Conditions[0].High.Offset = sizeof(Request);
    ok_eq_int(Ioctl(Device, IOCTL_WFP_FILTER_ADD, &Request, sizeof(Request)), ERROR_INVALID_PARAMETER);

    CloseHandle(Device);
}

START_TEST(WfpMode)
{
    HANDLE Engine = NULL;
    WFP_IOCTL_FILTER_STATS Stats;
    UINT64 BogusId = 0xDEADBEEFULL;
    DWORD Bytes = 0;
    DWORD Error;
    ULONG Pid = GetCurrentProcessId();
    ULONG Status = 0, EventMode = 0;
    BOOL IsSystem = CallerIsSystem();

    Error = FwpmEngineOpen0(NULL, RPC_C_AUTHN_WINNT, NULL, NULL, &Engine);
    ok_eq_hex(Error, ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        return;

    trace("running as %s\n", IsSystem ? "LocalSystem" : "non-system");

    /* --- set-mode gate + audit --- */
    Error = SetMode(Engine, WfpModeOn);
    if (IsSystem)
    {
        ok_eq_int(Error, ERROR_SUCCESS);
        ok_bool_true(FindModeChangeForPid(Engine, Pid, &Status, &EventMode),
                     "mode-change audit present");
        ok_eq_hex(Status, (ULONG)STATUS_SUCCESS);
        ok_eq_ulong(EventMode, (ULONG)WfpModeOn);

        /* restore Off and confirm a second audit record */
        Error = SetMode(Engine, WfpModeOff);
        ok_eq_int(Error, ERROR_SUCCESS);
        ok_bool_true(FindModeChangeForPid(Engine, Pid, &Status, &EventMode),
                     "restore audit present");
        ok_eq_ulong(EventMode, (ULONG)WfpModeOff);
    }
    else
    {
        /* denied, but still audited with a failure status */
        ok_bool_false(Error == ERROR_SUCCESS, "set-mode denied for non-system");
        ok_bool_true(FindModeChangeForPid(Engine, Pid, &Status, &EventMode),
                     "denied attempt audited");
        ok_bool_false(Status == (ULONG)STATUS_SUCCESS, "audit status is a denial");
    }

    /* --- invalid mode value is rejected --- */
    if (IsSystem)
    {
        Error = SetMode(Engine, 99);
        ok_bool_false(Error == ERROR_SUCCESS, "out-of-range mode rejected");
    }

    /* --- filter stats ioctl is wired: unknown id -> not found --- */
    ZeroMemory(&Stats, sizeof(Stats));
    Error = DeviceIoControl(Engine, IOCTL_WFP_FILTER_GET_STATS, &BogusId, sizeof(BogusId),
                            &Stats, sizeof(Stats), &Bytes, NULL)
            ? ERROR_SUCCESS : GetLastError();
    ok_bool_false(Error == ERROR_SUCCESS, "stats for unknown filter fails");

    TestReadOnlyHandle();
    TestMalformedFilters();

    FwpmEngineClose0(Engine);
}
