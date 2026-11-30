/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     CreateProcess and requestedExecutionLevel (ERROR_ELEVATION_REQUIRED)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winbase.h>
#include <winuser.h>
#include <lm.h>
#include <sddl.h>

#ifndef TokenElevationTypeLimited
#define TokenElevationTypeDefault 1
#define TokenElevationTypeFull    2
#define TokenElevationTypeLimited 3
#endif

#define ELEVREQ_TEST_USER     L"LntElevReqAdmin"
#define ELEVREQ_TEST_PASSWORD L"Lnt!ElevReq#2026q"

static const char ManifestFormat[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
    "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">"
    "<trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\"><security><requestedPrivileges>"
    "<requestedExecutionLevel level=\"%s\" uiAccess=\"false\"/>"
    "</requestedPrivileges></security></trustInfo></assembly>";

static BOOL
MakeImage(PCWSTR Path, PCSTR Level)
{
    WCHAR Self[MAX_PATH];
    CHAR Manifest[1024];
    HANDLE Update;

    if (!GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self)))
        return FALSE;
    if (!CopyFileW(Self, Path, FALSE))
        return FALSE;

    StringCbPrintfA(Manifest, sizeof(Manifest), ManifestFormat, Level);
    Update = BeginUpdateResourceW(Path, TRUE);
    if (!Update)
        return FALSE;
    if (!UpdateResourceW(Update, (LPCWSTR)RT_MANIFEST, MAKEINTRESOURCEW(1),
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                         Manifest, (DWORD)strlen(Manifest)))
    {
        EndUpdateResourceW(Update, TRUE);
        return FALSE;
    }
    return EndUpdateResourceW(Update, FALSE);
}

static BOOL
MakeUnmanifestedImage(PCWSTR Path)
{
    WCHAR Self[MAX_PATH];

    if (!GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self)))
        return FALSE;
    return CopyFileW(Self, Path, FALSE);
}

static BOOL
MakeNoRunLevelImage(PCWSTR Path)
{
    WCHAR Self[MAX_PATH];
    CHAR Manifest[1024];
    HANDLE Update;

    if (!GetModuleFileNameW(NULL, Self, ARRAYSIZE(Self)))
        return FALSE;
    if (!CopyFileW(Self, Path, FALSE))
        return FALSE;

    StringCbCopyA(Manifest, sizeof(Manifest),
                  "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                  "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">"
                  "<assemblyIdentity name=\"NoRunLevel\" version=\"1.0.0.0\" "
                  "processorArchitecture=\"*\" type=\"win32\"/></assembly>");
    Update = BeginUpdateResourceW(Path, TRUE);
    if (!Update)
        return FALSE;
    if (!UpdateResourceW(Update, (LPCWSTR)RT_MANIFEST, MAKEINTRESOURCEW(1),
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                         Manifest, (DWORD)strlen(Manifest)))
    {
        EndUpdateResourceW(Update, TRUE);
        return FALSE;
    }
    return EndUpdateResourceW(Update, FALSE);
}

static BOOL
IsElevated(HANDLE Token)
{
    TOKEN_ELEVATION Elevation;
    DWORD Length;
    HANDLE Process = NULL;
    BOOL Ret;

    if (!Token)
    {
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Process))
            return TRUE;
        Token = Process;
    }
    Ret = GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Length);
    if (Process)
        CloseHandle(Process);
    return !Ret || Elevation.TokenIsElevated;
}

static DWORD
GetTokenDword(HANDLE Token, TOKEN_INFORMATION_CLASS Class)
{
    DWORD Value = 0xdeadbeef, Size;

    GetTokenInformation(Token, Class, &Value, sizeof(Value), &Size);
    return Value;
}

