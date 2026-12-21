/*
 * PROJECT:     LiberNT service support library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Window station and desktop grants for processes a service starts for an RPC client
 * COPYRIGHT:   Eric Kohl 2022 <eric.kohl@reactos.org>
 *              Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <string.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <rpc.h>
#include <aclapi.h>
#include <strsafe.h>
#include <sddl.h>

#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>

#include <wine/debug.h>

#include "svcdesk.h"

WINE_DEFAULT_DEBUG_CHANNEL(svcdesk);

/* One lock for every grant: the window station and desktop DACLs are edited read-modify-write, and
   seclogon and appinfo each link this library, in one svchost or in two */
#define DESKTOP_ACCESS_MUTEX L"Global\\LiberNT.SvcDesk.DesktopAccess"
#define DESKTOP_ACCESS_WAIT_MS (30 * 1000)
static CRITICAL_SECTION DesktopAccessLock;
static HANDLE DesktopAccessMutex;
static INIT_ONCE DesktopAccessLockInit = INIT_ONCE_STATIC_INIT;

/* Every service account may create global names: a mutex that SYSTEM did not create is not ours */
static
BOOL
IsOwnedBySystem(
    _In_ HANDLE hObject)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor = NULL;
    PSID Owner = NULL;
    BOOL bSystem;

    if (GetSecurityInfo(hObject, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION,
                        &Owner, NULL, NULL, NULL, &SecurityDescriptor) != ERROR_SUCCESS)
    {
        return FALSE;
    }
    bSystem = Owner != NULL && IsWellKnownSid(Owner, WinLocalSystemSid);
    LocalFree(SecurityDescriptor);
    return bSystem;
}

static
BOOL
CALLBACK
InitDesktopAccessLock(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };

    InitializeCriticalSection(&DesktopAccessLock);
    /* SYSTEM only: nobody else may hold or release it */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)", SDDL_REVISION_1,
                                                             &Attributes.lpSecurityDescriptor, NULL))
    {
        DesktopAccessMutex = CreateMutexW(&Attributes, FALSE, DESKTOP_ACCESS_MUTEX);
        if (DesktopAccessMutex && GetLastError() == ERROR_ALREADY_EXISTS && !IsOwnedBySystem(DesktopAccessMutex))
        {
            ERR("%S exists and is not owned by SYSTEM; it is not used\n", DESKTOP_ACCESS_MUTEX);
            CloseHandle(DesktopAccessMutex);
            DesktopAccessMutex = NULL;
            SetLastError(ERROR_ACCESS_DENIED);
        }
        LocalFree(Attributes.lpSecurityDescriptor);
    }
    if (DesktopAccessMutex == NULL)
        ERR("The shared desktop access lock is unavailable (error %lu); grants serialize in this module only\n", GetLastError());
    return TRUE;
}

/* A holder that never lets go makes the caller fail, never hang */
static
DWORD
AcquireDesktopAccessLock(VOID)
{
    DWORD dwWait;

    InitOnceExecuteOnce(&DesktopAccessLockInit, InitDesktopAccessLock, NULL, NULL);
    EnterCriticalSection(&DesktopAccessLock);
    if (DesktopAccessMutex == NULL)
        return ERROR_SUCCESS;
    /* An abandoned mutex is owned all the same; the DACLs it guarded are re-read before every edit */
    dwWait = WaitForSingleObject(DesktopAccessMutex, DESKTOP_ACCESS_WAIT_MS);
    if (dwWait == WAIT_OBJECT_0 || dwWait == WAIT_ABANDONED)
        return ERROR_SUCCESS;
    LeaveCriticalSection(&DesktopAccessLock);
    ERR("The shared desktop access lock was not released within %u ms\n", DESKTOP_ACCESS_WAIT_MS);
    return dwWait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
}

static
VOID
ReleaseDesktopAccessLock(VOID)
{
    if (DesktopAccessMutex)
        ReleaseMutex(DesktopAccessMutex);
    LeaveCriticalSection(&DesktopAccessLock);
}


