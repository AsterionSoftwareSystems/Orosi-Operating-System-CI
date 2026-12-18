/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests that SE_SACL_PROTECTED survives a query of a SACL-less descriptor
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

START_TEST(NullSacl)
{
    WCHAR szPath[MAX_PATH], szFile[MAX_PATH];
    PSECURITY_DESCRIPTOR Sd = NULL;
    PACL Sacl = NULL;
    BOOL SaclPresent = TRUE, Defaulted = TRUE;
    SECURITY_DESCRIPTOR_CONTROL Control = 0;
    DWORD Revision = 0, error;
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

    /* A NULL SACL with PROTECTED leaves the descriptor without a SACL
     * but carrying SE_SACL_PROTECTED; a SACL query must observe the flag. */
    error = SetNamedSecurityInfoW(szFile, SE_FILE_OBJECT,
                                  SACL_SECURITY_INFORMATION | PROTECTED_SACL_SECURITY_INFORMATION,
                                  NULL, NULL, NULL, NULL);
    if (error == ERROR_PRIVILEGE_NOT_HELD)
    {
        skip("SetNamedSecurityInfoW(SACL) needs SeSecurityPrivilege\n");
        DeleteFileW(szFile);
        return;
    }
    ok(error == ERROR_SUCCESS, "SetNamedSecurityInfoW(NULL SACL, protected) error %lu\n", error);
    if (error != ERROR_SUCCESS)
    {
        DeleteFileW(szFile);
        return;
    }

    error = GetNamedSecurityInfoW(szFile, SE_FILE_OBJECT,
                                  SACL_SECURITY_INFORMATION,
                                  NULL, NULL, NULL, &Sacl, &Sd);
    ok(error == ERROR_SUCCESS, "GetNamedSecurityInfoW(SACL) error %lu\n", error);
    if (error != ERROR_SUCCESS)
    {
        DeleteFileW(szFile);
        return;
    }

    ok(GetSecurityDescriptorSacl(Sd, &SaclPresent, &Sacl, &Defaulted),
       "GetSecurityDescriptorSacl failed\n");
    trace("SACL present after a NULL-SACL set: %d\n", SaclPresent);
    ok(Sacl == NULL, "SACL pointer %p, expected NULL\n", Sacl);

    ok(GetSecurityDescriptorControl(Sd, &Control, &Revision),
       "GetSecurityDescriptorControl failed\n");
    ok(Control & SE_SACL_PROTECTED, "SE_SACL_PROTECTED not observed back (%x)\n", Control);

    LocalFree(Sd);
    DeleteFileW(szFile);
}