static DWORD
ReadEnableLua(void)
{
    HKEY Key;
    DWORD Value = 0, Size = sizeof(Value), Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                      0, KEY_READ, &Key) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExW(Key, L"EnableLUA", NULL, &Type, (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
        Value = 0;
    RegCloseKey(Key);
    return Value;
}

/* A local user that is a member of Administrators, logged on interactively: with EnableLUA=1 the
   token is the filtered half of a pair (T-LIM), with EnableLUA=0 a plain administrator (T-ADM). */
static HANDLE
LogonTestAdministrator(BOOL *UserCreated)
{
    USER_INFO_1 User = { 0 };
    LOCALGROUP_MEMBERS_INFO_0 Member;
    BYTE AdminsBuffer[SECURITY_MAX_SID_SIZE], UserBuffer[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(AdminsBuffer), UserSize = sizeof(UserBuffer);
    WCHAR GroupName[256], Domain[256];
    DWORD NameLength = ARRAYSIZE(GroupName), DomainLength = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    NET_API_STATUS NetStatus;
    HANDLE Token = NULL;

    *UserCreated = FALSE;
    NetUserDel(NULL, ELEVREQ_TEST_USER);
    User.usri1_name = ELEVREQ_TEST_USER;
    User.usri1_password = ELEVREQ_TEST_PASSWORD;
    User.usri1_priv = USER_PRIV_USER;
    User.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetStatus = NetUserAdd(NULL, 1, (LPBYTE)&User, NULL);
    if (NetStatus != NERR_Success)
    {
        skip("NetUserAdd failed %lu; the split-administrator checks need a local user\n", NetStatus);
        return NULL;
    }
    *UserCreated = TRUE;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminsBuffer, &Size) ||
        !LookupAccountSidW(NULL, AdminsBuffer, GroupName, &NameLength, Domain, &DomainLength, &Use))
    {
        skip("Cannot resolve the Administrators alias: %lu\n", GetLastError());
        return NULL;
    }
    /* by SID (level 0): the ".\\name" form of level 3 is not mapped on every system */
    DomainLength = ARRAYSIZE(Domain);
    if (!LookupAccountNameW(NULL, ELEVREQ_TEST_USER, UserBuffer, &UserSize, Domain, &DomainLength, &Use))
    {
        skip("Cannot resolve the test user: %lu\n", GetLastError());
        return NULL;
    }
    Member.lgrmi0_sid = UserBuffer;
    NetStatus = NetLocalGroupAddMembers(NULL, GroupName, 0, (LPBYTE)&Member, 1);
    if (NetStatus != NERR_Success)
    {
        skip("NetLocalGroupAddMembers(%ls) failed %lu\n", GroupName, NetStatus);
        return NULL;
    }

    if (!LogonUserW(ELEVREQ_TEST_USER, L".", ELEVREQ_TEST_PASSWORD,
                    LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Token))
    {
        skip("LogonUserW failed %lu\n", GetLastError());
        return NULL;
    }
    return Token;
}

static BOOL
Is32BitX86Image(PCWSTR Path)
{
    HANDLE File;
    IMAGE_DOS_HEADER DosHeader;
    IMAGE_FILE_HEADER FileHeader;
    DWORD Signature, Read;
    DWORD Machine = 0;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    if (ReadFile(File, &DosHeader, sizeof(DosHeader), &Read, NULL) &&
        Read == sizeof(DosHeader) && DosHeader.e_magic == IMAGE_DOS_SIGNATURE &&
        SetFilePointer(File, DosHeader.e_lfanew, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
        ReadFile(File, &Signature, sizeof(Signature), &Read, NULL) &&
        Read == sizeof(Signature) && Signature == IMAGE_NT_SIGNATURE &&
        ReadFile(File, &FileHeader, sizeof(FileHeader), &Read, NULL) &&
        Read == sizeof(FileHeader))
        Machine = FileHeader.Machine;

    CloseHandle(File);
    return Machine == IMAGE_FILE_MACHINE_I386;
}

static DWORD
Launch(HANDLE Token, PCWSTR Path, PWSTR Environment)
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR CmdLine[MAX_PATH + 2];
    DWORD Flags = CREATE_SUSPENDED | (Environment ? CREATE_UNICODE_ENVIRONMENT : 0);
    BOOL Ret;

    StringCchPrintfW(CmdLine, ARRAYSIZE(CmdLine), L"\"%s\"", Path);
    SetLastError(0xdeadbeef);
    if (Token)
        Ret = CreateProcessAsUserW(Token, Path, CmdLine, NULL, NULL, FALSE, Flags, Environment, NULL, &si, &pi);
    else
        Ret = CreateProcessW(Path, CmdLine, NULL, NULL, FALSE, Flags, Environment, NULL, &si, &pi);
    if (!Ret)
        return GetLastError();
    TerminateProcess(pi.hProcess, 0);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ERROR_SUCCESS;
}

