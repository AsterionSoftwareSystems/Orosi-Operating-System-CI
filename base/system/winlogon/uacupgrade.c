/*
 * PROJECT:     LiberNT winlogon
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     UAC default on an upgraded system: turned on only when an enabled
 *              administrator other than RID 500 exists (UAC DESIGN L9 upgrade rule).
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "winlogon.h"
#include <ntsecapi.h>
#include <ntsam.h>

#define UAC_SETUP_KEY       L"SYSTEM\\Setup"
#define UAC_PENDING_VALUE   L"OrosiUacUpgradePending"
#define UAC_DEFERRED_VALUE  L"OrosiUacUpgradeDeferred"
#define UAC_POLICY_KEY      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System"
#define UAC_SESSION_KEY     L"SYSTEM\\CurrentControlSet\\Control\\Session Manager"
#define UAC_SAM_WAIT_MS     60000
#define UAC_SAM_RETRY_MS    500

typedef enum _UAC_ADMIN_RESULT
{
    UacAdminFound,
    UacAdminNone,
    UacAdminUnknown
} UAC_ADMIN_RESULT;

static BOOL
UacReadDword(
    _In_ PCWSTR Key,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value);

    return RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_REG_DWORD, NULL, Value, &Size) == ERROR_SUCCESS;
}

static BOOL
UacWriteDword(
    _In_ PCWSTR Key,
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, Key, Name, REG_DWORD, &Value, sizeof(Value)) == ERROR_SUCCESS;
}

/* SAM starts after the LSA readiness event, so the first connect may come too early. */
static NTSTATUS
UacConnectSam(
    _Out_ PSAM_HANDLE Server)
{
    ULONG Waited = 0;
    NTSTATUS Status;

    for (;;)
    {
        Status = SamConnect(NULL, Server, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, NULL);
        if (NT_SUCCESS(Status) || Waited >= UAC_SAM_WAIT_MS)
            return Status;
        Sleep(UAC_SAM_RETRY_MS);
        Waited += UAC_SAM_RETRY_MS;
    }
}

/* A direct user of this machine's account domain: the domain SID plus one RID. */
static BOOL
UacIsAccountDomainUser(
    _In_ PSID Member,
    _In_ PSID Domain,
    _In_ ULONG Count)
{
    ULONG j;

    if (*RtlSubAuthorityCountSid(Member) != Count + 1 ||
        RtlCompareMemory(RtlIdentifierAuthoritySid(Member), RtlIdentifierAuthoritySid(Domain),
                         sizeof(SID_IDENTIFIER_AUTHORITY)) != sizeof(SID_IDENTIFIER_AUTHORITY))
    {
        return FALSE;
    }
    for (j = 0; j < Count; j++)
    {
        if (*RtlSubAuthoritySid(Member, j) != *RtlSubAuthoritySid(Domain, j))
            return FALSE;
    }
    return TRUE;
}

/* A member of BUILTIN\Administrators from the account domain, not RID 500, not disabled.
 * Anything SAM cannot describe does not count; a failed enumeration is Unknown. */
