/*
 * ReactOS Authorization Framework
 * Copyright (C) 2005 - 2006 ReactOS Team
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */
/*
 * PROJECT:         ReactOS Authorization Framework
 * FILE:            lib/authz/authz.c
 * PURPOSE:         Authorization Framework
 * PROGRAMMER:      Thomas Weidenmueller <w3seek@reactos.org>
 *
 * UPDATE HISTORY:
 *      09/30/2005  Created
 */

#include "precomp.h"

#define NDEBUG
#include <debug.h>

HINSTANCE hDllInstance;

BOOL
AuthzpCopyTokenGroups(
    _In_ PTOKEN_GROUPS Source,
    _Out_ PTOKEN_GROUPS *Copy)
{
    SIZE_T Size;

    *Copy = NULL;
    if (Source == NULL)
        return TRUE;

    Size = FIELD_OFFSET(TOKEN_GROUPS, Groups[Source->GroupCount]);
    *Copy = LocalAlloc(LMEM_FIXED, Size);
    if (*Copy == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    CopyMemory(*Copy, Source, Size);
    return TRUE;
}

BOOL
AuthzpCopyTokenPrivileges(
    _In_ PTOKEN_PRIVILEGES Source,
    _Out_ PTOKEN_PRIVILEGES *Copy)
{
    SIZE_T Size;

    *Copy = NULL;
    if (Source == NULL)
        return TRUE;

    Size = FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[Source->PrivilegeCount]);
    *Copy = LocalAlloc(LMEM_FIXED, Size);
    if (*Copy == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    CopyMemory(*Copy, Source, Size);
    return TRUE;
}

VOID
AuthzpFreeClientContextState(
    _Inout_ PAUTHZ_CLIENT_CONTEXT ClientCtx)
{
    if (ClientCtx->UserSid != NULL)
    {
        LocalFree((HLOCAL)ClientCtx->UserSid);
        ClientCtx->UserSid = NULL;
    }
    if (ClientCtx->Groups != NULL)
    {
        LocalFree((HLOCAL)ClientCtx->Groups);
        ClientCtx->Groups = NULL;
    }
    if (ClientCtx->RestrictedSids != NULL)
    {
        LocalFree((HLOCAL)ClientCtx->RestrictedSids);
        ClientCtx->RestrictedSids = NULL;
    }
    if (ClientCtx->Privileges != NULL)
    {
        LocalFree((HLOCAL)ClientCtx->Privileges);
        ClientCtx->Privileges = NULL;
    }
    if (ClientCtx->Token != NULL)
    {
        CloseHandle(ClientCtx->Token);
        ClientCtx->Token = NULL;
    }
    ClientCtx->IntegrityRid = SECURITY_MANDATORY_UNTRUSTED_RID;
    ClientCtx->MandatoryPolicy = 0;
}

static
BOOL
AuthzpCopySid(
    _In_ PSID Source,
    _Out_ PSID *Copy)
{
    DWORD Len;

    *Copy = NULL;
    if (Source == NULL)
        return TRUE;

    Len = GetLengthSid(Source);
    *Copy = LocalAlloc(LMEM_FIXED, Len);
    if (*Copy == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    CopySid(Len, *Copy, Source);
    return TRUE;
}

static BOOL
AuthzpSidInSet(
    _In_ PSID Sid,
    _In_ PSID UserSid,
    _In_opt_ PTOKEN_GROUPS Groups,
    _In_ BOOLEAN UseEnabledOnly)
{
    ULONG i;

    if (UserSid != NULL && EqualSid(Sid, UserSid))
        return TRUE;

    if (Groups != NULL)
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if (UseEnabledOnly && !(Groups->Groups[i].Attributes & SE_GROUP_ENABLED))
                continue;
            if (EqualSid(Sid, Groups->Groups[i].Sid))
                return TRUE;
        }
    }
    return FALSE;
}

static BOOL
AuthzpHasPrivilege(
    _In_opt_ PTOKEN_PRIVILEGES Privileges,
    _In_ PLUID_AND_ATTRIBUTES Wanted)
{
    ULONG i;

    if (Privileges == NULL)
        return FALSE;

    for (i = 0; i < Privileges->PrivilegeCount; i++)
    {
        if (Privileges->Privileges[i].Luid.LowPart == Wanted->LowPart &&
            Privileges->Privileges[i].Luid.HighPart == Wanted->HighPart)
        {
            return (Privileges->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED) != 0;
        }
    }
    return FALSE;
}