static HANDLE
MakeNonAdminToken(void)
{
    BYTE AdminsBuffer[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(AdminsBuffer);
    SID_AND_ATTRIBUTES Deny;
    HANDLE Process, Restricted = NULL;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminsBuffer, &Size))
        return NULL;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT,
                          &Process))
        return NULL;
    Deny.Sid = AdminsBuffer;
    Deny.Attributes = 0;
    if (!CreateRestrictedToken(Process, DISABLE_MAX_PRIVILEGE, 1, &Deny, 0, NULL, 0, NULL, &Restricted))
        Restricted = NULL;
    CloseHandle(Process);
    return Restricted;
}

START_TEST(ElevationRequired)
{
    WCHAR Dir[MAX_PATH], Admin[MAX_PATH], Invoker[MAX_PATH], Highest[MAX_PATH];
    WCHAR InvokerEnv[] = L"__COMPAT_LAYER=RunAsInvoker\0SystemRoot=C:\\Windows\0";
    WCHAR PlainEnv[] = L"SystemRoot=C:\\Windows\0";
    HANDLE Restricted, Self, Split = NULL;
    DWORD Error, RunnerType = 0, Lua, Type, Elevation;
    BOOL UserCreated = FALSE;

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(Admin, ARRAYSIZE(Admin), L"%selev_admin.exe", Dir);
    StringCchPrintfW(Invoker, ARRAYSIZE(Invoker), L"%selev_invoker.exe", Dir);
    StringCchPrintfW(Highest, ARRAYSIZE(Highest), L"%selev_highest.exe", Dir);

    if (!MakeImage(Admin, "requireAdministrator") ||
        !MakeImage(Invoker, "asInvoker") ||
        !MakeImage(Highest, "highestAvailable"))
    {
        skip("Cannot build the test images (error %lu)\n", GetLastError());
        goto Cleanup;
    }

    Lua = ReadEnableLua();
    Error = Launch(NULL, Invoker, NULL);
    ok(Error == ERROR_SUCCESS, "asInvoker: got %lu\n", Error);
    Error = Launch(NULL, Highest, NULL);
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Self))
    {
        RunnerType = GetTokenDword(Self, TokenElevationType);
        CloseHandle(Self);
    }
    if (RunnerType == TokenElevationTypeLimited)
        ok(Error == ERROR_ELEVATION_REQUIRED, "highestAvailable from the filtered runner: got %lu\n", Error);
    else
        ok(Error == ERROR_SUCCESS, "highestAvailable: got %lu\n", Error);

    /* with the policy off nothing asks for elevation, whoever the caller is (Windows starts the program) */
    Error = Launch(NULL, Admin, NULL);
    if (IsElevated(NULL))
        ok(Error == ERROR_SUCCESS, "elevated caller: got %lu\n", Error);
    else if (Lua == 1)
        ok(Error == ERROR_ELEVATION_REQUIRED, "non-elevated caller: got %lu\n", Error);
    else
        ok(Error == ERROR_SUCCESS, "non-elevated caller with EnableLUA=0: got %lu, Windows starts the program\n", Error);

    Restricted = MakeNonAdminToken();
    if (!Restricted || IsElevated(Restricted))
    {
        skip("No non-elevated token available\n");
    }
    else
    {
        Error = Launch(Restricted, Admin, PlainEnv);
        if (Lua == 1)
            ok(Error == ERROR_ELEVATION_REQUIRED, "requireAdministrator: got %lu\n", Error);
        else
            ok(Error != ERROR_ELEVATION_REQUIRED, "requireAdministrator with EnableLUA=0: got %lu, Windows asks nothing\n", Error);
        trace("requireAdministrator from the restricted token (EnableLUA=%lu): %lu\n", Lua, Error);

        Error = Launch(Restricted, Admin, InvokerEnv);
        ok(Error != ERROR_ELEVATION_REQUIRED, "RunAsInvoker: got %lu\n", Error);

        /* a restricted copy keeps the source token's elevation type: from a filtered runner it is
           still Limited and highestAvailable asks for elevation, like the runner row above */
        Error = Launch(Restricted, Highest, PlainEnv);
        if (GetTokenDword(Restricted, TokenElevationType) == TokenElevationTypeLimited)
            ok(Error == ERROR_ELEVATION_REQUIRED, "highestAvailable from a restricted Limited token: got %lu\n", Error);
        else
            ok(Error != ERROR_ELEVATION_REQUIRED, "highestAvailable: got %lu\n", Error);

        Error = Launch(Restricted, Invoker, PlainEnv);
        ok(Error != ERROR_ELEVATION_REQUIRED, "asInvoker: got %lu\n", Error);
    }
    if (Restricted)
        CloseHandle(Restricted);

    /* The manifest cases with a real logon token (T-LIM when EnableLUA=1, T-ADM when 0) */
    Split = LogonTestAdministrator(&UserCreated);
    if (Split)
    {
        Type = GetTokenDword(Split, TokenElevationType);
        Elevation = GetTokenDword(Split, TokenElevation);
        trace("EnableLUA=%lu: the administrator's logon token has type %lu, elevation %lu\n", Lua, Type, Elevation);
        if (Lua == 1)
        {
            TOKEN_LINKED_TOKEN Link = { NULL };
            DWORD Size;

            ok(Type == TokenElevationTypeLimited, "EnableLUA=1: interactive administrator type %lu, expected %u\n",
               Type, TokenElevationTypeLimited);
            ok(Elevation == 0, "EnableLUA=1: the filtered token reports elevation %lu\n", Elevation);

            Error = Launch(Split, Highest, PlainEnv);
            ok(Error == ERROR_ELEVATION_REQUIRED, "highestAvailable from T-LIM: got %lu, expected 740\n", Error);
            Error = Launch(Split, Admin, PlainEnv);
            ok(Error == ERROR_ELEVATION_REQUIRED, "requireAdministrator from T-LIM: got %lu, expected 740\n", Error);
            /* these rows only need "not 740"; the error itself says whether the runner could
               assign the token (0) or lacked SeAssignPrimaryTokenPrivilege (1314) */
            Error = Launch(Split, Invoker, PlainEnv);
            ok(Error != ERROR_ELEVATION_REQUIRED, "asInvoker from T-LIM: got %lu\n", Error);
            trace("asInvoker from T-LIM: %lu\n", Error);
            Error = Launch(Split, Highest, InvokerEnv);
            ok(Error != ERROR_ELEVATION_REQUIRED, "highestAvailable + RunAsInvoker from T-LIM: got %lu\n", Error);
            trace("highestAvailable + RunAsInvoker from T-LIM: %lu\n", Error);

            /* the other half: an identification-level copy without SeTcbPrivilege, enough to query */
            if (GetTokenInformation(Split, TokenLinkedToken, &Link, sizeof(Link), &Size) && Link.LinkedToken)
            {
                ok(GetTokenDword(Link.LinkedToken, TokenElevationType) == TokenElevationTypeFull,
                   "the linked token is not the full half\n");
                ok(GetTokenDword(Link.LinkedToken, TokenElevation) == 1,
                   "the full half reports elevation %lu\n", GetTokenDword(Link.LinkedToken, TokenElevation));
                CloseHandle(Link.LinkedToken);
            }
            else
            {
                ok(FALSE, "TokenLinkedToken failed: %lu\n", GetLastError());
            }
        }
        else
        {
            ok(Type == TokenElevationTypeDefault, "EnableLUA=0: administrator type %lu, expected %u\n",
               Type, TokenElevationTypeDefault);
            ok(Elevation == 1, "EnableLUA=0: the administrator reports elevation %lu\n", Elevation);
            Error = Launch(Split, Highest, PlainEnv);
            ok(Error != ERROR_ELEVATION_REQUIRED, "highestAvailable from T-ADM: got %lu\n", Error);
            trace("highestAvailable from T-ADM: %lu\n", Error);
            Error = Launch(Split, Admin, PlainEnv);
            ok(Error != ERROR_ELEVATION_REQUIRED, "requireAdministrator from T-ADM: got %lu\n", Error);
            trace("requireAdministrator from T-ADM: %lu\n", Error);
        }
        CloseHandle(Split);
    }
    if (UserCreated)
        NetUserDel(NULL, ELEVREQ_TEST_USER);

