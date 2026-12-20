/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        base/system/services/security.c
 * PURPOSE:     Security functions
 * COPYRIGHT:   Eric Kohl
 */

/* INCLUDES *****************************************************************/

#include "services.h"

#define NDEBUG
#include <debug.h>

static PSID pNullSid = NULL;
static PSID pWorldSid = NULL;
static PSID pLocalSystemSid = NULL;
static PSID pAuthenticatedUserSid = NULL;
static PSID pAliasAdminsSid = NULL;
static PSID pInteractiveSid = NULL;
static PSID pServiceSid = NULL;

static PACL pDefaultDacl = NULL;
static PACL pDefaultSacl = NULL;
static PACL pPipeDacl = NULL;
static PACL pManagerDacl = NULL;

PSECURITY_DESCRIPTOR pDefaultSD = NULL;
PSECURITY_DESCRIPTOR pPipeSD = NULL;
PSECURITY_DESCRIPTOR pManagerSD = NULL;


/* FUNCTIONS ****************************************************************/

static
VOID
ScmFreeSids(VOID)
{
    if (pNullSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pNullSid);

    if (pWorldSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pWorldSid);

    if (pLocalSystemSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pLocalSystemSid);

    if (pAuthenticatedUserSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pAuthenticatedUserSid);

    if (pAliasAdminsSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pAliasAdminsSid);

    if (pInteractiveSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pInteractiveSid);

    if (pServiceSid != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pServiceSid);
}


