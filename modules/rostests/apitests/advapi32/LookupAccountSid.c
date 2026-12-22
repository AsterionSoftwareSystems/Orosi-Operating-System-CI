/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests LookupAccountSidW and LookupAccountSidLocalW
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "precomp.h"
#include <sddl.h>

typedef struct
{
    PCWSTR Sid;
    PCWSTR Name;
} SID_TEST;

static const SID_TEST Tests[] =
{
    { L"S-1-15-2-1", L"ALL APPLICATION PACKAGES" },
    { L"S-1-15-2-2", L"ALL RESTRICTED APPLICATION PACKAGES" },
    { L"S-1-15-3-1", L"Your Internet connection" },
    { L"S-1-15-3-2", L"Your Internet connection, including incoming connections from the Internet" },
    { L"S-1-15-3-3", L"Your home or work networks" },
    { L"S-1-15-3-4", L"Your pictures library" },
    { L"S-1-15-3-5", L"Your videos library" },
    { L"S-1-15-3-6", L"Your music library" },
    { L"S-1-15-3-7", L"Your documents library" },
    { L"S-1-15-3-8", L"Your Windows credentials" },
    { L"S-1-15-3-9", L"Software and hardware certificates or a smart card" },
    { L"S-1-15-3-10", L"Removable storage" },
    { L"S-1-15-3-11", L"Your Appointments" },
    { L"S-1-15-3-12", L"Your Contacts" },
};

static const PCWSTR UnmappedSids[] =
{
    L"S-1-15-2-3",
    L"S-1-15-3-1024",
};

static void
TestSid(const SID_TEST *Test)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use = SidTypeUnknown;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(Test->Sid, &Sid), "%s: ConvertStringSidToSidW failed: %lu\n",
       wine_dbgstr_w(Test->Sid), GetLastError());
    if (!Sid)
        return;

    SetLastError(0xdeadbeef);
    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "%s: lookup failed with error %lu\n", wine_dbgstr_w(Test->Sid), GetLastError());
    if (Ret)
    {
        ok(!wcscmp(Name, Test->Name), "%s: name is %s\n", wine_dbgstr_w(Test->Sid), wine_dbgstr_w(Name));
        ok(!wcscmp(Domain, L"APPLICATION PACKAGE AUTHORITY"), "%s: domain is %s\n",
           wine_dbgstr_w(Test->Sid), wine_dbgstr_w(Domain));
        ok(Use == SidTypeWellKnownGroup, "%s: use is %d\n", wine_dbgstr_w(Test->Sid), Use);
    }
    LocalFree(Sid);
}

static void
TestUnmappedSid(PCWSTR SidString)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed: %lu\n",
       wine_dbgstr_w(SidString), GetLastError());
    if (!Sid)
        return;

    SetLastError(0xdeadbeef);
    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(!Ret, "%s: lookup succeeded\n", wine_dbgstr_w(SidString));
    ok(GetLastError() == ERROR_NONE_MAPPED, "%s: error %lu\n", wine_dbgstr_w(SidString), GetLastError());
    LocalFree(Sid);
}

typedef BOOL (WINAPI *PFN_LOOKUPACCOUNTSIDLOCALW)(PSID, LPWSTR, LPDWORD, LPWSTR, LPDWORD, PSID_NAME_USE);

static VOID
TestLocalLookup(PFN_LOOKUPACCOUNTSIDLOCALW Function, PCWSTR SidString)
{
    WCHAR Name[256], Domain[256], LocalName[256], LocalDomain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    DWORD cchLocalName = ARRAYSIZE(LocalName), cchLocalDomain = ARRAYSIZE(LocalDomain);
    SID_NAME_USE Use = SidTypeUnknown, LocalUse = SidTypeUnknown;
    PSID Sid = NULL;
    BOOL Ret, LocalRet;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed: %lu\n",
       wine_dbgstr_w(SidString), GetLastError());
    if (!Sid)
        return;

    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    LocalRet = Function(Sid, LocalName, &cchLocalName, LocalDomain, &cchLocalDomain, &LocalUse);
    ok(Ret && LocalRet, "%s: lookup %d, local lookup %d, error %lu\n", wine_dbgstr_w(SidString), Ret, LocalRet, GetLastError());
    if (Ret && LocalRet)
    {
        ok(!wcscmp(Name, LocalName), "%s: local name %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(LocalName));
        ok(!wcscmp(Domain, LocalDomain), "%s: local domain %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(LocalDomain));
        ok(Use == LocalUse, "%s: local use %d, use %d\n", wine_dbgstr_w(SidString), LocalUse, Use);
        ok(cchLocalName == cchName && cchLocalDomain == cchDomain, "%s: local lengths %lu %lu\n",
           wine_dbgstr_w(SidString), cchLocalName, cchLocalDomain);
    }
    LocalFree(Sid);
}

static VOID
TestLookupAccountSidLocal(VOID)
{
    PFN_LOOKUPACCOUNTSIDLOCALW pLookupAccountSidLocalW;
    HMODULE Sechost;

    ok(GetProcAddress(GetModuleHandleW(L"advapi32.dll"), "LookupAccountSidLocalW") == NULL,
       "advapi32 exports LookupAccountSidLocalW\n");

    Sechost = LoadLibraryW(L"sechost.dll");
    ok(Sechost != NULL, "sechost.dll failed to load, error %lu\n", GetLastError());
    if (!Sechost)
        return;

    pLookupAccountSidLocalW = (PFN_LOOKUPACCOUNTSIDLOCALW)GetProcAddress(Sechost, "LookupAccountSidLocalW");
    ok(pLookupAccountSidLocalW != NULL, "sechost does not export LookupAccountSidLocalW\n");
    if (pLookupAccountSidLocalW)
    {
        TestLocalLookup(pLookupAccountSidLocalW, L"S-1-5-18");
        TestLocalLookup(pLookupAccountSidLocalW, L"S-1-15-2-1");
        TestLocalLookup(pLookupAccountSidLocalW, L"S-1-1-0");
    }
    FreeLibrary(Sechost);
}

static BOOL
IsCallerLocalSystem(VOID)
{
    UCHAR Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    HANDLE Token;
    DWORD Length;
    BOOL Result = FALSE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length))
            Result = IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, WinLocalSystemSid);
        CloseHandle(Token);
    }
    return Result;
}