static
PSID
GetLogonSid(
    _In_ HANDLE hToken,
    _Out_ PVOID *Buffer)
{
    PTOKEN_GROUPS Groups;
    PTOKEN_USER User;
    DWORD Length = 0, i;

    *Buffer = NULL;
    GetTokenInformation(hToken, TokenGroups, NULL, 0, &Length);
    if (Length && (Groups = HeapAlloc(GetProcessHeap(), 0, Length)) != NULL)
    {
        if (GetTokenInformation(hToken, TokenGroups, Groups, Length, &Length))
        {
            for (i = 0; i < Groups->GroupCount; i++)
            {
                if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                {
                    *Buffer = Groups;
                    return Groups->Groups[i].Sid;
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, Groups);
    }

    Length = 0;
    GetTokenInformation(hToken, TokenUser, NULL, 0, &Length);
    if (Length && (User = HeapAlloc(GetProcessHeap(), 0, Length)) != NULL)
    {
        if (GetTokenInformation(hToken, TokenUser, User, Length, &Length))
        {
            *Buffer = User;
            return User->User.Sid;
        }
        HeapFree(GetProcessHeap(), 0, User);
    }
    return NULL;
}

typedef struct _DESKTOP_GRANT
{
    LIST_ENTRY ListEntry;
    LONG Count;
    DWORD SessionId;
    BOOL WinStaAdded;
    BOOL DesktopAdded;
    PSID Sid;
    WCHAR Path[MAX_PATH];
} DESKTOP_GRANT;

typedef struct _DESKTOP_GRANT_WAIT
{
    PDESKTOP_GRANT Grant;
    HANDLE hProcess;
    HANDLE hWait;
    LONG Owners;
    BOOL HandedOver;
} DESKTOP_GRANT_WAIT, *PDESKTOP_GRANT_WAIT;

static LIST_ENTRY DesktopGrantList = { &DesktopGrantList, &DesktopGrantList };

static
BOOL
FindAllowAce(
    _In_opt_ PACL Dacl,
    _In_ PSID Sid,
    _Out_opt_ PDWORD Index)
{
    ACL_SIZE_INFORMATION Information;
    PACCESS_ALLOWED_ACE Ace;
    DWORD i;

    if (Dacl == NULL ||
        !GetAclInformation(Dacl, &Information, sizeof(Information), AclSizeInformation))
    {
        return FALSE;
    }
    for (i = 0; i < Information.AceCount; i++)
    {
        if (GetAce(Dacl, i, (PVOID *)&Ace) &&
            Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            EqualSid((PSID)&Ace->SidStart, Sid))
        {
            if (Index)
                *Index = i;
            return TRUE;
        }
    }
    return FALSE;
}

static
DWORD
AllowSid(
    _In_ HANDLE hObject,
    _In_ PSID Sid,
    _In_ ACCESS_MASK Access,
    _Out_ PBOOL Added)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor = NULL;
    PACL OldDacl = NULL, NewDacl = NULL;
    EXPLICIT_ACCESSW Entry;
    DWORD dwError;

    *Added = FALSE;
    dwError = GetSecurityInfo(hObject, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION,
                              NULL, NULL, &OldDacl, NULL, &SecurityDescriptor);
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (FindAllowAce(OldDacl, Sid, NULL))
    {
        LocalFree(SecurityDescriptor);
        return ERROR_SUCCESS;
    }

    ZeroMemory(&Entry, sizeof(Entry));
    Entry.grfAccessPermissions = Access;
    Entry.grfAccessMode = GRANT_ACCESS;
    Entry.grfInheritance = NO_INHERITANCE;
    Entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
    Entry.Trustee.ptstrName = (LPWSTR)Sid;

    dwError = SetEntriesInAclW(1, &Entry, OldDacl, &NewDacl);
    if (dwError == ERROR_SUCCESS)
    {
        dwError = SetSecurityInfo(hObject, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION,
                                  NULL, NULL, NewDacl, NULL);
        *Added = (dwError == ERROR_SUCCESS);
        LocalFree(NewDacl);
    }
    LocalFree(SecurityDescriptor);
    return dwError;
}

static
VOID
RevokeSid(
    _In_ HANDLE hObject,
    _In_ PSID Sid)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor = NULL;
    PACL Dacl = NULL;
    DWORD Index;

    if (GetSecurityInfo(hObject, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION,
                        NULL, NULL, &Dacl, NULL, &SecurityDescriptor) != ERROR_SUCCESS)
    {
        return;
    }
    if (FindAllowAce(Dacl, Sid, &Index) && DeleteAce(Dacl, Index))
        SetSecurityInfo(hObject, SE_WINDOW_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, Dacl, NULL);
    LocalFree(SecurityDescriptor);
}

