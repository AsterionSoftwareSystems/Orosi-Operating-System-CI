/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test the samlib account enumeration functions
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Expectations measured on Windows 11 26100.9974:
 * - entries and names come back in one block: the names follow the entries;
 * - a non-zero UserAccountControl returns the users that have at least one
 *   of its bits, and filtered-out users still advance the context;
 * - a preferred length that is too small still returns one entry, with
 *   STATUS_MORE_ENTRIES;
 * - an empty result is STATUS_SUCCESS with a count of 0;
 * - NetUserEnum passes its FILTER_* bits on as these account types, ignores
 *   other bits, and 0 returns every user.
 */

#include <apitest.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <wchar.h>
#include <lmcons.h>
#include <lmaccess.h>
#include <lmapibuf.h>
#include <lmerr.h>

typedef LONG SAMT_STATUS;

#define SAMT_SUCCESS            ((SAMT_STATUS)0x00000000)
#define SAMT_MORE_ENTRIES       ((SAMT_STATUS)0x00000105)

typedef struct _SAMT_STRING
{
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} SAMT_STRING, *PSAMT_STRING;

typedef struct _SAMT_RID_ENUMERATION
{
    ULONG RelativeId;
    SAMT_STRING Name;
} SAMT_RID_ENUMERATION, *PSAMT_RID_ENUMERATION;

#define SAMT_SERVER_ACCESS      0x30    /* SAM_SERVER_ENUMERATE_DOMAINS | SAM_SERVER_LOOKUP_DOMAIN */
#define SAMT_DOMAIN_LIST        0x100   /* DOMAIN_LIST_ACCOUNTS */
#define SAMT_DISABLED           0x1     /* USER_ACCOUNT_DISABLED */
#define SAMT_NORMAL             0x10    /* USER_NORMAL_ACCOUNT */
#define SAMT_INTERDOMAIN        0x40    /* USER_INTERDOMAIN_TRUST_ACCOUNT */
#define SAMT_WORKSTATION        0x80    /* USER_WORKSTATION_TRUST_ACCOUNT */
#define SAMT_SERVER             0x100   /* USER_SERVER_TRUST_ACCOUNT */
#define SAMT_ALL                0xFFFFFFFF

static SAMT_STATUS (WINAPI *pSamConnect)(PSAMT_STRING, PHANDLE, ACCESS_MASK, PVOID);
static SAMT_STATUS (WINAPI *pSamCloseHandle)(HANDLE);
static SAMT_STATUS (WINAPI *pSamFreeMemory)(PVOID);
static SAMT_STATUS (WINAPI *pSamEnumerateDomainsInSamServer)(HANDLE, PULONG, PVOID *, ULONG, PULONG);
static SAMT_STATUS (WINAPI *pSamLookupDomainInSamServer)(HANDLE, PSAMT_STRING, PSID *);
static SAMT_STATUS (WINAPI *pSamOpenDomain)(HANDLE, ACCESS_MASK, PSID, PHANDLE);
static SAMT_STATUS (WINAPI *pSamEnumerateUsersInDomain)(HANDLE, PULONG, ULONG, PVOID *, ULONG, PULONG);
static SAMT_STATUS (WINAPI *pSamEnumerateGroupsInDomain)(HANDLE, PULONG, PVOID *, ULONG, PULONG);
static SAMT_STATUS (WINAPI *pSamEnumerateAliasesInDomain)(HANDLE, PULONG, PVOID *, ULONG, PULONG);

/* Every name is set and lies after the entries, inside the same block */
static
VOID
CheckNames(
    _In_ PCSTR What,
    _In_ PSAMT_RID_ENUMERATION Entries,
    _In_ ULONG Count)
{
    PUCHAR NamesStart = (PUCHAR)&Entries[Count];
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        PSAMT_STRING Name = &Entries[i].Name;

        ok(Name->Buffer != NULL, "%s %lu (RID %lu): NULL name buffer\n", What, i, Entries[i].RelativeId);
        if (Name->Buffer == NULL)
            continue;
        ok(Name->Length != 0 && (Name->Length % sizeof(WCHAR)) == 0,
           "%s %lu: name length %u\n", What, i, Name->Length);
        ok(Name->MaximumLength >= Name->Length,
           "%s %lu: maximum length %u < length %u\n", What, i, Name->MaximumLength, Name->Length);
        ok((PUCHAR)Name->Buffer >= NamesStart,
           "%s %lu: name %p is not after the entries (%p)\n", What, i, Name->Buffer, NamesStart);
    }
}

