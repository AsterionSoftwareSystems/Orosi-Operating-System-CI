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

/* Size of a self-contained copy of Source: the group array followed by every SID */
SIZE_T
AuthzpTokenGroupsLength(
    _In_ PTOKEN_GROUPS Source)
{
    SIZE_T Size = FIELD_OFFSET(TOKEN_GROUPS, Groups[Source->GroupCount]);
    ULONG i;

    for (i = 0; i < Source->GroupCount; i++)
        Size += GetLengthSid(Source->Groups[i].Sid);
    return Size;
}

/* Packs Source into Dest (AuthzpTokenGroupsLength bytes); the SID pointers point into Dest */
VOID
AuthzpPackTokenGroups(
    _In_ PTOKEN_GROUPS Source,
    _Out_ PTOKEN_GROUPS Dest)
{
    PBYTE Tail = (PBYTE)Dest + FIELD_OFFSET(TOKEN_GROUPS, Groups[Source->GroupCount]);
    ULONG i;
    DWORD Length;

    Dest->GroupCount = Source->GroupCount;
    for (i = 0; i < Source->GroupCount; i++)
    {
        Length = GetLengthSid(Source->Groups[i].Sid);
        CopyMemory(Tail, Source->Groups[i].Sid, Length);
        Dest->Groups[i].Sid = (PSID)Tail;
        Dest->Groups[i].Attributes = Source->Groups[i].Attributes;
        Tail += Length;
    }
}

BOOL
AuthzpCopyTokenGroups(
    _In_ PTOKEN_GROUPS Source,
    _Out_ PTOKEN_GROUPS *Copy)
{
    *Copy = NULL;
    if (Source == NULL)
        return TRUE;

    *Copy = LocalAlloc(LMEM_FIXED, AuthzpTokenGroupsLength(Source));
    if (*Copy == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    AuthzpPackTokenGroups(Source, *Copy);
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

/* True when Sid is the user SID or a group whose attributes include one of RequiredAttributes (0 = any group) */
static BOOL
AuthzpSidInSet(
    _In_ PSID Sid,
    _In_opt_ PSID UserSid,
    _In_opt_ PTOKEN_GROUPS Groups,
    _In_ ULONG RequiredAttributes)
{
    ULONG i;

    if (UserSid != NULL && EqualSid(Sid, UserSid))
        return TRUE;

    if (Groups != NULL)
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if (RequiredAttributes != 0 && !(Groups->Groups[i].Attributes & RequiredAttributes))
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
    _In_ ULONG Privilege)
{
    ULONG i;

    if (Privileges == NULL)
        return FALSE;

    for (i = 0; i < Privileges->PrivilegeCount; i++)
    {
        if (Privileges->Privileges[i].Luid.LowPart == Privilege &&
            Privileges->Privileges[i].Luid.HighPart == 0)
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

static BOOLEAN
AuthzpIsObjectAce(
    _In_ UCHAR AceType)
{
    return AceType == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE ||
           AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE;
}

/* The SID of an ACE, or NULL when the ACE is too short to hold all of it */
static PSID
AuthzpAceSid(
    _In_ PACE_HEADER AceHeader)
{
    SIZE_T Offset = FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart);
    ULONG Flags;
    PSID Sid;

    if (AuthzpIsObjectAce(AceHeader->AceType))
    {
        Offset = FIELD_OFFSET(ACCESS_ALLOWED_OBJECT_ACE, ObjectType);
        if (AceHeader->AceSize < Offset)
            return NULL;
        Flags = ((PACCESS_ALLOWED_OBJECT_ACE)AceHeader)->Flags;
        if (Flags & ACE_OBJECT_TYPE_PRESENT)
            Offset += sizeof(GUID);
        if (Flags & ACE_INHERITED_OBJECT_TYPE_PRESENT)
            Offset += sizeof(GUID);
    }

    if (AceHeader->AceSize < Offset + FIELD_OFFSET(SID, SubAuthority))
        return NULL;
    Sid = (PSID)((PBYTE)AceHeader + Offset);
    if (AceHeader->AceSize - Offset < GetSidLengthRequired(((SID *)Sid)->SubAuthorityCount))
        return NULL;
    return Sid;
}

/* Mirror of SepMandatoryIntegrityCheck: rights forbidden by the label policy */
static ACCESS_MASK
AuthzpMandatoryDenied(
    _In_ PAUTHZ_CLIENT_CONTEXT ClientCtx,
    _In_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ PGENERIC_MAPPING GenericMapping)
{
    PACL Sacl = NULL;
    BOOL Present = FALSE;
    BOOL Defaulted = FALSE;
    PVOID AceVoid;
    PACE_HEADER AceHeader;
    PSID LabelSid;
    ULONG i;
    ULONG ObjectRid = SECURITY_MANDATORY_MEDIUM_RID;
    ULONG Policy = SYSTEM_MANDATORY_LABEL_NO_WRITE_UP;
    ACCESS_MASK Denied = 0;

    if (!(ClientCtx->MandatoryPolicy & TOKEN_MANDATORY_POLICY_NO_WRITE_UP))
        return 0;

    if (GetSecurityDescriptorSacl(SecurityDescriptor, &Present, &Sacl, &Defaulted) &&
        Present && Sacl != NULL)
    {
        for (i = 0; i < Sacl->AceCount; i++)
        {
            if (!GetAce(Sacl, i, &AceVoid))
                break;
            AceHeader = (PACE_HEADER)AceVoid;
            if (AceHeader->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE ||
                (AceHeader->AceFlags & INHERIT_ONLY_ACE))
                continue;
            LabelSid = AuthzpAceSid(AceHeader);
            if (LabelSid == NULL)
                continue;
            ObjectRid = AuthzpIntegrityRidFromSid(LabelSid);
            Policy = ((PSYSTEM_MANDATORY_LABEL_ACE)AceVoid)->Mask & SYSTEM_MANDATORY_LABEL_VALID_MASK;
            break;
        }
    }

    if (ClientCtx->IntegrityRid >= ObjectRid)
        return 0;

    if (Policy & SYSTEM_MANDATORY_LABEL_NO_WRITE_UP)
        Denied |= GenericMapping->GenericWrite | DELETE | WRITE_DAC | WRITE_OWNER;
    if (Policy & SYSTEM_MANDATORY_LABEL_NO_READ_UP)
        Denied |= GenericMapping->GenericRead;
    if (Policy & SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP)
        Denied |= GenericMapping->GenericExecute;

    return Denied & ~(READ_CONTROL | SYNCHRONIZE);
}

static BOOL
AuthzpDaclContainsOwnerRightsAce(
    _In_ PACL Dacl,
    _In_ PSID OwnerRightsSid)
{
    PVOID AceVoid;
    PACE_HEADER AceHeader;
    PSID AceSid;
    ULONG i;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, &AceVoid))
            break;
        AceHeader = (PACE_HEADER)AceVoid;
        if (AceHeader->AceType != ACCESS_ALLOWED_ACE_TYPE &&
            AceHeader->AceType != ACCESS_DENIED_ACE_TYPE)
            continue;
        AceSid = AuthzpAceSid(AceHeader);
        if (AceSid != NULL && EqualSid(AceSid, OwnerRightsSid))
            return TRUE;
    }
    return FALSE;
}

