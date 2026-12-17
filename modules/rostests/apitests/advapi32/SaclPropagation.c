/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SetNamedSecurityInfoW with SACL_SECURITY_INFORMATION pushes inheritable audit ACEs down a tree
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

typedef struct _SACL_STATE
{
    ULONG Audits;
    ULONG Labels;
    UCHAR AuditFlags[2];
} SACL_STATE;

static WCHAR s_Root[MAX_PATH];

static void
PathOf(PCWSTR Child, PWSTR Buffer)
{
    _snwprintf(Buffer, MAX_PATH - 1, L"%s\\%s", s_Root, Child);
    Buffer[MAX_PATH - 1] = UNICODE_NULL;
}

static BOOL
EnableSecurityPrivilege(void)
{
    TOKEN_PRIVILEGES Privileges;
    HANDLE Token;
    BOOL Result;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    Result = LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &Privileges.Privileges[0].Luid) &&
             AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
             GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Result;
}

static BOOL
ReadSacl(PCWSTR Path, SACL_STATE *State)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    PACE_HEADER Ace;
    DWORD Error;
    ULONG i;

    ZeroMemory(State, sizeof(*State));
    Error = GetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                  NULL, NULL, NULL, &Sacl, &Descriptor);
    ok(Error == ERROR_SUCCESS, "%s: query failed with %lu\n", wine_dbgstr_w(Path), Error);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    for (i = 0; Sacl && i < Sacl->AceCount; i++)
    {
        if (!GetAce(Sacl, i, (PVOID *)&Ace))
            continue;
        if (Ace->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            State->Labels++;
        else if (Ace->AceType == SYSTEM_AUDIT_ACE_TYPE)
        {
            if (State->Audits < ARRAYSIZE(State->AuditFlags))
                State->AuditFlags[State->Audits] = Ace->AceFlags;
            State->Audits++;
        }
    }
    LocalFree(Descriptor);
    return TRUE;
}

static DWORD
SetSaclParts(PCWSTR Path, PCWSTR Sddl, SECURITY_INFORMATION Information)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    BOOL Present, Defaulted;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return GetLastError();
    GetSecurityDescriptorSacl(Descriptor, &Present, &Sacl, &Defaulted);
    Error = SetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, Information,
                                  NULL, NULL, NULL, Sacl);
    LocalFree(Descriptor);
    return Error;
}

static DWORD
SetSacl(PCWSTR Path, PCWSTR Sddl)
{
    return SetSaclParts(Path, Sddl, SACL_SECURITY_INFORMATION);
}

static void
ExpectInheritedAudit(PCWSTR Child, UCHAR InheritFlags)
{
    WCHAR Path[MAX_PATH];
    SACL_STATE State;

    PathOf(Child, Path);
    if (!ReadSacl(Path, &State))
        return;
    ok(State.Audits == 1, "%s: %lu audit ACEs\n", wine_dbgstr_w(Child), State.Audits);
    ok(State.AuditFlags[0] == (INHERITED_ACE | SUCCESSFUL_ACCESS_ACE_FLAG | InheritFlags),
       "%s: audit flags 0x%x\n", wine_dbgstr_w(Child), State.AuditFlags[0]);
}

static BOOL
HasPersistentAcls(PCWSTR Path)
{
    WCHAR Root[MAX_PATH];
    DWORD Flags = 0;

    return GetVolumePathNameW(Path, Root, ARRAYSIZE(Root)) &&
           GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0) &&
           (Flags & FILE_PERSISTENT_ACLS);
}

static void
CreateFileAt(PCWSTR Child)
{
    WCHAR Path[MAX_PATH];

    PathOf(Child, Path);
    CloseHandle(CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

static void
DeleteTree(void)
{
    static PCWSTR Files[] = { L"sub\\deep.txt", L"file.txt", L"explicit.txt", L"late.txt" };
    WCHAR Path[MAX_PATH];
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Files); i++)
    {
        PathOf(Files[i], Path);
        DeleteFileW(Path);
    }
    PathOf(L"sub", Path);
    RemoveDirectoryW(Path);
    RemoveDirectoryW(s_Root);
}