static
BOOL
HasRid(
    _In_ PSAMT_RID_ENUMERATION Entries,
    _In_ ULONG Count,
    _In_ ULONG Rid)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (Entries[i].RelativeId == Rid)
            return TRUE;
    }
    return FALSE;
}

static
SAMT_STATUS
EnumUsers(
    _In_ HANDLE Domain,
    _In_ ULONG Filter,
    _In_ ULONG PreferredLength,
    _Out_ PSAMT_RID_ENUMERATION *Entries,
    _Out_ PULONG Count,
    _Out_ PULONG Context)
{
    *Context = 0;
    *Entries = NULL;
    *Count = 0;
    return pSamEnumerateUsersInDomain(Domain, Context, Filter, (PVOID *)Entries, PreferredLength, Count);
}

static
HANDLE
OpenDomain(
    _In_ HANDLE Server,
    _In_ PSAMT_STRING Name)
{
    PSID Sid = NULL;
    HANDLE Domain = NULL;
    SAMT_STATUS Status;

    Status = pSamLookupDomainInSamServer(Server, Name, &Sid);
    ok(Status == SAMT_SUCCESS, "SamLookupDomainInSamServer(%.*ls): 0x%08lx\n",
       Name->Length / (int)sizeof(WCHAR), Name->Buffer, Status);
    if (Status != SAMT_SUCCESS)
        return NULL;

    Status = pSamOpenDomain(Server, SAMT_DOMAIN_LIST, Sid, &Domain);
    ok(Status == SAMT_SUCCESS, "SamOpenDomain: 0x%08lx\n", Status);
    pSamFreeMemory(Sid);
    return (Status == SAMT_SUCCESS) ? Domain : NULL;
}

