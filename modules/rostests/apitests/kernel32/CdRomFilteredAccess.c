/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test that a token with Administrators deny-only can query a CD-ROM volume
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

static
HANDLE
CreateFilteredImpersonationToken(VOID)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    SID_AND_ATTRIBUTES Disable;
    PSID Administrators = NULL;
    HANDLE Token = NULL, Restricted = NULL, Impersonation = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Token))
        return NULL;
    if (!AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &Administrators))
    {
        CloseHandle(Token);
        return NULL;
    }
    Disable.Sid = Administrators;
    Disable.Attributes = 0;
    if (CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
    {
        if (!DuplicateToken(Restricted, SecurityImpersonation, &Impersonation))
            Impersonation = NULL;
        CloseHandle(Restricted);
    }
    FreeSid(Administrators);
    CloseHandle(Token);
    return Impersonation;
}

static
VOID
TestDrive(
    _In_ HANDLE Filtered,
    _In_ WCHAR Letter)
{
    WCHAR Root[] = L"?:\\";
    WCHAR Name[MAX_PATH + 1];
    DWORD SelfError, FilteredError;
    BOOL SelfRet, FilteredRet;

    Root[0] = Letter;

    SetLastError(0xdeadbeef);
    SelfRet = GetVolumeInformationW(Root, Name, ARRAYSIZE(Name), NULL, NULL, NULL, NULL, 0);
    SelfError = GetLastError();

    if (!SetThreadToken(NULL, Filtered))
    {
        ok(0, "%c: SetThreadToken failed %lu\n", (char)Letter, GetLastError());
        return;
    }
    SetLastError(0xdeadbeef);
    FilteredRet = GetVolumeInformationW(Root, Name, ARRAYSIZE(Name), NULL, NULL, NULL, NULL, 0);
    FilteredError = GetLastError();
    SetThreadToken(NULL, NULL);

    ok(FilteredRet || FilteredError != ERROR_ACCESS_DENIED,
       "%c: filtered token refused, self ret %d error %lu\n", (char)Letter, SelfRet, SelfError);
    ok(FilteredRet == SelfRet, "%c: filtered ret %d error %lu, self ret %d error %lu\n",
       (char)Letter, FilteredRet, FilteredError, SelfRet, SelfError);
    if (!FilteredRet && !SelfRet)
        ok(FilteredError == SelfError, "%c: filtered error %lu, self error %lu\n",
           (char)Letter, FilteredError, SelfError);
}

START_TEST(CdRomFilteredAccess)
{
    WCHAR Root[] = L"?:\\";
    HANDLE Filtered;
    WCHAR Letter;
    ULONG Tested = 0;

    Filtered = CreateFilteredImpersonationToken();
    if (Filtered == NULL)
    {
        skip("No filtered token, error %lu\n", GetLastError());
        return;
    }

    for (Letter = L'A'; Letter <= L'Z'; Letter++)
    {
        Root[0] = Letter;
        if (GetDriveTypeW(Root) != DRIVE_CDROM)
            continue;
        TestDrive(Filtered, Letter);
        Tested++;
    }

    if (Tested == 0)
        skip("No CD-ROM drive\n");

    CloseHandle(Filtered);
}
