/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for cacls directory display, ACL editing and error reporting
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"
#include <aclapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _RUN
{
    char Out[16384];
    char Err[16384];
    DWORD ExitCode;
} RUN;

static RUN s_Run;
static char s_Dir[MAX_PATH];
static char s_File[MAX_PATH];
static PSID s_GuestsSid;

static void ReadAll(HANDLE h, char *Buffer, DWORD Size)
{
    DWORD Total = 0, Read;
    while (Total < Size - 1 && ReadFile(h, Buffer + Total, Size - 1 - Total, &Read, NULL) && Read)
        Total += Read;
    Buffer[Total] = 0;
}

static BOOL RunCommandLine(const char *CommandLine)
{
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE OutR, OutW, ErrR, ErrW;
    char CmdLine[1200];

    memset(&s_Run, 0, sizeof(s_Run));
    strcpy(CmdLine, CommandLine);
    CreatePipe(&OutR, &OutW, &sa, 0);
    CreatePipe(&ErrR, &ErrW, &sa, 0);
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
    ReadAll(OutR, s_Run.Out, sizeof(s_Run.Out));
    ReadAll(ErrR, s_Run.Err, sizeof(s_Run.Err));
    CloseHandle(OutR);
    CloseHandle(ErrR);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &s_Run.ExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return TRUE;
}

static BOOL RunCacls(const char *Args)
{
    char CommandLine[1100];
    sprintf(CommandLine, "cacls.exe %s", Args);
    return RunCommandLine(CommandLine);
}

static BOOL RunCaclsConfirm(const char *Args, char Answer)
{
    char CommandLine[1150];
    /* STARTF_USESTDHANDLES with a piped hStdInput hangs CUI startup on Orosi; use cmd's own pipe. */
    sprintf(CommandLine, "cmd.exe /c \"echo %c| cacls.exe %s\"", Answer, Args);
    return RunCommandLine(CommandLine);
}

static BOOL CountAce(PSID Sid, BYTE AceType, DWORD *Mask, BYTE *Flags)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD Size = 0, i, Found = 0;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;

    if (!GetFileSecurityA(s_File, DACL_SECURITY_INFORMATION, NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    Sd = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Sd)
        return 0;
    if (!GetFileSecurityA(s_File, DACL_SECURITY_INFORMATION, Sd, Size, &Size) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        HeapFree(GetProcessHeap(), 0, Sd);
        return 0;
    }
    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACE_HEADER Ace;
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            continue;
        if (Ace->AceType != ACCESS_ALLOWED_ACE_TYPE && Ace->AceType != ACCESS_DENIED_ACE_TYPE)
            continue;
        if (EqualSid(Sid, (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart))
        {
            if (Ace->AceType == AceType)
            {
                Found++;
                if (Mask)
                    *Mask = ((PACCESS_ALLOWED_ACE)Ace)->Mask;
                if (Flags)
                    *Flags = Ace->AceFlags;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Sd);
    return Found;
}

static DWORD CountTotalAces(const char *Path)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD Size = 0, Total = 0;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE;

    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return 0;
    Sd = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Sd)
        return 0;
    if (GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, Sd, Size, &Size) &&
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present && Dacl)
        Total = Dacl->AceCount;
    HeapFree(GetProcessHeap(), 0, Sd);
    return Total;
}

static void ResetDacl(const char *Path)
{
    SECURITY_DESCRIPTOR Sd;
    /* A NULL DACL grants Everyone full control; an empty DACL would deny add-subdirectory. */
    InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorDacl(&Sd, TRUE, NULL, FALSE);
    SetFileSecurityA(Path, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, &Sd);
}

static BOOL IsDeniedAceType(BYTE AceType)
{
    return AceType == ACCESS_DENIED_ACE_TYPE ||
           AceType == ACCESS_DENIED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_DENIED_CALLBACK_ACE_TYPE ||
           AceType == ACCESS_DENIED_CALLBACK_OBJECT_ACE_TYPE;
}