static
DWORD
ScmCreateSids(VOID)
{
    SID_IDENTIFIER_AUTHORITY NullAuthority = {SECURITY_NULL_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    PULONG pSubAuthority;
    ULONG ulLength1 = RtlLengthRequiredSid(1);
    ULONG ulLength2 = RtlLengthRequiredSid(2);

    /* Create the Null SID */
    pNullSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pNullSid == NULL)
    {
        return ERROR_OUTOFMEMORY;
    }

    RtlInitializeSid(pNullSid, &NullAuthority, 1);
    pSubAuthority = RtlSubAuthoritySid(pNullSid, 0);
    *pSubAuthority = SECURITY_NULL_RID;

    /* Create the World SID */
    pWorldSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pWorldSid == NULL)
    {
        return ERROR_OUTOFMEMORY;
    }

    RtlInitializeSid(pWorldSid, &WorldAuthority, 1);
    pSubAuthority = RtlSubAuthoritySid(pWorldSid, 0);
    *pSubAuthority = SECURITY_WORLD_RID;

    /* Create the LocalSystem SID */
    pLocalSystemSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pLocalSystemSid == NULL)
    {
        return ERROR_OUTOFMEMORY;
    }

    RtlInitializeSid(pLocalSystemSid, &NtAuthority, 1);
    pSubAuthority = RtlSubAuthoritySid(pLocalSystemSid, 0);
    *pSubAuthority = SECURITY_LOCAL_SYSTEM_RID;

    /* Create the AuthenticatedUser SID */
    pAuthenticatedUserSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pAuthenticatedUserSid == NULL)
    {
        return ERROR_OUTOFMEMORY;
    }

    RtlInitializeSid(pAuthenticatedUserSid, &NtAuthority, 1);
    pSubAuthority = RtlSubAuthoritySid(pAuthenticatedUserSid, 0);
    *pSubAuthority = SECURITY_AUTHENTICATED_USER_RID;

    /* Create the AliasAdmins SID */
    pAliasAdminsSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength2);
    if (pAliasAdminsSid == NULL)
    {
        return ERROR_OUTOFMEMORY;
    }

    RtlInitializeSid(pAliasAdminsSid, &NtAuthority, 2);
    pSubAuthority = RtlSubAuthoritySid(pAliasAdminsSid, 0);
    *pSubAuthority = SECURITY_BUILTIN_DOMAIN_RID;
    pSubAuthority = RtlSubAuthoritySid(pAliasAdminsSid, 1);
    *pSubAuthority = DOMAIN_ALIAS_RID_ADMINS;

    pInteractiveSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pInteractiveSid == NULL)
        return ERROR_OUTOFMEMORY;

    RtlInitializeSid(pInteractiveSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(pInteractiveSid, 0) = SECURITY_INTERACTIVE_RID;

    pServiceSid = RtlAllocateHeap(RtlGetProcessHeap(), 0, ulLength1);
    if (pServiceSid == NULL)
        return ERROR_OUTOFMEMORY;

    RtlInitializeSid(pServiceSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(pServiceSid, 0) = SECURITY_SERVICE_RID;

    return ERROR_SUCCESS;
}


static
DWORD
ScmCreateAcls(VOID)
{
    ULONG ulLength;

    /* Create DACL */
    ulLength = sizeof(ACL) +
               (sizeof(ACE) + RtlLengthSid(pLocalSystemSid)) +
               (sizeof(ACE) + RtlLengthSid(pAliasAdminsSid)) +
               (sizeof(ACE) + RtlLengthSid(pInteractiveSid)) +
               (sizeof(ACE) + RtlLengthSid(pServiceSid));

    pDefaultDacl = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ulLength);
    if (pDefaultDacl == NULL)
        return ERROR_OUTOFMEMORY;

    RtlCreateAcl(pDefaultDacl, ulLength, ACL_REVISION);

    RtlAddAccessAllowedAce(pDefaultDacl,
                           ACL_REVISION,
                           READ_CONTROL | SERVICE_ENUMERATE_DEPENDENTS | SERVICE_INTERROGATE |
                           SERVICE_PAUSE_CONTINUE | SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS |
                           SERVICE_START | SERVICE_STOP | SERVICE_USER_DEFINED_CONTROL,
                           pLocalSystemSid);

    RtlAddAccessAllowedAce(pDefaultDacl,
                           ACL_REVISION,
                           SERVICE_ALL_ACCESS,
                           pAliasAdminsSid);

    /* As on Windows 11: interactive and service logons may query, other logons get no access */
    RtlAddAccessAllowedAce(pDefaultDacl,
                           ACL_REVISION,
                           READ_CONTROL | SERVICE_ENUMERATE_DEPENDENTS | SERVICE_INTERROGATE |
                           SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_USER_DEFINED_CONTROL,
                           pInteractiveSid);

    RtlAddAccessAllowedAce(pDefaultDacl,
                           ACL_REVISION,
                           READ_CONTROL | SERVICE_ENUMERATE_DEPENDENTS | SERVICE_INTERROGATE |
                           SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_USER_DEFINED_CONTROL,
                           pServiceSid);

    /* Create SACL: audit failed access by anyone */
    ulLength = sizeof(ACL) +
               (sizeof(ACE) + RtlLengthSid(pWorldSid));

    pDefaultSacl = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ulLength);
    if (pDefaultSacl == NULL)
        return ERROR_OUTOFMEMORY;

    RtlCreateAcl(pDefaultSacl, ulLength, ACL_REVISION);

    RtlAddAuditAccessAce(pDefaultSacl,
                         ACL_REVISION,
                         SERVICE_ALL_ACCESS,
                         pWorldSid,
                         FALSE,
                         TRUE);

    /* Create the pipe DACL */
    ulLength = sizeof(ACL) +
               (sizeof(ACE) + RtlLengthSid(pWorldSid));

    pPipeDacl = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ulLength);
    if (pPipeDacl == NULL)
        return ERROR_OUTOFMEMORY;

    RtlCreateAcl(pPipeDacl, ulLength, ACL_REVISION);

    RtlAddAccessAllowedAce(pPipeDacl,
                           ACL_REVISION,
                           GENERIC_ALL,
                           pWorldSid);

    ulLength = sizeof(ACL) +
               (sizeof(ACE) + RtlLengthSid(pAuthenticatedUserSid)) +
               (sizeof(ACE) + RtlLengthSid(pInteractiveSid)) +
               (sizeof(ACE) + RtlLengthSid(pServiceSid)) +
               (sizeof(ACE) + RtlLengthSid(pLocalSystemSid)) +
               (sizeof(ACE) + RtlLengthSid(pAliasAdminsSid));

    pManagerDacl = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, ulLength);
    if (pManagerDacl == NULL)
        return ERROR_OUTOFMEMORY;

    RtlCreateAcl(pManagerDacl, ulLength, ACL_REVISION);

    RtlAddAccessAllowedAce(pManagerDacl,
                           ACL_REVISION,
                           SC_MANAGER_CONNECT,
                           pAuthenticatedUserSid);

    RtlAddAccessAllowedAce(pManagerDacl,
                           ACL_REVISION,
                           SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE |
                           SC_MANAGER_QUERY_LOCK_STATUS | READ_CONTROL,
                           pInteractiveSid);

    RtlAddAccessAllowedAce(pManagerDacl,
                           ACL_REVISION,
                           SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE |
                           SC_MANAGER_QUERY_LOCK_STATUS | READ_CONTROL,
                           pServiceSid);

    RtlAddAccessAllowedAce(pManagerDacl,
                           ACL_REVISION,
                           SC_MANAGER_CONNECT | SC_MANAGER_ENUMERATE_SERVICE |
                           SC_MANAGER_QUERY_LOCK_STATUS | SC_MANAGER_MODIFY_BOOT_CONFIG |
                           READ_CONTROL,
                           pLocalSystemSid);

    RtlAddAccessAllowedAce(pManagerDacl,
                           ACL_REVISION,
                           SC_MANAGER_ALL_ACCESS,
                           pAliasAdminsSid);

    return ERROR_SUCCESS;
}


