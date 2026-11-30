/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the LUA token filtering and the UAC linked pair
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <lm.h>
#include <tlhelp32.h>
#include <ntsecapi.h>
#include <ndk/setypes.h>

#ifndef TokenElevationTypeLimited
#define TokenElevationTypeFull    2
#define TokenElevationTypeLimited 3
#endif

static
BOOL
GetTokenDword(HANDLE Token, TOKEN_INFORMATION_CLASS Class, DWORD *Value)
{
    DWORD Size = 0;

    *Value = 0;
    return GetTokenInformation(Token, Class, Value, sizeof(*Value), &Size);
}

static
BOOL
IsLuaPrivilege(const LUID *Luid)
{
    if (Luid->HighPart != 0)
        return FALSE;
    return Luid->LowPart == SE_CHANGE_NOTIFY_PRIVILEGE ||
           Luid->LowPart == SE_SHUTDOWN_PRIVILEGE ||
           Luid->LowPart == SE_UNDOCK_PRIVILEGE ||
           Luid->LowPart == SE_INC_WORKING_SET_PRIVILEGE ||
           Luid->LowPart == SE_TIME_ZONE_PRIVILEGE;
}

/* Child side: runs with the LUA token. Bit mask of failures in the exit code. */
static
DWORD
RunChild(DWORD ParentPid, HANDLE InheritedImpersonation, BOOL ExpectLink)
{
    HANDLE Parent, Token = NULL, ThreadToken = NULL;
    SECURITY_IMPERSONATION_LEVEL Level = SecurityAnonymous;
    DWORD Size, Value, Failures = 0;

    /* Our own pair, seen without SeTcbPrivilege */
    if (ExpectLink && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        TOKEN_LINKED_TOKEN Link = { NULL };
        TOKEN_TYPE Type = TokenPrimary;
        HANDLE Copy = NULL;

        if (!GetTokenDword(Token, TokenElevationType, &Value) || Value != TokenElevationTypeLimited)
            Failures |= 0x2000;
        if (!GetTokenInformation(Token, TokenLinkedToken, &Link, sizeof(Link), &Size) || !Link.LinkedToken)
            Failures |= 0x80;
        else
        {
            if (!GetTokenInformation(Link.LinkedToken, TokenType, &Type, sizeof(Type), &Size) || Type != TokenImpersonation)
                Failures |= 0x200;
            if (!GetTokenInformation(Link.LinkedToken, TokenImpersonationLevel, &Level, sizeof(Level), &Size) ||
                Level != SecurityIdentification)
                Failures |= 0x400;
            if (DuplicateTokenEx(Link.LinkedToken, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Copy))
            {
                Failures |= 0x800;
                CloseHandle(Copy);
            }
            if (SetThreadToken(NULL, Link.LinkedToken))
            {
                if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &ThreadToken))
                {
                    if (!GetTokenInformation(ThreadToken, TokenImpersonationLevel, &Level, sizeof(Level), &Size) ||
                        Level > SecurityIdentification)
                        Failures |= 0x1000;
                    CloseHandle(ThreadToken);
                    ThreadToken = NULL;
                }
                RevertToSelf();
            }
            CloseHandle(Link.LinkedToken);
        }
        CloseHandle(Token);
        Token = NULL;
    }

    if (ParentPid == 0)
        return Failures;

    Parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ParentPid);
    if (!Parent)
        return Failures | 0x100;

    /* Looking at the elevated token is fine, taking it is not */
    if (!OpenProcessToken(Parent, TOKEN_QUERY, &Token))
        Failures |= 0x1;
    else
        CloseHandle(Token);
    if (OpenProcessToken(Parent, TOKEN_DUPLICATE, &Token))
    {
        Failures |= 0x2;
        CloseHandle(Token);
    }
    else if (GetLastError() != ERROR_ACCESS_DENIED)
        Failures |= 0x4;
    if (OpenProcessToken(Parent, TOKEN_IMPERSONATE, &Token))
    {
        Failures |= 0x8;
        CloseHandle(Token);
    }
    CloseHandle(Parent);

    /* An elevated impersonation token handed to us only gives identification */
    if (InheritedImpersonation == NULL)
        return Failures;
    if (!SetThreadToken(NULL, InheritedImpersonation))
        return Failures | 0x10;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &ThreadToken))
        Failures |= 0x20;
    else
    {
        if (!GetTokenInformation(ThreadToken, TokenImpersonationLevel, &Level, sizeof(Level), &Size) ||
            Level != SecurityIdentification)
        {
            Failures |= 0x40;
        }
        CloseHandle(ThreadToken);
    }
    RevertToSelf();
    return Failures;
}

