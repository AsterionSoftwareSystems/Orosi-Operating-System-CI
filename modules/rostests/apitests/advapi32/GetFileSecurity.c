/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for GetFileSecurity and SetFileSecurity on owner-only DACLs
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"
#include <aclapi.h>
#include <sddl.h>
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>

static BOOL
BuildDacl(PSID GuestsSid, PSID OwnerRightsSid, int Mode, PSECURITY_DESCRIPTOR *OutSd)
{
    EXPLICIT_ACCESS_W Ea[2];
    DWORD Count = 0, RelSize = 0, Err;
    PACL NewAcl = NULL;
    SECURITY_DESCRIPTOR AbsSd;
    PSECURITY_DESCRIPTOR RelSd;

    ZeroMemory(Ea, sizeof(Ea));
    if (Mode > 0)
    {
        Ea[Count].grfAccessPermissions = (Mode == 1) ? (READ_CONTROL | WRITE_DAC) :
                                         (Mode == 2) ? READ_CONTROL : WRITE_DAC;
        Ea[Count].grfAccessMode = (Mode == 1) ? DENY_ACCESS : GRANT_ACCESS;
        Ea[Count].grfInheritance = NO_INHERITANCE;
        Ea[Count].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        Ea[Count].Trustee.ptstrName = (LPWSTR)OwnerRightsSid;
        Count++;
    }
    Ea[Count].grfAccessPermissions = FILE_ALL_ACCESS;
    Ea[Count].grfAccessMode = GRANT_ACCESS;
    Ea[Count].grfInheritance = NO_INHERITANCE;
    Ea[Count].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    Ea[Count].Trustee.ptstrName = (LPWSTR)GuestsSid;
    Count++;

    Err = SetEntriesInAclW(Count, Ea, NULL, &NewAcl);
    if (Err != ERROR_SUCCESS)
        return FALSE;

    InitializeSecurityDescriptor(&AbsSd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorControl(&AbsSd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    SetSecurityDescriptorDacl(&AbsSd, TRUE, NewAcl, FALSE);
    if (!MakeSelfRelativeSD(&AbsSd, NULL, &RelSize) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        LocalFree(NewAcl);
        return FALSE;
    }
    RelSd = HeapAlloc(GetProcessHeap(), 0, RelSize);
    if (!RelSd || !MakeSelfRelativeSD(&AbsSd, RelSd, &RelSize))
    {
        HeapFree(GetProcessHeap(), 0, RelSd);
        LocalFree(NewAcl);
        return FALSE;
    }
    LocalFree(NewAcl);
    *OutSd = RelSd;
    return TRUE;
}

static BOOL
TokenHoldsOwner(PSID Owner)
{
    HANDLE Token = NULL;
    DWORD Size = 0, i;
    BOOL Found = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (!GetTokenInformation(Token, TokenUser, NULL, 0, &Size) && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        TOKEN_USER *Tu = HeapAlloc(GetProcessHeap(), 0, Size);
        if (Tu && GetTokenInformation(Token, TokenUser, Tu, Size, &Size))
            Found = EqualSid(Owner, Tu->User.Sid);
        HeapFree(GetProcessHeap(), 0, Tu);
    }
    Size = 0;
    if (!Found &&
        !GetTokenInformation(Token, TokenGroups, NULL, 0, &Size) && GetLastError() == ERROR_INSUFFICIENT_BUFFER)
    {
        TOKEN_GROUPS *Tg = HeapAlloc(GetProcessHeap(), 0, Size);
        if (Tg && GetTokenInformation(Token, TokenGroups, Tg, Size, &Size))
        {
            for (i = 0; i < Tg->GroupCount; i++)
            {
                if ((Tg->Groups[i].Attributes & SE_GROUP_ENABLED) && EqualSid(Owner, Tg->Groups[i].Sid))
                {
                    Found = TRUE;
                    break;
                }
            }
        }
        HeapFree(GetProcessHeap(), 0, Tg);
    }
    CloseHandle(Token);
    return Found;
}

static NTSTATUS
OpenWithAccess(const WCHAR *Path, ACCESS_MASK Mask)
{
    UNICODE_STRING NtPath;
    OBJECT_ATTRIBUTES Oa;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;
    HANDLE Handle = NULL;

    if (!RtlDosPathNameToNtPathName_U((PWSTR)Path, &NtPath, NULL, NULL))
        return STATUS_OBJECT_NAME_NOT_FOUND;
    InitializeObjectAttributes(&Oa, &NtPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&Handle, Mask, &Oa, &Io, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          FILE_OPEN, FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (Handle)
        CloseHandle(Handle);
    RtlFreeUnicodeString(&NtPath);
    return Status;
}

static BOOL
CallerIsOwner(const WCHAR *Path)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    PSID Owner = NULL;
    BOOL Result = FALSE;

    if (GetNamedSecurityInfoW((LPWSTR)Path, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                              &Owner, NULL, NULL, NULL, &Sd) == ERROR_SUCCESS)
        Result = TokenHoldsOwner(Owner);
    LocalFree(Sd);
    return Result;
}

static void
CheckGuestsOnly(const char *PathA, const WCHAR *PathW, PSECURITY_DESCRIPTOR Sd)
{
    UCHAR Buf[512];
    DWORD Need = 0;
    BOOL Ret;
    NTSTATUS Status;

    ok(SetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Sd),
       "initial SetFileSecurityW failed with %lu\n", GetLastError());

    Status = OpenWithAccess(PathW, READ_CONTROL | SYNCHRONIZE);
    ok(Status == STATUS_ACCESS_DENIED, "READ_CONTROL|SYNCHRONIZE status 0x%08lx\n", (ULONG)Status);
    Status = OpenWithAccess(PathW, READ_CONTROL);
    ok(Status == STATUS_SUCCESS, "READ_CONTROL status 0x%08lx\n", (ULONG)Status);
    Status = OpenWithAccess(PathW, WRITE_DAC);
    ok(Status == STATUS_SUCCESS, "WRITE_DAC status 0x%08lx\n", (ULONG)Status);

    SetLastError(ERROR_SUCCESS);
    Ret = GetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Buf, sizeof(Buf), &Need);
    ok(Ret, "GetFileSecurityW on Guests:F failed with %lu\n", GetLastError());

    SetLastError(ERROR_SUCCESS);
    Ret = GetFileSecurityA(PathA, DACL_SECURITY_INFORMATION, Buf, sizeof(Buf), &Need);
    ok(Ret, "GetFileSecurityA on Guests:F failed with %lu\n", GetLastError());

    SetLastError(ERROR_SUCCESS);
    Ret = SetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Sd);
    ok(Ret, "SetFileSecurityW on Guests:F failed with %lu\n", GetLastError());

    SetLastError(ERROR_SUCCESS);
    Ret = SetFileSecurityA(PathA, DACL_SECURITY_INFORMATION, Sd);
    ok(Ret, "SetFileSecurityA on Guests:F failed with %lu\n", GetLastError());
}

