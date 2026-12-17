/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for the authz AccessCheck evaluator
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winnt.h>
#include <winerror.h>
#include <authz.h>
#include <sddl.h>
#include <lmerr.h>

#define MAX_SIDS 16
#define WORK_SUBDIR L"\\authz-apitest"

static WCHAR WorkDir[MAX_PATH];
static AUTHZ_RESOURCE_MANAGER_HANDLE ResMan;

static BOOL
GetCurrentUserSid(
    _Out_ PSID Sid,
    _Inout_ PDWORD SidLen)
{
    HANDLE Token;
    PTOKEN_USER User;
    DWORD Len;
    BOOL Ok = FALSE;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return FALSE;
    }

    if (!GetTokenInformation(Token, TokenUser, NULL, 0, &Len) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        User = (PTOKEN_USER)LocalAlloc(LMEM_FIXED, Len);
        if (User != NULL)
        {
            if (GetTokenInformation(Token, TokenUser, User, Len, &Len) &&
                *SidLen >= GetLengthSid(User->User.Sid))
            {
                Ok = CopySid(*SidLen, Sid, User->User.Sid) != 0;
            }
            LocalFree(User);
        }
    }
    CloseHandle(Token);
    return Ok;
}

static BOOL
SetDaclFromSddl(
    _In_ LPCWSTR Path,
    _In_ LPCWSTR SddlDacl)
{
    PSECURITY_DESCRIPTOR SD = NULL;
    BOOL Ok;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(SddlDacl,
                                                              SDDL_REVISION_1,
                                                              &SD,
                                                              NULL))
        return FALSE;

    Ok = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, SD);
    LocalFree(SD);
    return Ok;
}

static BOOL
SetLabelFromSddl(
    _In_ LPCWSTR Path,
    _In_ LPCWSTR SddlSacl)
{
    PSECURITY_DESCRIPTOR SD = NULL;
    BOOL Ok;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(SddlSacl,
                                                              SDDL_REVISION_1,
                                                              &SD,
                                                              NULL))
        return FALSE;

    Ok = SetFileSecurityW(Path, LABEL_SECURITY_INFORMATION, SD);
    LocalFree(SD);
    return Ok;
}

static BOOL
MakeTestFile(
    _In_ LPCWSTR Name,
    _In_opt_ LPCWSTR SddlDacl,
    _Out_ WCHAR *FullPath)
{
    HANDLE File;
    SECURITY_ATTRIBUTES SA;

    swprintf(FullPath, MAX_PATH, L"%s\\%s", WorkDir, Name);
    ZeroMemory(&SA, sizeof(SA));
    SA.nLength = sizeof(SA);

    File = CreateFileW(FullPath, GENERIC_WRITE | GENERIC_READ | WRITE_DAC,
                       0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(File);

    if (SddlDacl != NULL)
        return SetDaclFromSddl(FullPath, SddlDacl);
    return TRUE;
}

static AUTHZ_CLIENT_CONTEXT_HANDLE
ContextFromCurrentToken(void)
{
    HANDLE Token;
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx = NULL;

    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return NULL;
    }

    {
        LUID ZeroLuid;
        ZeroLuid.LowPart = 0;
        ZeroLuid.HighPart = 0;
        AuthzInitializeContextFromToken(0, Token, ResMan, NULL, ZeroLuid, NULL, &Ctx);
    }
    CloseHandle(Token);
    return Ctx;
}

static GENERIC_MAPPING FileMapping = {
    FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS
};

static BOOL
OnK9Disk(void)
{
    return GetEnvironmentVariableW(L"AUTHZ_TEST_ROOT", NULL, 0) != 0;
}

static ACCESS_MASK
MapDesired(
    _In_ ACCESS_MASK Desired)
{
    MapGenericMask(&Desired, &FileMapping);
    return Desired;
}