#define GRANT_WINSTA_ACCESS (WINSTA_ALL_ACCESS | STANDARD_RIGHTS_REQUIRED)
#define GRANT_DESKTOP_ACCESS (DESKTOP_READOBJECTS | DESKTOP_CREATEWINDOW | DESKTOP_CREATEMENU | \
                              DESKTOP_HOOKCONTROL | DESKTOP_JOURNALRECORD | DESKTOP_JOURNALPLAYBACK | \
                              DESKTOP_ENUMERATE | DESKTOP_WRITEOBJECTS | DESKTOP_SWITCHDESKTOP | \
                              STANDARD_RIGHTS_REQUIRED)

BOOL
IsServiceAccountToken(
    _In_ HANDLE hToken)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    DWORD Length;

    if (!GetTokenInformation(hToken, TokenUser, User, sizeof(Buffer), &Length))
        return TRUE;
    return IsWellKnownSid(User->User.Sid, WinNetworkServiceSid) ||
           IsWellKnownSid(User->User.Sid, WinLocalServiceSid);
}

/* win32u: user32's opens resolve names in the caller's own session, and the client lives in another */
HWINSTA NTAPI NtUserOpenWindowStation(_In_ POBJECT_ATTRIBUTES ObjectAttributes, _In_ ACCESS_MASK dwDesiredAccess);
HDESK NTAPI NtUserOpenDesktop(_In_ POBJECT_ATTRIBUTES ObjectAttributes, _In_ DWORD dwFlags, _In_ ACCESS_MASK dwDesiredAccess);

/* standard rights only: win32k refuses a cross-session open that asks for object-specific rights */
#define GRANT_OBJECT_ACCESS (READ_CONTROL | WRITE_DAC)

static const GENERIC_MAPPING WinStaMapping =
{
    STANDARD_RIGHTS_READ | WINSTA_ENUMDESKTOPS | WINSTA_ENUMERATE | WINSTA_READATTRIBUTES | WINSTA_READSCREEN,
    STANDARD_RIGHTS_WRITE | WINSTA_ACCESSCLIPBOARD | WINSTA_CREATEDESKTOP | WINSTA_WRITEATTRIBUTES,
    STANDARD_RIGHTS_EXECUTE | WINSTA_ACCESSGLOBALATOMS | WINSTA_EXITWINDOWS,
    GRANT_WINSTA_ACCESS
};
static const GENERIC_MAPPING DesktopMapping =
{
    STANDARD_RIGHTS_READ | DESKTOP_ENUMERATE | DESKTOP_READOBJECTS,
    STANDARD_RIGHTS_WRITE | DESKTOP_CREATEMENU | DESKTOP_CREATEWINDOW | DESKTOP_HOOKCONTROL |
        DESKTOP_JOURNALPLAYBACK | DESKTOP_JOURNALRECORD | DESKTOP_WRITEOBJECTS,
    STANDARD_RIGHTS_EXECUTE | DESKTOP_SWITCHDESKTOP,
    GRANT_DESKTOP_ACCESS
};

/* Caller holds DesktopAccessLock: the path is opened in the client's session (a service lives in
   session 0, the console in another) with the rights the grant needs */