static ULONG
AuthzpIntegrityRidFromSid(
    _In_ PSID Sid)
{
    UCHAR count = *GetSidSubAuthorityCount(Sid);

    if (count == 0)
        return SECURITY_MANDATORY_UNTRUSTED_RID;
    return *GetSidSubAuthority(Sid, count - 1);
}

/* Mirror of SepMandatoryIntegrityCheck: rights forbidden by the label policy. */
static ACCESS_MASK
AuthzpMandatoryDenied(
    _In_ PAUTHZ_CLIENT_CONTEXT ClientCtx,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_opt_ PGENERIC_MAPPING GenericMapping)
{
    PACL Sacl = NULL;
    BOOL Present = FALSE;
    BOOL Defaulted = FALSE;
    PVOID AceVoid;
    PACE_HEADER AceHeader;
    ULONG i;
    ULONG ObjectRid = SECURITY_MANDATORY_MEDIUM_RID;
    ULONG Policy = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
    ACCESS_MASK Denied = 0;

    if (!(ClientCtx->MandatoryPolicy & TOKEN_MANDATORY_POLICY_NO_WRITE_UP))
        return 0;

    if (!GetSecurityDescriptorSacl(SecurityDescriptor, &Present, &Sacl, &Defaulted))
        return 0;
    if (!Present || Sacl == NULL)
        return 0;

    for (i = 0; i < Sacl->AceCount; i++)
    {
        if (!GetAce(Sacl, i, &AceVoid))
            break;
        AceHeader = (PACE_HEADER)AceVoid;
        if (AceHeader->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;
        if (AceHeader->AceFlags & INHERIT_ONLY_ACE)
            continue;
        ObjectRid = AuthzpIntegrityRidFromSid((PSID)&((PSYSTEM_MANDATORY_LABEL_ACE)AceVoid)->SidStart);
        Policy = ((PSYSTEM_MANDATORY_LABEL_ACE)AceVoid)->AccessMask & SYSTEM_MANDATORY_LABEL_VALID_MASK;
        break;
    }

    if (ClientCtx->IntegrityRid >= ObjectRid)
        return 0;

    if (Policy & SYSTEM_MANDATORY_LABEL_NO_WRITE_UP)
    {
        if (GenericMapping != NULL)
            Denied |= GenericMapping->GenericWrite;
        Denied |= DELETE | WRITE_DAC | WRITE_OWNER;
    }
    if (Policy & SYSTEM_MANDATORY_LABEL_NO_READ_UP)
    {
        if (GenericMapping != NULL)
            Denied |= GenericMapping->GenericRead;
    }
    if (Policy & SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP)
    {
        if (GenericMapping != NULL)
            Denied |= GenericMapping->GenericExecute;
    }

    return Denied & ~(READ_CONTROL | SYNCHRONIZE);
}

static BOOL
AuthzpDaclContainsOwnerRightsAce(
    _In_ PACL Dacl)
{
    PVOID AceVoid;
    PACE_HEADER AceHeader;
    ULONG i;
    PSID AceSid;
    SID_IDENTIFIER_AUTHORITY CreatorAuthority = SECURITY_CREATOR_SID_AUTHORITY;
    PSID OwnerRightsSid = NULL;
    BOOL Found = FALSE;

    if (!AllocateAndInitializeSid(&CreatorAuthority, 1,
                                  SECURITY_CREATOR_OWNER_RIGHTS_RID, 0, 0, 0, 0, 0, 0, 0,
                                  &OwnerRightsSid))
        return FALSE;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, &AceVoid))
            break;
        AceHeader = (PACE_HEADER)AceVoid;
        if (AceHeader->AceType != ACCESS_ALLOWED_ACE_TYPE &&
            AceHeader->AceType != ACCESS_DENIED_ACE_TYPE)
            continue;
        AceSid = (PSID)&((PACCESS_ALLOWED_ACE)AceVoid)->SidStart;
        if (EqualSid(AceSid, OwnerRightsSid))
        {
            Found = TRUE;
            break;
        }
    }
    FreeSid(OwnerRightsSid);
    return Found;
}

