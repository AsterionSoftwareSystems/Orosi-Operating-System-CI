/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Event log channel rights: who may read, clear and write the Security log, who may clear the others
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

/* A token like a standard user's: privileges removed, Administrators deny-only */
static HANDLE
CreateFilteredToken(VOID)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    SID_AND_ATTRIBUTES Deny = { 0 };
    HANDLE hProcessToken = NULL, hFiltered = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &hProcessToken))
        return NULL;
    if (AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                 0, 0, 0, 0, 0, 0, &Deny.Sid))
    {
        if (!CreateRestrictedToken(hProcessToken, DISABLE_MAX_PRIVILEGE, 1, &Deny, 0, NULL, 0, NULL, &hFiltered))
            hFiltered = NULL;
        FreeSid(Deny.Sid);
    }
    CloseHandle(hProcessToken);
    return hFiltered;
}

/* Whether this process is an enabled member of a BUILTIN alias */
static BOOL
InAlias(DWORD Rid)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    PSID Sid;
    BOOL Member = FALSE;

    if (AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, Rid, 0, 0, 0, 0, 0, 0, &Sid))
    {
        if (!CheckTokenMembership(NULL, Sid, &Member))
            Member = FALSE;
        FreeSid(Sid);
    }
    return Member;
}

/* Whether this process's token holds a privilege at all (enabled or not) */
static BOOL
TokenHoldsPrivilege(LPCWSTR Name)
{
    HANDLE hToken;
    BYTE Buffer[2048];
    PTOKEN_PRIVILEGES Privileges = (PTOKEN_PRIVILEGES)Buffer;
    DWORD Size, i;
    LUID Luid;
    BOOL Held = FALSE;

    if (!LookupPrivilegeValueW(NULL, Name, &Luid) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        return FALSE;
    }
    if (GetTokenInformation(hToken, TokenPrivileges, Buffer, sizeof(Buffer), &Size))
    {
        for (i = 0; i < Privileges->PrivilegeCount; i++)
        {
            Held |= Privileges->Privileges[i].Luid.LowPart == Luid.LowPart &&
                    Privileges->Privileges[i].Luid.HighPart == Luid.HighPart;
        }
    }
    CloseHandle(hToken);
    return Held;
}