static void
CheckOwnerRightsModes(const WCHAR *PathW, PSID GuestsSid, PSID OwnerRightsSid)
{
    PSECURITY_DESCRIPTOR Sd = NULL;
    UCHAR Buf[512];
    DWORD Need = 0;
    HANDLE File;
    BOOL Ret;
    int Mode;

    for (Mode = 1; Mode <= 3; Mode++)
    {
        File = CreateFileW(PathW, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(File != INVALID_HANDLE_VALUE, "CreateFileW mode %d failed with %lu\n", Mode, GetLastError());
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);

        ok(BuildDacl(GuestsSid, OwnerRightsSid, Mode, &Sd), "BuildDacl mode %d failed\n", Mode);
        if (!Sd)
            continue;
        ok(SetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Sd), "setup mode %d failed with %lu\n", Mode, GetLastError());

        SetLastError(ERROR_SUCCESS);
        Ret = GetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Buf, sizeof(Buf), &Need);
        if (Mode == 2)
            ok(Ret, "GetFileSecurityW with OWNER RIGHTS:Allow RC failed with %lu\n", GetLastError());
        else
            ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "GetFileSecurityW mode %d ret %d err %lu\n", Mode, Ret, GetLastError());

        SetLastError(ERROR_SUCCESS);
        Ret = SetFileSecurityW(PathW, DACL_SECURITY_INFORMATION, Sd);
        if (Mode == 3)
            ok(Ret, "SetFileSecurityW with OWNER RIGHTS:Allow WD failed with %lu\n", GetLastError());
        else
            ok(!Ret && GetLastError() == ERROR_ACCESS_DENIED, "SetFileSecurityW mode %d ret %d err %lu\n", Mode, Ret, GetLastError());

        HeapFree(GetProcessHeap(), 0, Sd);
        Sd = NULL;
        ok(DeleteFileW(PathW), "DeleteFileW mode %d failed with %lu\n", Mode, GetLastError());
    }
}