typedef struct _AUTHZ_WALK_RIGHTS
{
    ACCESS_MASK Granted;
    ACCESS_MASK Denied;
    ACCESS_MASK Remaining;
} AUTHZ_WALK_RIGHTS, *PAUTHZ_WALK_RIGHTS;

static VOID
AuthzpAnalyzeAces(
    _In_ BOOLEAN MaximumAllowed,
    _In_ ACCESS_MASK RemainingAccess,
    _In_ PACL Dacl,
    _In_ PAUTHZ_CLIENT_CONTEXT ClientCtx,
    _In_ BOOLEAN UseRestrictedSet,
    _In_ BOOLEAN TokenIsOwner,
    _Inout_ PAUTHZ_WALK_RIGHTS Rights)
{
    ULONG AceIndex;
    PVOID AceVoid;
    PACE_HEADER AceHeader;
    PSID AceSid;
    ACCESS_MASK Access;
    BOOL Matches;
    PSID UserSid = ClientCtx->UserSid;
    PTOKEN_GROUPS Groups = ClientCtx->Groups;
    PTOKEN_GROUPS Restricted = ClientCtx->RestrictedSids;

    if (!MaximumAllowed)
        Rights->Remaining = RemainingAccess;

    for (AceIndex = 0; AceIndex < Dacl->AceCount; AceIndex++)
    {
        if (!GetAce(Dacl, AceIndex, &AceVoid))
            break;
        AceHeader = (PACE_HEADER)AceVoid;
        if (AceHeader->AceFlags & INHERIT_ONLY_ACE)
            continue;

        if (AceHeader->AceType != ACCESS_DENIED_ACE_TYPE &&
            AceHeader->AceType != ACCESS_DENIED_OBJECT_ACE_TYPE &&
            AceHeader->AceType != ACCESS_DENIED_CALLBACK_ACE_TYPE &&
            AceHeader->AceType != ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE &&
            AceHeader->AceType != ACCESS_ALLOWED_ACE_TYPE &&
            AceHeader->AceType != ACCESS_ALLOWED_OBJECT_ACE_TYPE &&
            AceHeader->AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE &&
            AceHeader->AceType != ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE)
            continue;

        AceSid = (PSID)&((PACCESS_ALLOWED_ACE)AceVoid)->SidStart;
        if (UseRestrictedSet)
        {
            Matches = AuthzpSidInSet(AceSid, NULL, Restricted, FALSE);
        }
        else
        {
            /* S-1-3-4 owner rights SID matches a token that owns the object */
            Matches = AuthzpSidInSet(AceSid, UserSid, Groups, TRUE);
            if (!Matches && TokenIsOwner)
            {
                static SID_IDENTIFIER_AUTHORITY CreatorAuthority = SECURITY_CREATOR_SID_AUTHORITY;
                static SID OwnerRightsSidBuffer;
                static BOOL OwnerRightsSidReady = FALSE;
                PSID OwnerRightsSid = (PSID)&OwnerRightsSidBuffer;

                if (!OwnerRightsSidReady)
                {
                    InitializeSid(OwnerRightsSid, &CreatorAuthority, 1);
                    *GetSidSubAuthority(OwnerRightsSid, 0) = SECURITY_CREATOR_OWNER_RIGHTS_RID;
                    OwnerRightsSidReady = TRUE;
                }
                if (EqualSid(AceSid, OwnerRightsSid))
                    Matches = TRUE;
            }
        }

        if (!Matches)
            continue;

        Access = ((PACCESS_ALLOWED_ACE)AceVoid)->AccessMask;

        if (AceHeader->AceType == ACCESS_DENIED_ACE_TYPE ||
            AceHeader->AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
            AceHeader->AceType == ACCESS_DENIED_CALLBACK_ACE_TYPE ||
            AceHeader->AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE)
        {
            if (MaximumAllowed)
                Rights->Denied |= (Access & ~Rights->Granted);
            else
            {
                if (Rights->Remaining & Access)
                    Rights->Denied |= Access;
                Rights->Remaining &= ~Access;
                Rights->Granted &= ~Access;
            }
        }
        else
        {
            if (MaximumAllowed)
                Rights->Granted |= (Access & ~Rights->Denied);
            else
            {
                Rights->Granted |= (Access & Rights->Remaining);
                Rights->Remaining &= ~Access;
            }
        }

        if (!MaximumAllowed && Rights->Remaining == 0)
            break;
    }
}

