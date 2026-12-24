/*
 * PROJECT:     ReactOS Secondary Logon Service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Secondary Logon service RPC server
 * COPYRIGHT:   Eric Kohl 2022 <eric.kohl@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include "precomp.h"

#include <seclogon_s.h>
#include <svcdesk.h>
#include <ntsecapi.h>

#define SECL_STATUS_ACCOUNT_RESTRICTION ((NTSTATUS)0xC000006EL)

WINE_DEFAULT_DEBUG_CHANNEL(seclogon);

/* FUNCTIONS *****************************************************************/

void __RPC_FAR * __RPC_USER midl_user_allocate(SIZE_T len)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len);
}


void __RPC_USER midl_user_free(void __RPC_FAR * ptr)
{
    HeapFree(GetProcessHeap(), 0, ptr);
}


DWORD
StartRpcServer(VOID)
{
    NTSTATUS Status;
    RPC_STATUS RpcStatus;

    Status = lpServiceGlobals->StartRpcServer(L"seclogon", ISeclogon_v1_0_s_ifspec);
    TRACE("StartRpcServer returned 0x%08lx\n", Status);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    /* Callers bind over local RPC, which gives the server their process id */
    RpcStatus = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)L"seclogon", NULL);
    if (RpcStatus != RPC_S_OK && RpcStatus != RPC_S_DUPLICATE_ENDPOINT)
        return RpcStatus;

    return ERROR_SUCCESS;
}


DWORD
StopRpcServer(VOID)
{
    NTSTATUS Status;

    Status = lpServiceGlobals->StopRpcServer(ISeclogon_v1_0_s_ifspec);
    TRACE("StopRpcServer returned 0x%08lx\n", Status);

    return RtlNtStatusToDosError(Status);
}


#define SECL_TOKEN_ACCESS (TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | \
                           TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID)

/* A token handed over by the caller is used only for a caller that may impersonate (CreateProcessWithTokenW) */
static
BOOL
SeclTakeCallerToken(
    _In_ handle_t hBinding,
    _In_ SECL_REQUEST *pRequest,
    _Out_ PHANDLE phToken)
{
    PRIVILEGE_SET Privilege;
    HANDLE hClientToken = NULL;
    HANDLE hCallerProcess = NULL;
    HANDLE hCallerToken = NULL;
    OBJECT_BASIC_INFORMATION BasicInfo;
    TOKEN_TYPE Type;
    DWORD dwLength;
    NTSTATUS Status;
    BOOL bHeld = FALSE;
    BOOL bTaken = FALSE;
    DWORD dwError = ERROR_PRIVILEGE_NOT_HELD;
    BOOL bResult;

    *phToken = NULL;

    Privilege.PrivilegeCount = 1;
    Privilege.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privilege.Privilege[0].Attributes = 0;
    if (!LookupPrivilegeValueW(NULL, SE_IMPERSONATE_NAME, &Privilege.Privilege[0].Luid))
        return FALSE;

    if (RpcImpersonateClient(hBinding) != RPC_S_OK)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hClientToken))
    {
        if (!PrivilegeCheck(hClientToken, &Privilege, &bHeld))
            bHeld = FALSE;
        CloseHandle(hClientToken);
    }

    /* The handle is taken as the caller, so it comes only from a process the caller could take it from itself */
    if (bHeld)
    {
        hCallerProcess = OpenProcess(PROCESS_DUP_HANDLE, FALSE, pRequest->dwProcessId);
        bTaken = hCallerProcess != NULL &&
                 DuplicateHandle(hCallerProcess,
                                 (HANDLE)(ULONG_PTR)pRequest->hToken,
                                 GetCurrentProcess(),
                                 &hCallerToken,
                                 0,
                                 FALSE,
                                 DUPLICATE_SAME_ACCESS);
        dwError = GetLastError();
        if (hCallerProcess != NULL)
            CloseHandle(hCallerProcess);
    }

    RpcRevertToSelf();

    if (!bTaken)
    {
        SetLastError(dwError);
        return FALSE;
    }

    Status = NtQueryObject(hCallerToken, ObjectBasicInformation, &BasicInfo, sizeof(BasicInfo), NULL);
    if (!NT_SUCCESS(Status) ||
        (BasicInfo.GrantedAccess & SECL_TOKEN_ACCESS) != SECL_TOKEN_ACCESS ||
        !GetTokenInformation(hCallerToken, TokenType, &Type, sizeof(Type), &dwLength))
    {
        CloseHandle(hCallerToken);
        SetLastError(NT_SUCCESS(Status) ? ERROR_ACCESS_DENIED : RtlNtStatusToDosError(Status));
        return FALSE;
    }

    /* The caller's token is duplicated into a fresh primary token rather than used as it is,
       so the new session is set on the duplicate and a token already assigned to a running
       process can still be handed over again. */
    bResult = DuplicateTokenEx(hCallerToken,
                               MAXIMUM_ALLOWED,
                               NULL,
                               SecurityImpersonation,
                               TokenPrimary,
                               phToken);
    CloseHandle(hCallerToken);

    return bResult;
}


