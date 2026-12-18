/*
 * PROJECT:         LiberNT Winlogon
 * LICENSE:         GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:         Capture and resume restart-registered apps for SHUTDOWN_RESTARTAPPS
 * COPYRIGHT:       Copyright 2026 Leeway Open Software
 */

#include "winlogon.h"

#include <basewer.h>
#include <ndk/ntndk.h>
#include <sddl.h>
#include <tlhelp32.h>

#define WL_RESTARTAPPS_MARKER_KEY    L"SOFTWARE\\Orosi\\Shutdown"
#define WL_RESTARTAPPS_MARKER_VALUE  L"RestartAppsSession"
#define WL_RESTARTAPPS_STORE_KEY     L"Software\\Orosi\\RestartApps"
#define WL_RESTARTAPPS_MAX_ENTRIES   32
#define WL_RESTARTAPPS_MAX_ARGS      1024
#define WL_RESTARTAPPS_OWNERS_ONLY   L"D:P(A;;GA;;;OW)(A;;GA;;;SY)"

typedef struct _WL_RESTART_ENTRY
{
    WCHAR CommandLine[MAX_PATH + 1 + WL_RESTARTAPPS_MAX_ARGS + 1];
} WL_RESTART_ENTRY, *PWL_RESTART_ENTRY;

static
VOID
WlraClearMarker(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WL_RESTARTAPPS_MARKER_KEY, 0,
                      KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegDeleteValueW(Key, WL_RESTARTAPPS_MARKER_VALUE);
        RegCloseKey(Key);
    }
}

static
BOOL
WlraReadRegistration(
    _In_ HANDLE Process,
    _Out_ BASE_WER_REGISTRATION *Registration)
{
    PROCESS_BASIC_INFORMATION BasicInformation;
    PVOID RemoteRegistration;
    SIZE_T Read;

    RtlZeroMemory(Registration, sizeof(*Registration));

    if (NtQueryInformationProcess(Process, ProcessBasicInformation,
                                  &BasicInformation, sizeof(BasicInformation),
                                  NULL) != STATUS_SUCCESS ||
        BasicInformation.PebBaseAddress == NULL)
        return FALSE;

    RemoteRegistration = NULL;
    if (!ReadProcessMemory(Process,
                           (PCHAR)BasicInformation.PebBaseAddress +
                               FIELD_OFFSET(PEB, WerRegistrationData),
                           &RemoteRegistration, sizeof(RemoteRegistration), &Read) ||
        Read != sizeof(RemoteRegistration) || RemoteRegistration == NULL)
        return FALSE;

    if (!ReadProcessMemory(Process, RemoteRegistration, Registration,
                           BASE_WER_SHARED_SIZE, &Read) ||
        Read != BASE_WER_SHARED_SIZE)
        return FALSE;

    return Registration->Signature == BASE_WER_REGISTRATION_SIGNATURE;
}

/* The registered string is a command line whose first token is the app-supplied
   name; drop it and keep only the arguments. */
static
VOID
WlraSkipImageToken(
    _Inout_ PWSTR Args)
{
    PWSTR p = Args;

    if (*p == L'"')
    {
        p++;
        while (*p && *p != L'"')
            p++;
        if (*p == L'"')
            p++;
    }
    else
    {
        while (*p && *p != L' ')
            p++;
    }
    while (*p == L' ')
        p++;

    if (p != Args)
        memmove(Args, p, (wcslen(p) + 1) * sizeof(WCHAR));
}

