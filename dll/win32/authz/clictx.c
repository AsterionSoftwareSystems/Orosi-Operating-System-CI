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
 * FILE:            lib/authz/clictx.c
 * PURPOSE:         Authorization Framework
 * PROGRAMMER:      Thomas Weidenmueller <w3seek@reactos.com>
 *
 * UPDATE HISTORY:
 *      10/07/2005  Created
 */

#include "precomp.h"

#include <lm.h>
#include <lmerr.h>

#define NDEBUG
#include <debug.h>

/* Win11 gives Everyone, Authenticated Users and the aliases these attributes */
#define AUTHZP_GROUP_ATTRIBUTES (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)

/* The next free SID slot of a packed group block built for Slots entries; it is used once committed */
static PSID
AuthzpReserveGroup(IN PTOKEN_GROUPS Groups,
                   IN DWORD Slots)
{
    PSID Slot = (PBYTE)Groups + FIELD_OFFSET(TOKEN_GROUPS, Groups[Slots]) +
                (SIZE_T)Groups->GroupCount * SECURITY_MAX_SID_SIZE;

    Groups->Groups[Groups->GroupCount].Sid = Slot;
    return Slot;
}

static VOID
AuthzpCommitGroup(IN PTOKEN_GROUPS Groups,
                  IN DWORD Attributes)
{
    Groups->Groups[Groups->GroupCount].Attributes = Attributes;
    Groups->GroupCount++;
}

