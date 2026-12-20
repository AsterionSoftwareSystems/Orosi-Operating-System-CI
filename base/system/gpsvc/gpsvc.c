/*
 * gpsvc - Group Policy Client service (local GPO). svchost-hosted (netsvcs).
 * Creates the policy-refresh events that userenv's RefreshPolicy/RefreshPolicyEx
 * signal, and on each signal (and at start, and on a background interval) applies
 * the Machine %SystemRoot%\System32\GroupPolicy\Machine\Registry.pol to HKLM via
 * gpedit.dll's ApplyLocalPolicy. Local GPO only.
 *
 * Machine policy only for now: gpsvc runs as LocalSystem, so applying the User
 * section here would write SYSTEM's own hive (S-1-5-18), not the logged-on user's.
 * User policy is deferred to a user-context applier (logon / RegOpenCurrentUser on
 * impersonation); until then the User section is intentionally not applied.
 *
 * Clean-room: the event-name strings are the IPC contract with userenv (match
 * dll/win32/userenv/gpolicy.c); the service/registry APIs are the public Win32
 * contracts. No Microsoft, ReactOS or Wine code. See dll/win32/gpedit/NODERIV-gpedit.md.
 */

#include <windows.h>
#include <strsafe.h>
#include <sddl.h>
#include <gpedit.h> /* ApplyLocalPolicy (extern "C" export of gpedit.dll) */
#include <evntprov.h>

/* Event names shared with userenv (RefreshPolicy OpenEventW+SetEvent them; we
 * own their lifetime by creating them). Must match userenv/gpolicy.c exactly. */
static const WCHAR szMachineRefresh[] = L"Global\\userenv: machine policy refresh event";
static const WCHAR szMachineForce[] = L"Global\\userenv: machine policy force refresh event";
static const WCHAR szUserRefresh[] = L"userenv: user policy refresh event";
static const WCHAR szUserForce[] = L"userenv: user policy force refresh event";
static const WCHAR szMachineApplied[] = L"Global\\userenv: Machine Group Policy has been applied";

#define GPSVC_INTERVAL_MS (90 * 60 * 1000) /* background refresh ~90 min */

static SERVICE_STATUS_HANDLE g_hStatus;
static SERVICE_STATUS g_status;
static HANDLE g_hStop;

static void SetState(DWORD state, DWORD wait)
{
    g_status.dwCurrentState = state;
    g_status.dwControlsAccepted = (state == SERVICE_RUNNING) ? SERVICE_ACCEPT_STOP : 0;
    g_status.dwWaitHint = wait;
    g_status.dwCheckPoint = (state == SERVICE_RUNNING || state == SERVICE_STOPPED) ? 0
                                                                                   : g_status.dwCheckPoint + 1;
    SetServiceStatus(g_hStatus, &g_status);
}

static DWORD WINAPI HandlerEx(DWORD ctrl, DWORD evt, LPVOID data, LPVOID ctx)
{
    UNREFERENCED_PARAMETER(evt);
    UNREFERENCED_PARAMETER(data);
    UNREFERENCED_PARAMETER(ctx);
    switch (ctrl)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            SetState(SERVICE_STOP_PENDING, 3000);
            SetEvent(g_hStop);
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            return NO_ERROR;
        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

/* Read a whole file into a heap buffer (caller frees). S_FALSE if absent. */
static HRESULT ReadWholeFile(LPCWSTR path, BYTE **out, SIZE_T *outLen)
{
    *out = NULL;
    *outLen = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return (GetLastError() == ERROR_FILE_NOT_FOUND) ? S_FALSE : E_FAIL;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > 0x04000000)
    {
        CloseHandle(h);
        return E_FAIL;
    }
    SIZE_T len = (SIZE_T)sz.QuadPart;
    BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, len ? len : 1);
    if (!buf)
    {
        CloseHandle(h);
        return E_OUTOFMEMORY;
    }
    DWORD got = 0;
    BOOL ok = (len == 0) || ReadFile(h, buf, (DWORD)len, &got, NULL);
    CloseHandle(h);
    if (!ok || got != len)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        return E_FAIL;
    }
    *out = buf;
    *outLen = len;
    return S_OK;
}

/* Apply one section's Registry.pol under its hive root. */
static void ApplySection(BOOL machine)
{
    WCHAR win[MAX_PATH], pol[MAX_PATH];
    if (!GetWindowsDirectoryW(win, MAX_PATH))
        return;
    if (FAILED(StringCchPrintfW(pol, MAX_PATH, L"%s\\System32\\GroupPolicy\\%s\\Registry.pol", win,
                                machine ? L"Machine" : L"User")))
        return;
    BYTE *buf = NULL;
    SIZE_T len = 0;
    HRESULT hr = ReadWholeFile(pol, &buf, &len);
    if (hr == S_OK)
        ApplyLocalPolicy(buf, len, machine ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER);
    if (buf)
        HeapFree(GetProcessHeap(), 0, buf);
    if (machine)
    {
        HANDLE a = OpenEventW(EVENT_MODIFY_STATE, FALSE, szMachineApplied);
        if (a)
        {
            SetEvent(a);
            CloseHandle(a);
        }
    }
}

/* {AEA1B4FA-97D1-45F2-A64C-4D69FFFD92C9} Microsoft-Windows-GroupPolicy; Operational is channel 16 */
static const GUID gp_provider = {0xaea1b4fa, 0x97d1, 0x45f2, {0xa6, 0x4c, 0x4d, 0x69, 0xff, 0xfd, 0x92, 0xc9}};

