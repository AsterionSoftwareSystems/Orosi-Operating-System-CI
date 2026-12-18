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

#define WL_RESTARTAPPS_MARKER_KEY    L"Software\\Orosi\\Shutdown"
#define WL_RESTARTAPPS_MARKER_VALUE  L"RestartApps"
#define WL_RESTARTAPPS_STORE_KEY     L"Software\\Orosi\\RestartApps"
#define WL_RESTARTAPPS_MAX_ENTRIES   32
#define WL_RESTARTAPPS_MAX_ARGS      1024
#define WL_RESTARTAPPS_STORE_AGE_MAX (7 * 24 * 60 * 60 * 10000000LL) /* 7 days, 100-ns */
#define WL_RESTARTAPPS_OWNERS_ONLY   L"D:P(A;;GA;;;OW)(A;;GA;;;SY)"

typedef struct _WL_RESTART_ENTRY
{
    WCHAR CommandLine[MAX_PATH + 1 + WL_RESTARTAPPS_MAX_ARGS + 1];
} WL_RESTART_ENTRY, *PWL_RESTART_ENTRY;

static WL_RESTART_ENTRY WlraCaptureEntries[WL_RESTARTAPPS_MAX_ENTRIES];
static WL_RESTART_ENTRY WlraResumeEntries[WL_RESTARTAPPS_MAX_ENTRIES];

/* The marker lives in the requesting user's HKCU: advapi32 only writes it after
   the shutdown was scheduled, so a failed call leaves nothing behind, and winlogon
   reading it back under the user's token also proves the request belongs to the
   user being logged off. */
static
BOOL
WlraOpenUserMarker(
    _In_ HANDLE Token,
    _In_ REGSAM Access,
    _Out_ PHKEY UserKey,
    _Out_opt_ PHKEY MarkerKey)
{
    HKEY User = NULL, Marker = NULL;

    *UserKey = NULL;
    if (MarkerKey)
        *MarkerKey = NULL;

    if (!ImpersonateLoggedOnUser(Token))
        return FALSE;
    if (RegOpenCurrentUser(KEY_CREATE_SUB_KEY, &User) != ERROR_SUCCESS)
    {
        RevertToSelf();
        return FALSE;
    }
    if (RegOpenKeyExW(User, WL_RESTARTAPPS_MARKER_KEY, 0, Access, &Marker) != ERROR_SUCCESS)
        Marker = NULL;

    *UserKey = User;
    if (MarkerKey)
        *MarkerKey = Marker;
    RevertToSelf();
    return TRUE;
}

