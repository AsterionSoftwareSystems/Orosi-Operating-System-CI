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

        /* Expand local groups for the SID unless the caller skips them. */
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
            DWORD GroupIndex;
            SIZE_T GroupsSize;

            if (LookupAccountSidW(NULL, UserSid, Name, &NameLen, Domain, &DomainLen, &Use))
            {
                if (NetUserGetLocalGroups(NULL, Name, 0, 0,
                                            (LPBYTE)&GroupsInfo,
                                            MAX_PREFERRED_LENGTH,
                                            &EntriesRead,
                                            &TotalEntries) == NERR_Success)
                {
                    if (EntriesRead != 0)
                    {
                        GroupsSize = FIELD_OFFSET(TOKEN_GROUPS, Groups[EntriesRead]);
                        ClientCtx->Groups = LocalAlloc(LMEM_FIXED, GroupsSize);
                        if (ClientCtx->Groups == NULL)
                        {
                            NetApiBufferFree(GroupsInfo);
                            goto Fail;
                        }
                        ClientCtx->Groups->GroupCount = 0;
                        for (GroupIndex = 0; GroupIndex < EntriesRead; GroupIndex++)
                        {
                            BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
                            DWORD SidLen = SECURITY_MAX_SID_SIZE;
                            DWORD ReferencedDomainLen = 0;

                            DWORD WriteIndex = ClientCtx->Groups->GroupCount;
                            if (LookupAccountNameW(NULL, GroupsInfo[GroupIndex].lgrui0_name,
                                                    (PSID)SidBuffer, &SidLen,
                                                    NULL, &ReferencedDomainLen, &Use))
                            {
                                CopySid(GetLengthSid((PSID)SidBuffer),
                                        ClientCtx->Groups->Groups[WriteIndex].Sid,
                                        (PSID)SidBuffer);
                                ClientCtx->Groups->Groups[WriteIndex].Attributes =
                                    SE_GROUP_ENABLED | SE_GROUP_MANDATORY;
                                ClientCtx->Groups->GroupCount++;
                            }
                            /* An unresolvable group name is skipped. */
                        }
                    }
                    NetApiBufferFree(GroupsInfo);
                }
            }
        }

        *pAuthzClientContext = (AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx;
        return TRUE;

Fail:
        AuthzpFreeClientContextState(ClientCtx);
        LocalFree((HLOCAL)ClientCtx);
        return FALSE;
}

/* initialize the client context structure */
#if DBG
            ClientCtx->Tag = CLIENTCTX_TAG;
#endif

            /* simply copy the SID */
            SidLen = GetLengthSid(UserSid);
            ClientCtx->UserSid = (PSID)LocalAlloc(LMEM_FIXED,
                                                  SidLen);
            if (ClientCtx->UserSid == NULL)
            {
                LocalFree((HLOCAL)ClientCtx);
                goto FailNoMemory;
            }
            CopySid(SidLen,
                    ClientCtx->UserSid,
                    UserSid);

            ClientCtx->AuthzResourceManager = AuthzResourceManager;
            ClientCtx->Luid = Identifier;
            ClientCtx->ExpirationTime.QuadPart = (pExpirationTime != NULL ? pExpirationTime->QuadPart : 0);
            ClientCtx->ServerContext = NULL; /* FIXME */
            ClientCtx->DynamicGroupArgs = DynamicGroupArgs;

            /* return the client context handle */
            *pAuthzClientContext = (AUTHZ_CLIENT_CONTEXT_HANDLE)ClientCtx;
            Ret = TRUE;
        }
        else
        {
FailNoMemory:
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        }
    }
    else
        SetLastError(ERROR_INVALID_PARAMETER);

    return Ret;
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
                                              ? FIELD_OFFSET(TOKEN_GROUPS, Privileges[ClientCtx->Groups->PrivilegeCount])
                                              : 0);
                        *pSizeRequired = SizeNeeded;
                        if (BufferSize < SizeNeeded || Buffer == NULL)
                        {
                            SetLastError(ERROR_INSUFFICIENT_BUFFER);
                        }
                        else
                        {
                            if (SizeNeeded != 0)
                                CopyMemory(Buffer, ClientCtx->Groups, SizeNeeded);
                            else
                                ((TOKEN_GROUPS)Buffer)->GroupCount = 0;
                            Ret = TRUE;
                        }
                        break;
                    }

            case AuthzContextInfoRestrictedSids:
            {
                        DWORD SizeNeeded = (ClientCtx->RestrictedSids != NULL
                                              ? FIELD_OFFSET(TOKEN_GROUPS, Privileges[ClientCtx->RestrictedSids->PrivilegeCount])
                                              : 0);
                        *pSizeRequired = SizeNeeded;
                        if (BufferSize < SizeNeeded || Buffer == NULL)
                        {
                            SetLastError(ERROR_INSUFFICIENT_BUFFER);
                        }
                        else
                        {
                            if (SizeNeeded != 0)
                                CopyMemory(Buffer, ClientCtx->RestrictedSids, SizeNeeded);
                            else
                                ((TOKEN_GROUPS)Buffer)->GroupCount = 0;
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
                                ((TOKEN_PRIVILEGES)Buffer)->PrivilegeCount = 0;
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