static void GpWrite(REGHANDLE prov, USHORT id, UCHAR opcode, const GUID *activity, ULONG count, const WCHAR **text)
{
    EVENT_DESCRIPTOR desc;
    EVENT_DATA_DESCRIPTOR data[6];
    ULONG i;

    for (i = 0; i < count; i++)
        EventDataDescCreate(&data[i], text[i], (ULONG)((wcslen(text[i]) + 1) * sizeof(WCHAR)));
    EventDescCreate(&desc, id, 1, 16, 4, 0, opcode, 0x4000000000000000ULL);
    EventWriteTransfer(prov, &desc, activity, NULL, count, data);
}

/* Machine policy at boot, bracketed by the Operational events 4000 (start) and 8000 (completed) */
static void ApplyBootPolicy(void)
{
    REGHANDLE prov = 0;
    GUID activity = {0};
    WCHAR host[MAX_COMPUTERNAME_LENGTH + 1], who[MAX_COMPUTERNAME_LENGTH + 16], act[40], secs[16];
    DWORD len = ARRAYSIZE(host), t0 = GetTickCount();
    const WCHAR *start[6], *done[5];

    if (!GetComputerNameW(host, &len))
        host[0] = UNICODE_NULL;
    StringCchPrintfW(who, ARRAYSIZE(who), L"WORKGROUP\\%s$", host);
    if (EventRegister(&gp_provider, NULL, NULL, &prov) != ERROR_SUCCESS)
        prov = 0;
    EventActivityIdControl(EVENT_ACTIVITY_CTRL_CREATE_ID, &activity);
    StringCchPrintfW(act, ARRAYSIZE(act), L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                     activity.Data1, activity.Data2, activity.Data3,
                     activity.Data4[0], activity.Data4[1], activity.Data4[2], activity.Data4[3],
                     activity.Data4[4], activity.Data4[5], activity.Data4[6], activity.Data4[7]);

    start[0] = act; start[1] = who; start[2] = L"1"; start[3] = L"false"; start[4] = L"false"; start[5] = L"true";
    if (prov)
        GpWrite(prov, 4000, 1, &activity, 6, start);

    ApplySection(TRUE);

    StringCchPrintfW(secs, ARRAYSIZE(secs), L"%lu", (GetTickCount() - t0) / 1000);
    done[0] = secs; done[1] = L"0"; done[2] = who; done[3] = L"1"; done[4] = L"false";
    if (prov)
    {
        GpWrite(prov, 8000, 2, &activity, 5, done);
        EventUnregister(prov);
    }
}

VOID WINAPI SvcEntry_gpsvc(DWORD argc, LPWSTR *argv)
{
    UNREFERENCED_PARAMETER(argc);
    UNREFERENCED_PARAMETER(argv);
    g_status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    g_hStatus = RegisterServiceCtrlHandlerExW(L"gpsvc", HandlerEx, NULL);
    if (!g_hStatus)
        return;
    SetState(SERVICE_START_PENDING, 3000);

    /* Auto-reset events, created so userenv's RefreshPolicy OpenEventW succeeds.
     * Administrators and authenticated users get EVENT_MODIFY_STATE|SYNCHRONIZE so
     * gpupdate and RefreshPolicy from a logged-on administrator can signal them;
     * with the default (LocalSystem-only) DACL their OpenEventW failed silently. */
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, FALSE };
    PSECURITY_DESCRIPTOR sd = NULL;
    LPSECURITY_ATTRIBUTES psa = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x100002;;;AU)",
                                                             SDDL_REVISION_1, &sd, NULL))
    {
        sa.lpSecurityDescriptor = sd;
        psa = &sa;
    }
    HANDLE mR = CreateEventW(psa, FALSE, FALSE, szMachineRefresh);
    HANDLE mF = CreateEventW(psa, FALSE, FALSE, szMachineForce);
    HANDLE uR = CreateEventW(psa, FALSE, FALSE, szUserRefresh);
    HANDLE uF = CreateEventW(psa, FALSE, FALSE, szUserForce);
    g_hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (sd)
        LocalFree(sd);
    if (!mR || !mF || !uR || !uF || !g_hStop)
    {
        SetState(SERVICE_STOPPED, 0);
        return;
    }

    SetState(SERVICE_RUNNING, 0);
    ApplyBootPolicy(); /* machine policy at service start (boot) */

    HANDLE waits[5] = {mR, mF, uR, uF, g_hStop};
    for (;;)
    {
        DWORD r = WaitForMultipleObjects(5, waits, FALSE, GPSVC_INTERVAL_MS);
        if (r == WAIT_OBJECT_0 + 4)
            break; /* stop */
        if (r == WAIT_TIMEOUT)
            ApplySection(TRUE); /* background refresh (machine only) */
        else if (r == WAIT_OBJECT_0 + 0 || r == WAIT_OBJECT_0 + 1)
            ApplySection(TRUE);
        /* user-policy refresh signals (uR/uF) are consumed but not applied here:
         * applying as LocalSystem would write SYSTEM's hive. User policy is deferred
         * to a user-context applier. */
    }

    CloseHandle(mR);
    CloseHandle(mF);
    CloseHandle(uR);
    CloseHandle(uF);
    CloseHandle(g_hStop);
    SetState(SERVICE_STOPPED, 0);
}