static
DWORD
OpenDesktopPath(
    _In_ PCWSTR DesktopPath,
    _In_ DWORD SessionId,
    _Out_ HWINSTA *phWinSta,
    _Out_ HDESK *phDesktop)
{
    WCHAR WinStaName[MAX_PATH], DirectoryName[64];
    PCWSTR DesktopName, Separator;
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE hDirectory = NULL;
    NTSTATUS Status;
    DWORD dwError;

    *phWinSta = NULL;
    *phDesktop = NULL;
    Separator = wcschr(DesktopPath, L'\\');
    if (Separator)
    {
        if ((SIZE_T)(Separator - DesktopPath) >= ARRAYSIZE(WinStaName))
            return ERROR_INVALID_PARAMETER;
        CopyMemory(WinStaName, DesktopPath, (Separator - DesktopPath) * sizeof(WCHAR));
        WinStaName[Separator - DesktopPath] = UNICODE_NULL;
        DesktopName = Separator + 1;
    }
    else
    {
        wcscpy(WinStaName, L"WinSta0");
        DesktopName = DesktopPath;
    }

    if (SessionId == 0)
        StringCchCopyW(DirectoryName, ARRAYSIZE(DirectoryName), L"\\Windows\\WindowStations");
    else
        StringCchPrintfW(DirectoryName, ARRAYSIZE(DirectoryName), L"\\Sessions\\%lu\\Windows\\WindowStations", SessionId);
    RtlInitUnicodeString(&Name, DirectoryName);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&hDirectory, DIRECTORY_TRAVERSE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
    {
        dwError = RtlNtStatusToDosError(Status);
        ERR("Opening %S failed with status 0x%08lx\n", DirectoryName, Status);
        return dwError;
    }

    RtlInitUnicodeString(&Name, WinStaName);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, hDirectory, NULL);
    *phWinSta = NtUserOpenWindowStation(&ObjectAttributes, GRANT_OBJECT_ACCESS);
    dwError = *phWinSta ? ERROR_SUCCESS : GetLastError();
    NtClose(hDirectory);
    if (*phWinSta == NULL)
    {
        ERR("Opening %S\\%S failed with error %lu\n", DirectoryName, WinStaName, dwError);
        return dwError;
    }

    RtlInitUnicodeString(&Name, DesktopName);
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE, *phWinSta, NULL);
    *phDesktop = NtUserOpenDesktop(&ObjectAttributes, 0, GRANT_OBJECT_ACCESS);
    if (*phDesktop == NULL)
    {
        dwError = GetLastError();
        ERR("Opening desktop %S\\%S in session %lu failed with error %lu\n", WinStaName, DesktopName, SessionId, dwError);
        return dwError;
    }
    return ERROR_SUCCESS;
}

static
VOID
CloseDesktopPath(
    _In_opt_ HWINSTA hWinSta,
    _In_opt_ HDESK hDesktop)
{
    if (hDesktop)
        CloseDesktop(hDesktop);
    if (hWinSta)
        CloseWindowStation(hWinSta);
}

/* What the client may do with the object, by its own token against the object's descriptor */
static
DWORD
CheckClientObjectAccess(
    _In_ HANDLE hObject,
    _In_ HANDLE hClientToken,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ const GENERIC_MAPPING *Mapping,
    _In_ PCSTR What)
{
    PSECURITY_DESCRIPTOR SecurityDescriptor = NULL;
    BYTE PrivilegeBuffer[sizeof(PRIVILEGE_SET) + 8 * sizeof(LUID_AND_ATTRIBUTES)];
    DWORD PrivilegeLength = sizeof(PrivilegeBuffer), Granted = 0, dwError;
    GENERIC_MAPPING LocalMapping = *Mapping;
    BOOL Allowed = FALSE;

    dwError = GetSecurityInfo(hObject, SE_WINDOW_OBJECT,
                              OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL, &SecurityDescriptor);
    if (dwError != ERROR_SUCCESS)
    {
        ERR("Reading the %s descriptor failed with error %lu\n", What, dwError);
        return dwError;
    }
    if (!AccessCheck(SecurityDescriptor, hClientToken, DesiredAccess, &LocalMapping,
                     (PPRIVILEGE_SET)PrivilegeBuffer, &PrivilegeLength, &Granted, &Allowed))
    {
        dwError = GetLastError();
        ERR("AccessCheck on the %s failed with error %lu\n", What, dwError);
    }
    else if (!Allowed)
    {
        dwError = ERROR_ACCESS_DENIED;
        ERR("The client holds 0x%lx of 0x%lx on the %s; nothing is granted\n", Granted, DesiredAccess, What);
    }
    LocalFree(SecurityDescriptor);
    return dwError;
}