static
void
TestMediumChild(HANDLE Process, HANDLE Lua)
{
    SECURITY_ATTRIBUTES Inheritable = { sizeof(Inheritable), NULL, TRUE };
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Exe[MAX_PATH], CommandLine[MAX_PATH + 64];
    HANDLE Impersonation = NULL;
    DWORD ExitCode = 0xffffffff;
    BOOL Ret;

    if (!GetModuleFileNameW(NULL, Exe, _countof(Exe)))
    {
        skip("GetModuleFileNameW failed: %lu\n", GetLastError());
        return;
    }

    Ret = DuplicateTokenEx(Process, TOKEN_ALL_ACCESS, &Inheritable, SecurityImpersonation,
                           TokenImpersonation, &Impersonation);
    ok(Ret, "DuplicateTokenEx failed: %lu\n", GetLastError());
    if (!Ret)
        return;

    StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" TokenLua child %lu %p 0", Exe, GetCurrentProcessId(), Impersonation);
    Ret = CreateProcessAsUserW(Lua, Exe, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL,
                               &StartupInfo, &ProcessInfo);
    ok(Ret, "CreateProcessAsUserW(LUA token) failed: %lu\n", GetLastError());
    if (Ret)
    {
        ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "The child did not finish\n");
        ok(GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode), "GetExitCodeProcess failed: %lu\n", GetLastError());
        ok(ExitCode == 0, "Medium child failures: 0x%lx (1 query denied, 2 duplicate granted, 4 wrong error, "
           "8 impersonate granted, 10 SetThreadToken, 20 OpenThreadToken, 40 level not identification, 100 OpenProcess)\n",
           ExitCode);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
    CloseHandle(Impersonation);
}

#define PAIR_TEST_USER     L"LntLuaPairTest"
#define PAIR_TEST_PASSWORD L"Lnt!LuaPair#2026q"
#define ELEV_TEST_USER     L"LntLuaElevTest"
#define ELEV_TEST_PASSWORD L"Lnt!LuaElev#2026q"

/* Adds the user to a built-in alias by SID (level 0): the ".\\name" form of level 3 is not
   mapped on every system */
static
BOOL
AddToBuiltinAlias(WELL_KNOWN_SID_TYPE Alias, PCWSTR UserName)
{
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE], UserBuffer[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(SidBuffer), UserSize = sizeof(UserBuffer);
    WCHAR GroupName[256], Domain[256];
    DWORD NameLength = ARRAYSIZE(GroupName), DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    LOCALGROUP_MEMBERS_INFO_0 Member;
    NET_API_STATUS NetStatus;

    if (!CreateWellKnownSid(Alias, NULL, SidBuffer, &Size) ||
        !LookupAccountSidW(NULL, SidBuffer, GroupName, &NameLength, Domain, &DomainLength, &Use))
        return FALSE;
    DomainLength = ARRAYSIZE(Domain);
    if (!LookupAccountNameW(NULL, UserName, UserBuffer, &UserSize, Domain, &DomainLength, &Use))
        return FALSE;
    Member.lgrmi0_sid = UserBuffer;
    NetStatus = NetLocalGroupAddMembers(NULL, GroupName, 0, (LPBYTE)&Member, 1);
    if (NetStatus != NERR_Success)
        trace("NetLocalGroupAddMembers(%ls, level 0) failed %lu\n", GroupName, NetStatus);
    return NetStatus == NERR_Success;
}

static
DWORD
ReadEnableLua(void)
{
    HKEY Key;
    DWORD Value = 0, Size = sizeof(Value), Kind;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                      0, KEY_READ, &Key) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExW(Key, L"EnableLUA", NULL, &Kind, (LPBYTE)&Value, &Size) != ERROR_SUCCESS || Kind != REG_DWORD)
        Value = 0;
    RegCloseKey(Key);
    return Value;
}

static
DWORD
GetIntegrityRid(HANDLE Token)
{
    BYTE Buffer[256];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD Size;

    if (!GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Size))
        return 0xffffffff;
    return *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
}

/* Grant or revoke one privilege to a local account through the LSA policy */
static
BOOL
SetAccountPrivilege(PCWSTR UserName, PCWSTR Privilege, BOOL Grant)
{
    LSA_OBJECT_ATTRIBUTES Attributes = {0};
    LSA_HANDLE Policy = NULL;
    LSA_UNICODE_STRING Right;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(SidBuffer);
    WCHAR Domain[256];
    DWORD DomainSize = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    NTSTATUS Status;

    if (!LookupAccountNameW(NULL, UserName, SidBuffer, &SidSize, Domain, &DomainSize, &Use))
        return FALSE;
    if (!NT_SUCCESS(LsaOpenPolicy(NULL, &Attributes, POLICY_LOOKUP_NAMES | POLICY_CREATE_ACCOUNT, &Policy)))
        return FALSE;
    Right.Buffer = (PWSTR)Privilege;
    Right.Length = (USHORT)(wcslen(Privilege) * sizeof(WCHAR));
    Right.MaximumLength = Right.Length + sizeof(WCHAR);
    if (Grant)
        Status = LsaAddAccountRights(Policy, SidBuffer, &Right, 1);
    else
        Status = LsaRemoveAccountRights(Policy, SidBuffer, FALSE, &Right, 1);
    LsaClose(Policy);
    return NT_SUCCESS(Status);
}

/* One interactive logon of an elevated account, checked against the shape Windows gives it:
   EnableLUA=1: the filtered half (type 3, elevation 0, Medium) linked to the full half
   (type 2, elevation 1, High); EnableLUA=0: one token, type 1, and High / elevation 1 when a
   group elevates the account (ElevatedWhenLuaOff), Medium / elevation 0 when only a privilege
   does, as Windows answers. */