static ACCESS_MASK
QueryAccess(
    _In_ LPCWSTR Path,
    _In_ AUTHZ_CLIENT_CONTEXT_HANDLE Ctx,
    _In_ ACCESS_MASK Desired,
    _Out_ PDWORD WinError)
{
    AUTHZ_ACCESS_REQUEST Request;
    AUTHZ_ACCESS_REPLY Reply;
    ACCESS_MASK Granted = 0;
    DWORD Error = ERROR_SUCCESS;
    DWORD ReplyError = 0xFFFFFFFF;
    PSECURITY_DESCRIPTOR SD = NULL;
    DWORD SDLen = 0;

    if (!GetFileSecurityW(Path, DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                          NULL, 0, &SDLen) && SDLen == 0)
    {
        *WinError = GetLastError();
        return 0;
    }
    SD = LocalAlloc(LMEM_FIXED, SDLen);
    if (SD == NULL || !GetFileSecurityW(Path,
                                        DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                        SD, SDLen, &SDLen))
    {
        *WinError = GetLastError();
        LocalFree(SD);
        return 0;
    }

    ZeroMemory(&Request, sizeof(Request));
    Request.DesiredAccess = MapDesired(Desired);

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.ResultListLength = 1;
    Reply.GrantedAccessMask = &Granted;
    Reply.Error = &ReplyError;

    /* A completed evaluation returns TRUE; the outcome is in Reply.Error[0] */
    if (!AuthzAccessCheck(0, Ctx, &Request, NULL, SD, NULL, 0, &Reply, NULL))
    {
        Error = GetLastError();
        ok(0, "AuthzAccessCheck failed instead of reporting a result, err=%lu\n", Error);
    }
    else
    {
        Error = ReplyError;
        ok(Error == ERROR_SUCCESS || Granted == 0, "denied result carries granted=0x%08lx\n", Granted);
    }

    LocalFree(SD);
    *WinError = Error;
    return Granted;
}

static void
Test_AllowDeny(void)
{
    WCHAR Path[MAX_PATH];
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = SECURITY_MAX_SID_SIZE;
    WCHAR Sddl[256];
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx;
    ACCESS_MASK Granted;
    DWORD Error;

    if (!OnK9Disk())
    {
        skip("requires an NTFS volume with ACLs (K9 disk)\n");
        return;
    }

    if (!GetCurrentUserSid((PSID)SidBuffer, &SidLen))
    {
        skip("no user SID\n");
        return;
    }

    Ctx = ContextFromCurrentToken();
    if (!Ctx)
    {
        skip("no client context\n");
        return;
    }

    /* Case 1: explicit allow for the user */
    {
        LPWSTR SidStr = NULL;
        ok(ConvertSidToStringSidW((PSID)SidBuffer, &SidStr) != 0, "ConvertSidToStringSidW failed\n");
        swprintf(Sddl, _countof(Sddl), L"D:(A;;FA;;;%s)", SidStr);
        LocalFree(SidStr);
    }
    ok(MakeTestFile(L"allow.dat", Sddl, Path), "MakeTestFile allow.dat failed\n");
    Granted = QueryAccess(Path, Ctx, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Error);
    ok(Error == ERROR_SUCCESS, "allow case: AuthzAccessCheck failed err=%lu\n", Error);
    ok((Granted & MapDesired(FILE_GENERIC_READ | FILE_GENERIC_WRITE)) == MapDesired(FILE_GENERIC_READ | FILE_GENERIC_WRITE),
       "allow case: granted=0x%08lx\n", Granted);

    /* Case 2: deny write to Everyone beats the user allow */
    {
        LPWSTR SidStr = NULL;
        ConvertSidToStringSidW((PSID)SidBuffer, &SidStr);
        swprintf(Sddl, _countof(Sddl), L"D:(D;;0x2;;;WD)(A;;FA;;;%s)", SidStr);
        LocalFree(SidStr);
    }
    ok(MakeTestFile(L"deny.dat", Sddl, Path), "MakeTestFile deny.dat failed\n");

    Granted = QueryAccess(Path, Ctx, FILE_GENERIC_READ, &Error);
    ok(Error == ERROR_SUCCESS, "deny-read case: err=%lu\n", Error);
    ok((Granted & MapDesired(FILE_GENERIC_READ)) == MapDesired(FILE_GENERIC_READ), "deny-read granted=0x%08lx\n", Granted);

    Granted = QueryAccess(Path, Ctx, FILE_GENERIC_WRITE, &Error);
    ok(Error == ERROR_ACCESS_DENIED, "deny-write case: expected ACCESS_DENIED got %lu\n", Error);

    AuthzFreeContext(Ctx);
}