static
VOID
TestAccountDomain(
    _In_ HANDLE Domain)
{
    PSAMT_RID_ENUMERATION Entries, Filtered;
    ULONG Count, Context, FilteredCount, FilteredContext;
    SAMT_STATUS Status;

    /* No filter: every user, with names */
    Status = EnumUsers(Domain, 0, SAMT_ALL, &Entries, &Count, &Context);
    ok(Status == SAMT_SUCCESS, "users: 0x%08lx\n", Status);
    if (Status != SAMT_SUCCESS)
        return;
    ok(Count >= 2, "users: count %lu\n", Count);
    ok(Context == Count, "users: context %lu, count %lu\n", Context, Count);
    CheckNames("user", Entries, Count);
    ok(HasRid(Entries, Count, DOMAIN_USER_RID_ADMIN), "users: no Administrator (500)\n");
    ok(HasRid(Entries, Count, DOMAIN_USER_RID_GUEST), "users: no Guest (501)\n");

    /* Any bit of the filter matches */
    Status = EnumUsers(Domain, SAMT_NORMAL, SAMT_ALL, &Filtered, &FilteredCount, &FilteredContext);
    ok(Status == SAMT_SUCCESS && FilteredCount == Count,
       "normal accounts: 0x%08lx, count %lu of %lu\n", Status, FilteredCount, Count);
    if (Filtered) pSamFreeMemory(Filtered);

    Status = EnumUsers(Domain, SAMT_NORMAL | SAMT_INTERDOMAIN, SAMT_ALL, &Filtered, &FilteredCount, &FilteredContext);
    ok(Status == SAMT_SUCCESS && FilteredCount == Count,
       "normal or interdomain: 0x%08lx, count %lu of %lu\n", Status, FilteredCount, Count);
    if (Filtered) pSamFreeMemory(Filtered);

    /* No trust accounts on a workstation; the context still covers every user */
    Status = EnumUsers(Domain, SAMT_INTERDOMAIN | SAMT_WORKSTATION | SAMT_SERVER, SAMT_ALL,
                       &Filtered, &FilteredCount, &FilteredContext);
    ok(Status == SAMT_SUCCESS, "trust accounts: 0x%08lx\n", Status);
    ok(FilteredCount == 0, "trust accounts: count %lu\n", FilteredCount);
    ok(FilteredContext == Context, "trust accounts: context %lu, expected %lu\n", FilteredContext, Context);
    if (Filtered) pSamFreeMemory(Filtered);

    /* Guest is disabled by default */
    Status = EnumUsers(Domain, SAMT_DISABLED, SAMT_ALL, &Filtered, &FilteredCount, &FilteredContext);
    ok(Status == SAMT_SUCCESS, "disabled: 0x%08lx\n", Status);
    ok(FilteredCount < Count, "disabled: count %lu of %lu\n", FilteredCount, Count);
    if (Status == SAMT_SUCCESS && Filtered != NULL)
    {
        CheckNames("disabled user", Filtered, FilteredCount);
        ok(HasRid(Filtered, FilteredCount, DOMAIN_USER_RID_GUEST), "disabled: no Guest (501)\n");
        pSamFreeMemory(Filtered);
    }

    /* A tiny preferred length still returns one entry */
    Status = EnumUsers(Domain, 0, 1, &Filtered, &FilteredCount, &FilteredContext);
    ok(Status == SAMT_MORE_ENTRIES, "preferred length 1: 0x%08lx\n", Status);
    ok(FilteredCount == 1, "preferred length 1: count %lu\n", FilteredCount);
    ok(FilteredContext == 1, "preferred length 1: context %lu\n", FilteredContext);
    if (Filtered != NULL)
    {
        CheckNames("first user", Filtered, FilteredCount);
        pSamFreeMemory(Filtered);
    }

    pSamFreeMemory(Entries);

    /* Groups: the None / Domain Users group */
    Context = 0;
    Entries = NULL;
    Status = pSamEnumerateGroupsInDomain(Domain, &Context, (PVOID *)&Entries, SAMT_ALL, &Count);
    ok(Status == SAMT_SUCCESS, "groups: 0x%08lx\n", Status);
    if (Status == SAMT_SUCCESS && Entries != NULL)
    {
        CheckNames("group", Entries, Count);
        ok(HasRid(Entries, Count, DOMAIN_GROUP_RID_USERS), "groups: no RID 513\n");
        pSamFreeMemory(Entries);
    }
}

static
VOID
TestBuiltinDomain(
    _In_ HANDLE Domain)
{
    PSAMT_RID_ENUMERATION Entries;
    ULONG Count, Context;
    SAMT_STATUS Status;

    /* No users: success, nothing returned */
    Status = EnumUsers(Domain, 0, SAMT_ALL, &Entries, &Count, &Context);
    ok(Status == SAMT_SUCCESS, "builtin users: 0x%08lx\n", Status);
    ok(Count == 0, "builtin users: count %lu\n", Count);
    ok(Context == 0, "builtin users: context %lu\n", Context);
    if (Entries != NULL)
        pSamFreeMemory(Entries);

    Context = 0;
    Entries = NULL;
    Status = pSamEnumerateAliasesInDomain(Domain, &Context, (PVOID *)&Entries, SAMT_ALL, &Count);
    ok(Status == SAMT_SUCCESS, "builtin aliases: 0x%08lx\n", Status);
    if (Status == SAMT_SUCCESS && Entries != NULL)
    {
        ok(Count >= 2, "builtin aliases: count %lu\n", Count);
        CheckNames("alias", Entries, Count);
        ok(HasRid(Entries, Count, DOMAIN_ALIAS_RID_ADMINS), "builtin aliases: no Administrators (544)\n");
        ok(HasRid(Entries, Count, DOMAIN_ALIAS_RID_USERS), "builtin aliases: no Users (545)\n");
        pSamFreeMemory(Entries);
    }
}

static
DWORD
CountNetUsers(
    _In_ DWORD Filter)
{
    LPBYTE Buffer = NULL;
    DWORD Read = 0, Total = 0;
    NET_API_STATUS Status;

    Status = NetUserEnum(NULL, 0, Filter, &Buffer, MAX_PREFERRED_LENGTH, &Read, &Total, NULL);
    ok(Status == NERR_Success, "NetUserEnum(filter 0x%lx): %lu\n", Filter, Status);
    if (Buffer != NULL)
        NetApiBufferFree(Buffer);
    return (Status == NERR_Success) ? Read : (DWORD)-1;
}

