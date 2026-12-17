/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for icacls enumeration, traversal and error reporting
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>

typedef struct _ICACLS_RUN
{
    char Out[16384];
    char Err[4096];
    DWORD ExitCode;
} ICACLS_RUN;

static ICACLS_RUN s_Run;
static char s_Dir[MAX_PATH];

static void ReadPipe(HANDLE h, char *Buffer, DWORD Size)
{
    DWORD Total = 0, Read;
    while (Total < Size - 1 && ReadFile(h, Buffer + Total, Size - 1 - Total, &Read, NULL) && Read)
        Total += Read;
    Buffer[Total] = 0;
}

static BOOL RunIcacls(const char *Args)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE OutR, OutW, ErrR, ErrW;
    char CmdLine[1200];

    memset(&s_Run, 0, sizeof(s_Run));
    _snprintf(CmdLine, sizeof(CmdLine) - 1, "icacls.exe %s", Args);
    CmdLine[sizeof(CmdLine) - 1] = 0;
    if (!CreatePipe(&OutR, &OutW, &sa, 0))
        return FALSE;
    if (!CreatePipe(&ErrR, &ErrW, &sa, 0))
    {
        CloseHandle(OutR);
        CloseHandle(OutW);
        return FALSE;
    }
    SetHandleInformation(OutR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ErrR, HANDLE_FLAG_INHERIT, 0);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = OutW;
    si.hStdError = ErrW;

    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "CreateProcessA(%s) failed with %lu\n", CmdLine, GetLastError());
        CloseHandle(OutR); CloseHandle(OutW); CloseHandle(ErrR); CloseHandle(ErrW);
        return FALSE;
    }
    CloseHandle(OutW);
    CloseHandle(ErrW);
    ReadPipe(OutR, s_Run.Out, sizeof(s_Run.Out));
    ReadPipe(ErrR, s_Run.Err, sizeof(s_Run.Err));
    CloseHandle(OutR);
    CloseHandle(ErrR);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &s_Run.ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

static BOOL SetSddl(const char *Path, const char *Sddl, SECURITY_INFORMATION Information)
{
    PSECURITY_DESCRIPTOR Descriptor;
    BOOL Result;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl, SDDL_REVISION_1, &Descriptor, NULL))
        return FALSE;
    Result = SetFileSecurityA(Path, Information, Descriptor);
    LocalFree(Descriptor);
    return Result;
}

/* "DOMAIN\name" as LookupAccountSid reports it, so the test does not depend on the UI language */
static void AccountName(const char *StringSid, char *Buffer, size_t Size)
{
    char Name[256], Domain[256];
    DWORD NameLength = sizeof(Name), DomainLength = sizeof(Domain);
    SID_NAME_USE Use;
    PSID Sid = NULL;

    Buffer[0] = 0;
    if (!ConvertStringSidToSidA(StringSid, &Sid))
        return;
    if (LookupAccountSidA(NULL, Sid, Name, &NameLength, Domain, &DomainLength, &Use))
    {
        if (Domain[0])
            _snprintf(Buffer, Size - 1, "%s\\%s", Domain, Name);
        else
            _snprintf(Buffer, Size - 1, "%s", Name);
        Buffer[Size - 1] = 0;
    }
    LocalFree(Sid);
}

static void ExpectAce(const char *StringSid, const char *Rights)
{
    char Name[300], Line[400];
    const char *Found;
    size_t Length;

    AccountName(StringSid, Name, sizeof(Name));
    ok(Name[0] != 0, "no account name for %s\n", StringSid);
    _snprintf(Line, sizeof(Line) - 1, "%s:%s", Name, Rights);
    Line[sizeof(Line) - 1] = 0;
    Length = strlen(Line);
    Found = strstr(s_Run.Out, Line);
    while (Found && Found[Length] != '\r' && Found[Length] != '\n')
        Found = strstr(Found + 1, Line);
    ok(Found != NULL, "missing line '%s' in:\n%s\n", Line, s_Run.Out);
}

