/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The groups AuthzInitializeContextFromSid gives a SID, as measured on Win11 26100
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <winerror.h>
#include <authz.h>
#include <ntsecapi.h>
#include <sddl.h>

#define ALIAS_ATTRIBUTES (SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_ENABLED)
#define NOT_PRESENT      MAXDWORD

static PTOKEN_GROUPS
QueryGroups(IN AUTHZ_RESOURCE_MANAGER_HANDLE ResMan,
            IN PSID Sid)
{
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx = NULL;
    PTOKEN_GROUPS Groups = NULL;
    LUID ZeroLuid = { 0, 0 };
    DWORD Size = 0;

    if (!AuthzInitializeContextFromSid(0, Sid, ResMan, NULL, ZeroLuid, NULL, &Ctx))
    {
        ok(0, "AuthzInitializeContextFromSid failed: %lu\n", GetLastError());
        return NULL;
    }
    AuthzGetInformationFromContext(Ctx, AuthzContextInfoGroupsSids, 0, &Size, NULL);
    if (Size != 0)
    {
        Groups = HeapAlloc(GetProcessHeap(), 0, Size);
        if (Groups != NULL &&
            !AuthzGetInformationFromContext(Ctx, AuthzContextInfoGroupsSids, Size, &Size, Groups))
        {
            ok(0, "AuthzGetInformationFromContext(GroupsSids) failed: %lu\n", GetLastError());
            HeapFree(GetProcessHeap(), 0, Groups);
            Groups = NULL;
        }
    }
    else
    {
        ok(0, "AuthzGetInformationFromContext(GroupsSids) returned no size: %lu\n", GetLastError());
    }
    AuthzFreeContext(Ctx);
    return Groups;
}

/* The attributes of Sid in Groups, or NOT_PRESENT */
static DWORD
GroupAttributes(IN PTOKEN_GROUPS Groups,
                IN PSID Sid)
{
    DWORD i;

    for (i = 0; i < Groups->GroupCount; i++)
    {
        if (EqualSid(Groups->Groups[i].Sid, Sid))
            return Groups->Groups[i].Attributes;
    }
    return NOT_PRESENT;
}

static BOOL
WellKnown(IN WELL_KNOWN_SID_TYPE Type,
          IN PSID DomainSid OPTIONAL,
          OUT PSID Sid)
{
    DWORD Size = SECURITY_MAX_SID_SIZE;

    return CreateWellKnownSid(Type, DomainSid, Sid, &Size);
}

/* The local account domain SID plus one RID */
static BOOL
AccountSid(IN PSID DomainSid,
           IN DWORD Rid,
           OUT PSID Sid)
{
    UCHAR Count = *GetSidSubAuthorityCount(DomainSid);
    DWORD i;

    if (!InitializeSid(Sid, GetSidIdentifierAuthority(DomainSid), Count + 1))
        return FALSE;
    for (i = 0; i < Count; i++)
        *GetSidSubAuthority(Sid, i) = *GetSidSubAuthority(DomainSid, i);
    *GetSidSubAuthority(Sid, Count) = Rid;
    return TRUE;
}