static
VOID
TestNetUserEnumFilter(VOID)
{
    DWORD All = CountNetUsers(0);

    ok(All >= 2 && All != (DWORD)-1, "NetUserEnum: %lu users\n", All);
    ok(CountNetUsers(FILTER_NORMAL_ACCOUNT) == All, "FILTER_NORMAL_ACCOUNT does not return every user\n");
    ok(CountNetUsers(FILTER_NORMAL_ACCOUNT | FILTER_SERVER_TRUST_ACCOUNT) == All, "any filter bit must match\n");
    ok(CountNetUsers(FILTER_WORKSTATION_TRUST_ACCOUNT) == 0, "workstation trust accounts listed\n");
    ok(CountNetUsers(FILTER_TEMP_DUPLICATE_ACCOUNT) == 0, "temporary duplicate accounts listed\n");
    ok(CountNetUsers(0x4) == All, "an unknown filter bit must be ignored\n");
}

START_TEST(SamEnumerate)
{
    HMODULE Samlib;
    HANDLE Server = NULL;
    PSAMT_RID_ENUMERATION Domains = NULL;
    ULONG Count = 0, Context = 0, i;
    SAMT_STATUS Status;

    Samlib = LoadLibraryW(L"samlib.dll");
    if (Samlib == NULL)
    {
        skip("samlib.dll not found\n");
        return;
    }

#define GET(Name) p##Name = (void *)GetProcAddress(Samlib, #Name); ok(p##Name != NULL, #Name " missing\n")
    GET(SamConnect);
    GET(SamCloseHandle);
    GET(SamFreeMemory);
    GET(SamEnumerateDomainsInSamServer);
    GET(SamLookupDomainInSamServer);
    GET(SamOpenDomain);
    GET(SamEnumerateUsersInDomain);
    GET(SamEnumerateGroupsInDomain);
    GET(SamEnumerateAliasesInDomain);
#undef GET
    if (!pSamConnect || !pSamCloseHandle || !pSamFreeMemory || !pSamEnumerateDomainsInSamServer ||
        !pSamLookupDomainInSamServer || !pSamOpenDomain || !pSamEnumerateUsersInDomain ||
        !pSamEnumerateGroupsInDomain || !pSamEnumerateAliasesInDomain)
    {
        FreeLibrary(Samlib);
        return;
    }

    Status = pSamConnect(NULL, &Server, SAMT_SERVER_ACCESS, NULL);
    ok(Status == SAMT_SUCCESS, "SamConnect: 0x%08lx\n", Status);
    if (Status != SAMT_SUCCESS)
    {
        FreeLibrary(Samlib);
        return;
    }

    /* The account domain and Builtin */
    Status = pSamEnumerateDomainsInSamServer(Server, &Context, (PVOID *)&Domains, SAMT_ALL, &Count);
    ok(Status == SAMT_SUCCESS, "domains: 0x%08lx\n", Status);
    ok(Count == 2, "domains: count %lu\n", Count);
    if (Status == SAMT_SUCCESS && Domains != NULL)
    {
        CheckNames("domain", Domains, Count);
        for (i = 0; i < Count; i++)
        {
            HANDLE Domain;
            BOOL Builtin;

            if (Domains[i].Name.Buffer == NULL)
                continue;

            Builtin = (Domains[i].Name.Length == 7 * sizeof(WCHAR) &&
                       !_wcsnicmp(Domains[i].Name.Buffer, L"Builtin", 7));
            Domain = OpenDomain(Server, &Domains[i].Name);
            if (Domain == NULL)
                continue;

            if (Builtin)
                TestBuiltinDomain(Domain);
            else
                TestAccountDomain(Domain);

            pSamCloseHandle(Domain);
        }
        pSamFreeMemory(Domains);
    }

    pSamCloseHandle(Server);
    FreeLibrary(Samlib);

    TestNetUserEnumFilter();
}