static
void
CheckElevatedLogon(PCWSTR UserName, PCWSTR Password, PCSTR What, BOOL ElevatedWhenLuaOff)
{
    HANDLE Token = NULL, Lua = NULL;
    TOKEN_LINKED_TOKEN Link = {NULL};
    DWORD Lua1 = ReadEnableLua(), Type, Value, Size;
    BOOL Ret;

    Ret = LogonUserW(UserName, L".", Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token);
    ok(Ret, "%s: LogonUserW failed: %lu\n", What, GetLastError());
    if (!Ret)
        return;

    ok(GetTokenDword(Token, TokenElevationType, &Type), "%s: TokenElevationType failed: %lu\n", What, GetLastError());
    ok(GetTokenDword(Token, TokenElevation, &Value), "%s: TokenElevation failed: %lu\n", What, GetLastError());
    trace("%s (EnableLUA=%lu): type %lu, elevation %lu, integrity 0x%lx\n", What, Lua1, Type, Value, GetIntegrityRid(Token));
    if (Lua1 == 1)
    {
        ok(Type == TokenElevationTypeLimited, "%s: EnableLUA=1 logon is not split, type %lu\n", What, Type);
        ok(Value == 0, "%s: the filtered half reports elevation %lu\n", What, Value);
        ok(GetIntegrityRid(Token) == SECURITY_MANDATORY_MEDIUM_RID, "%s: the filtered half is at 0x%lx, not Medium\n",
           What, GetIntegrityRid(Token));
        Ret = GetTokenInformation(Token, TokenLinkedToken, &Link, sizeof(Link), &Size);
        ok(Ret, "%s: TokenLinkedToken failed: %lu\n", What, GetLastError());
        if (Ret)
        {
            ok(GetTokenDword(Link.LinkedToken, TokenElevationType, &Type) && Type == TokenElevationTypeFull,
               "%s: the linked half has type %lu\n", What, Type);
            ok(GetTokenDword(Link.LinkedToken, TokenElevation, &Value) && Value == 1,
               "%s: the full half reports elevation %lu, Windows says 1\n", What, Value);
            ok(GetIntegrityRid(Link.LinkedToken) == SECURITY_MANDATORY_HIGH_RID, "%s: the full half is at 0x%lx, not High\n",
               What, GetIntegrityRid(Link.LinkedToken));
            CloseHandle(Link.LinkedToken);
        }
    }
    else
    {
        ok(Type == TokenElevationTypeDefault, "%s: EnableLUA=0 logon has type %lu\n", What, Type);
        if (ElevatedWhenLuaOff)
        {
            ok(Value == 1, "%s: an unsplit elevated account reports elevation %lu, expected 1\n", What, Value);
            ok(GetIntegrityRid(Token) == SECURITY_MANDATORY_HIGH_RID, "%s: an elevated account is at 0x%lx, not High\n",
               What, GetIntegrityRid(Token));
        }
        else
        {
            ok(Value == 0, "%s: a privilege-only account reports elevation %lu with the policy off, Windows says 0\n",
               What, Value);
            ok(GetIntegrityRid(Token) == SECURITY_MANDATORY_MEDIUM_RID, "%s: a privilege-only account is at 0x%lx, not Medium\n",
               What, GetIntegrityRid(Token));
        }
    }

    /* the LUA transform leaves the groups deny-only and drops the privileges: not elevated, whatever it was */
    Ret = CreateRestrictedToken(Token, LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &Lua);
    ok(Ret, "%s: CreateRestrictedToken(LUA_TOKEN) failed: %lu\n", What, GetLastError());
    if (Ret)
    {
        ok(GetTokenDword(Lua, TokenElevation, &Value) && Value == 0, "%s: the LUA copy reports elevation %lu\n", What, Value);
        CloseHandle(Lua);
    }
    CloseHandle(Token);
}

/* TokenElevation, the integrity level and the split follow one predicate, what the token holds:
   a member of Backup Operators alone, or a holder of SeBackupPrivilege or SeLoadDriverPrivilege
   alone, is split under EnableLUA=1; with the policy off the group member is elevated at High and
   the privilege holder stays at Medium, unelevated, as Windows does; a plain user is neither; the
   LUA copy of any of them is not elevated. Needs the right to create a local user. */