static BOOL IsAllowedAceType(BYTE AceType)
{
    return AceType == ACCESS_ALLOWED_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_OBJECT_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_CALLBACK_ACE_TYPE ||
           AceType == ACCESS_ALLOWED_CALLBACK_OBJECT_ACE_TYPE;
}

static BOOL InspectDaclOrder(const char *Path, BOOL *HasInheritedGuestsDeny)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD Size = 0, i;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, Ok = FALSE;
    BOOL SeenInherited = FALSE, SeenExplicitAllow = FALSE;

    *HasInheritedGuestsDeny = FALSE;
    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return FALSE;
    Sd = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Sd)
        return FALSE;
    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, Sd, Size, &Size) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
    {
        HeapFree(GetProcessHeap(), 0, Sd);
        return FALSE;
    }
    for (i = 0; i < Dacl->AceCount; i++)
    {
        PACE_HEADER Ace;
        if (!GetAce(Dacl, i, (PVOID *)&Ace))
            break;
        if (Ace->AceFlags & INHERITED_ACE)
        {
            SeenInherited = TRUE;
            if (Ace->AceType == ACCESS_DENIED_ACE_TYPE &&
                EqualSid(s_GuestsSid, (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart))
                *HasInheritedGuestsDeny = TRUE;
        }
        else
        {
            if (SeenInherited)
                break;
            if (IsAllowedAceType(Ace->AceType))
                SeenExplicitAllow = TRUE;
            else if (IsDeniedAceType(Ace->AceType) && SeenExplicitAllow)
                break;
        }
    }
    Ok = (i == Dacl->AceCount);
    HeapFree(GetProcessHeap(), 0, Sd);
    return Ok;
}

static DWORD AddInheritedDenyToParent(const char *Path)
{
    PSECURITY_DESCRIPTOR Sd = NULL, RelSd = NULL;
    PACL OldDacl = NULL, NewDacl = NULL;
    EXPLICIT_ACCESS_A Ea;
    SECURITY_DESCRIPTOR AbsSd;
    PSID Owner = NULL, Group = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, OwnerDef = FALSE, GroupDef = FALSE;
    DWORD Size = 0, RelSize = 0, Err = ERROR_SUCCESS;
    WORD Control = 0;
    DWORD ControlSize = sizeof(Control);

    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                          NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return GetLastError();
    Sd = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Sd)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                          Sd, Size, &Size) ||
        !GetSecurityDescriptorDacl(Sd, &Present, &OldDacl, &Defaulted) ||
        !GetSecurityDescriptorOwner(Sd, &Owner, &OwnerDef) ||
        !GetSecurityDescriptorGroup(Sd, &Group, &GroupDef) ||
        !GetSecurityDescriptorControl(Sd, &Control, &ControlSize))
    {
        Err = GetLastError();
        goto Done;
    }

    ZeroMemory(&Ea, sizeof(Ea));
    Ea.grfAccessPermissions = FILE_ALL_ACCESS;
    Ea.grfAccessMode = DENY_ACCESS;
    Ea.grfInheritance = CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE;
    Ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
    Ea.Trustee.ptstrName = (LPSTR)s_GuestsSid;

    Err = SetEntriesInAclA(1, &Ea, OldDacl, &NewDacl);
    if (Err != ERROR_SUCCESS)
        goto Done;

    InitializeSecurityDescriptor(&AbsSd, SECURITY_DESCRIPTOR_REVISION);
    if (Owner)
        SetSecurityDescriptorOwner(&AbsSd, Owner, OwnerDef);
    if (Group)
        SetSecurityDescriptorGroup(&AbsSd, Group, GroupDef);
    SetSecurityDescriptorControl(&AbsSd, SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ,
                                 SE_DACL_AUTO_INHERITED | SE_DACL_AUTO_INHERIT_REQ);
    if (!SetSecurityDescriptorDacl(&AbsSd, TRUE, NewDacl, FALSE))
    {
        Err = GetLastError();
        goto Done;
    }
    if (!MakeSelfRelativeSD(&AbsSd, NULL, &RelSize) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        Err = GetLastError();
        goto Done;
    }
    RelSd = HeapAlloc(GetProcessHeap(), 0, RelSize);
    if (!RelSd)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Done;
    }
    if (!MakeSelfRelativeSD(&AbsSd, RelSd, &RelSize) ||
        !SetFileSecurityA(Path, DACL_SECURITY_INFORMATION, RelSd))
        Err = GetLastError();