/* Caller holds DesktopAccessLock: what is granted must be what the client may already use itself */
static
DWORD
CheckClientDesktopAccess(
    _In_ handle_t hBinding,
    _In_ HWINSTA hWinSta,
    _In_ HDESK hDesktop)
{
    HANDLE hClientToken = NULL;
    DWORD dwError = ERROR_SUCCESS;

    if (RpcImpersonateClient(hBinding) != RPC_S_OK)
    {
        ERR("Cannot impersonate the client for the desktop check\n");
        return ERROR_ACCESS_DENIED;
    }
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hClientToken))
    {
        dwError = GetLastError();
        ERR("OpenThreadToken on the impersonated client failed with error %lu\n", dwError);
    }
    RpcRevertToSelf();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (IsServiceAccountToken(hClientToken))
        dwError = ERROR_ACCESS_DENIED;
    else
        dwError = CheckClientObjectAccess(hWinSta, hClientToken, GRANT_WINSTA_ACCESS, &WinStaMapping, "window station");
    if (dwError == ERROR_SUCCESS)
        dwError = CheckClientObjectAccess(hDesktop, hClientToken, GRANT_DESKTOP_ACCESS, &DesktopMapping, "desktop");
    CloseHandle(hClientToken);
    return dwError;
}

/* A caller that runs as a service account has no interactive desktop to share: no grant, no error */
BOOL
CallerIsServiceAccount(
    _In_ handle_t hBinding)
{
    HANDLE hClientToken = NULL;
    BOOL bService = FALSE;

    if (RpcImpersonateClient(hBinding) != RPC_S_OK)
        return FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hClientToken))
    {
        bService = IsServiceAccountToken(hClientToken);
        CloseHandle(hClientToken);
    }
    RpcRevertToSelf();
    return bService;
}

/* Windows grants the new logon access to the window station and desktop it inherits */
PDESKTOP_GRANT
GrantDesktopAccess(
    _In_ handle_t hBinding,
    _In_ HANDLE hToken,
    _In_ PCWSTR DesktopPath,
    _In_ DWORD SessionId,
    _Out_ PDWORD pdwError)
{
    PDESKTOP_GRANT Grant = NULL;
    PLIST_ENTRY Entry;
    HWINSTA hWinSta = NULL;
    HDESK hDesktop = NULL;
    PVOID SidBuffer;
    PSID Sid;
    DWORD dwError, SidLength;

    if (wcslen(DesktopPath) >= MAX_PATH)
    {
        *pdwError = ERROR_INVALID_PARAMETER;
        return NULL;
    }
    if (IsServiceAccountToken(hToken))
    {
        *pdwError = ERROR_ACCESS_DENIED;
        return NULL;
    }
    Sid = GetLogonSid(hToken, &SidBuffer);
    if (Sid == NULL)
    {
        *pdwError = GetLastError();
        ERR("No SID to grant %S to (error %lu)\n", DesktopPath, *pdwError);
        return NULL;
    }

    dwError = AcquireDesktopAccessLock();
    if (dwError != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, SidBuffer);
        *pdwError = dwError;
        return NULL;
    }
    dwError = OpenDesktopPath(DesktopPath, SessionId, &hWinSta, &hDesktop);
    if (dwError != ERROR_SUCCESS)
        goto done;
    dwError = CheckClientDesktopAccess(hBinding, hWinSta, hDesktop);
    if (dwError != ERROR_SUCCESS)
        goto done;

    for (Entry = DesktopGrantList.Flink; Entry != &DesktopGrantList; Entry = Entry->Flink)
    {
        Grant = CONTAINING_RECORD(Entry, DESKTOP_GRANT, ListEntry);
        if (EqualSid(Grant->Sid, Sid) && Grant->SessionId == SessionId && !_wcsicmp(Grant->Path, DesktopPath))
        {
            Grant->Count++;
            dwError = ERROR_SUCCESS;
            goto done;
        }
    }

    SidLength = GetLengthSid(Sid);
    Grant = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Grant) + SidLength);
    if (Grant == NULL)
    {
        dwError = ERROR_NOT_ENOUGH_MEMORY;
        goto done;
    }
    Grant->Count = 1;
    Grant->SessionId = SessionId;
    Grant->Sid = (PSID)(Grant + 1);
    CopySid(SidLength, Grant->Sid, Sid);
    wcscpy(Grant->Path, DesktopPath);

    dwError = AllowSid(hWinSta, Sid, GRANT_WINSTA_ACCESS, &Grant->WinStaAdded);
    if (dwError != ERROR_SUCCESS)
        ERR("Granting the window station of %S in session %lu failed with error %lu\n", DesktopPath, SessionId, dwError);
    if (dwError == ERROR_SUCCESS)
    {
        dwError = AllowSid(hDesktop, Sid, GRANT_DESKTOP_ACCESS, &Grant->DesktopAdded);
        if (dwError != ERROR_SUCCESS)
            ERR("Granting the desktop %S in session %lu failed with error %lu\n", DesktopPath, SessionId, dwError);
    }
    if (dwError != ERROR_SUCCESS)
    {
        if (Grant->WinStaAdded)
            RevokeSid(hWinSta, Sid);
        HeapFree(GetProcessHeap(), 0, Grant);
        Grant = NULL;
    }
    else
    {
        InsertTailList(&DesktopGrantList, &Grant->ListEntry);
    }