static
void
TestElevationByContent(void)
{
    USER_INFO_1 User = {0};
    HANDLE Token = NULL;
    DWORD Type, Value;
    NET_API_STATUS NetStatus;
    BOOL Ret;

    NetUserDel(NULL, ELEV_TEST_USER);
    User.usri1_name = ELEV_TEST_USER;
    User.usri1_password = ELEV_TEST_PASSWORD;
    User.usri1_priv = USER_PRIV_USER;
    User.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetStatus = NetUserAdd(NULL, 1, (LPBYTE)&User, NULL);
    if (NetStatus != NERR_Success)
    {
        skip("NetUserAdd failed %lu; the elevation-by-content checks need a local user\n", NetStatus);
        return;
    }

    /* a plain user: not elevated, not split, Medium */
    Ret = LogonUserW(ELEV_TEST_USER, L".", ELEV_TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token);
    ok(Ret, "LogonUserW (user) failed: %lu\n", GetLastError());
    if (Ret)
    {
        ok(GetTokenDword(Token, TokenElevation, &Value) && Value == 0, "A plain user reports elevation %lu\n", Value);
        ok(GetTokenDword(Token, TokenElevationType, &Type) && Type == TokenElevationTypeDefault,
           "A plain user has type %lu\n", Type);
        ok(GetIntegrityRid(Token) == SECURITY_MANDATORY_MEDIUM_RID, "A plain user is at 0x%lx, not Medium\n",
           GetIntegrityRid(Token));
        CloseHandle(Token);
        Token = NULL;
    }

    /* the same account holding SeBackupPrivilege alone: elevated by the privilege */
    if (SetAccountPrivilege(ELEV_TEST_USER, L"SeBackupPrivilege", TRUE))
    {
        CheckElevatedLogon(ELEV_TEST_USER, ELEV_TEST_PASSWORD, "SeBackupPrivilege holder", FALSE);

        /* a service logon of the same account is never split and answers elevation 1 at both
           policies, as Windows does for a service account holding one such privilege */
        if (SetAccountPrivilege(ELEV_TEST_USER, L"SeServiceLogonRight", TRUE))
        {
            HANDLE Service = NULL;
            DWORD SvcType = 0, SvcValue = 0;

            if (LogonUserW(ELEV_TEST_USER, L".", ELEV_TEST_PASSWORD, LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_DEFAULT, &Service))
            {
                ok(GetTokenDword(Service, TokenElevationType, &SvcType) && SvcType == TokenElevationTypeDefault,
                   "SeBackupPrivilege holder, service logon: type %lu, expected Default\n", SvcType);
                ok(GetTokenDword(Service, TokenElevation, &SvcValue) && SvcValue == 1,
                   "SeBackupPrivilege holder, service logon: elevation %lu, Windows says 1\n", SvcValue);
                trace("SeBackupPrivilege holder, service logon (EnableLUA=%lu): integrity 0x%lx\n",
                      ReadEnableLua(), GetIntegrityRid(Service));
                CloseHandle(Service);
            }
            else
            {
                skip("Service logon of the test user failed: %lu\n", GetLastError());
            }
            SetAccountPrivilege(ELEV_TEST_USER, L"SeServiceLogonRight", FALSE);
        }
        else
        {
            skip("Cannot grant SeServiceLogonRight to the user\n");
        }

        SetAccountPrivilege(ELEV_TEST_USER, L"SeBackupPrivilege", FALSE);
    }
    else
    {
        skip("Cannot grant SeBackupPrivilege to the user\n");
    }

    /* the same account holding SeLoadDriverPrivilege alone: elevated by the privilege, as Windows
       splits such a user */
    if (SetAccountPrivilege(ELEV_TEST_USER, L"SeLoadDriverPrivilege", TRUE))
    {
        CheckElevatedLogon(ELEV_TEST_USER, ELEV_TEST_PASSWORD, "SeLoadDriverPrivilege holder", FALSE);
        SetAccountPrivilege(ELEV_TEST_USER, L"SeLoadDriverPrivilege", FALSE);
    }
    else
    {
        skip("Cannot grant SeLoadDriverPrivilege to the user\n");
    }

    /* the same account in Backup Operators: elevated by the group */
    if (AddToBuiltinAlias(WinBuiltinBackupOperatorsSid, ELEV_TEST_USER))
        CheckElevatedLogon(ELEV_TEST_USER, ELEV_TEST_PASSWORD, "Backup Operators member", TRUE);
    else
        skip("Cannot add the user to Backup Operators\n");

    NetUserDel(NULL, ELEV_TEST_USER);
}

static
LUID
GetLogonId(HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_STATISTICS)];
    LUID Zero = {0, 0};
    DWORD Size;

    if (!GetTokenInformation(Token, TokenStatistics, Buffer, sizeof(Buffer), &Size))
        return Zero;
    return ((PTOKEN_STATISTICS)Buffer)->AuthenticationId;
}

/* Two logon sessions of one user: the LUA token of the second is paired with the
 * full token of the first, as LSA does it, then the pair is broken with a NULL link.
 * Needs SeTcbPrivilege and the right to create a local user. */
/* Enables one privilege on the process token; the service processes belong to other accounts */
static
BOOL
EnableProcessPrivilege(PCWSTR Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Privileges;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    Ret = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
          AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
          GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ret;
}

/* The processes of LocalService and NetworkService answer TokenElevation 1 at both policies,
   as on Windows: the service control manager logs those accounts on as services, and a
   service logon of an account holding an elevating privilege is elevated. Needs a runner
   that can open the service processes (SeDebugPrivilege). */
