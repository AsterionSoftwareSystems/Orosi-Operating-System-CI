/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SetNamedSecurityInfoW keeps a file's DACL protection when no protection flag is given
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

static BOOL
HasPersistentAcls(PCWSTR Path)
{
    WCHAR Root[MAX_PATH];
    DWORD Flags = 0;

    return GetVolumePathNameW(Path, Root, ARRAYSIZE(Root)) &&
           GetVolumeInformationW(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0) &&
           (Flags & FILE_PERSISTENT_ACLS);
}

static BOOL
SetRaw(PCWSTR Path, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    BOOL Ret;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return FALSE;
    Ret = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Descriptor);
    LocalFree(Descriptor);
    return Ret;
}

/* Sets the DACL of Sddl through SetNamedSecurityInfoW with the given flags */
static DWORD
SetNamed(PCWSTR Path, PCWSTR Sddl, SECURITY_INFORMATION Information)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    BOOL Present, Defaulted;
    PACL Dacl = NULL;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return GetLastError();
    GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted);
    Error = SetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, Information, NULL, NULL, Dacl, NULL);
    LocalFree(Descriptor);
    return Error;
}

/* Reads the DACL: protection, the number of ACEs and how many are inherited */
static void
ReadDacl(PCWSTR Path, BOOL *Protected, ULONG *Count, ULONG *Inherited)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    PACL Dacl = NULL;
    DWORD Revision, Error;
    ULONG i;

    *Protected = FALSE;
    *Count = *Inherited = 0;
    Error = GetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                  NULL, NULL, &Dacl, NULL, &Descriptor);
    ok(Error == ERROR_SUCCESS, "%s: query failed with %lu\n", wine_dbgstr_w(Path), Error);
    if (Error != ERROR_SUCCESS)
        return;
    GetSecurityDescriptorControl(Descriptor, &Control, &Revision);
    *Protected = !!(Control & SE_DACL_PROTECTED);
    for (i = 0; Dacl && i < Dacl->AceCount; i++)
    {
        PACE_HEADER Ace;
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            continue;
        (*Count)++;
        if (Ace->AceFlags & INHERITED_ACE)
            (*Inherited)++;
    }
    LocalFree(Descriptor);
}

static BOOL
IsAutoInherited(PCWSTR Path)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision;

    if (GetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, NULL, &Descriptor) != ERROR_SUCCESS)
        return FALSE;
    GetSecurityDescriptorControl(Descriptor, &Control, &Revision);
    LocalFree(Descriptor);
    return !!(Control & SE_DACL_AUTO_INHERITED);
}