Done:
    if (RelSd)
        HeapFree(GetProcessHeap(), 0, RelSd);
    if (NewDacl)
        LocalFree(NewDacl);
    HeapFree(GetProcessHeap(), 0, Sd);
    return Err;
}

static void TestCanonicalOrderWithInheritedDeny(void)
{
    char Args[MAX_PATH + 64], Root[MAX_PATH], Child[MAX_PATH];
    BOOL HasInheritedDeny = FALSE;
    DWORD Err;

    GetTempPathA(sizeof(Root), Root);
    strcat(Root, "cacls_apitest_inh");
    RemoveDirectoryA(Root);
    if (!CreateDirectoryA(Root, NULL))
    {
        skip("cannot create %s (%lu)\n", Root, GetLastError());
        return;
    }
    sprintf(Child, "%s\\child.txt", Root);
    Err = AddInheritedDenyToParent(Root);
    ok(Err == ERROR_SUCCESS, "setup parent Guests deny failed with %lu\n", Err);

    CloseHandle(CreateFileA(Child, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));
    InspectDaclOrder(Child, &HasInheritedDeny);
    ok(HasInheritedDeny, "new child did not inherit Guests deny from parent\n");

    sprintf(Args, "\"%s\" /E /G Guests:R", Child);
    if (RunCacls(Args))
    {
        HasInheritedDeny = FALSE;
        ok(s_Run.ExitCode == 0, "/E /G with inherited deny exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(InspectDaclOrder(Child, &HasInheritedDeny),
           "DACL not canonical (explicit deny, explicit allow, then inherited)\n");
        ok(HasInheritedDeny, "inherited Guests deny missing after /E /G\n");
    }

    ResetDacl(Child);
    DeleteFileA(Child);
    ResetDacl(Root);
    RemoveDirectoryA(Root);
}