static VOID
TestUser(IN AUTHZ_RESOURCE_MANAGER_HANDLE ResMan,
         IN PSID DomainSid,
         IN DWORD Rid,
         IN WELL_KNOWN_SID_TYPE Alias,
         IN BOOL Authenticated)
{
    BYTE User[SECURITY_MAX_SID_SIZE], Primary[SECURITY_MAX_SID_SIZE], Sid[SECURITY_MAX_SID_SIZE];
    PTOKEN_GROUPS Groups;
    DWORD Attr;

    if (!AccountSid(DomainSid, Rid, (PSID)User) || !AccountSid(DomainSid, DOMAIN_GROUP_RID_USERS, (PSID)Primary))
    {
        skip("Cannot build the account SIDs\n");
        return;
    }
    Groups = QueryGroups(ResMan, (PSID)User);
    if (Groups == NULL)
        return;

    WellKnown(WinWorldSid, NULL, (PSID)Sid);
    Attr = GroupAttributes(Groups, (PSID)Sid);
    ok(Attr == ALIAS_ATTRIBUTES, "RID %lu: Everyone attributes 0x%lx, expected 0x%x\n", Rid, Attr, ALIAS_ATTRIBUTES);

    WellKnown(WinAuthenticatedUserSid, NULL, (PSID)Sid);
    Attr = GroupAttributes(Groups, (PSID)Sid);
    if (Authenticated)
        ok(Attr == ALIAS_ATTRIBUTES, "RID %lu: Authenticated Users attributes 0x%lx, expected 0x%x\n", Rid, Attr, ALIAS_ATTRIBUTES);
    else
        ok(Attr == NOT_PRESENT, "RID %lu: Authenticated Users present (0x%lx), Guest has none\n", Rid, Attr);

    /* the primary group is enabled, but neither mandatory nor enabled by default */
    Attr = GroupAttributes(Groups, (PSID)Primary);
    ok(Attr == SE_GROUP_ENABLED, "RID %lu: primary group attributes 0x%lx, expected 0x%x\n", Rid, Attr, SE_GROUP_ENABLED);

    WellKnown(Alias, NULL, (PSID)Sid);
    Attr = GroupAttributes(Groups, (PSID)Sid);
    ok(Attr == ALIAS_ATTRIBUTES, "RID %lu: alias attributes 0x%lx, expected 0x%x\n", Rid, Attr, ALIAS_ATTRIBUTES);

    HeapFree(GetProcessHeap(), 0, Groups);
}

/* A group SID as input gets Everyone and nothing else */
static VOID
TestGroupInput(IN AUTHZ_RESOURCE_MANAGER_HANDLE ResMan)
{
    BYTE Users[SECURITY_MAX_SID_SIZE], World[SECURITY_MAX_SID_SIZE];
    PTOKEN_GROUPS Groups;

    WellKnown(WinBuiltinUsersSid, NULL, (PSID)Users);
    WellKnown(WinWorldSid, NULL, (PSID)World);
    Groups = QueryGroups(ResMan, (PSID)Users);
    if (Groups == NULL)
        return;
    ok(Groups->GroupCount == 1, "BUILTIN\\Users: %lu groups, expected 1\n", Groups->GroupCount);
    ok(GroupAttributes(Groups, (PSID)World) == ALIAS_ATTRIBUTES, "BUILTIN\\Users: Everyone attributes 0x%lx\n",
       GroupAttributes(Groups, (PSID)World));
    HeapFree(GetProcessHeap(), 0, Groups);
}

START_TEST(ContextGroups)
{
    AUTHZ_RESOURCE_MANAGER_HANDLE ResMan = NULL;
    LSA_OBJECT_ATTRIBUTES Attributes = { 0 };
    LSA_HANDLE Policy;
    PPOLICY_ACCOUNT_DOMAIN_INFO Domain = NULL;

    if (LsaOpenPolicy(NULL, &Attributes, POLICY_VIEW_LOCAL_INFORMATION, &Policy) != 0)
    {
        skip("LsaOpenPolicy failed\n");
        return;
    }
    LsaQueryInformationPolicy(Policy, PolicyAccountDomainInformation, (PVOID *)&Domain);
    LsaClose(Policy);
    if (Domain == NULL || Domain->DomainSid == NULL)
    {
        skip("No account domain SID\n");
        return;
    }
    if (!AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, NULL, NULL, NULL, NULL, &ResMan))
    {
        ok(0, "AuthzInitializeResourceManager failed: %lu\n", GetLastError());
        LsaFreeMemory(Domain);
        return;
    }

    TestUser(ResMan, Domain->DomainSid, DOMAIN_USER_RID_ADMIN, WinBuiltinAdministratorsSid, TRUE);
    TestUser(ResMan, Domain->DomainSid, DOMAIN_USER_RID_GUEST, WinBuiltinGuestsSid, FALSE);
    TestGroupInput(ResMan);

    AuthzFreeResourceManager(ResMan);
    LsaFreeMemory(Domain);
}
