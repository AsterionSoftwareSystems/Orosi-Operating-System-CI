/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     An interactive logon of an administrator carries a filtered token linked to the elevated one
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <lm.h>
#include <sddl.h>

#define TEST_USER     L"LntSplitAdmin"
#define TEST_PASSWORD L"Lnt!SplitAdm#2026q"

static
BOOL
QueryDword(
    _In_ HANDLE hToken,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Out_ PDWORD Value)
{
    DWORD Length;

    *Value = 0xdeadbeef;
    return GetTokenInformation(hToken, Class, Value, sizeof(*Value), &Length);
}

static
BOOL
LuaEnabled(VOID)
{
    DWORD Value = 1, Size = sizeof(Value);

    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                 L"EnableLUA", RRF_RT_REG_DWORD, NULL, &Value, &Size);
    return Value != 0;
}

static
BOOL
AddToAdministrators(VOID)
{
    LOCALGROUP_MEMBERS_INFO_3 Member;
    WCHAR Group[256], Domain[256], Account[256];
    DWORD GroupSize = ARRAYSIZE(Group), DomainSize = ARRAYSIZE(Domain);
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(SidBuffer), AccountSize = ARRAYSIZE(Account);
    SID_NAME_USE Use;
    PSID AdminSid = NULL;
    NET_API_STATUS Status;
    BOOL Result = FALSE;

    if (!ConvertStringSidToSidW(L"S-1-5-32-544", &AdminSid) ||
        !LookupAccountSidW(NULL, AdminSid, Group, &GroupSize, Domain, &DomainSize, &Use))
        goto done;

    /* The member is named with its domain: the local machine */
    DomainSize = ARRAYSIZE(Domain); /* LookupAccountSidW shrank it to the length of "BUILTIN" */
    if (!LookupAccountNameW(NULL, TEST_USER, SidBuffer, &SidSize, Domain, &DomainSize, &Use))
        goto done;
    StringCchPrintfW(Account, AccountSize, L"%ls\\%ls", Domain, TEST_USER);

    Member.lgrmi3_domainandname = Account;
    Status = NetLocalGroupAddMembers(NULL, Group, 3, (LPBYTE)&Member, 1);
    Result = Status == NERR_Success || Status == ERROR_MEMBER_IN_ALIAS;

done:
    if (AdminSid)
        LocalFree(AdminSid);
    return Result;
}

START_TEST(TokenSplitLogon)
{
    USER_INFO_1 UserInfo = {0};
    TOKEN_LINKED_TOKEN Linked;
    HANDLE hToken = NULL;
    DWORD Length, Type, Elevated, LinkedType, LinkedElevated;
    NET_API_STATUS Status;
    BOOL Ret;

    UserInfo.usri1_name = TEST_USER;
    UserInfo.usri1_password = TEST_PASSWORD;
    UserInfo.usri1_priv = USER_PRIV_USER;
    UserInfo.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetUserDel(NULL, TEST_USER);
    Status = NetUserAdd(NULL, 1, (LPBYTE)&UserInfo, NULL);
    if (Status != NERR_Success)
    {
        skip("NetUserAdd failed %lu; this test needs to create a local user\n", Status);
        return;
    }

    if (!AddToAdministrators())
    {
        skip("Adding %ls to Administrators failed %lu\n", TEST_USER, GetLastError());
        goto Cleanup;
    }

    /* A network logon of the administrator is not split: the full token, no link */
    Ret = LogonUserW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_NETWORK, LOGON32_PROVIDER_DEFAULT, &hToken);
    ok(Ret, "LogonUserW(network) failed %lu\n", GetLastError());
    if (Ret)
    {
        ok(QueryDword(hToken, TokenElevationType, &Type) && Type == TokenElevationTypeDefault,
           "network logon: TokenElevationType is %lu, expected %d\n", Type, TokenElevationTypeDefault);
        SetLastError(0xdeadbeef);
        ok(!GetTokenInformation(hToken, TokenLinkedToken, &Linked, sizeof(Linked), &Length) &&
           GetLastError() == ERROR_NO_SUCH_LOGON_SESSION,
           "network logon: a linked token exists or the error is %lu\n", GetLastError());
        CloseHandle(hToken);
        hToken = NULL;
    }

    /* An interactive logon is filtered with the elevated token linked */
    Ret = LogonUserW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken);
    ok(Ret, "LogonUserW(interactive) failed %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    if (!LuaEnabled())
    {
        skip("UAC is off\n");
        goto Cleanup;
    }

    ok(QueryDword(hToken, TokenElevationType, &Type) && Type == TokenElevationTypeLimited,
       "interactive logon: TokenElevationType is %lu, expected %d (limited)\n", Type, TokenElevationTypeLimited);
    ok(QueryDword(hToken, TokenElevation, &Elevated) && Elevated == 0,
       "interactive logon: the filtered token reports elevated (%lu)\n", Elevated);

    Linked.LinkedToken = NULL;
    SetLastError(0xdeadbeef);
    Ret = GetTokenInformation(hToken, TokenLinkedToken, &Linked, sizeof(Linked), &Length);
    ok(Ret, "interactive logon: TokenLinkedToken failed %lu\n", GetLastError());
    if (Ret)
    {
        ok(Linked.LinkedToken != NULL, "the linked token handle is NULL\n");
        if (Linked.LinkedToken)
        {
            ok(QueryDword(Linked.LinkedToken, TokenElevationType, &LinkedType) && LinkedType == TokenElevationTypeFull,
               "linked token: TokenElevationType is %lu, expected %d (full)\n", LinkedType, TokenElevationTypeFull);
            ok(QueryDword(Linked.LinkedToken, TokenElevation, &LinkedElevated) && LinkedElevated != 0,
               "linked token: not elevated (%lu)\n", LinkedElevated);
            CloseHandle(Linked.LinkedToken);
        }
    }

Cleanup:
    if (hToken)
        CloseHandle(hToken);
    NetUserDel(NULL, TEST_USER);
}