static DWORD SetCallbackDenyWithUserAllow(const char *Path)
{
    PSID UsersSid = NULL;
    DWORD SidSize = 0, DomainSize = 0, SidLen, CbAceSize, RelSize = 0, Err = ERROR_SUCCESS;
    char Domain[256];
    SID_NAME_USE Use;
    BYTE CbAce[sizeof(ACCESS_DENIED_CALLBACK_ACE) + 64];
    PACL Acl = NULL;
    SECURITY_DESCRIPTOR AbsSd;
    PSECURITY_DESCRIPTOR RelSd = NULL;

    if (!LookupAccountNameA(NULL, "Users", NULL, &SidSize, Domain, &DomainSize, &Use) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return GetLastError();
    UsersSid = HeapAlloc(GetProcessHeap(), 0, SidSize);
    if (!UsersSid)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (!LookupAccountNameA(NULL, "Users", UsersSid, &SidSize, Domain, &DomainSize, &Use))
    {
        Err = GetLastError();
        goto Done;
    }

    SidLen = GetLengthSid(s_GuestsSid);
    CbAceSize = FIELD_OFFSET(ACCESS_DENIED_CALLBACK_ACE, SidStart) + SidLen;
    if (CbAceSize > sizeof(CbAce))
    {
        Err = ERROR_INVALID_PARAMETER;
        goto Done;
    }
    ZeroMemory(CbAce, sizeof(CbAce));
    ((PACE_HEADER)CbAce)->AceType = ACCESS_DENIED_CALLBACK_ACE_TYPE;
    ((PACE_HEADER)CbAce)->AceFlags = 0;
    ((PACE_HEADER)CbAce)->AceSize = (WORD)CbAceSize;
    ((PACCESS_DENIED_CALLBACK_ACE)CbAce)->Mask = FILE_ALL_ACCESS;
    CopySid(SidLen, &((PACCESS_DENIED_CALLBACK_ACE)CbAce)->SidStart, s_GuestsSid);

    Acl = HeapAlloc(GetProcessHeap(), 0, 512);
    if (!Acl)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Done;
    }
    if (!InitializeAcl(Acl, 512, ACL_REVISION_DS) ||
        !AddAce(Acl, ACL_REVISION_DS, MAXDWORD, CbAce, CbAceSize) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION_DS, FILE_GENERIC_READ, UsersSid))
    {
        Err = GetLastError();
        goto Done;
    }

    InitializeSecurityDescriptor(&AbsSd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorControl(&AbsSd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    if (!SetSecurityDescriptorDacl(&AbsSd, TRUE, Acl, FALSE) ||
        (!MakeSelfRelativeSD(&AbsSd, NULL, &RelSize) && GetLastError() != ERROR_INSUFFICIENT_BUFFER))
    {
        Err = GetLastError();
        goto Done;
    }
    RelSd = HeapAlloc(GetProcessHeap(), 0, RelSize);
    if (!RelSd)
    {
        Err = ERROR_NOT_ENOUGH_MEMORY;
        goto Done;
    }
    if (!MakeSelfRelativeSD(&AbsSd, RelSd, &RelSize) ||
        !SetFileSecurityA(Path, DACL_SECURITY_INFORMATION, RelSd))
        Err = GetLastError();

Done:
    if (RelSd)
        HeapFree(GetProcessHeap(), 0, RelSd);
    if (Acl)
        HeapFree(GetProcessHeap(), 0, Acl);
    HeapFree(GetProcessHeap(), 0, UsersSid);
    return Err;
}

static BOOL HasExplicitAceOfType(const char *Path, BYTE AceType)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    DWORD Size = 0, i;
    PACL Dacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, Found = FALSE;

    if (!GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, NULL, 0, &Size) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return FALSE;
    Sd = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Sd)
        return FALSE;
    if (GetFileSecurityA(Path, DACL_SECURITY_INFORMATION, Sd, Size, &Size) &&
        GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present && Dacl)
    {
        for (i = 0; i < Dacl->AceCount; i++)
        {
            PACE_HEADER Ace;
            if (!GetAce(Dacl, i, (PVOID *)&Ace))
                break;
            if (!(Ace->AceFlags & INHERITED_ACE) && Ace->AceType == AceType)
            {
                Found = TRUE;
                break;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, Sd);
    return Found;
}

static void TestCallbackDenyOrder(void)
{
    char Args[MAX_PATH + 64], Root[MAX_PATH], File[MAX_PATH];
    BOOL HasInheritedDeny = FALSE;
    DWORD Err;

    GetTempPathA(sizeof(Root), Root);
    strcat(Root, "cacls_apitest_cb");
    ResetDacl(Root);
    RemoveDirectoryA(Root);
    if (!CreateDirectoryA(Root, NULL))
    {
        skip("cannot create %s (%lu)\n", Root, GetLastError());
        return;
    }
    sprintf(File, "%s\\cb.txt", Root);
    CloseHandle(CreateFileA(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));

    Err = SetCallbackDenyWithUserAllow(File);
    ok(Err == ERROR_SUCCESS, "setup callback deny failed with %lu\n", Err);
    if (Err == ERROR_SUCCESS)
    {
        ok(HasExplicitAceOfType(File, ACCESS_DENIED_CALLBACK_ACE_TYPE),
           "setup DACL missing explicit callback deny\n");
        ok(InspectDaclOrder(File, &HasInheritedDeny), "setup DACL not canonical\n");

        sprintf(Args, "\"%s\" /E /G Guests:R", File);
        if (RunCacls(Args))
        {
            HasInheritedDeny = FALSE;
            ok(s_Run.ExitCode == 0, "/E /G with callback deny exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
            ok(HasExplicitAceOfType(File, ACCESS_DENIED_CALLBACK_ACE_TYPE),
               "explicit callback deny lost after /E /G\n");
            ok(InspectDaclOrder(File, &HasInheritedDeny),
               "DACL not canonical with callback deny (explicit denies, explicit allows, then inherited)\n");
        }
    }

    ResetDacl(File);
    DeleteFileA(File);
    ResetDacl(Root);
    RemoveDirectoryA(Root);
}

static void TestDirectoryDisplay(void)
{
    char Args[MAX_PATH + 64], Header[MAX_PATH + 4];
    DWORD Total;

    sprintf(Args, "\"%s\"", s_Dir);
    if (RunCacls(Args))
    {
        sprintf(Header, "%s ", s_Dir);
        ok(s_Run.ExitCode == 0, "dir display exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(strstr(s_Run.Out, Header) != NULL && strchr(s_Run.Out, ':') != NULL,
           "dir display has no ACEs: '%s'\n", s_Run.Out);
    }

    sprintf(Args, "\"%s\\*\"", s_Dir);
    if (RunCacls(Args))
    {
        char FileHeader[MAX_PATH + 4];
        sprintf(FileHeader, "%s ", s_File);
        sprintf(Header, "%s ", s_Dir);
        ok(s_Run.ExitCode == 0, "dir wildcard exit %lu\n", s_Run.ExitCode);
        ok(strstr(s_Run.Out, FileHeader) != NULL, "wildcard missing file: '%s'\n", s_Run.Out);
        ok(strstr(s_Run.Out, Header) == NULL, "wildcard listed directory itself: '%s'\n", s_Run.Out);
    }

    sprintf(Args, "\"%s\" /T", s_Dir);
    if (RunCacls(Args))
    {
        char SubHeader[MAX_PATH + 8];
        sprintf(Header, "%s ", s_Dir);
        sprintf(SubHeader, "%s\\Sub\\g.txt ", s_Dir);
        ok(s_Run.ExitCode == 0, "dir /T exit %lu\n", s_Run.ExitCode);
        ok(strstr(s_Run.Out, Header) != NULL && strstr(s_Run.Out, SubHeader) != NULL,
           "dir /T did not recurse display: '%s'\n", s_Run.Out);
    }

    sprintf(Args, "\"%s\\missing.txt\"", s_Dir);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == ERROR_FILE_NOT_FOUND || s_Run.ExitCode == ERROR_PATH_NOT_FOUND,
           "missing file exit %lu, expected 2/3\n", s_Run.ExitCode);
        ok(s_Run.Err[0] != 0, "missing file printed no error\n");
    }

    Total = CountTotalAces(s_Dir);
    ok(Total > 0, "directory has no ACEs to test against\n");
}