static
DWORD
WlraCollectSessionApps(
    _In_ DWORD SessionId,
    _Out_ WL_RESTART_ENTRY *Entries,
    _In_ DWORD MaxEntries)
{
    HANDLE Snapshot, Process;
    PROCESSENTRY32W Entry;
    DWORD Count, Session, RestartLength, ImageLength;
    WCHAR ImagePath[MAX_PATH];
    WCHAR Args[WL_RESTARTAPPS_MAX_ARGS + 1];
    BASE_WER_REGISTRATION Registration;
    SIZE_T Read;
    BOOL Quoted;

    Count = 0;
    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
        return 0;

    Entry.dwSize = sizeof(Entry);
    if (!Process32FirstW(Snapshot, &Entry))
    {
        CloseHandle(Snapshot);
        return 0;
    }

    do
    {
        if (Count >= MaxEntries)
            break;
        if (Entry.th32ProcessID == 0 ||
            Entry.th32ProcessID == GetCurrentProcessId())
            continue;
        Session = 0;
        if (!ProcessIdToSessionId(Entry.th32ProcessID, &Session) ||
            Session != SessionId)
            continue;

        Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ,
                              FALSE, Entry.th32ProcessID);
        if (!Process)
            continue;

        ImagePath[0] = UNICODE_NULL;
        ImageLength = MAX_PATH;
        RestartLength = 0;
        Args[0] = UNICODE_NULL;

        if (WlraReadRegistration(Process, &Registration) &&
            (Registration.State & BASE_WER_RESTART_REGISTERED) &&
            !(Registration.RestartFlags & RESTART_NO_REBOOT) &&
            Registration.RestartCommandLine != 0 &&
            Registration.RestartLength > 0 &&
            Registration.RestartLength <= WL_RESTARTAPPS_MAX_ARGS &&
            QueryFullProcessImageNameW(Process, 0, ImagePath, &ImageLength))
        {
            RestartLength = Registration.RestartLength;
            if (ReadProcessMemory(Process,
                                  (PVOID)(ULONG_PTR)Registration.RestartCommandLine,
                                  Args, RestartLength * sizeof(WCHAR), &Read) &&
                Read == RestartLength * sizeof(WCHAR))
            {
                Args[RestartLength] = UNICODE_NULL;
                WlraSkipImageToken(Args);

                Quoted = wcschr(ImagePath, L' ') != NULL;
                if (Args[0] != UNICODE_NULL)
                {
                    _snwprintf(Entries[Count].CommandLine,
                               _countof(Entries[Count].CommandLine) - 1,
                               Quoted ? L"\"%s\" %s" : L"%s %s",
                               ImagePath, Args);
                }
                else
                {
                    _snwprintf(Entries[Count].CommandLine,
                               _countof(Entries[Count].CommandLine) - 1,
                               Quoted ? L"\"%s\"" : L"%s",
                               ImagePath);
                }
                Entries[Count].CommandLine[_countof(Entries[Count].CommandLine) - 1] = UNICODE_NULL;
                Count++;
            }
        }

        CloseHandle(Process);
    } while (Process32NextW(Snapshot, &Entry));

    CloseHandle(Snapshot);
    return Count;
}

static
BOOL
WlraStoreEntries(
    _In_ PWLSESSION Session,
    _In_ PWL_RESTART_ENTRY Entries,
    _In_ DWORD Count)
{
    HKEY UserKey, StoreKey;
    PSECURITY_DESCRIPTOR Descriptor;
    DWORD Index, Result;
    BOOL Stored;
    WCHAR Name[8];

    Stored = FALSE;
    if (!ImpersonateLoggedOnUser(Session->UserToken))
        return FALSE;

    if (RegOpenCurrentUser(KEY_CREATE_SUB_KEY, &UserKey) != ERROR_SUCCESS)
    {
        RevertToSelf();
        return FALSE;
    }

    Result = RegCreateKeyExW(UserKey, WL_RESTARTAPPS_STORE_KEY, 0, NULL, 0,
                             KEY_SET_VALUE | WRITE_DAC, NULL, &StoreKey, NULL);
    if (Result != ERROR_SUCCESS && Result != ERROR_ALREADY_EXISTS)
    {
        RegCloseKey(UserKey);
        RevertToSelf();
        return FALSE;
    }

    Descriptor = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            WL_RESTARTAPPS_OWNERS_ONLY, SDDL_REVISION_1, &Descriptor, NULL))
    {
        RegSetKeySecurity(StoreKey, DACL_SECURITY_INFORMATION, Descriptor);
        LocalFree(Descriptor);
    }

    for (Index = 0; Index < Count; Index++)
    {
        _snwprintf(Name, _countof(Name) - 1, L"%02lu", (unsigned long)(Index + 1));
        Name[_countof(Name) - 1] = UNICODE_NULL;
        RegSetValueExW(StoreKey, Name, 0, REG_SZ,
                       (const BYTE *)Entries[Index].CommandLine,
                       (DWORD)((wcslen(Entries[Index].CommandLine) + 1) * sizeof(WCHAR)));
    }

    Stored = TRUE;
    RegCloseKey(StoreKey);
    RegCloseKey(UserKey);
    RevertToSelf();
    return Stored;
}