done:
    if (dwError != ERROR_SUCCESS)
        Grant = NULL;
    CloseDesktopPath(hWinSta, hDesktop);
    ReleaseDesktopAccessLock();
    HeapFree(GetProcessHeap(), 0, SidBuffer);
    *pdwError = dwError;
    return Grant;
}

VOID
ReleaseDesktopGrant(
    _In_ PDESKTOP_GRANT Grant)
{
    HWINSTA hWinSta;
    HDESK hDesktop;
    BOOL bShared;

    /* The release cannot be refused: without the shared lock it still runs under the module's own */
    bShared = AcquireDesktopAccessLock() == ERROR_SUCCESS;
    if (!bShared)
        EnterCriticalSection(&DesktopAccessLock);
    if (--Grant->Count != 0)
    {
        if (bShared)
            ReleaseDesktopAccessLock();
        else
            LeaveCriticalSection(&DesktopAccessLock);
        return;
    }
    RemoveEntryList(&Grant->ListEntry);
    OpenDesktopPath(Grant->Path, Grant->SessionId, &hWinSta, &hDesktop);
    if (hDesktop && Grant->DesktopAdded)
        RevokeSid(hDesktop, Grant->Sid);
    if (hWinSta && Grant->WinStaAdded)
        RevokeSid(hWinSta, Grant->Sid);
    CloseDesktopPath(hWinSta, hDesktop);
    if (bShared)
        ReleaseDesktopAccessLock();
    else
        LeaveCriticalSection(&DesktopAccessLock);
    HeapFree(GetProcessHeap(), 0, Grant);
}

static
VOID
FinishDesktopGrantWait(
    _In_ PDESKTOP_GRANT_WAIT Wait)
{
    if (InterlockedDecrement(&Wait->Owners) != 0)
        return;
    UnregisterWait(Wait->hWait);
    if (!Wait->HandedOver)
        ReleaseDesktopGrant(Wait->Grant);
    CloseHandle(Wait->hProcess);
    HeapFree(GetProcessHeap(), 0, Wait);
}