/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzInitializeContextFromSid(IN DWORD Flags,
                              IN PSID UserSid,
                              IN AUTHZ_RESOURCE_MANAGER_HANDLE AuthzResourceManager,
                              IN PLARGE_INTEGER pExpirationTime,
                              IN LUID Identifier,
                              IN PVOID DynamicGroupArgs,
                              OUT PAUTHZ_CLIENT_CONTEXT_HANDLE pAuthzClientContext)
{
        PAUTHZ_CLIENT_CONTEXT ClientCtx;

        if (AuthzResourceManager == NULL || pAuthzClientContext == NULL ||
            UserSid == NULL || !IsValidSid(UserSid) ||
            (Flags & ~(DWORD)AUTHZ_SKIP_TOKEN_GROUPS))
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }

        VALIDATE_RESMAN_HANDLE(AuthzResourceManager);

        ClientCtx = (PAUTHZ_CLIENT_CONTEXT)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT,
            sizeof(AUTHZ_CLIENT_CONTEXT));
        if (ClientCtx == NULL)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }
        #if DBG
        ClientCtx->Tag = CLIENTCTX_TAG;
        #endif

        if (!AuthzpCopySid(UserSid, &ClientCtx->UserSid))
            goto Fail;

        ClientCtx->AuthzResourceManager = AuthzResourceManager;
        ClientCtx->Luid = Identifier;
        ClientCtx->ExpirationTime.QuadPart = (pExpirationTime != NULL ? pExpirationTime->QuadPart : 0);
        ClientCtx->ServerContext = NULL;
        ClientCtx->DynamicGroupArgs = DynamicGroupArgs;
        ClientCtx->IntegrityRid = SECURITY_MANDATORY_MEDIUM_RID;
        ClientCtx->MandatoryPolicy = TOKEN_MANDATORY_POLICY_NO_WRITE_UP;

        /* Expand the groups for the SID unless the caller skips them. Win11 gives a user
           Everyone, Authenticated Users (not Guest), its primary group and its local aliases,
           and gives any other SID Everyone only. */
        if (!(Flags & AUTHZ_SKIP_TOKEN_GROUPS))
        {
            WCHAR Name[256];
            WCHAR Domain[256];
            DWORD NameLen = ARRAYSIZE(Name);
            DWORD DomainLen = ARRAYSIZE(Domain);
            SID_NAME_USE Use;
            LPLOCALGROUP_USERS_INFO_0 GroupsInfo = NULL;
            DWORD EntriesRead = 0;
            DWORD TotalEntries = 0;
            DWORD GroupIndex, Slots;
            SIZE_T GroupsSize;
            BOOL IsUser;
            UCHAR SubCount = *GetSidSubAuthorityCount(UserSid);

            IsUser = LookupAccountSidW(NULL, UserSid, Name, &NameLen, Domain, &DomainLen, &Use) &&
                     Use == SidTypeUser;
            if (IsUser &&
                NetUserGetLocalGroups(NULL, Name, 0, 0, (LPBYTE *)&GroupsInfo, MAX_PREFERRED_LENGTH,
                                      &EntriesRead, &TotalEntries) != NERR_Success)
            {
                GroupsInfo = NULL;
                EntriesRead = 0;
            }

            /* one packed block: Everyone, Authenticated Users and the primary group, then the aliases */
            Slots = 3 + EntriesRead;
            GroupsSize = FIELD_OFFSET(TOKEN_GROUPS, Groups[Slots]) + (SIZE_T)Slots * SECURITY_MAX_SID_SIZE;
            ClientCtx->Groups = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, GroupsSize);
            if (ClientCtx->Groups == NULL)
            {
                if (GroupsInfo != NULL)
                    NetApiBufferFree(GroupsInfo);
                goto Fail;
            }
            ClientCtx->Groups->GroupCount = 0;

            {
                DWORD SidLen = SECURITY_MAX_SID_SIZE;

                if (CreateWellKnownSid(WinWorldSid, NULL, AuthzpReserveGroup(ClientCtx->Groups, Slots), &SidLen))
                    AuthzpCommitGroup(ClientCtx->Groups, AUTHZP_GROUP_ATTRIBUTES);
            }

            if (IsUser && SubCount > 0)
            {
                LPUSER_INFO_3 UserInfo = NULL;
                DWORD PrimaryRid = DOMAIN_GROUP_RID_USERS;
                PSID Slot;

                if (*GetSidSubAuthority(UserSid, SubCount - 1) != DOMAIN_USER_RID_GUEST)
                {
                    DWORD SidLen = SECURITY_MAX_SID_SIZE;

                    if (CreateWellKnownSid(WinAuthenticatedUserSid, NULL, AuthzpReserveGroup(ClientCtx->Groups, Slots), &SidLen))
                        AuthzpCommitGroup(ClientCtx->Groups, AUTHZP_GROUP_ATTRIBUTES);
                }

                /* the user's domain SID with the primary group RID, enabled only */
                if (NetUserGetInfo(NULL, Name, 3, (LPBYTE *)&UserInfo) == NERR_Success && UserInfo != NULL)
                {
                    PrimaryRid = UserInfo->usri3_primary_group_id;
                    NetApiBufferFree(UserInfo);
                }
                Slot = AuthzpReserveGroup(ClientCtx->Groups, Slots);
                if (CopySid(SECURITY_MAX_SID_SIZE, Slot, UserSid))
                {
                    *GetSidSubAuthority(Slot, SubCount - 1) = PrimaryRid;
                    AuthzpCommitGroup(ClientCtx->Groups, SE_GROUP_ENABLED);
                }
            }

            for (GroupIndex = 0; GroupIndex < EntriesRead; GroupIndex++)
            {
                BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
                WCHAR RefDomain[256];
                DWORD SidLen = SECURITY_MAX_SID_SIZE;
                DWORD RefDomainLen = ARRAYSIZE(RefDomain);

                if (LookupAccountNameW(NULL, GroupsInfo[GroupIndex].lgrui0_name, (PSID)SidBuffer, &SidLen,
                                       RefDomain, &RefDomainLen, &Use) &&
                    CopySid(SECURITY_MAX_SID_SIZE, AuthzpReserveGroup(ClientCtx->Groups, Slots), (PSID)SidBuffer))
                {
                    AuthzpCommitGroup(ClientCtx->Groups, AUTHZP_GROUP_ATTRIBUTES);
                }
                /* An unresolvable group name is skipped. */
            }
            if (GroupsInfo != NULL)
                NetApiBufferFree(GroupsInfo);
        }

        *pAuthzClientContext = (AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx;
        return TRUE;

Fail:
        AuthzpFreeClientContextState(ClientCtx);
        LocalFree((HLOCAL)ClientCtx);
        return FALSE;
}