static void TestFileEdit(void)
{
    char Args[MAX_PATH + 64];
    DWORD Mask = 0, Before;
    BYTE Flags = 0;

    Before = CountTotalAces(s_File);
    ok(Before > 0, "test file has no ACEs\n");

    sprintf(Args, "\"%s\" /E /G Guests:R", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "/E /G Guests:R exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, &Mask, &Flags) == 1,
           "expected 1 allow ACE for Guests\n");
        ok((Mask & (FILE_GENERIC_READ | FILE_EXECUTE)) == (FILE_GENERIC_READ | FILE_EXECUTE) &&
           !(Mask & FILE_WRITE_DATA), "Guests:R mask 0x%lx\n", Mask);
        ok((Flags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)) == 0,
           "file ACE has inherit flags 0x%x\n", Flags);
        ok(CountTotalAces(s_File) >= Before, "/E /G dropped existing ACEs\n");
    }

    sprintf(Args, "\"%s\" /E /G Guests:F", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "/E /G Guests:F exit %lu\n", s_Run.ExitCode);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, &Mask, NULL) == 1,
           "re-granting duplicated Guests ACE\n");
        ok((Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS, "Guests:F mask 0x%lx\n", Mask);
    }

    sprintf(Args, "\"%s\" /E /P Guests:N", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "/E /P Guests:N exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, &Mask, NULL) == 1 && Mask == 0,
           "Guests:N mask 0x%lx\n", Mask);
    }

    sprintf(Args, "\"%s\" /E /D Guests", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "/E /D Guests exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_DENIED_ACE_TYPE, &Mask, NULL) == 1 &&
           (Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS, "Guests deny ACE missing\n");
    }

    sprintf(Args, "\"%s\" /E /R Guests", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "/E /R Guests exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, NULL, NULL) == 0 &&
           CountAce(s_GuestsSid, ACCESS_DENIED_ACE_TYPE, NULL, NULL) == 0,
           "/E /R left Guests allow or deny ACEs behind\n");
    }
}