static void
Test_GroupAndInherited(void)
{
    WCHAR Path[MAX_PATH];
    WCHAR DirPath[MAX_PATH];
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = SECURITY_MAX_SID_SIZE;
    WCHAR Sddl[256];
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx;
    ACCESS_MASK Granted;
    DWORD Error;
    LPWSTR SidStr;

    if (!OnK9Disk())
    {
        skip("requires an NTFS volume with ACLs (K9 disk)\n");
        return;
    }

    if (!GetCurrentUserSid((PSID)SidBuffer, &SidLen))
    {
        skip("no user SID\n");
        return;
    }
    if (!ConvertSidToStringSidW((PSID)SidBuffer, &SidStr))
    {
        skip("no string SID\n");
        return;
    }

    Ctx = ContextFromCurrentToken();
    if (!Ctx)
    {
        LocalFree(SidStr);
        skip("no client context\n");
        return;
    }

    /* Case 3: deny read to Everyone blocks the user even with an allow */
    swprintf(Sddl, _countof(Sddl), L"D:(D;;0x1;;;WD)(A;;FA;;;%s)", SidStr);
    ok(MakeTestFile(L"groupdeny.dat", Sddl, Path), "MakeTestFile groupdeny.dat failed\n");
    Granted = QueryAccess(Path, Ctx, FILE_GENERIC_READ, &Error);
    ok(Error == ERROR_ACCESS_DENIED, "group-deny: expected ACCESS_DENIED got %lu\n", Error);

    /* Case 4: inherited ACE from the parent directory applies to the child file */
    swprintf(DirPath, _countof(DirPath), L"%s\\inherit.dir", WorkDir);
    if (CreateDirectoryW(DirPath, NULL) || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        WCHAR ChildPath[MAX_PATH];
        HANDLE File;
        /* Full access on the directory only (CI); the file gets nothing but the inherited OICI read */
        swprintf(Sddl, _countof(Sddl), L"D:(A;OICI;FR;;;%s)(A;CI;FA;;;%s)", SidStr, SidStr);
        ok(SetDaclFromSddl(DirPath, Sddl), "SetDaclFromSddl on dir failed\n");
        swprintf(ChildPath, _countof(ChildPath), L"%s\\child.dat", DirPath);
        File = CreateFileW(ChildPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            CloseHandle(File);
            /* The file inherits the object-inherit read only */
            Granted = QueryAccess(ChildPath, Ctx, FILE_GENERIC_READ, &Error);
            ok(Error == ERROR_SUCCESS, "inherited: err=%lu\n", Error);
            ok((Granted & MapDesired(FILE_GENERIC_READ)) == MapDesired(FILE_GENERIC_READ),
               "inherited granted=0x%08lx\n", Granted);
            Granted = QueryAccess(ChildPath, Ctx, FILE_GENERIC_WRITE, &Error);
            ok(Error == ERROR_ACCESS_DENIED, "inherited-write: expected ACCESS_DENIED got %lu\n", Error);
        }
    }

    AuthzFreeContext(Ctx);
    LocalFree(SidStr);
}