/*
 * @unimplemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzGetInformationFromContext(IN AUTHZ_CLIENT_CONTEXT_HANDLE hAuthzClientContext,
                               IN AUTHZ_CONTEXT_INFORMATION_CLASS InfoClass,
                               IN DWORD BufferSize,
                               OUT PDWORD pSizeRequired,
                               OUT PVOID Buffer)
{
    BOOL Ret = FALSE;

    if (hAuthzClientContext != NULL && pSizeRequired != NULL)
    {
        PAUTHZ_CLIENT_CONTEXT ClientCtx = (PAUTHZ_CLIENT_CONTEXT)hAuthzClientContext;

        VALIDATE_CLIENTCTX_HANDLE(hAuthzClientContext);

        switch (InfoClass)
        {
            case AuthzContextInfoUserSid:
            {
                DWORD SidLen = GetLengthSid(ClientCtx->UserSid);
                *pSizeRequired = SidLen;
                if (BufferSize < SidLen)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                }
                else
                {
                    Ret = CopySid(SidLen,
                                  (PSID)Buffer,
                                  ClientCtx->UserSid);
                }
                break;
            }

            case AuthzContextInfoGroupsSids:
            {
                        DWORD SizeNeeded = (ClientCtx->Groups != NULL
                                              ? (DWORD)AuthzpTokenGroupsLength(ClientCtx->Groups)
                                              : 0);
                        *pSizeRequired = SizeNeeded;
                        if (BufferSize < SizeNeeded || Buffer == NULL)
                        {
                            SetLastError(ERROR_INSUFFICIENT_BUFFER);
                        }
                        else
                        {
                            if (SizeNeeded != 0)
                                AuthzpPackTokenGroups(ClientCtx->Groups, (PTOKEN_GROUPS)Buffer);
                            else
                                ((PTOKEN_GROUPS)Buffer)->GroupCount = 0;
                            Ret = TRUE;
                        }
                        break;
                    }

            case AuthzContextInfoRestrictedSids:
            {
                        DWORD SizeNeeded = (ClientCtx->RestrictedSids != NULL
                                              ? (DWORD)AuthzpTokenGroupsLength(ClientCtx->RestrictedSids)
                                              : 0);
                        *pSizeRequired = SizeNeeded;
                        if (BufferSize < SizeNeeded || Buffer == NULL)
                        {
                            SetLastError(ERROR_INSUFFICIENT_BUFFER);
                        }
                        else
                        {
                            if (SizeNeeded != 0)
                                AuthzpPackTokenGroups(ClientCtx->RestrictedSids, (PTOKEN_GROUPS)Buffer);
                            else
                                ((PTOKEN_GROUPS)Buffer)->GroupCount = 0;
                            Ret = TRUE;
                        }
                        break;
                    }

            case AuthzContextInfoPrivileges:
            {
                        DWORD SizeNeeded = (ClientCtx->Privileges != NULL
                                              ? FIELD_OFFSET(TOKEN_PRIVILEGES, Privileges[ClientCtx->Privileges->PrivilegeCount])
                                              : 0);
                        *pSizeRequired = SizeNeeded;
                        if (BufferSize < SizeNeeded || Buffer == NULL)
                        {
                            SetLastError(ERROR_INSUFFICIENT_BUFFER);
                        }
                        else
                        {
                            if (SizeNeeded != 0)
                                CopyMemory(Buffer, ClientCtx->Privileges, SizeNeeded);
                            else
                                ((PTOKEN_PRIVILEGES)Buffer)->PrivilegeCount = 0;
                            Ret = TRUE;
                        }
                        break;
                    }

            case AuthzContextInfoExpirationTime:
                *pSizeRequired = sizeof(LARGE_INTEGER);
                if (BufferSize < sizeof(LARGE_INTEGER) || Buffer == NULL)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                }
                else
                {
                    *((PLARGE_INTEGER)Buffer) = ClientCtx->ExpirationTime;
                    Ret = TRUE;
                }
                break;

            case AuthzContextInfoServerContext:
                *pSizeRequired = sizeof(AUTHZ_CLIENT_CONTEXT_HANDLE);
                if (BufferSize < sizeof(AUTHZ_CLIENT_CONTEXT_HANDLE) || Buffer == NULL)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                }
                else
                {
                    *((PAUTHZ_CLIENT_CONTEXT_HANDLE)Buffer) = ClientCtx->ServerContext;
                    Ret = TRUE;
                }
                break;

            case AuthzContextInfoIdentifier:
                *pSizeRequired = sizeof(LUID);
                if (BufferSize < sizeof(LUID) || Buffer == NULL)
                {
                    SetLastError(ERROR_INSUFFICIENT_BUFFER);
                }
                else
                {
                    *((PLUID)Buffer) = ClientCtx->Luid;
                    Ret = TRUE;
                }
                break;

            default:
                SetLastError(ERROR_INVALID_PARAMETER);
                break;
        }
    }
    else
        SetLastError(ERROR_INVALID_PARAMETER);

    return Ret;
}


/*
 * @implemented
 */
AUTHZAPI
BOOL
WINAPI
AuthzFreeContext(IN AUTHZ_CLIENT_CONTEXT_HANDLE AuthzClientContext)
{
    BOOL Ret = FALSE;

    if (AuthzClientContext != NULL)
    {
        PAUTHZ_CLIENT_CONTEXT ClientCtx = (PAUTHZ_CLIENT_CONTEXT)AuthzClientContext;

        VALIDATE_CLIENTCTX_HANDLE(AuthzClientContext);

        AuthzpFreeClientContextState(ClientCtx);

        LocalFree((HLOCAL)ClientCtx);
        Ret = TRUE;
    }
    else
        SetLastError(ERROR_INVALID_PARAMETER);

    return Ret;
}
