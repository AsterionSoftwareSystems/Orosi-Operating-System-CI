/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the NULL-SACL form of SetNamedSecurityInfoW (Win11 semantics)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <aclapi.h>

static BOOL
EnableSecurityPrivilege(VOID)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;
    BOOL Result = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;

    if (LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &Privileges.Privileges[0].Luid))
    {
        Privileges.PrivilegeCount = 1;
        Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        Result = AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
                 GetLastError() == ERROR_SUCCESS;
    }

    CloseHandle(Token);
    return Result;
}

static VOID
CheckNullSacl(PCWSTR File, BOOL ExpectProtected)
{
    HANDLE Handle;
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Sacl = NULL;
    BOOL SaclPresent = FALSE, Defaulted = FALSE;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision = 0, Error;

    Handle = CreateFileW(File, READ_CONTROL | ACCESS_SYSTEM_SECURITY,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "CheckNullSacl open failed %lu\n", GetLastError());
    if (Handle == INVALID_HANDLE_VALUE)
        return;

    Error = GetSecurityInfo(Handle, SE_FILE_OBJECT, SACL_SECURITY_INFORMATION,
                            NULL, NULL, NULL, &Sacl, &Sd);
    ok(Error == ERROR_SUCCESS, "GetSecurityInfo(SACL) error %lu\n", Error);
    if (Error == ERROR_SUCCESS)
    {
        ok(GetSecurityDescriptorSacl(Sd, &SaclPresent, &Sacl, &Defaulted),
           "GetSecurityDescriptorSacl failed\n");
        /* The documented Win32 NULL SACL: SE_SACL_PRESENT set with a NULL ACL
         * pointer, the SACL twin of D:NO_ACCESS_CONTROL. Win11 per-check goes
         * to the host golden run. */
        ok(SaclPresent, "SACL not present after a NULL-SACL set\n");
        ok(Sacl == NULL, "SACL pointer %p, expected NULL\n", Sacl);
        ok(GetSecurityDescriptorControl(Sd, &Control, &Revision),
           "GetSecurityDescriptorControl failed\n");
        if (ExpectProtected)
        {
            ok(Control & SE_SACL_PROTECTED, "SE_SACL_PROTECTED not observed back (%x)\n", Control);
        }
        else
        {
            ok(!(Control & SE_SACL_PROTECTED), "SE_SACL_PROTECTED still set (%x)\n", Control);
        }
        LocalFree(Sd);
    }

    CloseHandle(Handle);
}

static DWORD
SetNullSacl(PCWSTR File, SECURITY_INFORMATION Information)
{
    return SetNamedSecurityInfoW((PWSTR)File, SE_FILE_OBJECT, Information,
                                 NULL, NULL, NULL, NULL);
}

START_TEST(NullSacl)
{
    WCHAR szPath[MAX_PATH], szFile[MAX_PATH];
    DWORD error;
    HANDLE hFile;

    if (!EnableSecurityPrivilege())
    {
        skip("SeSecurityPrivilege is not available\n");
        return;
    }

    GetTempPathW(_countof(szPath), szPath);
    GetTempFileNameW(szPath, L"nullsacl", 0, szFile);
    hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    CloseHandle(hFile);

    /* Plain NULL-SACL set: present-but-NULL SACL, protection clear. */
    error = SetNullSacl(szFile, SACL_SECURITY_INFORMATION);
    if (error == ERROR_PRIVILEGE_NOT_HELD)
    {
        skip("SetNamedSecurityInfoW(SACL) needs SeSecurityPrivilege\n");
        DeleteFileW(szFile);
        return;
    }
    ok(error == ERROR_SUCCESS, "plain NULL-SACL set error %lu\n", error);
    if (error == ERROR_SUCCESS)
        CheckNullSacl(szFile, FALSE);

    /* The same with PROTECTED keeps the flag observable through a SACL query. */
    error = SetNullSacl(szFile, SACL_SECURITY_INFORMATION | PROTECTED_SACL_SECURITY_INFORMATION);
    ok(error == ERROR_SUCCESS, "protected NULL-SACL set error %lu\n", error);
    if (error == ERROR_SUCCESS)
        CheckNullSacl(szFile, TRUE);

    /* An explicit UNPROTECTED set clears it again. */
    error = SetNullSacl(szFile, SACL_SECURITY_INFORMATION | UNPROTECTED_SACL_SECURITY_INFORMATION);
    ok(error == ERROR_SUCCESS, "unprotected NULL-SACL set error %lu\n", error);
    if (error == ERROR_SUCCESS)
        CheckNullSacl(szFile, FALSE);

    DeleteFileW(szFile);
}