static void
Test_PrivilegeAndIntegrity(void)
{
    WCHAR Path[MAX_PATH];
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx;
    ACCESS_MASK Granted;
    DWORD Error;
    HANDLE Token;
    TOKEN_PRIVILEGES TP;
    LUID SecLuid;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = SECURITY_MAX_SID_SIZE;
    WCHAR Sddl[256];
    LPWSTR SidStr;
    DWORD TokenIL = SECURITY_MANDATORY_MEDIUM_RID;
    DWORD IL;

    if (!OnK9Disk())
    {
        skip("requires an NTFS volume with ACLs (K9 disk)\n");
        return;
    }

    if (!GetCurrentUserSid((PSID)SidBuffer, &SidLen))
    {
        skip("no user SID\n");
        return;
    }
    if (!ConvertSidToStringSidW((PSID)SidBuffer, &SidStr))
    {
        skip("no string SID\n");
        return;
    }

    /* Learn the token integrity level to pick a label above it */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        BYTE ILBuffer[64];
        DWORD RetLen;
        if (GetTokenInformation(Token, TokenIntegrityLevel, ILBuffer, sizeof(ILBuffer), &RetLen))
        {
            PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)ILBuffer;
            if (*GetSidSubAuthorityCount(Label->Label.Sid) > 0)
                TokenIL = *GetSidSubAuthority(Label->Label.Sid,
                                              *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
        }
        CloseHandle(Token);
    }
    IL = TokenIL + 0x1000; /* one level above the token */

    /* Case 5: ACCESS_SYSTEM_SECURITY requires SeSecurityPrivilege in the context */
    swprintf(Sddl, _countof(Sddl), L"D:(A;;FA;;;%s)", SidStr);
    ok(MakeTestFile(L"sacl.dat", Sddl, Path), "MakeTestFile sacl.dat failed\n");
    Ctx = ContextFromCurrentToken();
    if (!Ctx)
    {
        LocalFree(SidStr);
        skip("no client context\n");
        return;
    }
    Granted = QueryAccess(Path, Ctx, ACCESS_SYSTEM_SECURITY, &Error);
    ok(Error == ERROR_ACCESS_DENIED, "sacl-no-priv: expected ACCESS_DENIED got %lu\n", Error);
    AuthzFreeContext(Ctx);

    /* Enable SeSecurityPrivilege and rebuild the context so it is captured */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
    {
        if (LookupPrivilegeValueW(NULL, L"SeSecurityPrivilege", &SecLuid))
        {
            TP.PrivilegeCount = 1;
            TP.Privileges[0].Luid = SecLuid;
            TP.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            if (AdjustTokenPrivileges(Token, FALSE, &TP, sizeof(TP), NULL, NULL) &&
                GetLastError() == ERROR_SUCCESS)
            {
                Ctx = ContextFromCurrentToken();
                if (Ctx)
                {
                    Granted = QueryAccess(Path, Ctx, ACCESS_SYSTEM_SECURITY, &Error);
                    ok(Error == ERROR_SUCCESS, "sacl-priv: err=%lu\n", Error);
                    ok((Granted & ACCESS_SYSTEM_SECURITY) == ACCESS_SYSTEM_SECURITY,
                       "sacl-priv granted=0x%08lx\n", Granted);
                    AuthzFreeContext(Ctx);
                }
            }
        }
        CloseHandle(Token);
    }

    /* Case 6: label one level above the token denies write, keeps read */
    swprintf(Sddl, _countof(Sddl), L"D:(D;;FA;;;WD)(A;;FA;;;%s)", SidStr);
    if (!MakeTestFile(L"label.dat", Sddl, Path))
    {
        ok(0, "MakeTestFile label.dat failed\n");
        LocalFree(SidStr);
        return;
    }
    {
        WCHAR LabelSddl[64];
        swprintf(LabelSddl, _countof(LabelSddl), L"S:(ML;;NW;;;S-1-16-%lu)", IL);
        if (!SetLabelFromSddl(Path, LabelSddl))
        {
            skip("setting a mandatory label needs SACL write support on the volume\n");
            LocalFree(SidStr);
            return;
        }
    }
    Ctx = ContextFromCurrentToken();
    if (Ctx)
    {
        Granted = QueryAccess(Path, Ctx, FILE_GENERIC_WRITE, &Error);
        ok(Error == ERROR_ACCESS_DENIED, "label-write: expected ACCESS_DENIED got %lu\n", Error);
        Granted = QueryAccess(Path, Ctx, FILE_GENERIC_READ, &Error);
        ok(Error == ERROR_SUCCESS, "label-read: err=%lu\n", Error);
        AuthzFreeContext(Ctx);
    }

    LocalFree(SidStr);
}

