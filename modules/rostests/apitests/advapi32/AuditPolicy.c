/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Advanced audit policy: enumeration, lookup, set and query per subcategory
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <ntsecapi.h>

/* {0CCE921D-69AE-11D9-BED3-505054503030}: File System */
static const GUID FileSystemGuid = { 0x0CCE921D, 0x69AE, 0x11D9, { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 } };
/* {6997984A-797A-11D9-BED3-505054503030}: Object Access */
static const GUID ObjectAccessGuid = { 0x6997984A, 0x797A, 0x11D9, { 0xBE, 0xD3, 0x50, 0x50, 0x54, 0x50, 0x30, 0x30 } };

static BOOL
SetPrivilege(LPCWSTR Name, BOOL Enable)
{
    HANDLE hToken;
    TOKEN_PRIVILEGES Privileges;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = Enable ? SE_PRIVILEGE_ENABLED : 0;
    Ret = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
          AdjustTokenPrivileges(hToken, FALSE, &Privileges, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;
    CloseHandle(hToken);
    return Ret;
}

static VOID
TestEnumeration(VOID)
{
    GUID *Categories = NULL, *SubCategories = NULL;
    ULONG Count = 0, i;
    PWSTR Name = NULL;
    POLICY_AUDIT_EVENT_TYPE Id;
    GUID Guid;
    BOOL Found = FALSE;

    ok(AuditEnumerateCategories(&Categories, &Count), "AuditEnumerateCategories failed: %lu\n", GetLastError());
    ok(Count == 9, "%lu categories, expected 9\n", Count);
    AuditFree(Categories);

    ok(AuditEnumerateSubCategories(&ObjectAccessGuid, FALSE, &SubCategories, &Count),
       "AuditEnumerateSubCategories(Object Access) failed: %lu\n", GetLastError());
    for (i = 0; i < Count; i++)
        Found |= IsEqualGUID(&SubCategories[i], &FileSystemGuid);
    ok(Found, "File System is not an Object Access subcategory\n");
    AuditFree(SubCategories);

    ok(AuditEnumerateSubCategories(NULL, TRUE, &SubCategories, &Count),
       "AuditEnumerateSubCategories(all) failed: %lu\n", GetLastError());
    ok(Count >= 50, "only %lu subcategories\n", Count);
    AuditFree(SubCategories);

    ok(AuditLookupSubCategoryNameW(&FileSystemGuid, &Name), "AuditLookupSubCategoryNameW failed\n");
    ok(Name && !wcscmp(Name, L"File System"), "File System is named %S\n", Name ? Name : L"(null)");
    AuditFree(Name);

    ok(AuditLookupCategoryGuidFromCategoryId(AuditCategoryObjectAccess, &Guid) && IsEqualGUID(&Guid, &ObjectAccessGuid),
       "AuditLookupCategoryGuidFromCategoryId(Object Access) gave the wrong GUID\n");
    ok(AuditLookupCategoryIdFromCategoryGuid(&ObjectAccessGuid, &Id) && Id == AuditCategoryObjectAccess,
       "AuditLookupCategoryIdFromCategoryGuid(Object Access) gave %d\n", Id);
    ok(!AuditLookupSubCategoryNameW(&ObjectAccessGuid, &Name) && GetLastError() == ERROR_INVALID_PARAMETER,
       "A category GUID was accepted as a subcategory\n");
}

static VOID
TestSetQuery(VOID)
{
    PAUDIT_POLICY_INFORMATION Before = NULL, After = NULL;
    AUDIT_POLICY_INFORMATION Set;

    /* Setting needs SeSecurityPrivilege; enable it as auditpol would */
    if (!SetPrivilege(L"SeSecurityPrivilege", TRUE))
    {
        skip("SeSecurityPrivilege is not held\n");
        return;
    }

    ok(AuditQuerySystemPolicy(&FileSystemGuid, 1, &Before), "AuditQuerySystemPolicy failed: %lu\n", GetLastError());
    if (Before == NULL)
        return;
    ok(IsEqualGUID(&Before->AuditCategoryGuid, &ObjectAccessGuid), "File System's category is wrong\n");

    Set.AuditSubCategoryGuid = FileSystemGuid;
    Set.AuditCategoryGuid = ObjectAccessGuid;
    Set.AuditingInformation = POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE;
    ok(AuditSetSystemPolicy(&Set, 1), "AuditSetSystemPolicy failed: %lu\n", GetLastError());
    ok(AuditQuerySystemPolicy(&FileSystemGuid, 1, &After), "AuditQuerySystemPolicy after set failed\n");
    if (After != NULL)
    {
        ok(After->AuditingInformation == (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE),
           "File System reads back as %lx\n", After->AuditingInformation);
        AuditFree(After);
    }

    /* An unknown subcategory changes nothing */
    Set.AuditSubCategoryGuid = ObjectAccessGuid;
    ok(!AuditSetSystemPolicy(&Set, 1) && GetLastError() == ERROR_INVALID_PARAMETER,
       "A category GUID was accepted by AuditSetSystemPolicy\n");

    /* Flags are added to the current ones; NONE resets first */
    Set.AuditSubCategoryGuid = FileSystemGuid;
    Set.AuditingInformation = POLICY_AUDIT_EVENT_SUCCESS;
    ok(AuditSetSystemPolicy(&Set, 1), "AuditSetSystemPolicy(SUCCESS) failed: %lu\n", GetLastError());
    ok(AuditQuerySystemPolicy(&FileSystemGuid, 1, &After), "AuditQuerySystemPolicy failed\n");
    if (After)
    {
        ok(After->AuditingInformation == (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE),
           "SUCCESS alone changed the policy to %lx\n", After->AuditingInformation);
        AuditFree(After);
        After = NULL;
    }
    Set.AuditingInformation = POLICY_AUDIT_EVENT_NONE | POLICY_AUDIT_EVENT_SUCCESS;
    ok(AuditSetSystemPolicy(&Set, 1), "AuditSetSystemPolicy(NONE | SUCCESS) failed: %lu\n", GetLastError());
    ok(AuditQuerySystemPolicy(&FileSystemGuid, 1, &After), "AuditQuerySystemPolicy failed\n");
    if (After)
    {
        ok(After->AuditingInformation == POLICY_AUDIT_EVENT_SUCCESS,
           "NONE | SUCCESS left the policy at %lx\n", After->AuditingInformation);
        AuditFree(After);
        After = NULL;
    }

    /* Put the original value back */
    Set.AuditingInformation = POLICY_AUDIT_EVENT_NONE |
        (Before->AuditingInformation & (POLICY_AUDIT_EVENT_SUCCESS | POLICY_AUDIT_EVENT_FAILURE));
    ok(AuditSetSystemPolicy(&Set, 1), "Restoring the policy failed\n");
    AuditFree(Before);
}

static VOID
TestWithoutPrivilege(VOID)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    SID_AND_ATTRIBUTES Deny = { 0 };
    HANDLE hProcessToken, hFiltered = NULL;
    PAUDIT_POLICY_INFORMATION Policy = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &hProcessToken))
        return;
    if (AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &Deny.Sid))
    {
        CreateRestrictedToken(hProcessToken, DISABLE_MAX_PRIVILEGE, 1, &Deny, 0, NULL, 0, NULL, &hFiltered);
        FreeSid(Deny.Sid);
    }
    CloseHandle(hProcessToken);
    if (hFiltered == NULL || !ImpersonateLoggedOnUser(hFiltered))
    {
        skip("No filtered token\n");
        if (hFiltered) CloseHandle(hFiltered);
        return;
    }

    SetLastError(0xdeadbeef);
    ok(!AuditQuerySystemPolicy(&FileSystemGuid, 1, &Policy), "AuditQuerySystemPolicy worked without SeSecurityPrivilege\n");
    ok(GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "error %lu, expected ERROR_PRIVILEGE_NOT_HELD\n", GetLastError());
    if (Policy) AuditFree(Policy);

    RevertToSelf();
    CloseHandle(hFiltered);
}

START_TEST(AuditPolicy)
{
    TestEnumeration();
    TestSetQuery();
    TestWithoutPrivilege();
}