/* The caller's process is opened as the caller and its session read from its own token, never from what the request names */
static
BOOL
SeclOpenCaller(
    _In_ handle_t hBinding,
    _In_ DWORD dwProcessId,
    _In_ DWORD dwAccess,
    _Out_ PHANDLE phProcess,
    _Out_ PDWORD pdwSessionId)
{
    HANDLE hClientToken = NULL;
    DWORD dwLength;
    DWORD dwError;

    *phProcess = NULL;
    *pdwSessionId = 0;

    if (RpcImpersonateClient(hBinding) != RPC_S_OK)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hClientToken) &&
        GetTokenInformation(hClientToken, TokenSessionId, pdwSessionId, sizeof(*pdwSessionId), &dwLength))
    {
        *phProcess = OpenProcess(dwAccess, FALSE, dwProcessId);
    }
    dwError = GetLastError();

    if (hClientToken != NULL)
        CloseHandle(hClientToken);

    RpcRevertToSelf();

    SetLastError(dwError);
    return *phProcess != NULL;
}


/* The process of CreateProcessWithTokenW is the caller's child and inherits only the standard handles the caller passes */
static
BOOL
SeclCreateTokenProcess(
    _In_ HANDLE hToken,
    _In_ SECL_REQUEST *pRequest,
    _In_ HANDLE hCallerProcess,
    _In_ DWORD dwCreationFlags,
    _In_opt_ PVOID pEnvironment,
    _In_ LPSTARTUPINFOW pStartupInfo,
    _Out_ LPPROCESS_INFORMATION pProcessInfo)
{
    STARTUPINFOEXW StartupInfo;
    HANDLE ahInherit[3];
    ULONG cInherit = 0;
    SIZE_T cbAttributes = 0;
    DWORD dwError;
    BOOL bResult;
    ULONG i, j;

    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.StartupInfo = *pStartupInfo;
    StartupInfo.StartupInfo.cb = sizeof(StartupInfo);

    if (pRequest->dwStartupFlags & STARTF_USESTDHANDLES)
    {
        StartupInfo.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        StartupInfo.StartupInfo.hStdInput = (HANDLE)(ULONG_PTR)pRequest->hStdInput;
        StartupInfo.StartupInfo.hStdOutput = (HANDLE)(ULONG_PTR)pRequest->hStdOutput;
        StartupInfo.StartupInfo.hStdError = (HANDLE)(ULONG_PTR)pRequest->hStdError;
        ahInherit[0] = StartupInfo.StartupInfo.hStdInput;
        ahInherit[1] = StartupInfo.StartupInfo.hStdOutput;
        ahInherit[2] = StartupInfo.StartupInfo.hStdError;
        for (i = 0; i < ARRAYSIZE(ahInherit); i++)
        {
            if (ahInherit[i] == NULL || ahInherit[i] == INVALID_HANDLE_VALUE)
                continue;
            for (j = 0; j < cInherit && ahInherit[j] != ahInherit[i]; j++)
                ;
            if (j == cInherit)
                ahInherit[cInherit++] = ahInherit[i];
        }
    }
    ASSERT(cInherit <= ARRAYSIZE(ahInherit));

    InitializeProcThreadAttributeList(NULL, 2, 0, &cbAttributes);
    StartupInfo.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, cbAttributes);
    if (StartupInfo.lpAttributeList == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    bResult = InitializeProcThreadAttributeList(StartupInfo.lpAttributeList, cInherit ? 2 : 1, 0, &cbAttributes);
    if (!bResult)
    {
        dwError = GetLastError();
        HeapFree(GetProcessHeap(), 0, StartupInfo.lpAttributeList);
        SetLastError(dwError);
        return FALSE;
    }

    bResult = UpdateProcThreadAttribute(StartupInfo.lpAttributeList,
                                        0,
                                        PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                        &hCallerProcess,
                                        sizeof(hCallerProcess),
                                        NULL,
                                        NULL) &&
              (cInherit == 0 ||
               UpdateProcThreadAttribute(StartupInfo.lpAttributeList,
                                         0,
                                         PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         ahInherit,
                                         cInherit * sizeof(HANDLE),
                                         NULL,
                                         NULL));
    if (bResult)
    {
        bResult = CreateProcessAsUserW(hToken,
                                       pRequest->ApplicationName,
                                       pRequest->CommandLine,
                                       NULL,
                                       NULL,
                                       cInherit != 0,
                                       dwCreationFlags | EXTENDED_STARTUPINFO_PRESENT,
                                       pEnvironment,
                                       pRequest->CurrentDirectory,
                                       &StartupInfo.StartupInfo,
                                       pProcessInfo);
    }

    dwError = GetLastError();
    DeleteProcThreadAttributeList(StartupInfo.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, StartupInfo.lpAttributeList);
    SetLastError(dwError);
    return bResult;
}