static
void
TestServiceAccountProcesses(void)
{
    BYTE LocalServiceSid[SECURITY_MAX_SID_SIZE], NetworkServiceSid[SECURITY_MAX_SID_SIZE];
    DWORD Size, Checked = 0, Opened = 0, Lua = ReadEnableLua();
    HANDLE Snapshot;
    PROCESSENTRY32W Entry;

    Size = sizeof(LocalServiceSid);
    if (!CreateWellKnownSid(WinLocalServiceSid, NULL, LocalServiceSid, &Size))
        return;
    Size = sizeof(NetworkServiceSid);
    if (!CreateWellKnownSid(WinNetworkServiceSid, NULL, NetworkServiceSid, &Size))
        return;
    if (!EnableProcessPrivilege(L"SeDebugPrivilege"))
    {
        skip("SeDebugPrivilege is not available; the service processes cannot be opened\n");
        return;
    }
    Snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snapshot == INVALID_HANDLE_VALUE)
    {
        skip("CreateToolhelp32Snapshot failed: %lu\n", GetLastError());
        return;
    }
    Entry.dwSize = sizeof(Entry);
    if (Process32FirstW(Snapshot, &Entry))
    {
        do
        {
            HANDLE Process, Token;
            BYTE UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
            PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
            DWORD Type = 0, Value = 0;
            PCSTR Account;

            Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID);
            if (!Process)
                continue;
            if (!OpenProcessToken(Process, TOKEN_QUERY, &Token))
            {
                CloseHandle(Process);
                continue;
            }
            Opened++;
            if (GetTokenInformation(Token, TokenUser, User, sizeof(UserBuffer), &Size))
            {
                Account = EqualSid(User->User.Sid, LocalServiceSid) ? "LocalService" :
                          EqualSid(User->User.Sid, NetworkServiceSid) ? "NetworkService" : NULL;
                if (Account)
                {
                    Checked++;
                    ok(GetTokenDword(Token, TokenElevationType, &Type) && Type == TokenElevationTypeDefault,
                       "%s process %lu (EnableLUA=%lu): type %lu, expected Default\n", Account, Entry.th32ProcessID, Lua, Type);
                    ok(GetTokenDword(Token, TokenElevation, &Value) && Value == 1,
                       "%s process %lu (EnableLUA=%lu): elevation %lu, Windows says 1\n", Account, Entry.th32ProcessID, Lua, Value);
                    trace("%s process %lu (EnableLUA=%lu): integrity 0x%lx\n", Account, Entry.th32ProcessID, Lua, GetIntegrityRid(Token));
                }
            }
            CloseHandle(Token);
            CloseHandle(Process);
        } while (Process32NextW(Snapshot, &Entry));
    }
    CloseHandle(Snapshot);
    if (Checked == 0)
        skip("No LocalService or NetworkService process could be checked (%lu processes opened)\n", Opened);
    else
        trace("%lu service-account processes checked\n", Checked);
}