static void
Test_FromSid(void)
{
    WCHAR Path[MAX_PATH];
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = SECURITY_MAX_SID_SIZE;
    WCHAR Sddl[256];
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx;
    ACCESS_MASK Granted;
    DWORD Error;
    LPWSTR SidStr;

    if (!OnK9Disk())
    {
        skip("requires an NTFS volume with ACLs (K9 disk)\n");
        return;
    }

    if (!GetCurrentUserSid((PSID)SidBuffer, &SidLen))
    {
        skip("no user SID\n");
        return;
    }
    if (!ConvertSidToStringSidW((PSID)SidBuffer, &SidStr))
    {
        skip("no string SID\n");
        return;
    }

    swprintf(Sddl, _countof(Sddl), L"D:(A;;FA;;;%s)", SidStr);
    LocalFree(SidStr);
    ok(MakeTestFile(L"fromsid.dat", Sddl, Path), "MakeTestFile fromsid.dat failed\n");

    /* Same-user SID context without token groups reaches the user allow */
    {
        LUID ZeroLuid;
        ZeroLuid.LowPart = 0;
        ZeroLuid.HighPart = 0;
        if (AuthzInitializeContextFromSid(0, (PSID)SidBuffer, ResMan, NULL, ZeroLuid, NULL, &Ctx))
        {
            Granted = QueryAccess(Path, Ctx, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &Error);
            ok(Error == ERROR_SUCCESS, "fromsid: err=%lu\n", Error);
            ok((Granted & MapDesired(FILE_GENERIC_READ)) == MapDesired(FILE_GENERIC_READ), "fromsid granted=0x%08lx\n", Granted);
            AuthzFreeContext(Ctx);
        }
        else
        {
            ok(0, "AuthzInitializeContextFromSid failed err=%lu\n", GetLastError());
        }
    }
}

/* Evaluates Desired against an in-memory SDDL descriptor; returns Reply.Error[0] */
static DWORD
CheckSddl(
    _In_ AUTHZ_CLIENT_CONTEXT_HANDLE Ctx,
    _In_ LPCWSTR Sddl,
    _In_ ACCESS_MASK Desired,
    _Out_ PACCESS_MASK Granted)
{
    AUTHZ_ACCESS_REQUEST Request;
    AUTHZ_ACCESS_REPLY Reply;
    PSECURITY_DESCRIPTOR SD = NULL;
    DWORD ReplyError = 0xFFFFFFFF;

    *Granted = 0xFFFFFFFF;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &SD, NULL))
        return 0xFFFFFFFF;

    ZeroMemory(&Request, sizeof(Request));
    Request.DesiredAccess = Desired;
    ZeroMemory(&Reply, sizeof(Reply));
    Reply.ResultListLength = 1;
    Reply.GrantedAccessMask = Granted;
    Reply.Error = &ReplyError;

    ok(AuthzAccessCheck(0, Ctx, &Request, NULL, SD, NULL, 0, &Reply, NULL),
       "AuthzAccessCheck(%ls) failed, err=%lu\n", Sddl, GetLastError());
    LocalFree(SD);
    return ReplyError;
}

static ULONG
CurrentIntegrityRid(void)
{
    HANDLE Token;
    BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;
    DWORD Len;
    ULONG Rid = SECURITY_MANDATORY_SYSTEM_RID;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return Rid;
    if (GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Buffer), &Len))
        Rid = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
    CloseHandle(Token);
    return Rid;
}