/* The token of the RPC client itself, never that of a process the request names */
static
BOOL
SeclClientPrimaryToken(
    _In_ handle_t hBinding,
    _Out_ PHANDLE phToken)
{
    HANDLE hClientToken = NULL;
    DWORD dwError;
    BOOL bResult;

    *phToken = NULL;

    if (RpcImpersonateClient(hBinding) != RPC_S_OK)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    bResult = OpenThreadToken(GetCurrentThread(), TOKEN_DUPLICATE | TOKEN_QUERY, TRUE, &hClientToken);
    dwError = GetLastError();
    RpcRevertToSelf();

    if (!bResult)
    {
        SetLastError(dwError);
        return FALSE;
    }

    bResult = DuplicateTokenEx(hClientToken, MAXIMUM_ALLOWED, NULL, SecurityImpersonation,
                               TokenPrimary, phToken);
    CloseHandle(hClientToken);
    return bResult;
}


static
PSID
SeclCallerLogonSid(
    _In_ handle_t hBinding,
    _Out_ PVOID *Buffer)
{
    PTOKEN_GROUPS Groups;
    HANDLE hToken;
    DWORD Length = 0, i;

    *Buffer = NULL;
    if (!SeclClientPrimaryToken(hBinding, &hToken))
        return NULL;
    GetTokenInformation(hToken, TokenGroups, NULL, 0, &Length);
    if (Length == 0 || (Groups = HeapAlloc(GetProcessHeap(), 0, Length)) == NULL)
    {
        CloseHandle(hToken);
        return NULL;
    }
    if (GetTokenInformation(hToken, TokenGroups, Groups, Length, &Length))
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
            {
                CloseHandle(hToken);
                *Buffer = Groups;
                return Groups->Groups[i].Sid;
            }
        }
    }
    CloseHandle(hToken);
    HeapFree(GetProcessHeap(), 0, Groups);
    return NULL;
}