static void TestDirectoryInheritance(void)
{
    char Args[MAX_PATH + 64];
    DWORD Mask = 0;
    BYTE Flags = 0;

    sprintf(Args, "\"%s\" /E /G Guests:R", s_Dir);
    if (RunCacls(Args))
    {
        PSECURITY_DESCRIPTOR Sd = NULL;
        DWORD Size = 0, i;
        PACL Dacl = NULL;
        BOOL Present = FALSE, Defaulted = FALSE, Found = FALSE;

        ok(s_Run.ExitCode == 0, "dir /E /G exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        if (GetFileSecurityA(s_Dir, DACL_SECURITY_INFORMATION, NULL, 0, &Size) ||
            GetLastError() == ERROR_INSUFFICIENT_BUFFER)
        {
            Sd = HeapAlloc(GetProcessHeap(), 0, Size);
            if (Sd && GetFileSecurityA(s_Dir, DACL_SECURITY_INFORMATION, Sd, Size, &Size) &&
                GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) && Present && Dacl)
            {
                for (i = 0; i < Dacl->AceCount; i++)
                {
                    PACE_HEADER Ace;
                    if (GetAce(Dacl, i, (PVOID *)&Ace) && Ace->AceType == ACCESS_ALLOWED_ACE_TYPE &&
                        EqualSid(s_GuestsSid, (PSID)&((PACCESS_ALLOWED_ACE)Ace)->SidStart))
                    {
                        Found = TRUE;
                        Mask = ((PACCESS_ALLOWED_ACE)Ace)->Mask;
                        Flags = Ace->AceFlags;
                    }
                }
            }
            if (Sd)
                HeapFree(GetProcessHeap(), 0, Sd);
        }
        ok(Found && (Mask & FILE_GENERIC_READ) == FILE_GENERIC_READ,
           "dir Guests:R allow ACE missing\n");
        ok((Flags & (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE)) ==
           (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE),
           "dir Guests:R lacks OI|CI flags (0x%x)\n", Flags);

        sprintf(Args, "\"%s\" /E /R Guests", s_Dir);
        RunCacls(Args);
    }

    sprintf(Args, "\"%s\" /T /E /G Guests:R", s_Dir);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == 0, "dir /T /E /G exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, NULL, NULL) == 1,
           "/T did not grant Guests on nested file\n");
    }
    sprintf(Args, "\"%s\" /T /E /R Guests", s_Dir);
    RunCacls(Args);
    ResetDacl(s_Dir);
    ResetDacl(s_File);
}