static VOID
TestLocalSystemUse(VOID)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain), cbSid;
    SID_NAME_USE Use = SidTypeUnknown;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    PSID Sid = NULL;
    BOOL CallerIsSystem = IsCallerLocalSystem();
    BOOL Ret;

    ok(ConvertStringSidToSidW(L"S-1-5-18", &Sid), "ConvertStringSidToSidW failed: %lu\n", GetLastError());
    if (!Sid)
        return;

    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "S-1-5-18: lookup failed with error %lu\n", GetLastError());
    if (Ret)
    {
        ok(!wcscmp(Name, L"SYSTEM"), "S-1-5-18: name is %s\n", wine_dbgstr_w(Name));
        ok(!wcscmp(Domain, L"NT AUTHORITY"), "S-1-5-18: domain is %s\n", wine_dbgstr_w(Domain));
        ok(Use == (CallerIsSystem ? SidTypeUser : SidTypeWellKnownGroup), "S-1-5-18: use is %d for a %s caller\n",
           Use, CallerIsSystem ? "SYSTEM" : "non-SYSTEM");
    }
    LocalFree(Sid);

    cbSid = sizeof(SidBuffer);
    cchDomain = ARRAYSIZE(Domain);
    Use = SidTypeUnknown;
    Ret = LookupAccountNameW(NULL, L"SYSTEM", SidBuffer, &cbSid, Domain, &cchDomain, &Use);
    ok(Ret, "SYSTEM: lookup failed with error %lu\n", GetLastError());
    if (Ret)
    {
        ok(IsWellKnownSid(SidBuffer, WinLocalSystemSid), "SYSTEM: wrong SID\n");
        ok(Use == SidTypeWellKnownGroup, "SYSTEM: use is %d\n", Use);
    }
}

/* Windows 11 client editions have the performance aliases of the builtin domain too */
static VOID
TestBuiltinAlias(PCWSTR SidString)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use = SidTypeUnknown;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed: %lu\n",
       wine_dbgstr_w(SidString), GetLastError());
    if (!Sid)
        return;

    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "%s: lookup failed with error %lu\n", wine_dbgstr_w(SidString), GetLastError());
    if (Ret)
    {
        ok(Name[0] != UNICODE_NULL, "%s: no name\n", wine_dbgstr_w(SidString));
        ok(!wcscmp(Domain, L"BUILTIN"), "%s: domain is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Domain));
        ok(Use == SidTypeAlias, "%s: use is %d\n", wine_dbgstr_w(SidString), Use);
    }
    LocalFree(Sid);
}

/* Well-known SIDs of the NT Authority must report the "NT AUTHORITY" domain,
 * not the machine name (whoami parity for SYSTEM / LOCAL SERVICE / ...). */