static
VOID
ScmFreeAcls(VOID)
{
    if (pDefaultDacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pDefaultDacl);

    if (pDefaultSacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pDefaultSacl);

    if (pPipeDacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pPipeDacl);

    if (pManagerDacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pManagerDacl);
}


static
DWORD
ScmCreateDefaultSD(VOID)
{
    NTSTATUS Status;

    /* Create the absolute security descriptor */
    pDefaultSD = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR));
    if (pDefaultSD == NULL)
        return ERROR_OUTOFMEMORY;

    DPRINT("pDefaultSD %p\n", pDefaultSD);

    Status = RtlCreateSecurityDescriptor(pDefaultSD,
                                         SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetOwnerSecurityDescriptor(pDefaultSD,
                                           pLocalSystemSid,
                                           FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetGroupSecurityDescriptor(pDefaultSD,
                                           pLocalSystemSid,
                                           FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetDaclSecurityDescriptor(pDefaultSD,
                                          TRUE,
                                          pDefaultDacl,
                                          FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetSaclSecurityDescriptor(pDefaultSD,
                                          TRUE,
                                          pDefaultSacl,
                                          FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    return ERROR_SUCCESS;
}


static
VOID
ScmFreeDefaultSD(VOID)
{
    if (pDefaultSD != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pDefaultSD);
}


static
DWORD
ScmCreatePipeSD(VOID)
{
    NTSTATUS Status;

    /* Create the absolute security descriptor */
    pPipeSD = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR));
    if (pPipeSD == NULL)
        return ERROR_OUTOFMEMORY;

    DPRINT("pPipeSD %p\n", pDefaultSD);

    Status = RtlCreateSecurityDescriptor(pPipeSD,
                                         SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetOwnerSecurityDescriptor(pPipeSD,
                                           pLocalSystemSid,
                                           FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetGroupSecurityDescriptor(pPipeSD,
                                           pLocalSystemSid,
                                           FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = RtlSetDaclSecurityDescriptor(pPipeSD,
                                          TRUE,
                                          pPipeDacl,
                                          FALSE);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    return ERROR_SUCCESS;
}


static
VOID
ScmFreePipeSD(VOID)
{
    if (pPipeSD != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pPipeSD);
}


static
DWORD
ScmCreateManagerSD(VOID)
{
    NTSTATUS Status;

    pManagerSD = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(SECURITY_DESCRIPTOR));
    if (pManagerSD == NULL)
        return ERROR_OUTOFMEMORY;

    Status = RtlCreateSecurityDescriptor(pManagerSD,
                                         SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetOwnerSecurityDescriptor(pManagerSD, pLocalSystemSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetGroupSecurityDescriptor(pManagerSD, pLocalSystemSid, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(pManagerSD, TRUE, pManagerDacl, FALSE);

    return NT_SUCCESS(Status) ? ERROR_SUCCESS : RtlNtStatusToDosError(Status);
}


static
VOID
ScmFreeManagerSD(VOID)
{
    if (pManagerSD != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, pManagerSD);
}


/* Check the RPC caller against a security descriptor and return the granted access. */
DWORD
ScmAccessCheckCaller(
    _In_ PSECURITY_DESCRIPTOR pSecurityDescriptor,
    _In_ DWORD dwDesiredAccess,
    _In_ PGENERIC_MAPPING pMapping,
    _Out_ PDWORD pdwGrantedAccess)
{
    BYTE PrivilegeBuffer[sizeof(PRIVILEGE_SET) + 4 * sizeof(LUID_AND_ATTRIBUTES)];
    DWORD dwPrivilegeLength = sizeof(PrivilegeBuffer);
    HANDLE hToken = NULL;
    BOOL bAccessStatus = FALSE;
    DWORD dwError = ERROR_SUCCESS;

    *pdwGrantedAccess = 0;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return ERROR_ACCESS_DENIED;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
        dwError = ERROR_ACCESS_DENIED;

    RpcRevertToSelf();

    if (dwError != ERROR_SUCCESS)
        return dwError;

    if (!AccessCheck(pSecurityDescriptor,
                     hToken,
                     dwDesiredAccess,
                     pMapping,
                     (PPRIVILEGE_SET)PrivilegeBuffer,
                     &dwPrivilegeLength,
                     pdwGrantedAccess,
                     &bAccessStatus) ||
        !bAccessStatus)
    {
        *pdwGrantedAccess = 0;
        /* A right that needs a privilege the caller lacks (ACCESS_SYSTEM_SECURITY) is reported as such */
        dwError = (GetLastError() == ERROR_PRIVILEGE_NOT_HELD) ? ERROR_PRIVILEGE_NOT_HELD : ERROR_ACCESS_DENIED;
    }

    CloseHandle(hToken);
    return dwError;
}


/* TRUE when the RPC caller holds the privilege enabled (PrivilegeCheck on its impersonation token). */
BOOL
ScmCallerHasPrivilege(
    _In_ ULONG Privilege)
{
    PRIVILEGE_SET Set;
    HANDLE hToken = NULL;
    BOOL bHeld = FALSE;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
    {
        Set.PrivilegeCount = 1;
        Set.Control = PRIVILEGE_SET_ALL_NECESSARY;
        Set.Privilege[0].Luid.LowPart = Privilege;
        Set.Privilege[0].Luid.HighPart = 0;
        Set.Privilege[0].Attributes = 0;
        if (!PrivilegeCheck(hToken, &Set, &bHeld))
            bHeld = FALSE;
        CloseHandle(hToken);
    }

    RpcRevertToSelf();
    return bHeld;
}


/* TRUE when the RPC caller is LocalSystem. */
BOOL
ScmIsCallerLocalSystem(VOID)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD dwLength;
    HANDLE hToken = NULL;
    BOOL bResult = FALSE;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
    {
        if (GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &dwLength))
            bResult = RtlEqualSid(((PTOKEN_USER)Buffer)->User.Sid, pLocalSystemSid);
        CloseHandle(hToken);
    }

    RpcRevertToSelf();
    return bResult;
}


/* TRUE when the RPC caller is LocalSystem or the user of hAccountToken (may be NULL). */
BOOL
ScmIsCallerAccount(HANDLE hAccountToken)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE AccountBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD dwLength;
    HANDLE hToken = NULL;
    PSID pCallerSid;
    BOOL bResult = FALSE;

    if (RpcImpersonateClient(NULL) != RPC_S_OK)
        return FALSE;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &hToken))
        hToken = NULL;

    RpcRevertToSelf();

    if (hToken == NULL)
        return FALSE;

    if (GetTokenInformation(hToken, TokenUser, Buffer, sizeof(Buffer), &dwLength))
    {
        pCallerSid = ((PTOKEN_USER)Buffer)->User.Sid;
        if (RtlEqualSid(pCallerSid, pLocalSystemSid))
            bResult = TRUE;
        else if (hAccountToken != NULL &&
                 GetTokenInformation(hAccountToken, TokenUser, AccountBuffer, sizeof(AccountBuffer), &dwLength))
            bResult = RtlEqualSid(pCallerSid, ((PTOKEN_USER)AccountBuffer)->User.Sid);
    }

    CloseHandle(hToken);
    return bResult;
}


DWORD
ScmCreateDefaultServiceSD(
    PSECURITY_DESCRIPTOR *ppSecurityDescriptor)
{
    PSECURITY_DESCRIPTOR pRelativeSD = NULL;
    DWORD dwBufferLength = 0;
    NTSTATUS Status;
    DWORD dwError = ERROR_SUCCESS;

    /* Convert the absolute SD to a self-relative SD */
    Status = RtlAbsoluteToSelfRelativeSD(pDefaultSD,
                                         NULL,
                                         &dwBufferLength);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        dwError = RtlNtStatusToDosError(Status);
        goto done;
    }

    DPRINT("BufferLength %lu\n", dwBufferLength);

    pRelativeSD = RtlAllocateHeap(RtlGetProcessHeap(),
                                  HEAP_ZERO_MEMORY,
                                  dwBufferLength);
    if (pRelativeSD == NULL)
    {
        dwError = ERROR_OUTOFMEMORY;
        goto done;
    }
    DPRINT("pRelativeSD %p\n", pRelativeSD);

    Status = RtlAbsoluteToSelfRelativeSD(pDefaultSD,
                                         pRelativeSD,
                                         &dwBufferLength);
    if (!NT_SUCCESS(Status))
    {
        dwError = RtlNtStatusToDosError(Status);
        goto done;
    }

    *ppSecurityDescriptor = pRelativeSD;

done:
    if (dwError != ERROR_SUCCESS)
    {
        if (pRelativeSD != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, pRelativeSD);
    }

    return dwError;
}


DWORD
ScmInitializeSecurity(VOID)
{
    DWORD dwError;

    dwError = ScmCreateSids();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ScmCreateAcls();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ScmCreateDefaultSD();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ScmCreatePipeSD();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    dwError = ScmCreateManagerSD();
    if (dwError != ERROR_SUCCESS)
        return dwError;

    return ERROR_SUCCESS;
}


VOID
ScmShutdownSecurity(VOID)
{
    ScmFreeManagerSD();
    ScmFreePipeSD();
    ScmFreeDefaultSD();
    ScmFreeAcls();
    ScmFreeSids();
}

/* EOF */