static BOOL HasPersistentAcls(const char *Path)
{
    char Root[MAX_PATH];
    DWORD Flags = 0;

    if (!GetVolumePathNameA(Path, Root, sizeof(Root)))
        return FALSE;
    return GetVolumeInformationA(Root, NULL, 0, NULL, NULL, &Flags, NULL, 0) &&
           (Flags & FILE_PERSISTENT_ACLS);
}

static void TestUsageAndErrors(void)
{
    char Args[MAX_PATH + 32];

    ok(RunIcacls("/?"), "run failed\n");
    ok(s_Run.ExitCode == 0, "/? exit %lu\n", s_Run.ExitCode);
    ok(strstr(s_Run.Out, "/setintegritylevel") != NULL, "usage text missing:\n%s\n", s_Run.Out);

    ok(RunIcacls("/T"), "run failed\n");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "switch first: exit %lu\n", s_Run.ExitCode);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\" /X", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "/X: exit %lu\n", s_Run.ExitCode);
    ok(strstr(s_Run.Err, "/X") != NULL, "/X not named in:\n%s\n", s_Run.Err);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\\missing.txt\"", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(s_Run.ExitCode == ERROR_FILE_NOT_FOUND, "missing file: exit %lu\n", s_Run.ExitCode);
    ok(strstr(s_Run.Err, "missing.txt: ") != NULL, "no error line in:\n%s\n", s_Run.Err);
    ok(strstr(s_Run.Out, "Failed processing 1 files") != NULL, "summary:\n%s\n", s_Run.Out);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\\*.none\"", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(s_Run.ExitCode == ERROR_FILE_NOT_FOUND, "no match: exit %lu\n", s_Run.ExitCode);
}

static void TestEnumeration(void)
{
    char File[MAX_PATH], Args[MAX_PATH + 32], *Second;
    size_t Indent;

    _snprintf(File, sizeof(File) - 1, "%s\\acl.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));

    ok(SetSddl(File, "S:(ML;;NW;;;LW)", LABEL_SECURITY_INFORMATION), "set label: %lu\n", GetLastError());
    ok(SetSddl(File, "D:P(D;;0x100116;;;WD)(A;;FA;;;BA)(A;;0x1200a9;;;BU)(A;OICI;0x1301bf;;;SY)(A;;RCWD;;;WD)",
               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION), "set DACL: %lu\n", GetLastError());

    _snprintf(Args, sizeof(Args) - 1, "\"%s\"", File);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(s_Run.ExitCode == 0, "exit %lu, err:\n%s\n", s_Run.ExitCode, s_Run.Err);
    ok(strncmp(s_Run.Out, File, strlen(File)) == 0 && s_Run.Out[strlen(File)] == ' ',
       "first line does not start with the name:\n%s\n", s_Run.Out);
    ExpectAce("S-1-1-0", "(DENY)(W)");
    ExpectAce("S-1-5-32-544", "(F)");
    ExpectAce("S-1-5-32-545", "(RX)");
    ExpectAce("S-1-5-18", "(OI)(CI)(M)");
    ExpectAce("S-1-1-0", "(RC,WDAC)");
    ExpectAce("S-1-16-4096", "(NW)");

    /* Later ACEs are indented by the width of the name */
    Second = strchr(s_Run.Out, '\n');
    Indent = strlen(File) + 1;
    ok(Second && strspn(Second + 1, " ") == Indent, "indent is not %u:\n%s\n", (unsigned)Indent, s_Run.Out);
    ok(strstr(s_Run.Out, "Successfully processed 1 files; Failed processing 0 files") != NULL,
       "summary:\n%s\n", s_Run.Out);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\" /Q", File);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(strstr(s_Run.Out, "Successfully processed") == NULL, "/Q printed the summary:\n%s\n", s_Run.Out);

    ok(SetSddl(File, "D:NO_ACCESS_CONTROL", DACL_SECURITY_INFORMATION), "set NULL DACL: %lu\n", GetLastError());
    _snprintf(Args, sizeof(Args) - 1, "\"%s\"", File);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(strstr(s_Run.Out, "No permissions are set") != NULL, "NULL DACL:\n%s\n", s_Run.Out);

    DeleteFileA(File);
}