/* Called at shutdown-final, after the marker was left by InitiateShutdownW with
   SHUTDOWN_RESTARTAPPS. Reads and clears the marker first so an aborted or failed
   pass can neither repeat nor leak into an unrelated shutdown. */
VOID
WlCaptureRestartApps(VOID)
{
    HKEY Key = NULL;
    DWORD Session, Size, TokenSession, TokenSize;
    WL_RESTART_ENTRY Entries[WL_RESTARTAPPS_MAX_ENTRIES];
    DWORD Count;

    Size = sizeof(Session);
    Session = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WL_RESTARTAPPS_MARKER_KEY, 0,
                      KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS ||
        RegQueryValueExW(Key, WL_RESTARTAPPS_MARKER_VALUE, NULL, NULL,
                         (PBYTE)&Session, &Size) != ERROR_SUCCESS)
    {
        if (Key != NULL)
            RegCloseKey(Key);
        return;
    }
    RegCloseKey(Key);
    WlraClearMarker();

    /* Only the session of the logged-on user being shut down; never another user's. */
    if (WLSession == NULL || WLSession->UserToken == NULL)
        return;
    TokenSize = sizeof(TokenSession);
    if (GetTokenInformation(WLSession->UserToken, TokenSessionId,
                            &TokenSession, sizeof(TokenSession), &TokenSize) &&
        TokenSession != Session)
        return;

    Count = WlraCollectSessionApps(Session, Entries, WL_RESTARTAPPS_MAX_ENTRIES);
    if (Count > 0)
        WlraStoreEntries(WLSession, Entries, Count);
}

/* Called when a scheduled shutdown is aborted: drop a pending marker so a later,
   unrelated shutdown does not pick it up. */
VOID
WlAbortRestartApps(VOID)
{
    WlraClearMarker();
}

/* Called once per logon after the shell activation. The store is read and deleted
   before any launch so each entry is consumed exactly once, even on failure. */
VOID
WlResumeRestartApps(
    _In_ PWLSESSION Session,
    _In_opt_ PVOID Environment)
{
    HKEY UserKey, StoreKey;
    DWORD Index, Type, Size;
    WCHAR Name[8];
    PWSTR CommandLine;
    WL_RESTART_ENTRY Entries[WL_RESTARTAPPS_MAX_ENTRIES];

    if (!ImpersonateLoggedOnUser(Session->UserToken))
        return;
    if (RegOpenCurrentUser(KEY_CREATE_SUB_KEY, &UserKey) != ERROR_SUCCESS)
    {
        RevertToSelf();
        return;
    }
    if (RegOpenKeyExW(UserKey, WL_RESTARTAPPS_STORE_KEY, 0,
                      KEY_QUERY_VALUE, &StoreKey) != ERROR_SUCCESS)
    {
        RegCloseKey(UserKey);
        RevertToSelf();
        return;
    }

    for (Index = 0; Index < WL_RESTARTAPPS_MAX_ENTRIES; Index++)
    {
        _snwprintf(Name, _countof(Name) - 1, L"%02lu", (unsigned long)(Index + 1));
        Name[_countof(Name) - 1] = UNICODE_NULL;
        Size = sizeof(Entries[Index].CommandLine);
        if (RegQueryValueExW(StoreKey, Name, NULL, &Type,
                             (PBYTE)Entries[Index].CommandLine, &Size) != ERROR_SUCCESS ||
            Type != REG_SZ)
            break;
        Entries[Index].CommandLine[_countof(Entries[Index].CommandLine) - 1] = UNICODE_NULL;
    }

    /* Consume once: delete the whole store before launching anything. */
    RegCloseKey(StoreKey);
    RegDeleteKeyW(UserKey, WL_RESTARTAPPS_STORE_KEY);
    RegCloseKey(UserKey);
    RevertToSelf();

    while (Index > 0)
    {
        Index--;
        CommandLine = Entries[Index].CommandLine;
        WlHlRunAsUser(Session, L"Default", Environment, CommandLine, NULL);
    }
}