static VOID
TestNtAuthorityDomain(PCWSTR SidString, PCWSTR ExpectedName)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use = SidTypeUnknown;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed: %lu\n",
       wine_dbgstr_w(SidString), GetLastError());
    if (!Sid)
        return;

    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "%s: lookup failed with error %lu\n", wine_dbgstr_w(SidString), GetLastError());
    if (Ret)
    {
        ok(!wcscmp(Name, ExpectedName), "%s: name is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Name));
        ok(!wcscmp(Domain, L"NT AUTHORITY"), "%s: domain is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Domain));
    }
    LocalFree(Sid);
}

/* The domain comes from the name's own referenced-domain entry, and is empty when it has none */
static void
TestDomainOf(PCWSTR SidString, PCWSTR ExpectedName, PCWSTR ExpectedDomain)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed\n", wine_dbgstr_w(SidString));
    if (!Sid)
        return;

    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "%s: lookup failed with error %lu\n", wine_dbgstr_w(SidString), GetLastError());
    if (Ret)
    {
        ok(!wcscmp(Name, ExpectedName), "%s: name is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Name));
        ok(!wcscmp(Domain, ExpectedDomain), "%s: domain is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Domain));
        ok(cchDomain == wcslen(ExpectedDomain), "%s: domain length %lu\n", wine_dbgstr_w(SidString), cchDomain);
    }

    /* Asking for the sizes reports the domain of the same entry */
    cchName = 0;
    cchDomain = 0;
    SetLastError(0xdeadbeef);
    Ret = LookupAccountSidW(NULL, Sid, NULL, &cchName, NULL, &cchDomain, &Use);
    ok(!Ret && GetLastError() == ERROR_INSUFFICIENT_BUFFER, "%s: size query %d/%lu\n",
       wine_dbgstr_w(SidString), Ret, GetLastError());
    ok(cchName == wcslen(ExpectedName) + 1, "%s: name size %lu\n", wine_dbgstr_w(SidString), cchName);
    ok(cchDomain == wcslen(ExpectedDomain) + 1, "%s: domain size %lu\n", wine_dbgstr_w(SidString), cchDomain);

    LocalFree(Sid);
}

/* NT SERVICE\name: the SID is S-1-5-80 plus the SHA-1 of the upper-case service name */
static void
TestServiceSid(PCWSTR SidString, PCWSTR ExpectedName, SID_NAME_USE ExpectedUse)
{
    WCHAR Name[256], Domain[256];
    DWORD cchName = ARRAYSIZE(Name), cchDomain = ARRAYSIZE(Domain);
    SID_NAME_USE Use = SidTypeUnknown;
    PSID Sid = NULL;
    BOOL Ret;

    ok(ConvertStringSidToSidW(SidString, &Sid), "%s: ConvertStringSidToSidW failed\n", wine_dbgstr_w(SidString));
    if (!Sid)
        return;
    Ret = LookupAccountSidW(NULL, Sid, Name, &cchName, Domain, &cchDomain, &Use);
    ok(Ret, "%s: lookup failed with error %lu\n", wine_dbgstr_w(SidString), GetLastError());
    if (Ret)
    {
        ok(!_wcsicmp(Name, ExpectedName), "%s: name is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Name));
        ok(!wcscmp(Domain, L"NT SERVICE"), "%s: domain is %s\n", wine_dbgstr_w(SidString), wine_dbgstr_w(Domain));
        ok(Use == ExpectedUse, "%s: use is %d\n", wine_dbgstr_w(SidString), Use);
    }
    LocalFree(Sid);
}

START_TEST(LookupAccountSid)
{
    ULONG i;

    TestDomainOf(L"S-1-1-0", L"Everyone", L"");
    TestDomainOf(L"S-1-3-0", L"CREATOR OWNER", L"");
    TestDomainOf(L"S-1-5-18", L"SYSTEM", L"NT AUTHORITY");
    TestDomainOf(L"S-1-5-32-544", L"Administrators", L"BUILTIN");
    TestDomainOf(L"S-1-16-4096", L"Low Mandatory Level", L"Mandatory Label");
    TestDomainOf(L"S-1-16-12288", L"High Mandatory Level", L"Mandatory Label");
    TestDomainOf(L"S-1-15-2-1", L"ALL APPLICATION PACKAGES", L"APPLICATION PACKAGE AUTHORITY");

    TestServiceSid(L"S-1-5-80-880578595-1860270145-482643319-2788375705-1540778122", L"EventLog",
                   SidTypeWellKnownGroup);
    TestServiceSid(L"S-1-5-80-0", L"ALL SERVICES", SidTypeWellKnownGroup);
    TestServiceSid(L"S-1-5-80", L"NT SERVICE", SidTypeDomain);
    TestUnmappedSid(L"S-1-5-80-1-2-3-4-5");

    for (i = 0; i < ARRAYSIZE(Tests); i++)
        TestSid(&Tests[i]);
    for (i = 0; i < ARRAYSIZE(UnmappedSids); i++)
        TestUnmappedSid(UnmappedSids[i]);
    TestLookupAccountSidLocal();
    TestLocalSystemUse();
    TestNtAuthorityDomain(L"S-1-5-19", L"LOCAL SERVICE");
    TestNtAuthorityDomain(L"S-1-5-20", L"NETWORK SERVICE");
    TestNtAuthorityDomain(L"S-1-5-11", L"Authenticated Users");
    TestNtAuthorityDomain(L"S-1-5-2", L"NETWORK");
    TestNtAuthorityDomain(L"S-1-5-4", L"INTERACTIVE");
    TestNtAuthorityDomain(L"S-1-5-6", L"SERVICE");
    TestBuiltinAlias(L"S-1-5-32-558");
    TestBuiltinAlias(L"S-1-5-32-559");
}
