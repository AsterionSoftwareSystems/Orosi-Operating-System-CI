/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test for token membership checks
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

typedef BOOL (WINAPI *PFN_MEMBERSHIPEX)(HANDLE, PSID, DWORD, PBOOL);

static PFN_MEMBERSHIPEX pEx;

static
void
Check(HANDLE Token, PSID Sid, BOOL Expected, DWORD ExpectedError, int Line)
{
    BOOL Ret, Member;
    DWORD Error;
    int Index;

    for (Index = 0; Index < (pEx ? 2 : 1); Index++)
    {
        Member = 0xdead;
        SetLastError(0xdeadbeef);
        Ret = Index ? pEx(Token, Sid, 0, &Member) : CheckTokenMembership(Token, Sid, &Member);
        Error = GetLastError();
        ok(Ret == !ExpectedError, "line %d/%d: returned %d, error %lu\n", Line, Index, Ret, Error);
        ok(Member == Expected, "line %d/%d: member %d\n", Line, Index, Member);
        ok(Error == (ExpectedError ? ExpectedError : 0xdeadbeef), "line %d/%d: error %lu\n", Line, Index, Error);
    }
}
#define CHECK(Token, Sid, Member, Error) Check(Token, Sid, Member, Error, __LINE__)

START_TEST(TokenMembership)
{
    SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    DWORD Buffer[SECURITY_MAX_SID_SIZE / sizeof(DWORD) + 1];
    PSID Unaligned = (PSID)((PUCHAR)Buffer + 1);
    HANDLE Process;
    PSID World;

    pEx = (PFN_MEMBERSHIPEX)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CheckTokenMembershipEx");

    if (!AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID,
                                  0, 0, 0, 0, 0, 0, 0, &World) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Process))
    {
        skip("Setup failed: %lu\n", GetLastError());
        return;
    }

    /* No thread token: the process token answers */
    CHECK(NULL, World, TRUE, 0);
    CHECK(Process, World, FALSE, ERROR_NO_IMPERSONATION_TOKEN);

    /* The SID must be aligned */
    CopyMemory(Unaligned, World, GetLengthSid(World));
    CHECK(NULL, Unaligned, FALSE, ERROR_NOACCESS);

    ok(ImpersonateSelf(SecurityImpersonation), "ImpersonateSelf: %lu\n", GetLastError());
    CHECK(NULL, World, TRUE, 0);
    RevertToSelf();

    ok(ImpersonateSelf(SecurityIdentification), "ImpersonateSelf: %lu\n", GetLastError());
    CHECK(NULL, World, FALSE, ERROR_BAD_IMPERSONATION_LEVEL);
    RevertToSelf();

    ok(ImpersonateSelf(SecurityAnonymous), "ImpersonateSelf: %lu\n", GetLastError());
    CHECK(NULL, World, FALSE, ERROR_CANT_OPEN_ANONYMOUS);
    RevertToSelf();

    CloseHandle(Process);
    FreeSid(World);
}