START_TEST(SaclPropagation)
{
    WCHAR Temp[MAX_PATH], Path[MAX_PATH];
    SACL_STATE State;
    DWORD Error;

    if (!EnableSecurityPrivilege())
    {
        skip("SeSecurityPrivilege is not available\n");
        return;
    }
    GetTempPathW(ARRAYSIZE(Temp), Temp);
    _snwprintf(s_Root, ARRAYSIZE(s_Root) - 1, L"%ssacl_propagate_%lu", Temp, GetCurrentProcessId());
    s_Root[ARRAYSIZE(s_Root) - 1] = UNICODE_NULL;
    if (!CreateDirectoryW(s_Root, NULL))
    {
        skip("cannot create %s (%lu)\n", wine_dbgstr_w(s_Root), GetLastError());
        return;
    }
    if (!HasPersistentAcls(s_Root))
    {
        skip("%s does not keep ACLs\n", wine_dbgstr_w(s_Root));
        RemoveDirectoryW(s_Root);
        return;
    }
    CreateFileAt(L"file.txt");
    CreateFileAt(L"explicit.txt");
    PathOf(L"sub", Path);
    CreateDirectoryW(Path, NULL);
    CreateFileAt(L"sub\\deep.txt");

    PathOf(L"explicit.txt", Path);
    Error = SetSacl(Path, L"S:(AU;FA;FW;;;WD)");
    ok(Error == ERROR_SUCCESS, "explicit audit: %lu\n", Error);

    /* An inheritable audit ACE on the directory reaches files, subdirectories and their children */
    Error = SetSacl(s_Root, L"S:(AU;OICISA;FR;;;WD)");
    ok(Error == ERROR_SUCCESS, "directory audit: %lu\n", Error);
    ExpectInheritedAudit(L"file.txt", 0);
    ExpectInheritedAudit(L"sub", OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
    ExpectInheritedAudit(L"sub\\deep.txt", 0);

    /* A child's explicit audit ACE stays first; the inherited one follows it */
    if (ReadSacl(Path, &State))
    {
        ok(State.Audits == 2, "explicit.txt: %lu audit ACEs\n", State.Audits);
        ok(State.AuditFlags[0] == FAILED_ACCESS_ACE_FLAG, "explicit.txt: first ACE flags 0x%x\n", State.AuditFlags[0]);
        ok(State.AuditFlags[1] == (INHERITED_ACE | SUCCESSFUL_ACCESS_ACE_FLAG),
           "explicit.txt: second ACE flags 0x%x\n", State.AuditFlags[1]);
    }

    /* A file created afterwards inherits the audit ACE at create time */
    CreateFileAt(L"late.txt");
    ExpectInheritedAudit(L"late.txt", 0);

    /* Clearing the directory SACL withdraws what it handed down and keeps explicit ACEs */
    Error = SetSacl(s_Root, L"S:");
    ok(Error == ERROR_SUCCESS, "clear audit: %lu\n", Error);
    PathOf(L"sub\\deep.txt", Path);
    if (ReadSacl(Path, &State))
        ok(State.Audits == 0, "deep.txt: %lu audit ACEs left\n", State.Audits);
    PathOf(L"explicit.txt", Path);
    if (ReadSacl(Path, &State))
        ok(State.Audits == 1 && State.AuditFlags[0] == FAILED_ACCESS_ACE_FLAG,
           "explicit.txt: %lu audit ACEs, flags 0x%x\n", State.Audits, State.AuditFlags[0]);

    /* SACL and LABEL information together carry an audit ACE and the label down */
    Error = SetSaclParts(s_Root, L"S:(ML;OICI;NW;;;LW)(AU;OICISA;FR;;;WD)",
                         SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "label and audit: %lu\n", Error);
    PathOf(L"sub\\deep.txt", Path);
    if (ReadSacl(Path, &State))
        ok(State.Audits == 1 && State.Labels == 1, "deep.txt: %lu audit, %lu label ACEs\n", State.Audits, State.Labels);

    SetSaclParts(s_Root, L"S:", SACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION);
    DeleteTree();
}
