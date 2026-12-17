/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SetNamedSecurityInfoW reaches a file through SeRestorePrivilege when its DACL shuts the caller out
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>

static BOOL
EnablePrivilege(PCWSTR Name, BOOL Enable)
{
    TOKEN_PRIVILEGES Privileges = {1};
    HANDLE Token;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return FALSE;
    Ret = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid);
    Privileges.Privileges[0].Attributes = Enable ? SE_PRIVILEGE_ENABLED : 0;
    if (Ret)
        Ret = AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ret;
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

/* The set open asks for READ_CONTROL too, which only SeBackupPrivilege grants past the DACL */
static BOOL
EnableBoth(BOOL Enable)
{
    return EnablePrivilege(L"SeBackupPrivilege", Enable) && EnablePrivilege(L"SeRestorePrivilege", Enable);
}

static DWORD
SetNamedDacl(PCWSTR Path, PCWSTR Sddl)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    BOOL Present, Defaulted;
    PACL Dacl = NULL;
    DWORD Error;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return GetLastError();
    GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted);
    Error = SetNamedSecurityInfoW((PWSTR)Path, SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                  NULL, NULL, Dacl, NULL);
    LocalFree(Descriptor);
    return Error;
}

START_TEST(BackupIntent)
{
    WCHAR Temp[MAX_PATH], File[MAX_PATH];
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    DWORD Error;

    GetTempPathW(ARRAYSIZE(Temp), Temp);
    _snwprintf(File, ARRAYSIZE(File) - 1, L"%sbackup_intent_%lu.txt", Temp, GetCurrentProcessId());
    File[ARRAYSIZE(File) - 1] = UNICODE_NULL;
    CloseHandle(CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    if (!HasPersistentAcls(File))
    {
        skip("%s does not keep ACLs\n", wine_dbgstr_w(File));
        DeleteFileW(File);
        return;
    }
    if (!EnableBoth(TRUE))
    {
        skip("SeBackupPrivilege and SeRestorePrivilege are not held\n");
        DeleteFileW(File);
        return;
    }

    /* SYSTEM owns the file and is the only one allowed in, so neither owner rights nor an ACE let us back in */
    ok(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYD:P(A;;FA;;;SY)", SDDL_REVISION_1, &Descriptor, NULL),
       "parse: %lu\n", GetLastError());
    ok(SetFileSecurityW(File, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, Descriptor),
       "lock out: %lu\n", GetLastError());
    LocalFree(Descriptor);

    EnableBoth(FALSE);
    Error = SetNamedDacl(File, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");
    ok(Error == ERROR_ACCESS_DENIED, "without the privileges: %lu\n", Error);

    /* With the privileges enabled the open goes through with backup intent */
    EnableBoth(TRUE);
    Error = SetNamedDacl(File, L"D:P(A;;FA;;;SY)(A;;FA;;;BA)");
    ok(Error == ERROR_SUCCESS, "with the privileges: %lu\n", Error);
    EnableBoth(FALSE);

    ok(DeleteFileW(File), "delete after restore: %lu\n", GetLastError());
}