static void TestTraversal(void)
{
    char Sub[MAX_PATH], File[MAX_PATH], Args[MAX_PATH + 32];

    _snprintf(Sub, sizeof(Sub) - 1, "%s\\sub", s_Dir);
    Sub[sizeof(Sub) - 1] = 0;
    _snprintf(File, sizeof(File) - 1, "%s\\sub\\deep.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    CreateDirectoryA(Sub, NULL);
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));

    _snprintf(Args, sizeof(Args) - 1, "\"%s\"", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(strstr(s_Run.Out, "deep.txt") == NULL, "listed a child without /T:\n%s\n", s_Run.Out);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\" /T", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(strstr(s_Run.Out, File) != NULL, "/T missed %s:\n%s\n", File, s_Run.Out);
    ok(strstr(s_Run.Out, "Successfully processed 3 files") != NULL, "/T summary:\n%s\n", s_Run.Out);

    _snprintf(Args, sizeof(Args) - 1, "\"%s\\*.txt\" /T", s_Dir);
    Args[sizeof(Args) - 1] = 0;
    ok(RunIcacls(Args), "run failed\n");
    ok(strstr(s_Run.Out, File) != NULL, "wildcard /T missed %s:\n%s\n", File, s_Run.Out);
    ok(strstr(s_Run.Out, "Successfully processed 1 files") != NULL, "wildcard summary:\n%s\n", s_Run.Out);

    DeleteFileA(File);
    RemoveDirectoryA(Sub);
}

typedef struct _ACE_FOUND
{
    ULONG Count;
    ACCESS_MASK Mask;
    BYTE Flags;
    ULONG Index;
} ACE_FOUND;

/* Looks for ACEs of one type for one SID in a file's DACL */
static BOOL FindAce(const char *Path, const char *StringSid, BYTE Type, ACE_FOUND *Found, PSECURITY_DESCRIPTOR_CONTROL Control)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Dacl = NULL;
    PSID Sid = NULL;
    DWORD Revision, i;
    BOOL Present, Defaulted;
    BYTE Buffer[4096];
    DWORD Needed;

    memset(Found, 0, sizeof(*Found));
    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Needed))
        return FALSE;
    Descriptor = Buffer;
    if (Control)
        GetSecurityDescriptorControl(Descriptor, Control, &Revision);
    if (!GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) || !ConvertStringSidToSidA(StringSid, &Sid))
        return FALSE;
    for (i = 0; Dacl && i < Dacl->AceCount; i++)
    {
        PACCESS_ALLOWED_ACE Ace;
        if (!GetAce(Dacl, i, (PVOID *)&Ace) || Ace->Header.AceType != Type || !EqualSid(&Ace->SidStart, Sid))
            continue;
        if (!Found->Count)
        {
            Found->Mask = Ace->Mask;
            Found->Flags = Ace->Header.AceFlags;
            Found->Index = i;
        }
        Found->Count++;
    }
    LocalFree(Sid);
    return TRUE;
}

static void RunOn(const char *Path, const char *Args)
{
    char CommandLine[MAX_PATH + 300];

    _snprintf(CommandLine, sizeof(CommandLine) - 1, "\"%s\" %s", Path, Args);
    CommandLine[sizeof(CommandLine) - 1] = 0;
    ok(RunIcacls(CommandLine), "run failed\n");
}