static VOID
TestLabelQuery(PCWSTR FileW)
{
    BYTE Buffer[1024];
    PSECURITY_DESCRIPTOR Sd = (PSECURITY_DESCRIPTOR)Buffer;
    DWORD Needed = 0;
    PACL Sacl = NULL;
    BOOL Present = FALSE, Defaulted = FALSE, Ret;
    SYSTEM_MANDATORY_LABEL_ACE *LabelAce;

    /* A label-only query must need no more than READ_CONTROL (Win11).
     * On a volume without persistent ACLs there is nothing to read. */
    SetLastError(0xdeadbeef);
    Ret = GetFileSecurityW(FileW, LABEL_SECURITY_INFORMATION, Sd, sizeof(Buffer), &Needed);
    ok(Ret, "GetFileSecurityW(LABEL_SECURITY_INFORMATION) failed with %lu\n", GetLastError());
    if (!Ret)
        return;

    ok(GetSecurityDescriptorSacl(Sd, &Present, &Sacl, &Defaulted),
       "GetSecurityDescriptorSacl failed with %lu\n", GetLastError());
    /* The query itself is the contract under test (READ_CONTROL is enough
     * for a label query). A file without a label legitimately has no SACL;
     * when a SACL is present its first ACE must be the mandatory label. */
    if (!Present || Sacl == NULL || Sacl->AceCount == 0)
        return;

    if (GetAce(Sacl, 0, (PVOID *)&LabelAce))
    {
        ok(LabelAce->Header.AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE,
           "first SACL ACE is type %u, expected SYSTEM_MANDATORY_LABEL_ACE_TYPE\n", LabelAce->Header.AceType);
        ok(*RtlSubAuthoritySid(&LabelAce->SidStart, 0) >= SECURITY_MANDATORY_LOW_RID &&
           *RtlSubAuthoritySid(&LabelAce->SidStart, 0) <= SECURITY_MANDATORY_SYSTEM_RID,
           "unexpected label RID %lu\n", *RtlSubAuthoritySid(&LabelAce->SidStart, 0));
    }
    else
    {
        ok(FALSE, "GetAce failed with %lu\n", GetLastError());
    }
}

START_TEST(GetFileSecurity)
{
    char DirA[MAX_PATH], FileA[MAX_PATH];
    WCHAR DirW[MAX_PATH], FileW[MAX_PATH], DenyW[MAX_PATH], OrW[MAX_PATH];
    DWORD Size = 0, DomainSize = 0;
    SID_NAME_USE Use;
    WCHAR Domain[128];
    PSID GuestsSid = NULL, OwnerRightsSid = NULL;
    PSECURITY_DESCRIPTOR GuestsOnlySd = NULL;
    HANDLE File;

    LookupAccountNameW(NULL, L"Guests", NULL, &Size, Domain, &DomainSize, &Use);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
    {
        skip("Guests account not found (%lu)\n", GetLastError());
        return;
    }
    GuestsSid = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!GuestsSid || !LookupAccountNameW(NULL, L"Guests", GuestsSid, &Size, Domain, &DomainSize, &Use))
    {
        skip("LookupAccountNameW(Guests) failed (%lu)\n", GetLastError());
        HeapFree(GetProcessHeap(), 0, GuestsSid);
        return;
    }
    if (!ConvertStringSidToSidW(L"S-1-3-4", &OwnerRightsSid) ||
        !BuildDacl(GuestsSid, OwnerRightsSid, 0, &GuestsOnlySd))
    {
        skip("cannot build test security descriptors\n");
        goto Done;
    }

    GetTempPathA(ARRAYSIZE(DirA), DirA);
    StringCchCatA(DirA, ARRAYSIZE(DirA), "filesec_apitest");
    CreateDirectoryA(DirA, NULL);
    MultiByteToWideChar(CP_ACP, 0, DirA, -1, DirW, ARRAYSIZE(DirW));

    StringCchPrintfA(FileA, ARRAYSIZE(FileA), "%s\\u.txt", DirA);
    StringCchPrintfW(FileW, ARRAYSIZE(FileW), L"%s\\u.txt", DirW);
    StringCchPrintfW(DenyW, ARRAYSIZE(DenyW), L"%s\\d.txt", DirW);
    StringCchPrintfW(OrW, ARRAYSIZE(OrW), L"%s\\o.txt", DirW);

    DeleteFileA(FileA);
    File = CreateFileA(FileA, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileA failed with %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);

    if (!CallerIsOwner(FileW))
    {
        skip("caller is not the file owner\n");
        DeleteFileA(FileA);
        goto Done;
    }

    TestLabelQuery(FileW);

    CheckGuestsOnly(FileA, FileW, GuestsOnlySd);
    ok(DeleteFileA(FileA), "DeleteFileA failed with %lu\n", GetLastError());

    CheckOwnerRightsModes(DenyW, GuestsSid, OwnerRightsSid);
    CheckOwnerRightsModes(OrW, GuestsSid, OwnerRightsSid);
    ok(RemoveDirectoryW(DirW), "RemoveDirectoryW failed with %lu\n", GetLastError());

Done:
    HeapFree(GetProcessHeap(), 0, GuestsOnlySd);
    LocalFree(OwnerRightsSid);
    HeapFree(GetProcessHeap(), 0, GuestsSid);
}