static void TestConfirmationAndErrors(void)
{
    char Args[MAX_PATH + 64], ShortFile[MAX_PATH];
    DWORD Before;

    ResetDacl(s_File);
    Before = CountTotalAces(s_File);
    if (!GetShortPathNameA(s_File, ShortFile, sizeof(ShortFile)))
        strcpy(ShortFile, s_File);

    sprintf(Args, "%s /G Guests:F", ShortFile);
    if (RunCaclsConfirm(Args, 'N'))
    {
        ok(s_Run.ExitCode == 0, "/G answered N exit %lu\n", s_Run.ExitCode);
        ok(CountTotalAces(s_File) == Before &&
           CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, NULL, NULL) == 0,
           "/G answered N still replaced the DACL\n");
    }

    sprintf(Args, "\"%s\" /E /G NoSuchUser:R", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == ERROR_NONE_MAPPED,
           "unknown user exit %lu\n", s_Run.ExitCode);
        ok(s_Run.Err[0] != 0, "unknown user printed no error\n");
        ok(CountTotalAces(s_File) == Before, "unknown user changed DACL\n");
    }

    sprintf(Args, "\"%s\" /E /G Guests:Z", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode != 0, "invalid perm Z exit %lu\n", s_Run.ExitCode);
        ok(CountTotalAces(s_File) == Before, "invalid perm changed DACL\n");
    }

    sprintf(Args, "\"%s\" /R Guests", s_File);
    if (RunCacls(Args))
    {
        ok(s_Run.ExitCode == ERROR_INVALID_PARAMETER || s_Run.ExitCode != 0,
           "/R without /E exit %lu\n", s_Run.ExitCode);
    }

    sprintf(Args, "%s /G Guests:F Administrators:F", ShortFile);
    if (RunCaclsConfirm(Args, 'Y'))
    {
        DWORD Mask = 0;
        ok(s_Run.ExitCode == 0, "/G answered Y exit %lu err '%s'\n", s_Run.ExitCode, s_Run.Err);
        ok(CountAce(s_GuestsSid, ACCESS_ALLOWED_ACE_TYPE, &Mask, NULL) == 1 &&
           (Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS, "/G answered Y missing Guests:F\n");
        ok(CountTotalAces(s_File) == 2, "/G without /E did not replace whole DACL (%lu ACEs)\n",
           CountTotalAces(s_File));
    }
    ResetDacl(s_File);
}

START_TEST(cacls)
{
    SID_NAME_USE Use;
    DWORD SidSize = 0, DomainSize = 0;
    char Domain[256];
    char SubDir[MAX_PATH], SubFile[MAX_PATH];

    if (!LookupAccountNameA(NULL, "Guests", NULL, &SidSize, Domain, &DomainSize, &Use) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        skip("Guests account not available (%lu)\n", GetLastError());
        return;
    }
    s_GuestsSid = HeapAlloc(GetProcessHeap(), 0, SidSize);
    if (!s_GuestsSid || !LookupAccountNameA(NULL, "Guests", s_GuestsSid, &SidSize, Domain, &DomainSize, &Use))
    {
        skip("cannot resolve Guests SID\n");
        if (s_GuestsSid)
            HeapFree(GetProcessHeap(), 0, s_GuestsSid);
        return;
    }

    GetTempPathA(sizeof(s_Dir), s_Dir);
    strcat(s_Dir, "cacls_apitest");
    ResetDacl(s_Dir);
    RemoveDirectoryA(s_Dir);
    CreateDirectoryA(s_Dir, NULL);
    sprintf(s_File, "%s\\f.txt", s_Dir);
    CloseHandle(CreateFileA(s_File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));

    sprintf(SubDir, "%s\\Sub", s_Dir);
    CreateDirectoryA(SubDir, NULL);
    sprintf(SubFile, "%s\\g.txt", SubDir);
    CloseHandle(CreateFileA(SubFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));

    TestDirectoryDisplay();
    TestFileEdit();
    TestDirectoryInheritance();
    TestCanonicalOrderWithInheritedDeny();
    TestCallbackDenyOrder();
    TestConfirmationAndErrors();

    ResetDacl(SubFile);
    DeleteFileA(SubFile);
    RemoveDirectoryA(SubDir);
    DeleteFileA(s_File);
    RemoveDirectoryA(s_Dir);
    HeapFree(GetProcessHeap(), 0, s_GuestsSid);
}