/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzAccessCheck(IN DWORD flags,
                 IN AUTHZ_CLIENT_CONTEXT_HANDLE AuthzClientContext,
                 IN PAUTHZ_ACCESS_REQUEST pRequest,
                 IN AUTHZ_AUDIT_INFO_HANDLE AuditInfo,
                 IN PSECURITY_DESCRIPTOR pSecurityDescriptor,
                 IN PSECURITY_DESCRIPTOR* OptionalSecurityDescriptorArray,
                 IN DWORD OptionalSecurityDescriptorCount  OPTIONAL,
                 IN OUT PAUTHZ_ACCESS_REPLY pReply,
                 OUT PAUTHZ_ACCESS_CHECK_RESULTS_HANDLE pAuthzHandle)
{
    PAUTHZ_CLIENT_CONTEXT ClientCtx;
    ACCESS_MASK DesiredAccess;
    ACCESS_MASK Granted = 0;
    ACCESS_MASK Remaining;
    ACCESS_MASK MandatoryDenied;
    ACCESS_MASK OwnerRights;
    BOOL Present = FALSE;
    BOOL Defaulted = FALSE;
    PACL Dacl = NULL;
    BOOL TokenIsOwner;
    PSID OwnerSid = NULL;
    GENERIC_MAPPING GenericMapping;
    PGENERIC_MAPPING pGenericMapping = NULL;
    AUTHZ_WALK_RIGHTS Rights = {0};
    AUTHZ_WALK_RIGHTS Second = {0};
    LUID SecurityPrivilege;
    LUID TakeOwnershipPrivilege;
    PAUTHZ_ACCESS_RESULTS Results;

    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(AuditInfo);
    UNREFERENCED_PARAMETER(OptionalSecurityDescriptorArray);
    UNREFERENCED_PARAMETER(OptionalSecurityDescriptorCount);

    if (AuthzClientContext == NULL || pRequest == NULL || pSecurityDescriptor == NULL ||
        pReply == NULL || pAuthzHandle == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (pRequest->ObjectTypeList != NULL && pRequest->ObjectTypeListLength != 0)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }

    ClientCtx = (PAUTHZ_CLIENT_CONTEXT)AuthzClientContext;
    VALIDATE_CLIENTCTX_HANDLE(AuthzClientContext);

    if (pReply->ResultListLength == 0 || pReply->GrantedAccessMask == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Expired contexts deny access */
    if (ClientCtx->ExpirationTime.QuadPart != 0)
    {
        LARGE_INTEGER Now;
        GetSystemTimeAsFileTime((LPFILETIME)&Now);
        if (Now.QuadPart > ClientCtx->ExpirationTime.QuadPart)
        {
            pReply->ResultListLength = 1;
            pReply->GrantedAccessMask[0] = 0;
            if (pReply->SaclEvaluationResults != NULL)
                pReply->SaclEvaluationResults[0] = 0;
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
    }

    *pAuthzHandle = NULL;

    if (pRequest->OptionalGenericMapping != NULL)
    {
        GenericMapping = *pRequest->OptionalGenericMapping;
        pGenericMapping = &GenericMapping;
    }

    DesiredAccess = pRequest->DesiredAccess;
    if (pGenericMapping != NULL)
        MapGenericMask(&DesiredAccess, pGenericMapping);

    Remaining = DesiredAccess;

    TokenIsOwner = GetSecurityDescriptorOwner(pSecurityDescriptor, &OwnerSid, &Defaulted) &&
                   OwnerSid != NULL && EqualSid(OwnerSid, ClientCtx->UserSid);

    MandatoryDenied = AuthzpMandatoryDenied(ClientCtx, pSecurityDescriptor, pGenericMapping);
    if (MandatoryDenied &&
        ((DesiredAccess & ~MAXIMUM_ALLOWED) & MandatoryDenied ||
         (!(DesiredAccess & MAXIMUM_ALLOWED) && (Granted & MandatoryDenied))))
    {
        pReply->ResultListLength = 1;
        pReply->GrantedAccessMask[0] = 0;
        if (pReply->SaclEvaluationResults != NULL)
            pReply->SaclEvaluationResults[0] = 0;
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    /* Owner implicit rights, subject to the integrity filter (kernel parity) */
    if (Remaining & (WRITE_DAC | READ_CONTROL | MAXIMUM_ALLOWED) && TokenIsOwner)
    {
        if (GetSecurityDescriptorDacl(pSecurityDescriptor, &Present, &Dacl, &Defaulted) &&
            (!Present || Dacl == NULL || !AuthzpDaclContainsOwnerRightsAce(Dacl)))
        {
            OwnerRights = (WRITE_DAC | READ_CONTROL) & ~MandatoryDenied;
            if (Remaining & MAXIMUM_ALLOWED)
                Granted |= OwnerRights;
            else
                Granted |= (Remaining & OwnerRights);
            Remaining &= ~OwnerRights;
        }
    }

    /* Privilege grants (kernel SePrivilegePolicyCheck parity) */
    SecurityPrivilege.LowPart = SE_SECURITY_PRIVILEGE;
    SecurityPrivilege.HighPart = 0;
    TakeOwnershipPrivilege.LowPart = SE_TAKE_OWNERSHIP_PRIVILEGE;
    TakeOwnershipPrivilege.HighPart = 0;

    if (Remaining & ACCESS_SYSTEM_SECURITY)
    {
        if (AuthzpHasPrivilege(ClientCtx->Privileges, (PLUID_AND_ATTRIBUTES)&SecurityPrivilege))
        {
            Granted |= ACCESS_SYSTEM_SECURITY;
            Remaining &= ~ACCESS_SYSTEM_SECURITY;
        }
        else
        {
            pReply->ResultListLength = 1;
            pReply->GrantedAccessMask[0] = 0;
            if (pReply->SaclEvaluationResults != NULL)
                pReply->SaclEvaluationResults[0] = 0;
            SetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
    }

    if ((Remaining & WRITE_OWNER) &&
        AuthzpHasPrivilege(ClientCtx->Privileges, (PLUID_AND_ATTRIBUTES)&TakeOwnershipPrivilege))
    {
        Granted |= WRITE_OWNER;
        Remaining &= ~WRITE_OWNER;
    }

    /* DACL evaluation */
    Present = FALSE;
    Dacl = NULL;
    if (!GetSecurityDescriptorDacl(pSecurityDescriptor, &Present, &Dacl, &Defaulted))
        return FALSE;

    if (!Present || Dacl == NULL)
    {
        Granted |= Remaining;
        if (Remaining & MAXIMUM_ALLOWED && pGenericMapping != NULL)
        {
            Granted &= ~MAXIMUM_ALLOWED;
            Granted |= pGenericMapping->GenericAll;
        }
        Remaining = 0;
    }
    else if (Dacl->AceCount == 0)
    {
        /* An empty DACL denies everything that is still wanted */
    }
    else if (Remaining != 0 || (DesiredAccess & MAXIMUM_ALLOWED))
    {
        if (DesiredAccess & MAXIMUM_ALLOWED)
        {
            AuthzpAnalyzeAces(TRUE, 0, Dacl, ClientCtx, FALSE, TokenIsOwner, &Rights);
            if (Rights.Granted & MAXIMUM_ALLOWED && pGenericMapping != NULL)
            {
                Rights.Granted &= ~MAXIMUM_ALLOWED;
                Rights.Granted |= pGenericMapping->GenericAll;
            }
            Granted |= Rights.Granted & ~Rights.Denied & ~MandatoryDenied;
            Remaining = 0;
        }
        else
        {
            Rights.Remaining = Remaining;
            AuthzpAnalyzeAces(FALSE, Remaining, Dacl, ClientCtx, FALSE, TokenIsOwner, &Rights);
            Granted |= Rights.Granted;
        }

        /* Restricted tokens intersect with what the restricted SIDs allow */
        if (ClientCtx->RestrictedSids != NULL && ClientCtx->RestrictedSids->GroupCount != 0)
        {
            Second.Granted = Granted;
            AuthzpAnalyzeAces(TRUE, 0, Dacl, ClientCtx, TRUE, FALSE, &Second);
            Granted &= Second.Granted;
        }

        Granted &= ~MandatoryDenied;
    }

    if (!(DesiredAccess & MAXIMUM_ALLOWED) && (DesiredAccess & ~Granted) != 0)
    {
        pReply->ResultListLength = 1;
        pReply->GrantedAccessMask[0] = 0;
        if (pReply->SaclEvaluationResults != NULL)
            pReply->SaclEvaluationResults[0] = 0;
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    pReply->ResultListLength = 1;
    pReply->GrantedAccessMask[0] = Granted;
    if (pReply->SaclEvaluationResults != NULL)
        pReply->SaclEvaluationResults[0] = 0;

    Results = LocalAlloc(LMEM_FIXED, sizeof(AUTHZ_ACCESS_RESULTS));
    if (Results != NULL)
    {
#if DBG
        Results->Tag = ACCESSRESULTS_TAG;
#endif
        Results->ClientContext = AuthzClientContext;
        Results->GrantedAccess = Granted;
        Results->GrantedAccessListLength = 1;
        *pAuthzHandle = (AUTHZ_ACCESS_CHECK_RESULTS_HANDLE)Results;
    }

    return TRUE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzAddSidsToContext(IN AUTHZ_CLIENT_CONTEXT_HANDLE OrigClientContext,
                      IN PSID_AND_ATTRIBUTES Sids,
                      IN DWORD SidCount,
                      IN PSID_AND_ATTRIBUTES RestrictedSids,
                      IN DWORD RestrictedSidCount,
                      OUT PAUTHZ_CLIENT_CONTEXT_HANDLE pNewClientContext)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzCachedAccessCheck(IN DWORD Flags,
                       IN AUTHZ_ACCESS_CHECK_RESULTS_HANDLE AuthzHandle,
                       IN PAUTHZ_ACCESS_REQUEST pRequest,
                       IN AUTHZ_AUDIT_EVENT_HANDLE AuditInfo,
                       OUT PAUTHZ_ACCESS_REPLY pReply)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzEnumerateSecurityEventSources(IN DWORD dwFlags,
                                   OUT PAUTHZ_SOURCE_SCHEMA_REGISTRATION Buffer,
                                   OUT PDWORD pdwCount,
                                   IN OUT PDWORD pdwLength)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzFreeAuditEvent(IN AUTHZ_AUDIT_EVENT_HANDLE pAuditEventInfo)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzFreeHandle(IN AUTHZ_ACCESS_CHECK_RESULTS_HANDLE AuthzHandle)
{
    if (AuthzHandle == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    LocalFree((HLOCAL)AuthzHandle);
    return TRUE;
}

/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzInitializeContextFromAuthzContext(IN DWORD flags,
                                       IN AUTHZ_CLIENT_CONTEXT_HANDLE AuthzHandle,
                                       IN PLARGE_INTEGER ExpirationTime,
                                       IN LUID Identifier,
                                       IN PVOID DynamicGroupArgs,
                                       OUT PAUTHZ_CLIENT_CONTEXT_HANDLE phNewAuthzHandle)
{
    PAUTHZ_CLIENT_CONTEXT Source;
    PAUTHZ_CLIENT_CONTEXT NewCtx;

    if (AuthzHandle == NULL || phNewAuthzHandle == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Source = (PAUTHZ_CLIENT_CONTEXT)AuthzHandle;
    VALIDATE_CLIENTCTX_HANDLE(AuthzHandle);

    NewCtx = (PAUTHZ_CLIENT_CONTEXT)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof(AUTHZ_CLIENT_CONTEXT));
    if (NewCtx == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
#if DBG
    NewCtx->Tag = CLIENTCTX_TAG;
#endif
    NewCtx->AuthzResourceManager = Source->AuthzResourceManager;
    NewCtx->Luid = Identifier;
    NewCtx->ExpirationTime.QuadPart = (ExpirationTime != NULL ? ExpirationTime->QuadPart : 0);
    NewCtx->DynamicGroupArgs = DynamicGroupArgs;
    NewCtx->IntegrityRid = Source->IntegrityRid;
    NewCtx->MandatoryPolicy = Source->MandatoryPolicy;

    if (!AuthzpCopySid(Source->UserSid, &NewCtx->UserSid) ||
        !AuthzpCopyTokenGroups(Source->Groups, &NewCtx->Groups) ||
        !AuthzpCopyTokenGroups(Source->RestrictedSids, &NewCtx->RestrictedSids) ||
        !AuthzpCopyTokenPrivileges(Source->Privileges, &NewCtx->Privileges))
    {
        AuthzpFreeClientContextState(NewCtx);
        LocalFree((HLOCAL)NewCtx);
        return FALSE;
    }

    if (Source->Token != NULL &&
        !DuplicateHandle(GetCurrentProcess(), Source->Token,
                         GetCurrentProcess(), &NewCtx->Token,
                         0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        NewCtx->Token = NULL;
    }

    *phNewAuthzHandle = (AUTHZ_CLIENT_CONTEXT_HANDLE)NewCtx;
    return TRUE;
}

/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzInitializeContextFromToken(IN DWORD Flags,
                                IN HANDLE TokenHandle,
                                IN AUTHZ_RESOURCE_MANAGER_HANDLE AuthzResourceManager,
                                IN PLARGE_INTEGER pExpirationTime,
                                IN LUID Identifier,
                                IN PVOID DynamicGroupArgs,
                                OUT PAUTHZ_CLIENT_CONTEXT_HANDLE pAuthzClientContext)
{
    PAUTHZ_CLIENT_CONTEXT ClientCtx;
    TOKEN_USER User;
    DWORD Length;
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_GROUPS Restricted = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    PTOKEN_MANDATORY_LABEL Label = NULL;
    HANDLE DupToken = NULL;

    if (Flags != 0 || TokenHandle == NULL || AuthzResourceManager == NULL ||
        pAuthzClientContext == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    VALIDATE_RESMAN_HANDLE(AuthzResourceManager);

    if (!DuplicateHandle(GetCurrentProcess(), TokenHandle,
                         GetCurrentProcess(), &DupToken,
                         TOKEN_QUERY, FALSE, 0))
    {
        return FALSE;
    }

    Length = sizeof(User);
    if (!GetTokenInformation(DupToken, TokenUser, &User, sizeof(User), &Length))
        goto Fail;

    Length = 0;
    GetTokenInformation(DupToken, TokenGroups, NULL, 0, &Length);
    if (Length != 0)
    {
        Groups = LocalAlloc(LMEM_FIXED, Length);
        if (Groups == NULL || !GetTokenInformation(DupToken, TokenGroups, Groups, Length, &Length))
            goto Fail;
    }

    Length = 0;
    GetTokenInformation(DupToken, TokenRestrictedSids, NULL, 0, &Length);
    if (Length != 0)
    {
        Restricted = LocalAlloc(LMEM_FIXED, Length);
        if (Restricted == NULL ||
            !GetTokenInformation(DupToken, TokenRestrictedSids, Restricted, Length, &Length))
        {
            LocalFree((HLOCAL)Restricted);
            Restricted = NULL;
        }
    }

    Length = 0;
    GetTokenInformation(DupToken, TokenPrivileges, NULL, 0, &Length);
    if (Length != 0)
    {
        Privileges = LocalAlloc(LMEM_FIXED, Length);
        if (Privileges == NULL ||
            !GetTokenInformation(DupToken, TokenPrivileges, Privileges, Length, &Length))
        {
            LocalFree((HLOCAL)Privileges);
            Privileges = NULL;
        }
    }

    Length = 0;
    GetTokenInformation(DupToken, TokenIntegrityLevel, NULL, 0, &Length);
    if (Length != 0)
    {
        Label = LocalAlloc(LMEM_FIXED, Length);
        if (Label != NULL && GetTokenInformation(DupToken, TokenIntegrityLevel, Label, Length, &Length))
        {
            /* captured below */
        }
        else
        {
            LocalFree((HLOCAL)Label);
            Label = NULL;
        }
    }

    ClientCtx = (PAUTHZ_CLIENT_CONTEXT)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof(AUTHZ_CLIENT_CONTEXT));
    if (ClientCtx == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Fail;
    }
#if DBG
    ClientCtx->Tag = CLIENTCTX_TAG;
#endif

    ClientCtx->AuthzResourceManager = AuthzResourceManager;
    ClientCtx->Luid = Identifier;
    ClientCtx->ExpirationTime.QuadPart = (pExpirationTime != NULL ? pExpirationTime->QuadPart : 0);
    ClientCtx->DynamicGroupArgs = DynamicGroupArgs;
    ClientCtx->Token = DupToken;
    DupToken = NULL;

    if (!AuthzpCopySid(User.User.Sid, &ClientCtx->UserSid))
        goto FailFree;

    ClientCtx->Groups = Groups;
    Groups = NULL;
    ClientCtx->RestrictedSids = Restricted;
    Restricted = NULL;
    ClientCtx->Privileges = Privileges;
    Privileges = NULL;

    if (Label != NULL)
    {
        ClientCtx->IntegrityRid = AuthzpIntegrityRidFromSid(Label->Label.Sid);
        ClientCtx->MandatoryPolicy = Label->Label.Attributes;
        LocalFree((HLOCAL)Label);
        Label = NULL;
    }
    else
    {
        ClientCtx->IntegrityRid = SECURITY_MANDATORY_MEDIUM_RID;
        ClientCtx->MandatoryPolicy = TOKEN_MANDATORY_POLICY_NO_WRITE_UP;
    }

    *pAuthzClientContext = (AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx;
    return TRUE;

FailFree:
    AuthzpFreeClientContextState(ClientCtx);
    LocalFree((HLOCAL)ClientCtx);
Fail:
    if (DupToken != NULL)
        CloseHandle(DupToken);
    if (Groups != NULL)
        LocalFree((HLOCAL)Groups);
    if (Restricted != NULL)
        LocalFree((HLOCAL)Restricted);
    if (Privileges != NULL)
        LocalFree((HLOCAL)Privileges);
    if (Label != NULL)
        LocalFree((HLOCAL)Label);
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPIV
AuthzInitializeObjectAccessAuditEvent(IN DWORD Flags,
                                      IN AUTHZ_AUDIT_EVENT_TYPE_HANDLE hAuditEventType,
                                      IN PWSTR szOperationType,
                                      IN PWSTR szObjectType,
                                      IN PWSTR szObjectName,
                                      IN PWSTR szAdditionalInfo,
                                      OUT PAUTHZ_AUDIT_EVENT_HANDLE phAuditEvent,
                                      IN DWORD dwAdditionalParamCount,
                                      ...)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPIV
AuthzInitializeObjectAccessAuditEvent2(IN DWORD Flags,
                                       IN AUTHZ_AUDIT_EVENT_TYPE_HANDLE hAuditEventType,
                                       IN PWSTR szOperationType,
                                       IN PWSTR szObjectType,
                                       IN PWSTR szObjectName,
                                       IN PWSTR szAdditionalInfo,
                                       IN PWSTR szAdditionalInfo2,
                                       OUT PAUTHZ_AUDIT_EVENT_HANDLE phAuditEvent,
                                       IN DWORD dwAdditionalParamCount,
                                       ...)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzInstallSecurityEventSource(IN DWORD dwFlags,
                                IN PAUTHZ_SOURCE_SCHEMA_REGISTRATION pRegistration)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzOpenObjectAudit(IN DWORD Flags,
                     IN AUTHZ_CLIENT_CONTEXT_HANDLE hAuthzClientContext,
                     IN PAUTHZ_ACCESS_REQUEST pRequest,
                     IN AUTHZ_AUDIT_EVENT_HANDLE hAuditEvent,
                     IN PSECURITY_DESCRIPTOR pSecurityDescriptor,
                     IN PSECURITY_DESCRIPTOR* OptionalSecurityDescriptorArray,
                     IN DWORD OptionalSecurityDescriptorCount,
                     IN PAUTHZ_ACCESS_REPLY pReply)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzRegisterSecurityEventSource(IN DWORD dwFlags,
                                 IN PWSTR szEventSourceName,
                                 OUT PAUTHZ_AUDIT_EVENT_HANDLE phEventProvider)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPIV
AuthzReportSecurityEvent(IN DWORD dwFlags,
                         IN AUTHZ_AUDIT_EVENT_HANDLE hAuditEvent,
                         IN DWORD dwAuditId,
                         IN PSID pUserSid,
                         IN DWORD dwCount,
                         ...)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzReportSecurityEventFromParams(IN DWORD dwFlags,
                                   IN AUTHZ_AUDIT_EVENT_HANDLE hAuditEvent,
                                   IN DWORD dwAuditId,
                                   IN PSID pUserSid,
                                   IN PAUDIT_PARAMS pParams)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzUninstallSecurityEventSource(IN DWORD dwFlags,
                                  IN PWSTR szEventSourceName)
{
    UNIMPLEMENTED;
    return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzUnregisterSecurityEventSource(IN DWORD dwFlags,
                                   IN OUT PAUTHZ_AUDIT_EVENT_HANDLE phEventProvider)
{
    UNIMPLEMENTED;
    return FALSE;
}