/* TRUE when the token carries Sid as its logon SID */
static
BOOL
TokenHasLogonSid(
    _In_ HANDLE hToken,
    _In_ PSID Sid)
{
    PTOKEN_GROUPS Groups;
    DWORD Length = 0, i;
    BOOL bFound = FALSE;

    GetTokenInformation(hToken, TokenGroups, NULL, 0, &Length);
    if (Length == 0 || (Groups = HeapAlloc(GetProcessHeap(), 0, Length)) == NULL)
        return FALSE;
    if (GetTokenInformation(hToken, TokenGroups, Groups, Length, &Length))
    {
        for (i = 0; i < Groups->GroupCount && !bFound; i++)
        {
            bFound = (Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID &&
                     EqualSid(Groups->Groups[i].Sid, Sid);
        }
    }
    HeapFree(GetProcessHeap(), 0, Groups);
    return bFound;
}

/* A running process of the session that still uses the granted logon SID, or NULL */
static
HANDLE
FindGrantUser(
    _In_ PDESKTOP_GRANT Grant)
{
    PSYSTEM_PROCESS_INFORMATION Info;
    PVOID Buffer = NULL;
    ULONG Size = 0x10000, Offset = 0;
    NTSTATUS Status;
    HANDLE hFound = NULL;

    for (;;)
    {
        Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
        if (Buffer == NULL)
            return NULL;
        Status = NtQuerySystemInformation(SystemProcessInformation, Buffer, Size, NULL);
        if (Status != STATUS_INFO_LENGTH_MISMATCH)
            break;
        HeapFree(GetProcessHeap(), 0, Buffer);
        Size *= 2;
    }
    if (!NT_SUCCESS(Status))
    {
        HeapFree(GetProcessHeap(), 0, Buffer);
        return NULL;
    }

    do
    {
        HANDLE hProcess, hToken;

        Info = (PSYSTEM_PROCESS_INFORMATION)((PBYTE)Buffer + Offset);
        Offset += Info->NextEntryOffset;
        if (Info->SessionId != Grant->SessionId || Info->UniqueProcessId == NULL ||
            HandleToUlong(Info->UniqueProcessId) == GetCurrentProcessId())
        {
            continue;
        }
        hProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                               HandleToUlong(Info->UniqueProcessId));
        if (hProcess == NULL)
            continue;
        if (WaitForSingleObject(hProcess, 0) == WAIT_TIMEOUT &&
            OpenProcessToken(hProcess, TOKEN_QUERY, &hToken))
        {
            if (TokenHasLogonSid(hToken, Grant->Sid))
                hFound = hProcess;
            CloseHandle(hToken);
        }
        if (hFound == NULL)
            CloseHandle(hProcess);
    } while (hFound == NULL && Info->NextEntryOffset != 0);

    HeapFree(GetProcessHeap(), 0, Buffer);
    return hFound;
}

/* The new logon keeps its access while any of its processes runs: a setup bootstrapper exits once it
   has started the real installer, which then still needs the desktop */
static
VOID
CALLBACK
DesktopGrantProcessExited(
    _In_ PVOID Context,
    _In_ BOOLEAN TimedOut)
{
    PDESKTOP_GRANT_WAIT Wait = Context;
    HANDLE hNext;

    UNREFERENCED_PARAMETER(TimedOut);
    hNext = FindGrantUser(Wait->Grant);
    if (hNext)
    {
        Wait->HandedOver = WatchDesktopGrant(Wait->Grant, hNext);
        CloseHandle(hNext);
    }
    FinishDesktopGrantWait(Wait);
}

/* Keeps Grant until hProcess exits; FALSE leaves Grant with the caller */
BOOL
WatchDesktopGrant(
    _In_ PDESKTOP_GRANT Grant,
    _In_ HANDLE hProcess)
{
    PDESKTOP_GRANT_WAIT Wait;

    Wait = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Wait));
    if (Wait == NULL)
        return FALSE;
    if (!DuplicateHandle(GetCurrentProcess(), hProcess, GetCurrentProcess(), &Wait->hProcess,
                         SYNCHRONIZE, FALSE, 0))
    {
        HeapFree(GetProcessHeap(), 0, Wait);
        return FALSE;
    }
    Wait->Grant = Grant;
    Wait->Owners = 2;
    if (!RegisterWaitForSingleObject(&Wait->hWait, Wait->hProcess, DesktopGrantProcessExited,
                                     Wait, INFINITE, WT_EXECUTEONLYONCE))
    {
        CloseHandle(Wait->hProcess);
        HeapFree(GetProcessHeap(), 0, Wait);
        return FALSE;
    }
    FinishDesktopGrantWait(Wait);
    return TRUE;
}

/* The client must already be able to use the desktop it names, in its own session */
DWORD
CheckClientDesktopPath(
    _In_ handle_t hBinding,
    _In_ PCWSTR DesktopPath,
    _In_ DWORD SessionId)
{
    HWINSTA hWinSta = NULL;
    HDESK hDesktop = NULL;
    DWORD dwError;

    if (wcslen(DesktopPath) >= MAX_PATH)
        return ERROR_INVALID_PARAMETER;
    dwError = AcquireDesktopAccessLock();
    if (dwError != ERROR_SUCCESS)
        return dwError;
    dwError = OpenDesktopPath(DesktopPath, SessionId, &hWinSta, &hDesktop);
    if (dwError == ERROR_SUCCESS)
        dwError = CheckClientDesktopAccess(hBinding, hWinSta, hDesktop);
    CloseDesktopPath(hWinSta, hDesktop);
    ReleaseDesktopAccessLock();
    return dwError;
}

/* EOF */