static void
Test_InMemory(void)
{
    AUTHZ_CLIENT_CONTEXT_HANDLE Ctx, Copy = NULL, RestrictedCtx = NULL;
    SID_IDENTIFIER_AUTHORITY WorldAuthority = SECURITY_WORLD_SID_AUTHORITY;
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    PSID World = NULL, Admins = NULL;
    SID_AND_ATTRIBUTES Restrict;
    HANDLE Token, Restricted;
    ACCESS_MASK Granted;
    BOOL IsAdmin = FALSE;
    PVOID Churn[16];
    DWORD Error;
    LUID ZeroLuid = { 0, 0 };
    WCHAR Sddl[256];
    LPWSTR SidStr = NULL;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = sizeof(SidBuffer);
    int i;

    Ctx = ContextFromCurrentToken();
    if (!Ctx)
    {
        skip("no client context\n");
        return;
    }

    /* A denied evaluation still succeeds and reports the result per entry */
    Error = CheckSddl(Ctx, L"D:", FILE_GENERIC_READ & ~SYNCHRONIZE, &Granted);
    ok(Error == ERROR_ACCESS_DENIED, "empty DACL: expected ACCESS_DENIED got %lu\n", Error);
    ok(Granted == 0, "empty DACL: granted=0x%08lx\n", Granted);
    Error = CheckSddl(Ctx, L"D:", MAXIMUM_ALLOWED, &Granted);
    ok(Error == ERROR_ACCESS_DENIED, "empty DACL max: expected ACCESS_DENIED got %lu\n", Error);

    /* No-write-up from a System label, read still allowed */
    if (CurrentIntegrityRid() < SECURITY_MANDATORY_SYSTEM_RID)
    {
        Error = CheckSddl(Ctx, L"D:(A;;FA;;;WD)S:(ML;;NW;;;SI)", FILE_WRITE_DATA, &Granted);
        ok(Error == ERROR_ACCESS_DENIED, "label write: expected ACCESS_DENIED got %lu\n", Error);
        Error = CheckSddl(Ctx, L"D:(A;;FA;;;WD)S:(ML;;NW;;;SI)", FILE_READ_DATA, &Granted);
        ok(Error == ERROR_SUCCESS, "label read: err=%lu\n", Error);
        Error = CheckSddl(Ctx, L"D:(A;;FA;;;WD)S:(ML;;NW;;;SI)", MAXIMUM_ALLOWED, &Granted);
        ok(Error == ERROR_SUCCESS && !(Granted & (FILE_WRITE_DATA | DELETE | WRITE_DAC)) && (Granted & FILE_READ_DATA),
           "label max: err=%lu granted=0x%08lx\n", Error, Granted);
    }
    else
    {
        skip("the test runs at System integrity\n");
    }

    /* Object ACEs scoped to an object type never apply without a type list */
    Error = CheckSddl(Ctx, L"D:(OA;;FA;bf967aba-0de6-11d0-a285-00aa003049e2;;WD)", FILE_READ_DATA, &Granted);
    if (Error != 0xFFFFFFFF)
        ok(Error == ERROR_ACCESS_DENIED, "typed object ACE: expected ACCESS_DENIED got %lu\n", Error);
    else
        skip("SDDL object ACEs are not supported\n");

    /* An owning group gets the implicit owner rights */
    AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                             0, 0, 0, 0, 0, 0, &Admins);
    if (Admins && CheckTokenMembership(NULL, Admins, &IsAdmin) && IsAdmin)
    {
        Error = CheckSddl(Ctx, L"O:BAD:(A;;FR;;;WD)", READ_CONTROL | WRITE_DAC, &Granted);
        ok(Error == ERROR_SUCCESS, "owning group: err=%lu\n", Error);
    }
    else
    {
        skip("not a member of Administrators\n");
    }

    /* A copied context owns its groups after the source is freed */
    ok(AuthzInitializeContextFromAuthzContext(0, Ctx, NULL, ZeroLuid, NULL, &Copy),
       "AuthzInitializeContextFromAuthzContext failed, err=%lu\n", GetLastError());
    AuthzFreeContext(Ctx);
    Ctx = NULL;
    for (i = 0; i < ARRAYSIZE(Churn); i++)
    {
        Churn[i] = LocalAlloc(LMEM_FIXED, 512);
        if (Churn[i])
            FillMemory(Churn[i], 512, 0xCC);
    }
    if (Copy)
    {
        Error = CheckSddl(Copy, L"D:(A;;FR;;;WD)", FILE_READ_DATA, &Granted);
        ok(Error == ERROR_SUCCESS, "copied context: err=%lu\n", Error);
        AuthzFreeContext(Copy);
    }
    for (i = 0; i < ARRAYSIZE(Churn); i++)
        LocalFree(Churn[i]);

    /* A restricted token gets only what both the normal and the restricted SIDs allow */
    AllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &World);
    if (World && GetCurrentUserSid((PSID)SidBuffer, &SidLen) &&
        ConvertSidToStringSidW((PSID)SidBuffer, &SidStr) &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Token))
    {
        Restrict.Sid = World;
        Restrict.Attributes = 0;
        if (CreateRestrictedToken(Token, 0, 0, NULL, 0, NULL, 1, &Restrict, &Restricted))
        {
            AuthzInitializeContextFromToken(0, Restricted, ResMan, NULL, ZeroLuid, NULL, &RestrictedCtx);
            ok(RestrictedCtx != NULL, "context from restricted token failed, err=%lu\n", GetLastError());
            if (RestrictedCtx)
            {
                swprintf(Sddl, _countof(Sddl), L"D:(A;;FA;;;%s)(A;;FR;;;WD)", SidStr);
                Error = CheckSddl(RestrictedCtx, Sddl, FILE_READ_DATA, &Granted);
                ok(Error == ERROR_SUCCESS, "restricted read: err=%lu\n", Error);
                Error = CheckSddl(RestrictedCtx, Sddl, FILE_WRITE_DATA, &Granted);
                ok(Error == ERROR_ACCESS_DENIED, "restricted write: expected ACCESS_DENIED got %lu\n", Error);
                AuthzFreeContext(RestrictedCtx);
            }
            CloseHandle(Restricted);
        }
        else
        {
            skip("CreateRestrictedToken failed, err=%lu\n", GetLastError());
        }

        /* A user SID disabled to deny-only matches deny ACEs only */
        Restrict.Sid = (PSID)SidBuffer;
        Restrict.Attributes = 0;
        if (CreateRestrictedToken(Token, 0, 1, &Restrict, 0, NULL, 0, NULL, &Restricted))
        {
            RestrictedCtx = NULL;
            AuthzInitializeContextFromToken(0, Restricted, ResMan, NULL, ZeroLuid, NULL, &RestrictedCtx);
            ok(RestrictedCtx != NULL, "context from deny-only token failed, err=%lu\n", GetLastError());
            if (RestrictedCtx)
            {
                swprintf(Sddl, _countof(Sddl), L"D:(A;;FR;;;%s)", SidStr);
                Error = CheckSddl(RestrictedCtx, Sddl, FILE_READ_DATA, &Granted);
                ok(Error == ERROR_ACCESS_DENIED, "deny-only user allow: expected ACCESS_DENIED got %lu\n", Error);
                swprintf(Sddl, _countof(Sddl), L"D:(D;;FR;;;%s)(A;;FR;;;WD)", SidStr);
                Error = CheckSddl(RestrictedCtx, Sddl, FILE_READ_DATA, &Granted);
                ok(Error == ERROR_ACCESS_DENIED, "deny-only user deny: expected ACCESS_DENIED got %lu\n", Error);
                AuthzFreeContext(RestrictedCtx);
            }
            CloseHandle(Restricted);
        }
        else
        {
            skip("CreateRestrictedToken (deny-only user) failed, err=%lu\n", GetLastError());
        }
        CloseHandle(Token);
    }
    else
    {
        skip("no restricted token setup\n");
    }

    if (SidStr)
        LocalFree(SidStr);
    if (World)
        FreeSid(World);
    if (Admins)
        FreeSid(Admins);
}