static
void
TestTwoSessions(void)
{
    USER_INFO_1 User = {0};
    HANDLE T1 = NULL, T2 = NULL, Lua2 = NULL, Linked = NULL;
    TOKEN_LINKED_TOKEN Link;
    LUID SessionA, SessionB, Id;
    DWORD Value, Size, Error;
    NET_API_STATUS NetStatus;
    BOOL Ret;

    NetUserDel(NULL, PAIR_TEST_USER);
    User.usri1_name = PAIR_TEST_USER;
    User.usri1_password = PAIR_TEST_PASSWORD;
    User.usri1_priv = USER_PRIV_USER;
    User.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetStatus = NetUserAdd(NULL, 1, (LPBYTE)&User, NULL);
    if (NetStatus != NERR_Success)
    {
        skip("NetUserAdd failed %lu; the two-session checks need a local user\n", NetStatus);
        return;
    }

    Ret = LogonUserW(PAIR_TEST_USER, L".", PAIR_TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &T1) &&
          LogonUserW(PAIR_TEST_USER, L".", PAIR_TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &T2);
    ok(Ret, "LogonUserW failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    SessionA = GetLogonId(T1);
    SessionB = GetLogonId(T2);
    ok(SessionA.LowPart != SessionB.LowPart || SessionA.HighPart != SessionB.HighPart,
       "Two logons share logon id %08lx:%08lx\n", SessionA.HighPart, SessionA.LowPart);

    Ret = CreateRestrictedToken(T2, LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &Lua2);
    ok(Ret, "CreateRestrictedToken(T2, LUA_TOKEN) failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    /* Link across the two sessions */
    Link.LinkedToken = T1;
    Ret = SetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link));
    ok(Ret, "Linking across two sessions failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    ok(GetTokenDword(Lua2, TokenElevationType, &Value) && Value == TokenElevationTypeLimited,
       "Limited side after the two-session link: %lu\n", Value);
    ok(GetTokenDword(T1, TokenElevationType, &Value) && Value == TokenElevationTypeFull,
       "Full side after the two-session link: %lu\n", Value);

    Ret = GetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link), &Size);
    ok(Ret, "Limited -> full across sessions failed: %lu\n", GetLastError());
    if (Ret)
    {
        Linked = Link.LinkedToken;
        Id = GetLogonId(Linked);
        ok(Id.LowPart == SessionA.LowPart && Id.HighPart == SessionA.HighPart,
           "The elevated side is in session %08lx:%08lx, expected %08lx:%08lx\n",
           Id.HighPart, Id.LowPart, SessionA.HighPart, SessionA.LowPart);
        /* The pair's full side belongs to a standard user here: linked, not elevated */
        ok(GetTokenDword(Linked, TokenElevation, &Value) && Value == 0,
           "A standard user's full side reports elevation %lu\n", Value);
        CloseHandle(Linked);
        Linked = NULL;
    }

    Ret = GetTokenInformation(T1, TokenLinkedToken, &Link, sizeof(Link), &Size);
    ok(Ret, "Full -> limited across sessions failed: %lu\n", GetLastError());
    if (Ret)
    {
        Linked = Link.LinkedToken;
        Id = GetLogonId(Linked);
        ok(Id.LowPart == SessionB.LowPart && Id.HighPart == SessionB.HighPart,
           "The limited side is in session %08lx:%08lx, expected %08lx:%08lx\n",
           Id.HighPart, Id.LowPart, SessionB.HighPart, SessionB.LowPart);
        ok(GetTokenDword(Linked, TokenElevationType, &Value) && Value == TokenElevationTypeLimited,
           "The limited side reports %lu\n", Value);
        CloseHandle(Linked);
        Linked = NULL;
    }

    /* A child of the limited token sees its own pair without SeTcbPrivilege */
    {
        STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
        PROCESS_INFORMATION ProcessInfo;
        WCHAR Exe[MAX_PATH], CommandLine[MAX_PATH + 64];
        DWORD ExitCode = 0xffffffff;

        if (GetModuleFileNameW(NULL, Exe, _countof(Exe)))
        {
            StringCchPrintfW(CommandLine, _countof(CommandLine), L"\"%ls\" TokenLua child 0 0 1", Exe);
            Ret = CreateProcessAsUserW(Lua2, Exe, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL,
                                       &StartupInfo, &ProcessInfo);
            ok(Ret, "CreateProcessAsUserW(two-session LUA token) failed: %lu\n", GetLastError());
            if (Ret)
            {
                ok(WaitForSingleObject(ProcessInfo.hProcess, 30000) == WAIT_OBJECT_0, "The linked child did not finish\n");
                ok(GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode), "GetExitCodeProcess failed: %lu\n", GetLastError());
                ok(ExitCode == 0, "Linked child failures: 0x%lx (80 no link, 200 not impersonation, 400 level, "
                   "800 primary copy granted, 1000 thread level above identification, 2000 type not limited)\n", ExitCode);
                CloseHandle(ProcessInfo.hThread);
                CloseHandle(ProcessInfo.hProcess);
            }
        }
    }

    /* A NULL link breaks the pair in both sessions */
    Link.LinkedToken = NULL;
    Ret = SetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link));
    ok(Ret, "Unlinking with a NULL handle failed: %lu\n", GetLastError());
    Ret = GetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link), &Size);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_NO_SUCH_LOGON_SESSION, "Limited side still linked: ret %d, error %lu\n", Ret, Error);
    Ret = GetTokenInformation(T1, TokenLinkedToken, &Link, sizeof(Link), &Size);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_NO_SUCH_LOGON_SESSION, "Full side still linked: ret %d, error %lu\n", Ret, Error);
    ok(GetTokenDword(T1, TokenElevationType, &Value) && Value == TokenElevationTypeDefault,
       "Full side after the unlink: %lu\n", Value);
    ok(GetTokenDword(Lua2, TokenElevationType, &Value) && Value == TokenElevationTypeLimited,
       "LUA token after the unlink: %lu\n", Value);

    /* And the sessions take a new pair afterwards */
    Link.LinkedToken = T1;
    Ret = SetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link));
    ok(Ret, "Relinking after the unlink failed: %lu\n", GetLastError());

    /* The unlink may drop the last reference on the elevated token */
    CloseHandle(T1);
    T1 = NULL;
    Link.LinkedToken = NULL;
    Ret = SetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link));
    ok(Ret, "Unlinking after the elevated handle is closed failed: %lu\n", GetLastError());
    Ret = GetTokenInformation(Lua2, TokenLinkedToken, &Link, sizeof(Link), &Size);
    Error = GetLastError();
    ok(!Ret && Error == ERROR_NO_SUCH_LOGON_SESSION, "Still linked after the last unlink: ret %d, error %lu\n", Ret, Error);

Cleanup:
    if (Lua2)
        CloseHandle(Lua2);
    if (T2)
        CloseHandle(T2);
    if (T1)
        CloseHandle(T1);
    NetUserDel(NULL, PAIR_TEST_USER);
}

/* CheckTokenMembership takes an impersonation token; duplicate a primary one for it */
static
BOOL
IsMemberViaImpersonation(HANDLE Token, PSID Sid, PBOOL IsMember)
{
    HANDLE Imp;
    BOOL Ret;

    *IsMember = FALSE;
    if (!DuplicateTokenEx(Token, TOKEN_QUERY, NULL, SecurityIdentification, TokenImpersonation, &Imp))
        return FALSE;
    Ret = CheckTokenMembership(Imp, Sid, IsMember);
    CloseHandle(Imp);
    return Ret;
}