START_TEST(DaclProtection)
{
    WCHAR Temp[MAX_PATH], Root[MAX_PATH], File[MAX_PATH], Dir[MAX_PATH], Child[MAX_PATH];
    BOOL Protected;
    ULONG Count, Inherited;
    DWORD Error;

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    _snwprintf(Root, ARRAYSIZE(Root) - 1, L"%sdacl_protect_%lu", Temp, GetCurrentProcessId());
    Root[ARRAYSIZE(Root) - 1] = UNICODE_NULL;
    _snwprintf(File, ARRAYSIZE(File) - 1, L"%s\\f.txt", Root);
    File[ARRAYSIZE(File) - 1] = UNICODE_NULL;
    if (!CreateDirectoryW(Root, NULL))
    {
        skip("cannot create %s (%lu)\n", wine_dbgstr_w(Root), GetLastError());
        return;
    }
    if (!HasPersistentAcls(Root))
    {
        skip("%s does not keep ACLs\n", wine_dbgstr_w(Root));
        RemoveDirectoryW(Root);
        return;
    }

    /* The parent hands down an inheritable ACE, so a lost protection shows as an inherited ACE */
    ok(SetRaw(Root, L"D:PARAI(A;OICI;FA;;;WD)"), "parent: %lu\n", GetLastError());
    CloseHandle(CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));

    Error = SetNamed(File, L"D:(A;;FA;;;BA)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "protect: %lu\n", Error);
    ReadDacl(File, &Protected, &Count, &Inherited);
    ok(Protected && Count == 1 && Inherited == 0, "protect: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);
    ok(IsAutoInherited(File), "protect: SE_DACL_AUTO_INHERITED missing\n");

    /* No protection flag: the DACL stays protected, both when it grows and when it shrinks */
    Error = SetNamed(File, L"D:(A;;FA;;;BA)(A;;FR;;;BU)", DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "grow: %lu\n", Error);
    ReadDacl(File, &Protected, &Count, &Inherited);
    ok(Protected && Count == 2 && Inherited == 0, "grow: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);
    ok(IsAutoInherited(File), "grow: SE_DACL_AUTO_INHERITED missing\n");

    Error = SetNamed(File, L"D:(A;;FA;;;BA)", DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "shrink: %lu\n", Error);
    ReadDacl(File, &Protected, &Count, &Inherited);
    ok(Protected && Count == 1 && Inherited == 0, "shrink: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);

    /* UNPROTECTED still turns inheritance back on */
    Error = SetNamed(File, L"D:(A;;FA;;;BA)", DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "unprotect: %lu\n", Error);
    ReadDacl(File, &Protected, &Count, &Inherited);
    ok(!Protected && Inherited >= 1, "unprotect: protected %d, %lu inherited\n", Protected, Inherited);

    /* And an unprotected DACL set without a flag stays unprotected */
    Error = SetNamed(File, L"D:(A;;FR;;;BU)", DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "plain: %lu\n", Error);
    ReadDacl(File, &Protected, &Count, &Inherited);
    ok(!Protected && Inherited >= 1, "plain: protected %d, %lu inherited\n", Protected, Inherited);

    /* A protected directory stays D:PAI, so what is created in it inherits with D:AI */
    _snwprintf(Dir, ARRAYSIZE(Dir) - 1, L"%s\\d", Root);
    Dir[ARRAYSIZE(Dir) - 1] = UNICODE_NULL;
    _snwprintf(Child, ARRAYSIZE(Child) - 1, L"%s\\c.txt", Dir);
    Child[ARRAYSIZE(Child) - 1] = UNICODE_NULL;
    ok(CreateDirectoryW(Dir, NULL), "dir: %lu\n", GetLastError());
    Error = SetNamed(Dir, L"D:(A;OICI;FA;;;BA)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "dir protect: %lu\n", Error);
    ReadDacl(Dir, &Protected, &Count, &Inherited);
    ok(Protected && Count == 1 && Inherited == 0, "dir protect: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);
    ok(IsAutoInherited(Dir), "dir protect: SE_DACL_AUTO_INHERITED missing\n");
    CloseHandle(CreateFileW(Child, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    ReadDacl(Child, &Protected, &Count, &Inherited);
    ok(!Protected && Count == 1 && Inherited == 1, "dir child: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);
    ok(IsAutoInherited(Child), "dir child: SE_DACL_AUTO_INHERITED missing\n");

    /* The owner of an empty protected DACL on a directory can still write it */
    DeleteFileW(Child);
    Error = SetNamed(Dir, L"D:", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "dir empty: %lu\n", Error);
    Error = SetNamed(Dir, L"D:(A;OICI;FA;;;WD)", DACL_SECURITY_INFORMATION);
    ok(Error == ERROR_SUCCESS, "dir owner grant: %lu\n", Error);
    ReadDacl(Dir, &Protected, &Count, &Inherited);
    ok(Protected && Count == 1 && Inherited == 0, "dir owner grant: protected %d, %lu ACEs, %lu inherited\n",
       Protected, Count, Inherited);

    RemoveDirectoryW(Dir);
    DeleteFileW(File);
    RemoveDirectoryW(Root);
}