/* As on Windows, the new logon carries the caller's logon SID instead of its own: no desktop DACL edits */
static
BOOL
SeclLogonWithCallerSid(
    _In_ SECL_REQUEST *pRequest,
    _In_ PSID LogonSid,
    _Out_ PHANDLE phToken)
{
    LSA_STRING ProcessName, PackageName, OriginName;
    UNICODE_STRING DomainName, UserName, Password;
    PMSV1_0_INTERACTIVE_LOGON AuthInfo = NULL;
    PVOID ProfileBuffer = NULL;
    ULONG ProfileBufferLength = 0, AuthInfoLength, Package = 0;
    LSA_OPERATIONAL_MODE Mode = 0;
    TOKEN_GROUPS LocalGroups;
    TOKEN_SOURCE Source;
    QUOTA_LIMITS Quota;
    HANDLE LsaHandle = NULL;
    LUID LogonId;
    NTSTATUS Status, SubStatus = 0;
    PBYTE Ptr;

    *phToken = NULL;
    RtlInitUnicodeString(&DomainName, pRequest->Domain);
    RtlInitUnicodeString(&UserName, pRequest->Username);
    RtlInitUnicodeString(&Password, pRequest->Password);

    AuthInfoLength = sizeof(*AuthInfo) + DomainName.MaximumLength + UserName.MaximumLength + Password.MaximumLength;
    AuthInfo = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, AuthInfoLength);
    if (AuthInfo == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    AuthInfo->MessageType = MsV1_0InteractiveLogon;
    Ptr = (PBYTE)(AuthInfo + 1);
    AuthInfo->LogonDomainName.Length = DomainName.Length;
    AuthInfo->LogonDomainName.MaximumLength = DomainName.MaximumLength;
    AuthInfo->LogonDomainName.Buffer = DomainName.MaximumLength ? (PWSTR)Ptr : NULL;
    if (DomainName.MaximumLength)
    {
        CopyMemory(Ptr, DomainName.Buffer, DomainName.MaximumLength);
        Ptr += DomainName.MaximumLength;
    }
    AuthInfo->UserName.Length = UserName.Length;
    AuthInfo->UserName.MaximumLength = UserName.MaximumLength;
    AuthInfo->UserName.Buffer = (PWSTR)Ptr;
    if (UserName.MaximumLength)
    {
        CopyMemory(Ptr, UserName.Buffer, UserName.MaximumLength);
        Ptr += UserName.MaximumLength;
    }
    AuthInfo->Password.Length = Password.Length;
    AuthInfo->Password.MaximumLength = Password.MaximumLength;
    AuthInfo->Password.Buffer = (PWSTR)Ptr;
    if (Password.MaximumLength)
        CopyMemory(Ptr, Password.Buffer, Password.MaximumLength);

    LocalGroups.GroupCount = 1;
    LocalGroups.Groups[0].Sid = LogonSid;
    LocalGroups.Groups[0].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED |
                                       SE_GROUP_LOGON_ID;

    CopyMemory(Source.SourceName, "seclogo", sizeof(Source.SourceName));
    AllocateLocallyUniqueId(&Source.SourceIdentifier);
    RtlInitString((PSTRING)&ProcessName, "Secondary Logon");
    RtlInitString((PSTRING)&PackageName, MSV1_0_PACKAGE_NAME);
    RtlInitString((PSTRING)&OriginName, "seclogon");

    Status = LsaRegisterLogonProcess(&ProcessName, &LsaHandle, &Mode);
    if (NT_SUCCESS(Status))
        Status = LsaLookupAuthenticationPackage(LsaHandle, &PackageName, &Package);
    if (NT_SUCCESS(Status))
    {
        Status = LsaLogonUser(LsaHandle, &OriginName, Interactive, Package, AuthInfo, AuthInfoLength,
                              &LocalGroups, &Source, &ProfileBuffer, &ProfileBufferLength, &LogonId,
                              phToken, &Quota, &SubStatus);
        /* Like LogonUser, report the specific restriction (disabled, expired, logon hours, workstation) */
        if (Status == SECL_STATUS_ACCOUNT_RESTRICTION && SubStatus != 0)
            Status = SubStatus;
    }
    if (ProfileBuffer != NULL)
        LsaFreeReturnBuffer(ProfileBuffer);
    if (LsaHandle != NULL)
        LsaDeregisterLogonProcess(LsaHandle);
    SecureZeroMemory(AuthInfo, AuthInfoLength);
    HeapFree(GetProcessHeap(), 0, AuthInfo);

    if (!NT_SUCCESS(Status))
    {
        *phToken = NULL;
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

/* The LimitBlankPasswordUse policy (default on; absent reads as on) */
static
BOOL
SeclLimitBlankPasswordUse(VOID)
{
    HKEY hKey;
    DWORD Value = 1, Size = sizeof(Value), Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\Lsa",
                      0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
    {
        return TRUE;
    }
    if (RegQueryValueExW(hKey, L"LimitBlankPasswordUse", NULL, &Type, (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        Value = 1;
    }
    RegCloseKey(hKey);
    return Value != 0;
}

/* The policy covers local accounts only: an empty domain, ".", or this computer's name */
static
BOOL
SeclTargetIsLocal(
    _In_opt_ PCWSTR Domain)
{
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Length = _countof(Computer);

    if (Domain == NULL || Domain[0] == UNICODE_NULL)
        return TRUE;
    if (Domain[0] == L'.' && Domain[1] == UNICODE_NULL)
        return TRUE;
    return GetComputerNameW(Computer, &Length) && _wcsicmp(Domain, Computer) == 0;
}

typedef struct _PROFILE_JOB
{
    LIST_ENTRY Entry;
    ULONG_PTR Number;
    HANDLE hJob;
    HANDLE hToken;
    HANDLE hProfile;
} PROFILE_JOB, *PPROFILE_JOB;

static HANDLE ProfileJobPort;
static CRITICAL_SECTION ProfileJobLock;
static LIST_ENTRY ProfileJobList;
static ULONG_PTR ProfileJobNumber;

/* Takes the entry with this number out of the list; NULL if it is not there any more */
static
PPROFILE_JOB
SeclTakeProfileJob(
    _In_ ULONG_PTR Number)
{
    PPROFILE_JOB Job, Found = NULL;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&ProfileJobLock);
    for (Entry = ProfileJobList.Flink; Entry != &ProfileJobList; Entry = Entry->Flink)
    {
        Job = CONTAINING_RECORD(Entry, PROFILE_JOB, Entry);
        if (Job->Number == Number)
        {
            RemoveEntryList(Entry);
            Found = Job;
            break;
        }
    }
    LeaveCriticalSection(&ProfileJobLock);
    return Found;
}

/* Unloads a profile when the last process of its job has ended */
static
DWORD
WINAPI
SeclProfileThread(
    _In_ PVOID Parameter)
{
    PPROFILE_JOB Job;
    LPOVERLAPPED ProcessId;
    ULONG_PTR Key;
    DWORD Message;

    UNREFERENCED_PARAMETER(Parameter);
    while (GetQueuedCompletionStatus(ProfileJobPort, &Message, &Key, &ProcessId, INFINITE))
    {
        if (Message != JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO)
            continue;
        /* An empty job can get processes again and report once more; its entry is gone by then */
        Job = SeclTakeProfileJob(Key);
        if (Job == NULL)
            continue;
        UnloadUserProfile(Job->hToken, Job->hProfile);
        CloseHandle(Job->hToken);
        CloseHandle(Job->hJob);
        HeapFree(GetProcessHeap(), 0, Job);
    }
    return 0;
}

static
BOOL
CALLBACK
SeclStartProfileThread(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    HANDLE hThread;

    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);
    ProfileJobPort = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    if (ProfileJobPort == NULL)
        return FALSE;
    InitializeCriticalSection(&ProfileJobLock);
    InitializeListHead(&ProfileJobList);
    hThread = CreateThread(NULL, 0, SeclProfileThread, NULL, 0, NULL);
    if (hThread == NULL)
    {
        DeleteCriticalSection(&ProfileJobLock);
        CloseHandle(ProfileJobPort);
        ProfileJobPort = NULL;
        return FALSE;
    }
    CloseHandle(hThread);
    return TRUE;
}

/* As on Windows, each start with a profile gets a job without limits; TRUE takes over hToken and hProfile */
static
BOOL
SeclHoldProfile(
    _In_ HANDLE hToken,
    _In_ HANDLE hProfile,
    _In_ HANDLE hProcess)
{
    static INIT_ONCE Once = INIT_ONCE_STATIC_INIT;
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT Port;
    PPROFILE_JOB Job;
    ULONG_PTR Number;
    DWORD dwError;

    if (!InitOnceExecuteOnce(&Once, SeclStartProfileThread, NULL, NULL))
        return FALSE;
    Job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Job));
    if (Job == NULL)
        return FALSE;
    Job->hToken = hToken;
    Job->hProfile = hProfile;
    Job->hJob = CreateJobObjectW(NULL, NULL);
    if (Job->hJob == NULL)
    {
        dwError = GetLastError();
        HeapFree(GetProcessHeap(), 0, Job);
        SetLastError(dwError);
        return FALSE;
    }

    /* The entry is in the list before the process joins, because the job may be empty again at once */
    EnterCriticalSection(&ProfileJobLock);
    Number = Job->Number = ++ProfileJobNumber;
    InsertTailList(&ProfileJobList, &Job->Entry);
    LeaveCriticalSection(&ProfileJobLock);

    Port.CompletionKey = (PVOID)Number;
    Port.CompletionPort = ProfileJobPort;
    if (SetInformationJobObject(Job->hJob, JobObjectAssociateCompletionPortInformation, &Port, sizeof(Port)) &&
        AssignProcessToJobObject(Job->hJob, hProcess))
    {
        return TRUE;
    }

    /* No process joined, so no message can have taken the entry */
    dwError = GetLastError();
    Job = SeclTakeProfileJob(Number);
    if (Job != NULL)
    {
        CloseHandle(Job->hJob);
        HeapFree(GetProcessHeap(), 0, Job);
    }
    SetLastError(dwError);
    return FALSE;
}