static void TestModify(void)
{
    char File[MAX_PATH], Dir[MAX_PATH], Child[MAX_PATH];
    ACE_FOUND Allow, Deny;
    SECURITY_DESCRIPTOR_CONTROL Control;

    _snprintf(File, sizeof(File) - 1, "%s\\modify.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    ok(SetSddl(File, "D:P(A;;FA;;;WD)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "baseline: %lu\n", GetLastError());

    RunOn(File, "/grant *S-1-5-32-545:(RX)");
    ok(s_Run.ExitCode == 0, "grant: exit %lu, err:\n%s\n", s_Run.ExitCode, s_Run.Err);
    ok(strstr(s_Run.Out, "processed file: ") != NULL, "grant output:\n%s\n", s_Run.Out);
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Allow, NULL);
    ok(Allow.Count == 1 && Allow.Mask == 0x1200a9, "grant: %lu ACEs, mask 0x%lx\n", Allow.Count, Allow.Mask);

    RunOn(File, "/grant *S-1-5-32-545:W");
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Allow, NULL);
    ok(Allow.Count == 1 && Allow.Mask == (0x1200a9 | 0x100116), "grant adds: %lu ACEs, mask 0x%lx\n", Allow.Count, Allow.Mask);

    RunOn(File, "/grant:r *S-1-5-32-545:R");
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Allow, NULL);
    ok(Allow.Count == 1 && Allow.Mask == 0x120089, "grant:r: %lu ACEs, mask 0x%lx\n", Allow.Count, Allow.Mask);

    RunOn(File, "/deny *S-1-5-32-546:(OI)W /Q");
    ok(s_Run.ExitCode == 0, "deny: exit %lu\n", s_Run.ExitCode);
    ok(strstr(s_Run.Out, "processed file") == NULL, "/Q printed:\n%s\n", s_Run.Out);
    FindAce(File, "S-1-5-32-546", ACCESS_DENIED_ACE_TYPE, &Deny, NULL);
    ok(Deny.Count == 1 && Deny.Mask == 0x100116 && Deny.Flags == OBJECT_INHERIT_ACE,
       "deny: %lu ACEs, mask 0x%lx, flags 0x%x\n", Deny.Count, Deny.Mask, Deny.Flags);
    ok(Deny.Index == 0, "deny is not first: %lu\n", Deny.Index);

    RunOn(File, "/remove:g *S-1-5-32-545");
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Allow, NULL);
    ok(Allow.Count == 0, "remove:g left %lu ACEs\n", Allow.Count);
    RunOn(File, "/remove:g *S-1-5-32-546");
    FindAce(File, "S-1-5-32-546", ACCESS_DENIED_ACE_TYPE, &Deny, NULL);
    ok(Deny.Count == 1, "remove:g took the deny\n");
    RunOn(File, "/remove *S-1-5-32-546");
    FindAce(File, "S-1-5-32-546", ACCESS_DENIED_ACE_TYPE, &Deny, NULL);
    ok(Deny.Count == 0, "remove left %lu denies\n", Deny.Count);

    RunOn(File, "/grant *S-1-1-0:XYZ");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "bad perm: exit %lu\n", s_Run.ExitCode);
    RunOn(File, "/grant icacls_no_such_user_42:F");
    ok(s_Run.ExitCode == ERROR_NONE_MAPPED, "unknown account: exit %lu\n", s_Run.ExitCode);
    RunOn(File, "/grant");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "no operand: exit %lu\n", s_Run.ExitCode);
    DeleteFileA(File);

    /* Inheritance: a child of a directory with an inheritable ACE */
    _snprintf(Dir, sizeof(Dir) - 1, "%s\\inherit", s_Dir);
    Dir[sizeof(Dir) - 1] = 0;
    _snprintf(Child, sizeof(Child) - 1, "%s\\inherit\\child.txt", s_Dir);
    Child[sizeof(Child) - 1] = 0;
    CreateDirectoryA(Dir, NULL);
    ok(SetSddl(Dir, "D:PARAI(A;OICI;FA;;;WD)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "dir baseline: %lu\n", GetLastError());
    CloseHandle(CreateFileA(Child, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    FindAce(Child, "S-1-1-0", ACCESS_ALLOWED_ACE_TYPE, &Allow, NULL);
    ok(Allow.Count == 1 && (Allow.Flags & INHERITED_ACE), "child did not inherit: %lu, 0x%x\n", Allow.Count, Allow.Flags);

    RunOn(Child, "/inheritance:d");
    ok(s_Run.ExitCode == 0, "inheritance:d exit %lu\n", s_Run.ExitCode);
    FindAce(Child, "S-1-1-0", ACCESS_ALLOWED_ACE_TYPE, &Allow, &Control);
    ok(Allow.Count == 1 && !(Allow.Flags & INHERITED_ACE) && (Control & SE_DACL_PROTECTED),
       "inheritance:d: %lu ACEs, flags 0x%x, control 0x%x\n", Allow.Count, Allow.Flags, Control);

    RunOn(Child, "/inheritance:e");
    FindAce(Child, "S-1-1-0", ACCESS_ALLOWED_ACE_TYPE, &Allow, &Control);
    ok(!(Control & SE_DACL_PROTECTED), "inheritance:e left it protected: 0x%x\n", Control);
    ok(Allow.Count >= 1, "inheritance:e: %lu ACEs\n", Allow.Count);

    RunOn(Child, "/inheritance:r");
    FindAce(Child, "S-1-1-0", ACCESS_ALLOWED_ACE_TYPE, &Allow, &Control);
    ok((Control & SE_DACL_PROTECTED), "inheritance:r not protected: 0x%x\n", Control);
    ok(Allow.Count == 1 && !(Allow.Flags & INHERITED_ACE), "inheritance:r kept %lu ACEs, flags 0x%x\n",
       Allow.Count, Allow.Flags);

    DeleteFileA(Child);
    RemoveDirectoryA(Dir);
}

static void TestVerbs(void)
{
    char File[MAX_PATH], Dir[MAX_PATH], Child[MAX_PATH];
    BYTE Buffer[1024];
    DWORD Needed;
    PSID Owner = NULL, Admins = NULL;
    BOOL Defaulted;
    ACE_FOUND Found;
    SECURITY_DESCRIPTOR_CONTROL Control;

    _snprintf(File, sizeof(File) - 1, "%s\\verbs.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    ok(SetSddl(File, "D:P(A;;FA;;;WD)(A;;FA;;;BA)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "baseline: %lu\n", GetLastError());

    RunOn(File, "/findsid *S-1-1-0");
    ok(s_Run.ExitCode == 0 && strstr(s_Run.Out, "SID Found: ") != NULL, "findsid hit: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Out);
    RunOn(File, "/findsid *S-1-5-32-546");
    ok(strstr(s_Run.Out, "No files with a matching SID was found") != NULL, "findsid miss:\n%s\n", s_Run.Out);

    RunOn(File, "/verify");
    ok(strstr(s_Run.Out, "No errors were found while verifying ACLs.") != NULL, "verify ok:\n%s\n", s_Run.Out);
    /* SetFileSecurity stores the ACEs in the given order, so a grant before a deny stays that way */
    ok(SetSddl(File, "D:P(A;;FA;;;WD)(D;;FA;;;BG)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "non-canonical: %lu\n", GetLastError());
    RunOn(File, "/verify");
    ok(strstr(s_Run.Out, "Ace entries not in canonical order.") != NULL, "verify bad:\n%s\n", s_Run.Out);

    RunOn(File, "/verify /grant *S-1-1-0:F");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "verb with edits: exit %lu\n", s_Run.ExitCode);

    RunOn(File, "/setowner *S-1-5-32-544");
    if (s_Run.ExitCode == 0)
    {
        ok(GetFileSecurityA(File, OWNER_SECURITY_INFORMATION, Buffer, sizeof(Buffer), &Needed), "owner query\n");
        ok(ConvertStringSidToSidA("S-1-5-32-544", &Admins), "sid\n");
        if (GetSecurityDescriptorOwner(Buffer, &Owner, &Defaulted) && Owner && Admins)
            ok(EqualSid(Owner, Admins), "owner was not changed\n");
        LocalFree(Admins);
    }
    else
    {
        skip("setowner to Administrators failed with %lu (not an administrator?)\n", s_Run.ExitCode);
    }
    DeleteFileA(File);

    /* /reset drops explicit ACEs and turns inheritance back on */
    _snprintf(Dir, sizeof(Dir) - 1, "%s\\reset", s_Dir);
    Dir[sizeof(Dir) - 1] = 0;
    _snprintf(Child, sizeof(Child) - 1, "%s\\reset\\child.txt", s_Dir);
    Child[sizeof(Child) - 1] = 0;
    CreateDirectoryA(Dir, NULL);
    ok(SetSddl(Dir, "D:P(A;OICI;FA;;;WD)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "dir baseline: %lu\n", GetLastError());
    CloseHandle(CreateFileA(Child, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    ok(SetSddl(Child, "D:P(A;;FA;;;WD)(A;;FR;;;BU)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "child explicit: %lu\n", GetLastError());
    RunOn(Child, "/reset");
    ok(s_Run.ExitCode == 0, "reset: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);
    FindAce(Child, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Found, &Control);
    ok(Found.Count == 0, "reset kept the explicit Users ACE\n");
    ok(!(Control & SE_DACL_PROTECTED), "reset left the DACL protected: 0x%x\n", Control);
    FindAce(Child, "S-1-1-0", ACCESS_ALLOWED_ACE_TYPE, &Found, NULL);
    ok(Found.Count == 1 && (Found.Flags & INHERITED_ACE), "reset: inherited ACE %lu, flags 0x%x\n", Found.Count, Found.Flags);
    DeleteFileA(Child);
    RemoveDirectoryA(Dir);
}

/* Reads the label ACEs of a file the way icacls does: count, and RID/mask/flags of the first */
static ULONG FindLabel(const char *Path, DWORD *Rid, ACCESS_MASK *Mask, BYTE *Flags)
{
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Sacl = NULL;
    DWORD i;
    ULONG Count = 0;

    *Rid = 0; *Mask = 0; *Flags = 0;
    if (GetNamedSecurityInfoA((LPSTR)Path, SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                              NULL, NULL, NULL, &Sacl, &Descriptor) != ERROR_SUCCESS)
        return 0;
    for (i = 0; Sacl && i < Sacl->AceCount; i++)
    {
        PSYSTEM_MANDATORY_LABEL_ACE Ace;
        if (!GetAce(Sacl, i, (PVOID *)&Ace) || Ace->Header.AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE)
            continue;
        if (!Count++)
        {
            *Rid = *GetSidSubAuthority(&Ace->SidStart, 0);
            *Mask = Ace->Mask;
            *Flags = Ace->Header.AceFlags;
        }
    }
    LocalFree(Descriptor);
    return Count;
}

static void TestIntegrity(void)
{
    char File[MAX_PATH], Dir[MAX_PATH];
    DWORD Rid;
    ACCESS_MASK Mask;
    BYTE Flags;
    ULONG Count;

    _snprintf(File, sizeof(File) - 1, "%s\\label.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));

    RunOn(File, "/setintegritylevel L");
    ok(s_Run.ExitCode == 0 && strstr(s_Run.Out, "processed file: ") != NULL,
       "low: exit %lu\n%s%s\n", s_Run.ExitCode, s_Run.Out, s_Run.Err);
    Count = FindLabel(File, &Rid, &Mask, &Flags);
    ok(Count == 1 && Rid == SECURITY_MANDATORY_LOW_RID && Mask == SYSTEM_MANDATORY_LABEL_NO_WRITE_UP && Flags == 0,
       "low: %lu labels, rid 0x%lx, mask 0x%lx, flags 0x%x\n", Count, Rid, Mask, Flags);

    /* A second level replaces the first; inheritance flags are dropped on files */
    RunOn(File, "/setintegritylevel (OI)(CI)medium");
    ok(s_Run.ExitCode == 0, "medium: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);
    Count = FindLabel(File, &Rid, &Mask, &Flags);
    ok(Count == 1 && Rid == SECURITY_MANDATORY_MEDIUM_RID && Flags == 0,
       "medium: %lu labels, rid 0x%lx, flags 0x%x\n", Count, Rid, Flags);

    RunOn(File, "/setintegritylevel X");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "bad level: exit %lu\n", s_Run.ExitCode);
    RunOn(File, "/setintegritylevel");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "no level: exit %lu\n", s_Run.ExitCode);
    DeleteFileA(File);

    _snprintf(Dir, sizeof(Dir) - 1, "%s\\labeldir", s_Dir);
    Dir[sizeof(Dir) - 1] = 0;
    CreateDirectoryA(Dir, NULL);
    RunOn(Dir, "/setintegritylevel (OI)(CI)L");
    ok(s_Run.ExitCode == 0, "dir low: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);
    Count = FindLabel(Dir, &Rid, &Mask, &Flags);
    ok(Count == 1 && Rid == SECURITY_MANDATORY_LOW_RID && Flags == (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE),
       "dir low: %lu labels, rid 0x%lx, flags 0x%x\n", Count, Rid, Flags);
    RemoveDirectoryA(Dir);
}

static void TestSaveRestore(void)
{
    char Dir[MAX_PATH], File[MAX_PATH], AclFile[MAX_PATH], Args[MAX_PATH + 64];
    WCHAR Text[512];
    DWORD Read = 0;
    HANDLE Handle;
    ACE_FOUND Users, Guests;

    _snprintf(Dir, sizeof(Dir) - 1, "%s\\savedir", s_Dir);
    Dir[sizeof(Dir) - 1] = 0;
    _snprintf(File, sizeof(File) - 1, "%s\\savedir\\a.txt", s_Dir);
    File[sizeof(File) - 1] = 0;
    _snprintf(AclFile, sizeof(AclFile) - 1, "%s\\acls.bin", s_Dir);
    AclFile[sizeof(AclFile) - 1] = 0;
    CreateDirectoryA(Dir, NULL);
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    ok(SetSddl(File, "D:P(A;;FA;;;WD)(A;;FR;;;BU)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "baseline: %lu\n", GetLastError());

    _snprintf(Args, sizeof(Args) - 1, "/save \"%s\"", AclFile);
    Args[sizeof(Args) - 1] = 0;
    RunOn(File, Args);
    ok(s_Run.ExitCode == 0, "save: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);

    /* UTF-16LE: the name relative to the directory, then the DACL as SDDL */
    memset(Text, 0, sizeof(Text));
    Handle = CreateFileA(AclFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "acl file missing: %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        ReadFile(Handle, Text, sizeof(Text) - sizeof(WCHAR), &Read, NULL);
        CloseHandle(Handle);
    }
    ok(!wcsncmp(Text, L"a.txt\r\nD:P", 10), "acl file text: %s\n", wine_dbgstr_w(Text));
    ok(wcsstr(Text, L"(A;;FR;;;BU)") != NULL, "acl file lacks the Users ACE: %s\n", wine_dbgstr_w(Text));

    ok(SetSddl(File, "D:P(A;;FA;;;WD)", DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION),
       "wipe: %lu\n", GetLastError());
    _snprintf(Args, sizeof(Args) - 1, "/restore \"%s\"", AclFile);
    Args[sizeof(Args) - 1] = 0;
    RunOn(Dir, Args);
    ok(s_Run.ExitCode == 0, "restore: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Users, NULL);
    ok(Users.Count == 1 && Users.Mask == 0x120089, "restore: %lu Users ACEs, mask 0x%lx\n", Users.Count, Users.Mask);

    _snprintf(Args, sizeof(Args) - 1, "/substitute *S-1-5-32-545 *S-1-5-32-546 /restore \"%s\"", AclFile);
    Args[sizeof(Args) - 1] = 0;
    RunOn(Dir, Args);
    ok(s_Run.ExitCode == 0, "substitute: exit %lu\n%s\n", s_Run.ExitCode, s_Run.Err);
    FindAce(File, "S-1-5-32-545", ACCESS_ALLOWED_ACE_TYPE, &Users, NULL);
    FindAce(File, "S-1-5-32-546", ACCESS_ALLOWED_ACE_TYPE, &Guests, NULL);
    ok(Users.Count == 0 && Guests.Count == 1 && Guests.Mask == 0x120089,
       "substitute: Users %lu, Guests %lu mask 0x%lx\n", Users.Count, Guests.Count, Guests.Mask);

    /* A hand-edited line without D: must not become a NULL DACL */
    Handle = CreateFileA(AclFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "rewrite acl file: %lu\n", GetLastError());
    if (Handle != INVALID_HANDLE_VALUE)
    {
        static const WCHAR NoDacl[] = L"a.txt\r\nO:BA\r\n";
        WriteFile(Handle, NoDacl, sizeof(NoDacl) - sizeof(WCHAR), &Read, NULL);
        CloseHandle(Handle);
    }
    _snprintf(Args, sizeof(Args) - 1, "/restore \"%s\"", AclFile);
    Args[sizeof(Args) - 1] = 0;
    RunOn(Dir, Args);
    ok(s_Run.ExitCode != 0, "restore without D: exit %lu\n", s_Run.ExitCode);
    FindAce(File, "S-1-5-32-546", ACCESS_ALLOWED_ACE_TYPE, &Guests, NULL);
    ok(Guests.Count == 1, "restore without D: changed the DACL (%lu Guests ACEs)\n", Guests.Count);

    /* 2700 Users ACEs fit an ACL; with a 15-subauthority SID substituted they would pass 64 KB */
    {
        static const WCHAR Head[] = L"a.txt\r\nD:P", Ace[] = L"(A;;FR;;;BU)", Tail[] = L"\r\n";
        const size_t Count = 2700, Len = _countof(Head) - 1 + Count * (_countof(Ace) - 1) + _countof(Tail);
        WCHAR *Big = HeapAlloc(GetProcessHeap(), 0, Len * sizeof(WCHAR));
        size_t i;

        ok(Big != NULL, "HeapAlloc\n");
        if (Big)
        {
            wcscpy(Big, Head);
            for (i = 0; i < Count; i++)
                wcscat(Big, Ace);
            wcscat(Big, Tail);
            Handle = CreateFileA(AclFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
            ok(Handle != INVALID_HANDLE_VALUE, "write big acl file: %lu\n", GetLastError());
            if (Handle != INVALID_HANDLE_VALUE)
            {
                WriteFile(Handle, Big, (DWORD)(wcslen(Big) * sizeof(WCHAR)), &Read, NULL);
                CloseHandle(Handle);
            }
            HeapFree(GetProcessHeap(), 0, Big);
        }
        _snprintf(Args, sizeof(Args) - 1,
                  "/substitute *S-1-5-32-545 *S-1-5-21-1-2-3-4-5-6-7-8-9-10-11-12-13-14 /restore \"%s\"", AclFile);
        Args[sizeof(Args) - 1] = 0;
        RunOn(Dir, Args);
        ok(s_Run.ExitCode != 0, "oversized substitute: exit %lu\n", s_Run.ExitCode);
        FindAce(File, "S-1-5-32-546", ACCESS_ALLOWED_ACE_TYPE, &Guests, NULL);
        ok(Guests.Count == 1, "oversized substitute changed the DACL (%lu Guests ACEs)\n", Guests.Count);
    }

    RunOn(File, "/substitute *S-1-5-32-545 *S-1-5-32-546");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "substitute without restore: exit %lu\n", s_Run.ExitCode);
    RunOn(File, "/save");
    ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER, "save without file: exit %lu\n", s_Run.ExitCode);

    DeleteFileA(AclFile);
    DeleteFileA(File);
    RemoveDirectoryA(Dir);
}

START_TEST(icacls)
{
    char Temp[MAX_PATH];

    GetTempPathA(sizeof(Temp), Temp);
    _snprintf(s_Dir, sizeof(s_Dir) - 1, "%sicacls_test_%lu", Temp, GetCurrentProcessId());
    s_Dir[sizeof(s_Dir) - 1] = 0;
    if (!CreateDirectoryA(s_Dir, NULL))
    {
        skip("cannot create %s (%lu)\n", s_Dir, GetLastError());
        return;
    }

    TestUsageAndErrors();
    TestTraversal();
    if (HasPersistentAcls(s_Dir))
    {
        TestEnumeration();
        TestModify();
        TestVerbs();
        TestIntegrity();
        TestSaveRestore();
    }
    else
        skip("%s does not keep ACLs; enumeration of set descriptors not tested\n", s_Dir);

    RemoveDirectoryA(s_Dir);
}