static VOID
TestAsAdministrator(VOID)
{
    HANDLE hLog;
    LPCWSTR Strings[1] = { L"forged" };
    BOOL Ret;
    DWORD Error;

    /* Reading Security: Administrators, Event Log Readers or SeSecurityPrivilege, as Win11's channel */
    SetLastError(0xdeadbeef);
    hLog = OpenEventLogW(NULL, L"Security");
    Error = GetLastError();     /* before anything else can overwrite it */
    if (!TokenHoldsPrivilege(L"SeSecurityPrivilege") && !InAlias(DOMAIN_ALIAS_RID_ADMINS) &&
        !InAlias(DOMAIN_ALIAS_RID_EVENT_LOG_READERS_GROUP))
    {
        trace("This token has no read right on Security (not elevated)\n");
        ok(hLog == NULL, "OpenEventLogW(Security) succeeded without a read right\n");
        ok(Error == ERROR_PRIVILEGE_NOT_HELD, "OpenEventLogW error %lu, expected ERROR_PRIVILEGE_NOT_HELD\n", Error);
        if (hLog != NULL)
            CloseEventLog(hLog);
        return;
    }
    ok(hLog != NULL, "OpenEventLogW(Security) with a read right failed: %lu\n", Error);
    if (hLog == NULL)
        return;

    /* ...but an administrator is not LSA: writing through that handle is refused */
    SetLastError(0xdeadbeef);
    Ret = ReportEventW(hLog, EVENTLOG_AUDIT_SUCCESS, 0, 4663, NULL, 1, 0, Strings, NULL);
    ok(!Ret, "ReportEventW into Security through a read handle succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "ReportEventW error %lu, expected ERROR_ACCESS_DENIED\n", GetLastError());
    CloseEventLog(hLog);

    /* Registering the Security source is LSA's alone */
    SetLastError(0xdeadbeef);
    hLog = RegisterEventSourceW(NULL, L"Security");
    ok(hLog == NULL, "RegisterEventSourceW(Security) as administrator succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "RegisterEventSourceW error %lu, expected ERROR_ACCESS_DENIED\n", GetLastError());
    if (hLog != NULL)
        DeregisterEventSource(hLog);
}

/* A backup written while clearing belongs to the caller, as a plain backup does (clears Application) */
static VOID
TestClearBackupOwner(VOID)
{
    WCHAR Path[MAX_PATH];
    BYTE OwnerBuffer[sizeof(TOKEN_OWNER) + SECURITY_MAX_SID_SIZE], Sd[512];
    PSID FileOwner = NULL, SystemSid = NULL;
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    HANDLE hToken, hLog;
    DWORD Size, Length;
    BOOL Defaulted;

    if (!InAlias(DOMAIN_ALIAS_RID_ADMINS))
    {
        skip("Not an elevated administrator\n");
        return;
    }
    Length = GetTempPathW(MAX_PATH - 16, Path);
    if (Length == 0 || Length >= MAX_PATH - 16)
    {
        skip("No temporary directory\n");
        return;
    }
    StringCchCatW(Path, MAX_PATH, L"evlsec.evt");
    DeleteFileW(Path);

    hLog = OpenEventLogW(NULL, L"Application");
    ok(hLog != NULL, "OpenEventLogW(Application) failed: %lu\n", GetLastError());
    if (hLog == NULL)
        return;
    ok(ClearEventLogW(hLog, Path), "ClearEventLogW(Application, backup) as administrator failed: %lu\n", GetLastError());
    CloseEventLog(hLog);

    if (!GetFileSecurityW(Path, OWNER_SECURITY_INFORMATION, (PSECURITY_DESCRIPTOR)Sd, sizeof(Sd), &Size) ||
        !GetSecurityDescriptorOwner((PSECURITY_DESCRIPTOR)Sd, &FileOwner, &Defaulted) || FileOwner == NULL)
    {
        ok(0, "Cannot read the backup file's owner: %lu\n", GetLastError());
        DeleteFileW(Path);
        return;
    }
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        if (GetTokenInformation(hToken, TokenOwner, OwnerBuffer, sizeof(OwnerBuffer), &Size))
        {
            ok(EqualSid(FileOwner, ((PTOKEN_OWNER)OwnerBuffer)->Owner),
               "The backup file is not owned by the caller's default owner\n");
        }
        CloseHandle(hToken);
    }
    if (AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &SystemSid))
    {
        ok(!EqualSid(FileOwner, SystemSid), "The backup file is owned by LocalSystem\n");
        FreeSid(SystemSid);
    }
    DeleteFileW(Path);
}

static VOID
TestAsFilteredUser(VOID)
{
    HANDLE hToken, hLog;

    hToken = CreateFilteredToken();
    ok(hToken != NULL, "CreateRestrictedToken failed: %lu\n", GetLastError());
    if (hToken == NULL)
        return;
    if (!ImpersonateLoggedOnUser(hToken))
    {
        skip("ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
        CloseHandle(hToken);
        return;
    }

    /* Without a read right the audit trail cannot be read */
    SetLastError(0xdeadbeef);
    hLog = OpenEventLogW(NULL, L"Security");
    ok(hLog == NULL, "OpenEventLogW(Security) without a read right succeeded\n");
    ok(GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "OpenEventLogW error %lu, expected ERROR_PRIVILEGE_NOT_HELD\n",
       GetLastError());
    if (hLog != NULL)
        CloseEventLog(hLog);

    /* ...nor written */
    SetLastError(0xdeadbeef);
    hLog = RegisterEventSourceW(NULL, L"Security");
    ok(hLog == NULL, "RegisterEventSourceW(Security) as a standard user succeeded\n");
    ok(GetLastError() == ERROR_ACCESS_DENIED, "RegisterEventSourceW error %lu, expected ERROR_ACCESS_DENIED\n",
       GetLastError());
    if (hLog != NULL)
        DeregisterEventSource(hLog);

    /* Application stays readable by everyone, but only Administrators and LocalSystem clear it */
    hLog = OpenEventLogW(NULL, L"Application");
    ok(hLog != NULL, "OpenEventLogW(Application) as a standard user failed: %lu\n", GetLastError());
    if (hLog != NULL)
    {
        SetLastError(0xdeadbeef);
        ok(!ClearEventLogW(hLog, NULL), "ClearEventLogW(Application) as a standard user succeeded\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "ClearEventLogW error %lu, expected ERROR_ACCESS_DENIED\n",
           GetLastError());
        CloseEventLog(hLog);
    }

    RevertToSelf();
    CloseHandle(hToken);
}

START_TEST(EventLogSecurity)
{
    TestAsAdministrator();
    TestClearBackupOwner();
    TestAsFilteredUser();
}