VOID
__stdcall
SeclCreateProcessWithLogonW(
    _In_ handle_t hBinding,
    _In_ SECL_REQUEST *pRequest,
    _Out_ SECL_RESPONSE *pResponse)
{
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo = {0};

    PROFILEINFOW ProfileInfo;
    HANDLE hToken = NULL;
    PDESKTOP_GRANT Grant = NULL;
    HANDLE hTargetProcessHandle = NULL;
    PVOID Environment = NULL;
    PVOID CallerSidBuffer = NULL;
    PSID CallerLogonSid = NULL;
    DWORD CreationFlags;
    DWORD SessionId;

    ULONG dwError = ERROR_SUCCESS;
    BOOL rc;

    TRACE("SeclCreateProcessWithLogonW(%p %p %p)\n", hBinding, pRequest, pResponse);

    ZeroMemory(&ProfileInfo, sizeof(ProfileInfo));
    ZeroMemory(&ProcessInfo, sizeof(ProcessInfo));

    if (pRequest != NULL)
    {
        TRACE("Username: '%S'\n", pRequest->Username);
        TRACE("Domain: '%S'\n", pRequest->Domain);
        TRACE("ApplicationName: '%S'\n", pRequest->ApplicationName);
        TRACE("CommandLine: '%S'\n", pRequest->CommandLine);
        TRACE("CurrentDirectory: '%S'\n", pRequest->CurrentDirectory);
        TRACE("LogonFlags: 0x%lx\n", pRequest->dwLogonFlags);
        TRACE("CreationFlags: 0x%lx\n", pRequest->dwCreationFlags);
        TRACE("ProcessId: %lu\n", pRequest->dwProcessId);
    }

    if (!SeclOpenCaller(hBinding,
                        pRequest->dwProcessId,
                        pRequest->hToken != 0 ? PROCESS_DUP_HANDLE | PROCESS_CREATE_PROCESS : PROCESS_DUP_HANDLE,
                        &hTargetProcessHandle,
                        &SessionId))
    {
        dwError = GetLastError();
        WARN("Opening the caller failed with Error %lu\n", dwError);
        goto done;
    }

    ZeroMemory(&ProfileInfo, sizeof(ProfileInfo));

    /* Logon */
    if (pRequest->hToken != 0)
    {
        rc = SeclTakeCallerToken(hBinding,
                                 pRequest,
                                 &hToken);
    }
    else if (pRequest->dwLogonFlags & LOGON_NETCREDENTIALS_ONLY)
    {
        /* FIXME: the credentials are not attached to the new process for network access */
        rc = SeclClientPrimaryToken(hBinding, &hToken);
    }
    else
    {
        /* A service caller has no interactive logon to share */
        if (!CallerIsServiceAccount(hBinding))
            CallerLogonSid = SeclCallerLogonSid(hBinding, &CallerSidBuffer);
        if (CallerLogonSid != NULL)
        {
            rc = SeclLogonWithCallerSid(pRequest, CallerLogonSid, &hToken);
        }
        else
        {
            rc = LogonUser(pRequest->Username,
                           pRequest->Domain,
                           pRequest->Password,
                           LOGON32_LOGON_INTERACTIVE,
                           LOGON32_PROVIDER_DEFAULT,
                           &hToken);
        }
        /* Applied after the logon succeeds so a missing account keeps its own error; msv1_0
           skips this policy for a trusted caller, so the secondary logon enforces it here. */
        if (rc != FALSE &&
            (pRequest->Password == NULL || pRequest->Password[0] == UNICODE_NULL) &&
            SeclTargetIsLocal(pRequest->Domain) &&
            SeclLimitBlankPasswordUse())
        {
            CloseHandle(hToken);
            hToken = NULL;
            dwError = ERROR_ACCOUNT_RESTRICTION;
            WARN("Blank password refused for the secondary logon (LimitBlankPasswordUse)\n");
            goto done;
        }
    }
    if (rc == FALSE)
    {
        dwError = GetLastError();
        WARN("Getting the token failed with Error %lu\n", dwError);
        goto done;
    }

    if (!SetTokenInformation(hToken, TokenSessionId, &SessionId, sizeof(SessionId)))
    {
        dwError = GetLastError();
        WARN("Setting the token session failed with Error %lu\n", dwError);
        goto done;
    }

    /* Load the user profile */
    if (pRequest->dwLogonFlags & LOGON_WITH_PROFILE)
    {
        ProfileInfo.dwSize = sizeof(ProfileInfo);
        ProfileInfo.lpUserName = pRequest->Username;

        rc = LoadUserProfileW(hToken,
                              &ProfileInfo);
        if (rc == FALSE)
        {
            dwError = GetLastError();
            WARN("LoadUserProfile() failed with Error %lu\n", dwError);
            goto done;
        }
    }

    /* Initialize the startup information */
    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.lpDesktop = pRequest->Desktop ? pRequest->Desktop : L"WinSta0\\Default";
    /* A logon that carries the caller's logon SID reaches the caller's desktop already */
    if (pRequest->hToken == 0 && pRequest->dwDesktopInherited && CallerLogonSid == NULL &&
        !CallerIsServiceAccount(hBinding))
    {
        /* Only the logon path grants the window station and desktop to a freshly logged-on
           user. When the caller hands over its own token, the child runs in the caller's
           session on a desktop the caller already reaches, so no grant and no watch are added.
           a process that cannot reach its window station dies in user32 before the caller sees it;
           the refused grant is the honest answer */
        Grant = GrantDesktopAccess(hBinding, hToken, StartupInfo.lpDesktop, SessionId, &dwError);
        if (Grant == NULL)
        {
            ERR("Granting access to %S failed with error %lu; the process is not created\n", StartupInfo.lpDesktop, dwError);
            goto done;
        }
    }

    /* FIXME: Get the rest of the startup info from the caller */

    CreationFlags = pRequest->dwCreationFlags;
    /* The process joins the job of its profile before it runs */
    if (ProfileInfo.hProfile != NULL)
        CreationFlags |= CREATE_SUSPENDED;
    if (pRequest->Environment == NULL)
    {
        if (!CreateEnvironmentBlock(&Environment, hToken, FALSE))
        {
            dwError = GetLastError();
            WARN("CreateEnvironmentBlock() failed with Error %lu\n", dwError);
            goto done;
        }
        CreationFlags |= CREATE_UNICODE_ENVIRONMENT;
    }

    /* Create Process */
    if (rc && pRequest->hToken != 0)
    {
        rc = SeclCreateTokenProcess(hToken,
                                    pRequest,
                                    hTargetProcessHandle,
                                    CreationFlags,
                                    Environment ? Environment : pRequest->Environment,
                                    &StartupInfo,
                                    &ProcessInfo);
    }
    else if (rc)
    {
        rc = CreateProcessAsUserW(hToken,
                                  pRequest->ApplicationName,
                                  pRequest->CommandLine,
                                  NULL,  // lpProcessAttributes,
                                  NULL,  // lpThreadAttributes,
                                  FALSE, // bInheritHandles,
                                  CreationFlags,
                                  Environment ? Environment : pRequest->Environment,
                                  pRequest->CurrentDirectory,
                                  &StartupInfo,
                                  &ProcessInfo);
    }
    if (rc == FALSE)
    {
        dwError = GetLastError();
        WARN("CreateProcessAsUser() failed with Error %lu\n", dwError);
        goto done;
    }

    if (Grant && WatchDesktopGrant(Grant, ProcessInfo.hProcess))
        Grant = NULL;

    if (ProfileInfo.hProfile != NULL)
    {
        if (SeclHoldProfile(hToken, ProfileInfo.hProfile, ProcessInfo.hProcess))
        {
            ProfileInfo.hProfile = NULL;
            hToken = NULL;
        }
        else
        {
            dwError = GetLastError();
            if (WaitForSingleObject(ProcessInfo.hProcess, 0) != WAIT_OBJECT_0)
            {
                /* Without a job nobody knows when the last process ends, so the profile stays loaded */
                ERR("No job for the profile (Error %lu); it stays loaded\n", dwError);
                ProfileInfo.hProfile = NULL;
            }
            dwError = ERROR_SUCCESS;
        }
        if (!(pRequest->dwCreationFlags & CREATE_SUSPENDED) &&
            ResumeThread(ProcessInfo.hThread) == (DWORD)-1)
        {
            dwError = GetLastError();
            WARN("Starting the process failed with Error %lu\n", dwError);
            TerminateProcess(ProcessInfo.hProcess, dwError);
            goto done;
        }
    }

    /* Return process info to the caller */
    if (pResponse != NULL)
    {
        HANDLE hOutProcess = NULL, hOutThread = NULL;

        DuplicateHandle(GetCurrentProcess(),
                        ProcessInfo.hProcess,
                        hTargetProcessHandle,
                        &hOutProcess,
                        0,
                        FALSE,
                        DUPLICATE_SAME_ACCESS);

        DuplicateHandle(GetCurrentProcess(),
                        ProcessInfo.hThread,
                        hTargetProcessHandle,
                        &hOutThread,
                        0,
                        FALSE,
                        DUPLICATE_SAME_ACCESS);

        pResponse->hProcess = (ULONG64)(ULONG_PTR)hOutProcess;
        pResponse->hThread = (ULONG64)(ULONG_PTR)hOutThread;

        pResponse->dwProcessId = ProcessInfo.dwProcessId;
        pResponse->dwThreadId = ProcessInfo.dwThreadId;
    }

done:
    if (hTargetProcessHandle)
        CloseHandle(hTargetProcessHandle);

    if (ProcessInfo.hThread)
        CloseHandle(ProcessInfo.hThread);

    if (ProcessInfo.hProcess)
        CloseHandle(ProcessInfo.hProcess);

    if (Grant != NULL)
        ReleaseDesktopGrant(Grant);

    if (CallerSidBuffer != NULL)
        HeapFree(GetProcessHeap(), 0, CallerSidBuffer);

    if (Environment != NULL)
        DestroyEnvironmentBlock(Environment);

    if (ProfileInfo.hProfile != NULL)
        UnloadUserProfile(hToken, ProfileInfo.hProfile);

    if (hToken != NULL)
        CloseHandle(hToken);

    if (pResponse != NULL)
        pResponse->dwError = dwError;
}