static
VOID
WlraClearMarker(
    _In_ HANDLE Token)
{
    HKEY User, Marker;

    if (!WlraOpenUserMarker(Token, KEY_SET_VALUE, &User, &Marker))
        return;
    if (Marker)
    {
        RegDeleteValueW(Marker, WL_RESTARTAPPS_MARKER_VALUE);
        RegCloseKey(Marker);
    }
    RegCloseKey(User);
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

/* The session can host processes of other users (runas, services); only collect
   processes whose token user matches the user being logged off. */
static
BOOL
WlraProcessBelongsToUser(
    _In_ HANDLE Process,
    _In_ PSID UserSid)
{
    HANDLE Token = NULL;
    DECLSPEC_ALIGN(8) UCHAR Buffer[64];
    PTOKEN_USER pTokenUser = (PTOKEN_USER)Buffer;
    DWORD Length;
    BOOL Equal = FALSE;

    if (!OpenProcessToken(Process, TOKEN_QUERY, &Token))
        return FALSE;

    Length = sizeof(Buffer);
    if (!GetTokenInformation(Token, TokenUser, pTokenUser, sizeof(Buffer), &Length))
    {
        if (Length > sizeof(Buffer))
        {
            pTokenUser = HeapAlloc(GetProcessHeap(), 0, Length);
            if (pTokenUser)
            {
                if (!GetTokenInformation(Token, TokenUser, pTokenUser, Length, &Length))
                {
                    HeapFree(GetProcessHeap(), 0, pTokenUser);
                    pTokenUser = NULL;
                }
            }
        }
        else
        {
            pTokenUser = NULL;
        }
    }

    if (pTokenUser)
    {
        Equal = EqualSid(pTokenUser->User.Sid, UserSid);
        if (Length > sizeof(Buffer))
            HeapFree(GetProcessHeap(), 0, pTokenUser);
    }

    CloseHandle(Token);
    return Equal;
}

static
DWORD
WlraCollectSessionApps(
    _In_ DWORD SessionId,
    _In_ PSID UserSid,
    _Out_ PWL_RESTART_ENTRY Entries,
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

        if (WlraProcessBelongsToUser(Process, UserSid) &&
            WlraReadRegistration(Process, &Registration) &&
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
    WCHAR Name[8];
    LARGE_INTEGER Now;
    BOOL Stored;

    Stored = FALSE;
    if (!ImpersonateLoggedOnUser(Session->UserToken))
        return FALSE;
    if (RegOpenCurrentUser(KEY_CREATE_SUB_KEY, &UserKey) != ERROR_SUCCESS)
    {
        RevertToSelf();
        return FALSE;
    }

    /* Drop any previous list first: a stale store with more entries would leave
       values behind that the resume pass would launch. Fail closed if the
       owner-only ACL cannot be applied. */
    RegDeleteKeyW(UserKey, WL_RESTARTAPPS_STORE_KEY);
    Result = RegCreateKeyExW(UserKey, WL_RESTARTAPPS_STORE_KEY, 0, NULL, 0,
                             KEY_SET_VALUE | WRITE_DAC, NULL, &StoreKey, NULL);
    if (Result != ERROR_SUCCESS && Result != ERROR_ALREADY_EXISTS)
    {
        RegCloseKey(UserKey);
        RevertToSelf();
        return FALSE;
    }

    Descriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            WL_RESTARTAPPS_OWNERS_ONLY, SDDL_REVISION_1, &Descriptor, NULL) ||
        RegSetKeySecurity(StoreKey, DACL_SECURITY_INFORMATION, Descriptor) != ERROR_SUCCESS)
    {
        if (Descriptor)
            LocalFree(Descriptor);
        RegCloseKey(StoreKey);
        RegDeleteKeyW(UserKey, WL_RESTARTAPPS_STORE_KEY);
        RegCloseKey(UserKey);
        RevertToSelf();
        return FALSE;
    }
    LocalFree(Descriptor);

    /* A capture timestamp lets the resume pass discard a store left behind by a
       shutdown that never restarted (power loss) once it is no longer current. */
    NtQuerySystemTime(&Now);
    RegSetValueExW(StoreKey, L"00", 0, REG_QWORD,
                   (const BYTE *)&Now, sizeof(Now));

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

/* Called at shutdown-final. The marker was left in the requesting user's HKCU by
   InitiateShutdownW only after the shutdown was scheduled, and is read back here
   under that user's token: its mere presence both requests the capture and proves
   the request belongs to the user being logged off. */
VOID
WlCaptureRestartApps(VOID)
{
    HKEY UserKey, MarkerKey = NULL;
    DWORD Type, Marker, Size, Session;
    DECLSPEC_ALIGN(8) UCHAR SidBuffer[64];
    PTOKEN_USER pTokenUser = (PTOKEN_USER)SidBuffer;
    DWORD SidLength;
    BOOL HaveSid;

    if (WLSession == NULL || WLSession->UserToken == NULL)
        return;

    if (!WlraOpenUserMarker(WLSession->UserToken, KEY_QUERY_VALUE | KEY_SET_VALUE,
                            &UserKey, &MarkerKey))
        return;

    Marker = 0;
    Size = sizeof(Marker);
    if (MarkerKey == NULL ||
        RegQueryValueExW(MarkerKey, WL_RESTARTAPPS_MARKER_VALUE, NULL, &Type,
                         (PBYTE)&Marker, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD || Marker == 0)
    {
        if (MarkerKey)
            RegCloseKey(MarkerKey);
        RegCloseKey(UserKey);
        return;
    }
    RegCloseKey(MarkerKey);

    /* Consume the marker before collecting: a capture failure must not repeat. */
    RegDeleteKeyW(UserKey, WL_RESTARTAPPS_MARKER_KEY);
    RegCloseKey(UserKey);

    SidLength = sizeof(SidBuffer);
    HaveSid = GetTokenInformation(WLSession->UserToken, TokenUser,
                                  pTokenUser, sizeof(SidBuffer), &SidLength);
    if (!HaveSid && SidLength > sizeof(SidBuffer))
    {
        pTokenUser = HeapAlloc(GetProcessHeap(), 0, SidLength);
        if (pTokenUser)
            HaveSid = GetTokenInformation(WLSession->UserToken, TokenUser,
                                          pTokenUser, SidLength, &SidLength);
    }
    if (!HaveSid)
    {
        if ((PVOID)pTokenUser != (PVOID)SidBuffer)
            HeapFree(GetProcessHeap(), 0, pTokenUser);
        return;
    }

    Session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);

    {
        DWORD Count;

        Count = WlraCollectSessionApps(Session, pTokenUser->User.Sid,
                                       WlraCaptureEntries, WL_RESTARTAPPS_MAX_ENTRIES);
        if (Count > 0)
            WlraStoreEntries(WLSession, WlraCaptureEntries, Count);
    }

    if ((PVOID)pTokenUser != (PVOID)SidBuffer)
        HeapFree(GetProcessHeap(), 0, pTokenUser);
}

/* Called when a scheduled shutdown is aborted: drop a pending marker so a later,
   unrelated shutdown does not pick it up. */
VOID
WlAbortRestartApps(VOID)
{
    if (WLSession == NULL || WLSession->UserToken == NULL)
        return;
    WlraClearMarker(WLSession->UserToken);
}

/* Called once per logon after the shell activation. The store is read and deleted
   before any launch so each entry is consumed exactly once, even on failure. A
   store older than a week is discarded: it belongs to a restart that never
   happened. */
VOID
WlResumeRestartApps(
    _In_ PWLSESSION Session,
    _In_opt_ PVOID Environment)
{
    HKEY UserKey, StoreKey;
    DWORD Index, Type, Size;
    WCHAR Name[8];
    PWSTR CommandLine;
    LARGE_INTEGER Captured, Now;
    BOOL Fresh;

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

    Fresh = FALSE;
    Size = sizeof(Captured);
    if (RegQueryValueExW(StoreKey, L"00", NULL, &Type,
                         (PBYTE)&Captured, &Size) == ERROR_SUCCESS &&
        Type == REG_QWORD)
    {
        NtQuerySystemTime(&Now);
        Fresh = (Now.QuadPart - Captured.QuadPart) >= 0 &&
                (Now.QuadPart - Captured.QuadPart) < WL_RESTARTAPPS_STORE_AGE_MAX;
    }

    for (Index = 0; Index < WL_RESTARTAPPS_MAX_ENTRIES; Index++)
    {
        _snwprintf(Name, _countof(Name) - 1, L"%02lu", (unsigned long)(Index + 1));
        Name[_countof(Name) - 1] = UNICODE_NULL;
        Size = sizeof(WlraResumeEntries[Index].CommandLine);
        if (RegQueryValueExW(StoreKey, Name, NULL, &Type,
                             (PBYTE)WlraResumeEntries[Index].CommandLine, &Size) != ERROR_SUCCESS ||
            Type != REG_SZ)
            break;
        WlraResumeEntries[Index].CommandLine[_countof(WlraResumeEntries[Index].CommandLine) - 1] = UNICODE_NULL;
    }

    /* Consume once: delete the whole store before launching anything. */
    RegCloseKey(StoreKey);
    RegDeleteKeyW(UserKey, WL_RESTARTAPPS_STORE_KEY);
    RegCloseKey(UserKey);
    RevertToSelf();

    if (!Fresh)
        return;

    while (Index > 0)
    {
        Index--;
        CommandLine = WlraResumeEntries[Index].CommandLine;
        WlHlRunAsUser(Session, L"Default", Environment, CommandLine, NULL);
    }
}