static UAC_ADMIN_RESULT
UacFindUsableAdmin(VOID)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD ComputerChars = ARRAYSIZE(Computer);
    UNICODE_STRING DomainName;
    SAM_HANDLE Server = NULL, Builtin = NULL, Account = NULL, Alias = NULL, User;
    PSID BuiltinSid = NULL, AccountSid = NULL, *Members = NULL;
    PUSER_CONTROL_INFORMATION Control;
    UAC_ADMIN_RESULT Result = UacAdminUnknown;
    ULONG MemberCount = 0, i, Count, Rid;

    if (!GetComputerNameW(Computer, &ComputerChars))
        return UacAdminUnknown;
    RtlInitUnicodeString(&DomainName, Computer);
    if (!NT_SUCCESS(UacConnectSam(&Server)))
        return UacAdminUnknown;
    if (!AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_BUILTIN_DOMAIN_RID, 0, 0, 0, 0, 0, 0, 0, &BuiltinSid))
        goto done;
    if (!NT_SUCCESS(SamOpenDomain(Server, DOMAIN_LOOKUP, BuiltinSid, &Builtin)) ||
        !NT_SUCCESS(SamOpenAlias(Builtin, ALIAS_LIST_MEMBERS, DOMAIN_ALIAS_RID_ADMINS, &Alias)) ||
        !NT_SUCCESS(SamLookupDomainInSamServer(Server, &DomainName, &AccountSid)) ||
        !NT_SUCCESS(SamOpenDomain(Server, DOMAIN_LOOKUP, AccountSid, &Account)) ||
        !NT_SUCCESS(SamGetMembersInAlias(Alias, &Members, &MemberCount)))
    {
        goto done;
    }

    Result = UacAdminNone;
    Count = *RtlSubAuthorityCountSid(AccountSid);
    for (i = 0; i < MemberCount && Result != UacAdminFound; i++)
    {
        if (!UacIsAccountDomainUser(Members[i], AccountSid, Count))
            continue;
        Rid = *RtlSubAuthoritySid(Members[i], Count);
        if (Rid == DOMAIN_USER_RID_ADMIN)
            continue;
        if (!NT_SUCCESS(SamOpenUser(Account, USER_READ_ACCOUNT, Rid, &User)))
            continue;
        Control = NULL;
        if (NT_SUCCESS(SamQueryInformationUser(User, UserControlInformation, (PVOID *)&Control)) && Control &&
            !(Control->UserAccountControl & USER_ACCOUNT_DISABLED))
        {
            Result = UacAdminFound;
        }
        if (Control)
            SamFreeMemory(Control);
        SamCloseHandle(User);
    }

done:
    if (Members)
        SamFreeMemory(Members);
    if (Account)
        SamCloseHandle(Account);
    if (AccountSid)
        SamFreeMemory(AccountSid);
    if (Alias)
        SamCloseHandle(Alias);
    if (Builtin)
        SamCloseHandle(Builtin);
    if (BuiltinSid)
        FreeSid(BuiltinSid);
    SamCloseHandle(Server);
    return Result;
}

/*
 * Setup marks an upgrade (txtsetup.sif HiveInfs.Upgrade). Before the first logon,
 * UAC goes on only when another administrator can still sign in; otherwise it stays
 * off and Settings or OOBE asks. An evaluation SAM cannot answer keeps UAC off and
 * the mark, so the next boot decides.
 */
VOID
WlApplyUacUpgradeRule(VOID)
{
    UAC_ADMIN_RESULT Result;
    DWORD Pending = 0;

    if (!UacReadDword(UAC_SETUP_KEY, UAC_PENDING_VALUE, &Pending) || Pending == 0)
        return;

    Result = UacFindUsableAdmin();
    if (Result == UacAdminFound)
    {
        if (!UacWriteDword(UAC_POLICY_KEY, L"EnableLUA", 1))
        {
            ERR("WL: L9 upgrade: cannot turn UAC on; it stays as installed\n");
            return;
        }
        /* LSA reads EnableLUA per logon, so this boot's first logon is already split. */
        UacWriteDword(UAC_SESSION_KEY, L"EnableLUABoot", 1);
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, UAC_SETUP_KEY, UAC_DEFERRED_VALUE);
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, UAC_SETUP_KEY, UAC_PENDING_VALUE);
        TRACE("WL: L9 upgrade: an administrator other than RID 500 exists; UAC is on\n");
        return;
    }

    /* Fail closed: an absent EnableLUA reads as 1 in LSA, so write the 0 explicitly. */
    UacWriteDword(UAC_POLICY_KEY, L"EnableLUA", 0);
    UacWriteDword(UAC_SESSION_KEY, L"EnableLUABoot", 0);
    if (Result == UacAdminNone)
    {
        UacWriteDword(UAC_SETUP_KEY, UAC_DEFERRED_VALUE, 1);
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, UAC_SETUP_KEY, UAC_PENDING_VALUE);
        ERR("WL: L9 upgrade: no enabled administrator other than RID 500; UAC stays off\n");
    }
    else
    {
        ERR("WL: L9 upgrade: SAM did not answer; UAC stays off until the next boot decides\n");
    }
}