Cleanup:
    DeleteFileW(Admin);
    DeleteFileW(Invoker);
    DeleteFileW(Highest);
}

static BOOL
AreInstallerDetectionPoliciesEnabled(void)
{
    HKEY PolicyKey;
    DWORD EnableLUA = 0;
    DWORD EnableInstaller = 0;
    DWORD Size;
    LONG Result;

    Result = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                          L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                          0,
                          KEY_READ,
                          &PolicyKey);
    if (Result != ERROR_SUCCESS)
        return FALSE;

    Size = sizeof(EnableLUA);
    RegQueryValueExW(PolicyKey, L"EnableLUA", NULL, NULL, (LPBYTE)&EnableLUA, &Size);

    Size = sizeof(EnableInstaller);
    Result = RegQueryValueExW(PolicyKey, L"EnableInstallerDetection", NULL, NULL,
                              (LPBYTE)&EnableInstaller, &Size);
    RegCloseKey(PolicyKey);

    return EnableLUA == 1 && Result == ERROR_SUCCESS && EnableInstaller == 1;
}

START_TEST(InstallerDetection)
{
    WCHAR Dir[MAX_PATH], SetupExe[MAX_PATH], SetupInvoker[MAX_PATH], SetupNoLevel[MAX_PATH];
    WCHAR PlainEnv[] = L"SystemRoot=C:\\Windows\0";
    HANDLE Restricted;
    DWORD Error;

    /* kernel32_apitest.exe has no manifest (version.rc and UI language .rc only),
       so the copied image is truly unmanifested */
    if (!AreInstallerDetectionPoliciesEnabled())
    {
        skip("EnableLUA or EnableInstallerDetection not both set to 1\n");
        return;
    }

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(SetupExe, ARRAYSIZE(SetupExe), L"%ssetup_d1_test.exe", Dir);
    StringCchPrintfW(SetupInvoker, ARRAYSIZE(SetupInvoker), L"%ssetup_d1_asInvoker.exe", Dir);
    StringCchPrintfW(SetupNoLevel, ARRAYSIZE(SetupNoLevel), L"%ssetup_d1_noLevel.exe", Dir);

    if (!MakeUnmanifestedImage(SetupExe) ||
        !MakeImage(SetupInvoker, "asInvoker") ||
        !MakeNoRunLevelImage(SetupNoLevel))
    {
        skip("Cannot build the test images (error %lu)\n", GetLastError());
        goto Cleanup;
    }

    Restricted = MakeNonAdminToken();
    if (!Restricted || IsElevated(Restricted))
    {
        skip("No non-elevated token available\n");
    }
    else
    {
        Error = Launch(Restricted, SetupExe, PlainEnv);
        if (Is32BitX86Image(SetupExe))
            ok(Error == ERROR_ELEVATION_REQUIRED, "unmanifested setup.exe: got %lu (expected %lu)\n",
               Error, (DWORD)ERROR_ELEVATION_REQUIRED);
        else
            ok(Error != ERROR_ELEVATION_REQUIRED,
               "non-x86-32 target: installer detection does not apply, got %lu\n", Error);

        Error = Launch(Restricted, SetupInvoker, PlainEnv);
        ok(Error != ERROR_ELEVATION_REQUIRED,
           "manifested asInvoker setup.exe: got %lu (should not be elevation required)\n", Error);

        Error = Launch(Restricted, SetupNoLevel, PlainEnv);
        if (Is32BitX86Image(SetupNoLevel))
            ok(Error == ERROR_ELEVATION_REQUIRED,
               "manifest without requestedExecutionLevel setup.exe: got %lu (expected %lu)\n",
               Error, (DWORD)ERROR_ELEVATION_REQUIRED);
        else
            ok(Error != ERROR_ELEVATION_REQUIRED,
               "non-x86-32 target: installer detection does not apply, got %lu\n", Error);
    }
    if (Restricted)
        CloseHandle(Restricted);

Cleanup:
    DeleteFileW(SetupExe);
    DeleteFileW(SetupInvoker);
    DeleteFileW(SetupNoLevel);
}
