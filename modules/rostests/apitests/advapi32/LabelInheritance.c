/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SetNamedSecurityInfoW pushes an inheritable mandatory label down a directory tree
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

typedef struct _LABEL_STATE
{
    ULONG Count;
    UCHAR Flags[2];
    ULONG Rid[2];
    ACCESS_MASK Mask[2];
} LABEL_STATE;

static WCHAR s_Root[MAX_PATH];

static void
PathOf(PCWSTR Child, PWSTR Buffer)
{
    _snwprintf(Buffer, MAX_PATH - 1, L"%s\\%s", s_Root, Child);
    Buffer[MAX_PATH - 1] = UNICODE_NULL;
}

static BOOL
ReadLabel(PCWSTR Path, LABEL_STATE *State)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    DWORD Error;
    ULONG i;

    ZeroMemory(State, sizeof(*State));
    Error = GetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                                  NULL, NULL, NULL, &Sacl, &Descriptor);
    ok(Error == ERROR_SUCCESS, "%s: query failed with %lu\n", wine_dbgstr_w(Path), Error);
    if (Error != ERROR_SUCCESS)
        return FALSE;

    for (i = 0; Sacl && i < Sacl->AceCount; i++)
    {
        PSYSTEM_MANDATORY_LABEL_ACE Ace;

        if (!GetAce(Sacl, i, (PVOID *)&Ace) || Ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;
        if (State->Count < ARRAYSIZE(State->Flags))
        {
            State->Flags[State->Count] = Ace->Header.AceFlags;
            State->Rid[State->Count] = *GetSidSubAuthority(&Ace->SidStart, 0);
            State->Mask[State->Count] = Ace->Mask;
        }
        State->Count++;
    }
    LocalFree(Descriptor);
    return TRUE;
}

static DWORD
SetLabel(PCWSTR Path, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    BOOL Present, Defaulted;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return GetLastError();
    GetSecurityDescriptorSacl(Descriptor, &Present, &Sacl, &Defaulted);
    Error = SetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                                  NULL, NULL, NULL, Sacl);
    LocalFree(Descriptor);
    return Error;
}


/* The same, through the tree API (TREE_SEC_INFO_SET walks every child) */
static DWORD
SetTreeLabel(PCWSTR Path, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    BOOL Present, Defaulted;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return GetLastError();
    GetSecurityDescriptorSacl(Descriptor, &Present, &Sacl, &Defaulted);
    Error = TreeSetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                                      NULL, NULL, NULL, Sacl, TREE_SEC_INFO_SET, NULL, ProgressInvokeNever, NULL);
    LocalFree(Descriptor);
    return Error;
}
static void
ExpectInherited(PCWSTR Child, UCHAR InheritFlags)
{
    WCHAR Path[MAX_PATH];
    LABEL_STATE State;

    PathOf(Child, Path);
    if (!ReadLabel(Path, &State))
        return;
    ok(State.Count == 1, "%s: %lu label ACEs\n", wine_dbgstr_w(Child), State.Count);
    ok(State.Flags[0] == (INHERITED_ACE | InheritFlags), "%s: flags 0x%x\n", wine_dbgstr_w(Child), State.Flags[0]);
    ok(State.Rid[0] == SECURITY_MANDATORY_LOW_RID, "%s: level 0x%lx\n", wine_dbgstr_w(Child), State.Rid[0]);
    ok(State.Mask[0] == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP, "%s: policy 0x%lx\n", wine_dbgstr_w(Child), State.Mask[0]);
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
CreateTree(void)
{
    WCHAR Path[MAX_PATH];

    PathOf(L"file.txt", Path);
    CloseHandle(CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    PathOf(L"explicit.txt", Path);
    CloseHandle(CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    PathOf(L"sub", Path);
    CreateDirectoryW(Path, NULL);
    PathOf(L"sub\\deep.txt", Path);
    CloseHandle(CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
}

static void
DeleteTree(void)
{
    static PCWSTR Files[] = { L"sub\\deep.txt", L"file.txt", L"explicit.txt" };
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

START_TEST(LabelInheritance)
{
    WCHAR Temp[MAX_PATH], Path[MAX_PATH];
    LABEL_STATE State;
    DWORD Error;

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    _snwprintf(s_Root, ARRAYSIZE(s_Root) - 1, L"%slabel_inherit_%lu", Temp, GetCurrentProcessId());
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
    CreateTree();

    PathOf(L"explicit.txt", Path);
    Error = SetLabel(Path, L"S:(ML;;NR;;;LW)");
    ok(Error == ERROR_SUCCESS, "explicit label: %lu\n", Error);

    /* An inheritable label on the directory reaches files, subdirectories and their children */
    Error = SetLabel(s_Root, L"S:(ML;OICI;NW;;;LW)");
    ok(Error == ERROR_SUCCESS, "directory label: %lu\n", Error);
    ExpectInherited(L"file.txt", 0);
    ExpectInherited(L"sub", OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
    ExpectInherited(L"sub\\deep.txt", 0);

    /* A child's explicit label stays first; the inherited one follows it */
    if (ReadLabel(Path, &State))
    {
        ok(State.Count == 2, "explicit.txt: %lu label ACEs\n", State.Count);
        ok(State.Flags[0] == 0 && State.Mask[0] == SYSTEM_MANDATORY_LABEL_NO_READ_UP,
           "explicit.txt: first ACE flags 0x%x policy 0x%lx\n", State.Flags[0], State.Mask[0]);
        ok(State.Flags[1] == INHERITED_ACE, "explicit.txt: second ACE flags 0x%x\n", State.Flags[1]);
    }

    /* Clearing the directory label withdraws what it handed down */
    Error = SetLabel(s_Root, L"S:");
    ok(Error == ERROR_SUCCESS, "clear label: %lu\n", Error);
    PathOf(L"sub\\deep.txt", Path);
    if (ReadLabel(Path, &State))
        ok(State.Count == 0, "deep.txt: %lu label ACEs left\n", State.Count);
    PathOf(L"explicit.txt", Path);
    if (ReadLabel(Path, &State))
        ok(State.Count == 1 && State.Flags[0] == 0, "explicit.txt: %lu ACEs, flags 0x%x\n", State.Count, State.Flags[0]);

    /* The tree API takes LABEL_SECURITY_INFORMATION as well */
    Error = SetTreeLabel(s_Root, L"S:(ML;OICI;NW;;;LW)");
    ok(Error == ERROR_SUCCESS, "tree label: %lu\n", Error);
    ExpectInherited(L"file.txt", 0);
    ExpectInherited(L"sub", OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
    ExpectInherited(L"sub\\deep.txt", 0);
    Error = SetTreeLabel(s_Root, L"S:");
    ok(Error == ERROR_SUCCESS, "tree clear: %lu\n", Error);
    PathOf(L"sub\\deep.txt", Path);
    if (ReadLabel(Path, &State))
        ok(State.Count == 0, "tree clear: deep.txt kept %lu label ACEs\n", State.Count);

    DeleteTree();
}