START_TEST(AccessCheck)
{
    WCHAR Temp[MAX_PATH];
    DWORD Attrs;

    /* The K9 NTFS scratch disk is passed as D: by the leg harness; default to %TEMP% */
    if (GetEnvironmentVariableW(L"AUTHZ_TEST_ROOT", Temp, ARRAYSIZE(Temp)) == 0)
    {
        if (GetEnvironmentVariableW(L"TEMP", Temp, ARRAYSIZE(Temp)) == 0)
        {
            skip("no TEMP\n");
            return;
        }
    }

    swprintf(WorkDir, _countof(WorkDir), L"%s%s", Temp, WORK_SUBDIR);
    Attrs = GetFileAttributesW(WorkDir);
    if (Attrs == INVALID_FILE_ATTRIBUTES)
    {
        if (!CreateDirectoryW(WorkDir, NULL))
        {
            skip("cannot create work dir\n");
            return;
        }
    }

    if (!AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, NULL, NULL,
                                        NULL, NULL, &ResMan))
    {
        skip("AuthzInitializeResourceManager failed\n");
        return;
    }

    Test_AllowDeny();
    Test_GroupAndInherited();
    Test_PrivilegeAndIntegrity();
    Test_FromSid();
    Test_InMemory();

    AuthzFreeResourceManager(ResMan);
}