/* A callback ACE applies only when the resource manager's callback says so; without one, deny ACEs apply and allow ACEs do not */
static BOOL
AuthzpCallbackAceApplies(
    _In_ PAUTHZ_CLIENT_CONTEXT ClientCtx,
    _In_ PACE_HEADER AceHeader,
    _In_opt_ PVOID Args,
    _In_ BOOLEAN IsDeny)
{
    PAUTHZ_RESMAN ResMan = (PAUTHZ_RESMAN)ClientCtx->AuthzResourceManager;
    BOOL Applicable = FALSE;

    if (ResMan == NULL || ResMan->pfnAccessCheck == NULL)
        return IsDeny;
    if (!ResMan->pfnAccessCheck((AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx, AceHeader, Args, &Applicable))
        return IsDeny;
    return Applicable;
}

/*
 * Rights the DACL grants to one SID set, evaluated like MAXIMUM_ALLOWED: the first ACE that
 * names a bit decides it. The restricted pass matches the restricted SIDs only.
 */
static ACCESS_MASK
AuthzpDaclGrant(
    _In_ PAUTHZ_CLIENT_CONTEXT ClientCtx,
    _In_ PACL Dacl,
    _In_opt_ PSID OwnerSid,
    _In_ BOOLEAN UseRestrictedSet,
    _In_ PGENERIC_MAPPING GenericMapping,
    _In_opt_ PVOID Args)
{
    SID_IDENTIFIER_AUTHORITY CreatorAuthority = SECURITY_CREATOR_SID_AUTHORITY;
    BYTE OwnerRightsBuffer[SECURITY_MAX_SID_SIZE];
    PSID OwnerRightsSid = (PSID)OwnerRightsBuffer;
    PSID UserSid = UseRestrictedSet ? NULL : ClientCtx->UserSid;
    PSID AllowUserSid = (ClientCtx->UserAttributes & SE_GROUP_USE_FOR_DENY_ONLY) ? NULL : UserSid;
    PTOKEN_GROUPS Groups = UseRestrictedSet ? ClientCtx->RestrictedSids : ClientCtx->Groups;
    ULONG AllowAttributes = UseRestrictedSet ? 0 : SE_GROUP_ENABLED;
    ULONG DenyAttributes = UseRestrictedSet ? 0 : (SE_GROUP_ENABLED | SE_GROUP_USE_FOR_DENY_ONLY);
    ACCESS_MASK Granted = 0;
    ACCESS_MASK Denied = 0;
    ACCESS_MASK Access;
    PACE_HEADER AceHeader;
    PVOID AceVoid;
    PSID AceSid;
    BOOLEAN IsDeny;
    BOOLEAN IsCallback;
    BOOL IsOwner;
    BOOL Matches;
    ULONG i;

    InitializeSid(OwnerRightsSid, &CreatorAuthority, 1);
    *GetSidSubAuthority(OwnerRightsSid, 0) = SECURITY_CREATOR_OWNER_RIGHTS_RID;

    IsOwner = OwnerSid != NULL && AuthzpSidInSet(OwnerSid, AllowUserSid, Groups, AllowAttributes);
    if (IsOwner && !AuthzpDaclContainsOwnerRightsAce(Dacl, OwnerRightsSid))
        Granted = READ_CONTROL | WRITE_DAC;

    for (i = 0; i < Dacl->AceCount; i++)
    {
        if (!GetAce(Dacl, i, &AceVoid))
            break;
        AceHeader = (PACE_HEADER)AceVoid;
        if (AceHeader->AceFlags & INHERIT_ONLY_ACE)
            continue;

        switch (AceHeader->AceType)
        {
            case ACCESS_ALLOWED_ACE_TYPE:
            case ACCESS_ALLOWED_OBJECT_ACE_TYPE:
                IsDeny = FALSE; IsCallback = FALSE; break;
            case ACCESS_ALLOWED_CALLBACK_ACE_TYPE:
            case ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE:
                IsDeny = FALSE; IsCallback = TRUE; break;
            case ACCESS_DENIED_ACE_TYPE:
            case ACCESS_DENIED_OBJECT_ACE_TYPE:
                IsDeny = TRUE; IsCallback = FALSE; break;
            case ACCESS_DENIED_CALLBACK_ACE_TYPE:
            case ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE:
                IsDeny = TRUE; IsCallback = TRUE; break;
            default:
                continue;
        }

        AceSid = AuthzpAceSid(AceHeader);
        if (AceSid == NULL)
            continue;
        /* No object type list is supported, so ACEs scoped to an object type never apply */
        if (AuthzpIsObjectAce(AceHeader->AceType) &&
            (((PACCESS_ALLOWED_OBJECT_ACE)AceHeader)->Flags & ACE_OBJECT_TYPE_PRESENT))
            continue;

        Matches = AuthzpSidInSet(AceSid, IsDeny ? UserSid : AllowUserSid, Groups,
                                 IsDeny ? DenyAttributes : AllowAttributes) ||
                  (IsOwner && EqualSid(AceSid, OwnerRightsSid));
        if (!Matches)
            continue;
        if (IsCallback && !AuthzpCallbackAceApplies(ClientCtx, AceHeader, Args, IsDeny))
            continue;

        Access = ((PACCESS_ALLOWED_ACE)AceHeader)->Mask;
        MapGenericMask(&Access, GenericMapping);
        if (IsDeny)
            Denied |= Access & ~Granted;
        else
            Granted |= Access & ~Denied;
    }
    return Granted;
}

/*
 * @implemented
 *
 * A completed evaluation returns TRUE and reports the outcome in pReply->Error[0]
 * (ERROR_SUCCESS or ERROR_ACCESS_DENIED); FALSE means invalid parameters or a failure.
 * Labels and generic bits in ACEs are mapped with the file generic mapping.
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
    GENERIC_MAPPING FileMapping = { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
    PAUTHZ_CLIENT_CONTEXT ClientCtx;
    ACCESS_MASK Wanted;
    ACCESS_MASK Granted = 0;
    BOOLEAN MaximumAllowed;
    DWORD Error = ERROR_SUCCESS;
    BOOL Present = FALSE;
    BOOL Defaulted = FALSE;
    PACL Dacl = NULL;
    PSID OwnerSid = NULL;
    PAUTHZ_ACCESS_RESULTS Results;

    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(AuditInfo);
    UNREFERENCED_PARAMETER(OptionalSecurityDescriptorArray);
    UNREFERENCED_PARAMETER(OptionalSecurityDescriptorCount);

    if (AuthzClientContext == NULL || pRequest == NULL || pSecurityDescriptor == NULL ||
        pReply == NULL || pReply->ResultListLength == 0 || pReply->GrantedAccessMask == NULL ||
        pReply->Error == NULL)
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

    if (!IsValidSecurityDescriptor(pSecurityDescriptor))
    {
        SetLastError(ERROR_INVALID_SECURITY_DESCR);
        return FALSE;
    }
    if (!GetSecurityDescriptorOwner(pSecurityDescriptor, &OwnerSid, &Defaulted) ||
        !GetSecurityDescriptorDacl(pSecurityDescriptor, &Present, &Dacl, &Defaulted))
    {
        return FALSE;
    }
    if (Present && Dacl != NULL && !IsValidAcl(Dacl))
    {
        SetLastError(ERROR_INVALID_ACL);
        return FALSE;
    }

    if (pAuthzHandle != NULL)
        *pAuthzHandle = NULL;

    MaximumAllowed = (pRequest->DesiredAccess & MAXIMUM_ALLOWED) != 0;
    Wanted = pRequest->DesiredAccess & ~MAXIMUM_ALLOWED;

    /* Expired contexts deny access */
    if (ClientCtx->ExpirationTime.QuadPart != 0)
    {
        LARGE_INTEGER Now;
        GetSystemTimeAsFileTime((LPFILETIME)&Now);
        if (Now.QuadPart > ClientCtx->ExpirationTime.QuadPart)
        {
            Error = ERROR_ACCESS_DENIED;
            goto Done;
        }
    }

    if (!Present || Dacl == NULL)
    {
        Granted = FileMapping.GenericAll | Wanted;
    }
    else
    {
        Granted = AuthzpDaclGrant(ClientCtx, Dacl, OwnerSid, FALSE, &FileMapping, pRequest->OptionalArguments);
        if (ClientCtx->RestrictedSids != NULL && ClientCtx->RestrictedSids->GroupCount != 0)
            Granted &= AuthzpDaclGrant(ClientCtx, Dacl, OwnerSid, TRUE, &FileMapping, pRequest->OptionalArguments);
    }
    Granted &= ~ACCESS_SYSTEM_SECURITY;

    /* Privilege grants (kernel SePrivilegePolicyCheck parity) */
    if ((Wanted & ACCESS_SYSTEM_SECURITY) && AuthzpHasPrivilege(ClientCtx->Privileges, SE_SECURITY_PRIVILEGE))
        Granted |= ACCESS_SYSTEM_SECURITY;
    if (((Wanted & WRITE_OWNER) || MaximumAllowed) &&
        AuthzpHasPrivilege(ClientCtx->Privileges, SE_TAKE_OWNERSHIP_PRIVILEGE))
    {
        Granted |= WRITE_OWNER;
    }

    Granted &= ~AuthzpMandatoryDenied(ClientCtx, pSecurityDescriptor, &FileMapping);

    if ((Wanted & ~Granted) != 0 || (MaximumAllowed && Granted == 0))
        Error = ERROR_ACCESS_DENIED;
    else if (!MaximumAllowed)
        Granted = Wanted;

Done:
    if (Error != ERROR_SUCCESS)
        Granted = 0;
    pReply->GrantedAccessMask[0] = Granted;
    pReply->Error[0] = Error;
    if (pReply->SaclEvaluationResults != NULL)
        pReply->SaclEvaluationResults[0] = 0;

    if (pAuthzHandle != NULL)
    {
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
    NewCtx->UserAttributes = Source->UserAttributes;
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
    PTOKEN_USER User = NULL;
    DWORD Length;
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_GROUPS Restricted = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    PTOKEN_MANDATORY_LABEL Label = NULL;
    HANDLE DupToken = NULL;
    TOKEN_MANDATORY_POLICY Policy;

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

    Length = 0;
    GetTokenInformation(DupToken, TokenUser, NULL, 0, &Length);
    if (Length != 0)
    {
        User = LocalAlloc(LMEM_FIXED, Length);
        if (User == NULL || !GetTokenInformation(DupToken, TokenUser, User, Length, &Length))
            goto Fail;
    }
    if (User == NULL)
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

    ClientCtx->UserAttributes = User->User.Attributes;
    if (!AuthzpCopySid(User->User.Sid, &ClientCtx->UserSid))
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
        LocalFree((HLOCAL)Label);
        Label = NULL;
    }
    else
    {
        ClientCtx->IntegrityRid = SECURITY_MANDATORY_MEDIUM_RID;
    }

    if (GetTokenInformation(ClientCtx->Token, TokenMandatoryPolicy, &Policy, sizeof(Policy), &Length))
        ClientCtx->MandatoryPolicy = Policy.Policy;
    else
        ClientCtx->MandatoryPolicy = TOKEN_MANDATORY_POLICY_NO_WRITE_UP;

    LocalFree((HLOCAL)User);
    *pAuthzClientContext = (AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx;
    return TRUE;

FailFree:
    AuthzpFreeClientContextState(ClientCtx);
    LocalFree((HLOCAL)ClientCtx);
Fail:
    if (DupToken != NULL)
        CloseHandle(DupToken);
    if (User != NULL)
        LocalFree((HLOCAL)User);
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
                                 IN PCWSTR szEventSourceName,
                                 IN PAUTHZ_SECURITY_EVENT_PROVIDER_HANDLE phEventProvider)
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