START_TEST(TokenLua)
{
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    HANDLE Process = NULL, Lua = NULL;
    PSID AdminsSid = NULL;
    BYTE Buffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)Buffer;
    PTOKEN_PRIVILEGES Privileges = (PTOKEN_PRIVILEGES)Buffer;
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    PTOKEN_STATISTICS Statistics = (PTOKEN_STATISTICS)Buffer;
    TOKEN_LINKED_TOKEN Linked;
    TOKEN_PRIVILEGES Enable;
    DWORD Size, Value, i, Error;
    BOOL Ret, IsAdmin = FALSE, Found = FALSE;

    if (Argc >= 6 && !strcmp(Argv[2], "child"))
    {
        ExitProcess(RunChild(strtoul(Argv[3], NULL, 10),
                             (HANDLE)(ULONG_PTR)strtoull(Argv[4], NULL, 16),
                             Argv[5][0] == '1'));
    }

    ok(AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                0, 0, 0, 0, 0, 0, &AdminsSid), "AllocateAndInitializeSid failed: %lu\n", GetLastError());
    ok(OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &Process),
       "OpenProcessToken failed: %lu\n", GetLastError());
    if (!AdminsSid || !Process)
        goto Cleanup;

    /* CheckTokenMembership wants an impersonation token, as on Windows */
    ok(IsMemberViaImpersonation(Process, AdminsSid, &IsAdmin), "CheckTokenMembership failed: %lu\n", GetLastError());
    trace("The process token %s a member of Administrators\n", IsAdmin ? "is" : "is not");

    /* The LUA transform itself */
    Ret = CreateRestrictedToken(Process, LUA_TOKEN, 0, NULL, 0, NULL, 0, NULL, &Lua);
    ok(Ret, "CreateRestrictedToken(LUA_TOKEN) failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    Ret = GetTokenInformation(Lua, TokenGroups, Groups, sizeof(Buffer), &Size);
    ok(Ret, "TokenGroups failed: %lu\n", GetLastError());
    for (i = 0; Ret && i < Groups->GroupCount; i++)
    {
        if (!EqualSid(Groups->Groups[i].Sid, AdminsSid))
            continue;
        Found = TRUE;
        ok(Groups->Groups[i].Attributes & SE_GROUP_USE_FOR_DENY_ONLY,
           "Administrators is not deny-only: 0x%lx\n", Groups->Groups[i].Attributes);
        ok(!(Groups->Groups[i].Attributes & SE_GROUP_ENABLED),
           "Administrators is still enabled: 0x%lx\n", Groups->Groups[i].Attributes);
    }
    /* An already limited runner carries the group deny-only; the LUA copy keeps it that way */
    ok(!IsAdmin || Found, "Administrators enabled in the process token but missing from the LUA token\n");

    Value = 0xdead;
    ok(IsMemberViaImpersonation(Lua, AdminsSid, (PBOOL)&Value), "CheckTokenMembership(LUA) failed: %lu\n", GetLastError());
    ok(Value == FALSE, "The LUA token still passes an Administrators membership check\n");

    Ret = GetTokenInformation(Lua, TokenPrivileges, Privileges, sizeof(Buffer), &Size);
    ok(Ret, "TokenPrivileges failed: %lu\n", GetLastError());
    for (i = 0; Ret && i < Privileges->PrivilegeCount; i++)
    {
        ok(IsLuaPrivilege(&Privileges->Privileges[i].Luid), "Privilege %lu survived the LUA filtering\n",
           Privileges->Privileges[i].Luid.LowPart);
    }

    Ret = GetTokenInformation(Lua, TokenIntegrityLevel, Label, sizeof(Buffer), &Size);
    ok(Ret, "TokenIntegrityLevel failed: %lu\n", GetLastError());
    if (Ret)
    {
        DWORD Rid = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
        ok(Rid <= SECURITY_MANDATORY_MEDIUM_RID, "The LUA token is above Medium: 0x%lx\n", Rid);
    }

    ok(GetTokenDword(Lua, TokenHasRestrictions, &Value) && Value == 1, "TokenHasRestrictions = %lu\n", Value);
    ok(GetTokenDword(Lua, TokenElevation, &Value) && Value == 0, "TokenElevation = %lu\n", Value);
    ok(GetTokenDword(Lua, TokenElevationType, &Value) && Value == TokenElevationTypeLimited,
       "TokenElevationType = %lu, expected %u\n", Value, TokenElevationTypeLimited);

    TestElevationByContent();
    TestServiceAccountProcesses();

    /* What a Medium process of the same user can do with our elevated token */
    Ret = GetTokenInformation(Process, TokenIntegrityLevel, Label, sizeof(Buffer), &Size);
    if (Ret && *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1) >= SECURITY_MANDATORY_HIGH_RID)
        TestMediumChild(Process, Lua);
    else
        skip("The test process is not High: the Medium child checks need an elevated runner\n");

    /* No pair yet, unless the runner's own logon already is one (a limited console session) */
    Linked.LinkedToken = (HANDLE)(ULONG_PTR)0xdeadbeef;
    Ret = GetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked), &Size);
    Error = GetLastError();
    if (GetTokenDword(Process, TokenElevationType, &Value) && Value == TokenElevationTypeLimited)
    {
        ok(Ret, "Query in a split logon: ret %d, error %lu\n", Ret, Error);
        if (Ret && Linked.LinkedToken != (HANDLE)(ULONG_PTR)0xdeadbeef)
            CloseHandle(Linked.LinkedToken);
    }
    else
    {
        ok(!Ret && Error == ERROR_NO_SUCH_LOGON_SESSION, "Unpaired query: ret %d, error %lu\n", Ret, Error);
        ok(Linked.LinkedToken == (HANDLE)(ULONG_PTR)0xdeadbeef, "Unpaired query wrote %p\n", Linked.LinkedToken);
    }

    /* Linking needs SeTcbPrivilege */
    Enable.PrivilegeCount = 1;
    Enable.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    LookupPrivilegeValueW(NULL, L"SeTcbPrivilege", &Enable.Privileges[0].Luid);
    AdjustTokenPrivileges(Process, FALSE, &Enable, 0, NULL, NULL);
    if (GetLastError() == ERROR_NOT_ALL_ASSIGNED)
    {
        Linked.LinkedToken = Process;
        Ret = SetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked));
        Error = GetLastError();
        ok(!Ret && Error == ERROR_PRIVILEGE_NOT_HELD, "Link without SeTcb: ret %d, error %lu\n", Ret, Error);
        skip("SeTcbPrivilege is not held; the pairing checks need to run as SYSTEM\n");
        goto Cleanup;
    }

    /* The System session never carries a pair; the pairing checks need a logon session */
    Ret = GetTokenInformation(Process, TokenStatistics, Statistics, sizeof(Buffer), &Size);
    ok(Ret, "TokenStatistics failed: %lu\n", GetLastError());
    if (Ret && Statistics->AuthenticationId.HighPart == 0 && Statistics->AuthenticationId.LowPart <= 999)
    {
        Linked.LinkedToken = Process;
        Ret = SetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked));
        Error = GetLastError();
        ok(!Ret && Error == ERROR_INVALID_PARAMETER, "Pair on a well-known session: ret %d, error %lu\n", Ret, Error);
        skip("The runner is in a well-known logon session; the same-session pairing checks need a LogonUser session\n");
        TestTwoSessions();
        goto Cleanup;
    }

    Linked.LinkedToken = Process;
    Ret = SetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked));
    ok(Ret, "Linking the pair failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;

    ok(GetTokenDword(Lua, TokenElevationType, &Value) && Value == TokenElevationTypeLimited,
       "Limited side: TokenElevationType = %lu\n", Value);
    ok(GetTokenDword(Process, TokenElevationType, &Value) && Value == TokenElevationTypeFull,
       "Full side: TokenElevationType = %lu\n", Value);

    Linked.LinkedToken = NULL;
    Ret = GetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked), &Size);
    ok(Ret && Linked.LinkedToken != NULL, "Limited -> full query: ret %d, error %lu\n", Ret, GetLastError());
    if (Ret && Linked.LinkedToken)
    {
        ok(GetTokenDword(Linked.LinkedToken, TokenElevation, &Value) && Value == 1,
           "The linked token is not elevated: %lu\n", Value);
        CloseHandle(Linked.LinkedToken);
    }

    /* Without SeTcbPrivilege (impersonating the LUA token) the query only looks */
    Ret = ImpersonateLoggedOnUser(Lua);
    ok(Ret, "ImpersonateLoggedOnUser(LUA) failed: %lu\n", GetLastError());
    if (Ret)
    {
        HANDLE Weak = NULL, Copy = NULL;
        TOKEN_TYPE Type = TokenPrimary;
        SECURITY_IMPERSONATION_LEVEL Level = SecurityAnonymous;

        Linked.LinkedToken = NULL;
        Ret = GetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked), &Size);
        ok(Ret && Linked.LinkedToken != NULL, "Query without SeTcb: ret %d, error %lu\n", Ret, GetLastError());
        Weak = Ret ? Linked.LinkedToken : NULL;
        if (Weak)
        {
            ok(GetTokenInformation(Weak, TokenType, &Type, sizeof(Type), &Size) && Type == TokenImpersonation,
               "Without SeTcb the linked token is not an impersonation token: %d\n", Type);
            ok(GetTokenInformation(Weak, TokenImpersonationLevel, &Level, sizeof(Level), &Size) &&
               Level == SecurityIdentification, "Without SeTcb the level is %d, expected identification\n", Level);
            ok(!DuplicateTokenEx(Weak, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenPrimary, &Copy),
               "A primary copy of the identification token was granted\n");
            if (Copy) CloseHandle(Copy);
            Copy = NULL;
            ok(!DuplicateToken(Weak, SecurityIdentification, &Copy),
               "The identification token handle allows TOKEN_DUPLICATE\n");
            if (Copy) CloseHandle(Copy);
            CloseHandle(Weak);
        }
        RevertToSelf();
    }

    /* A second pair on the same session is refused */
    Linked.LinkedToken = Process;
    Ret = SetTokenInformation(Lua, TokenLinkedToken, &Linked, sizeof(Linked));
    ok(!Ret, "A second link on the same session succeeded\n");

    TestTwoSessions();

Cleanup:
    if (Lua)
        CloseHandle(Lua);
    if (Process)
        CloseHandle(Process);
    if (AdminsSid)
        FreeSid(AdminsSid);
}

