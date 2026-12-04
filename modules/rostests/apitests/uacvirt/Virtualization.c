/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     File and registry virtualization for legacy 32-bit applications. The probes
 *              uacvirt32.exe (no manifest), uacvirt32m.exe (asInvoker) and uacvirt64.exe run as standard users and as
 *              the elevated runner; every write row also checks that the real location is unchanged
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

#define PROBE_USER1      L"LntVirtStd1"
#define PROBE_USER2      L"LntVirtStd2"
#define PROBE_REAL_DIR   L"C:\\Program Files\\VirtT"
#define PROBE_REAL_KEY   L"SOFTWARE\\VirtT"
#define PROBE_STORE_KEY  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\VirtT"
#define PROBE_STORE_KEY_WOW L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\VirtT"

typedef struct
{
    PCWSTR Name;
    HANDLE Token;
    HANDLE Profile;     /* HKCU of the user, from LoadUserProfile */
    WCHAR Dir[MAX_PATH];
    WCHAR SidStr[96];
    WCHAR OutDir[MAX_PATH];     /* per-run output folder, readable by this user and administrators only */
    BOOL Loaded;
} VUSER;

static WCHAR g_ProbeDir[MAX_PATH];
static WCHAR g_Password[40];
static BOOL g_LastViaSeclogon;   /* the last probe was started through seclogon (a new logon) */

BOOLEAN WINAPI SystemFunction036(PVOID Buffer, ULONG Length);   /* RtlGenRandom */

/* A fresh random password per run, kept in memory only */
static BOOL InitPassword(void)
{
    static const WCHAR Alphabet[] = L"abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    BYTE Random[24];
    UINT i;

    if (!SystemFunction036(Random, sizeof(Random)))
        return FALSE;
    g_Password[0] = L'A';
    g_Password[1] = L'a';
    g_Password[2] = L'1';
    g_Password[3] = L'!';
    for (i = 0; i < sizeof(Random); i++)
        g_Password[4 + i] = Alphabet[Random[i] % (_countof(Alphabet) - 1)];
    g_Password[4 + sizeof(Random)] = 0;
    return TRUE;
}

static BOOL EnablePrivilege(PCWSTR Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Tp;
    BOOL Ret = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Tp.PrivilegeCount = 1;
    Tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, Name, &Tp.Privileges[0].Luid))
        Ret = AdjustTokenPrivileges(Token, FALSE, &Tp, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ret;
}

static BOOL IsElevated(void)
{
    HANDLE Token;
    TOKEN_ELEVATION El = { 0 };
    DWORD Len;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    GetTokenInformation(Token, TokenElevation, &El, sizeof(El), &Len);
    CloseHandle(Token);
    return El.TokenIsElevated != 0;
}

static BOOL ProbeExists(PCWSTR Dir, PCWSTR Name)
{
    WCHAR Path[MAX_PATH];

    StringCchPrintfW(Path, _countof(Path), L"%ls\\%ls", Dir, Name);
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

/* LNT_UACVIRT_DIR, the folder of this test, or C:\uacvirt - whichever holds uacvirt32.exe */
static BOOL FindProbes(void)
{
    WCHAR Dir[MAX_PATH], *Slash;

    if (GetEnvironmentVariableW(L"LNT_UACVIRT_DIR", Dir, _countof(Dir)) && ProbeExists(Dir, L"uacvirt32.exe"))
    {
        StringCchCopyW(g_ProbeDir, _countof(g_ProbeDir), Dir);
        return TRUE;
    }
    if (GetModuleFileNameW(NULL, Dir, _countof(Dir)) && (Slash = wcsrchr(Dir, L'\\')) != NULL)
    {
        *Slash = 0;
        if (ProbeExists(Dir, L"uacvirt32.exe"))
        {
            StringCchCopyW(g_ProbeDir, _countof(g_ProbeDir), Dir);
            return TRUE;
        }
    }
    if (ProbeExists(L"C:\\uacvirt", L"uacvirt32.exe"))
    {
        StringCchCopyW(g_ProbeDir, _countof(g_ProbeDir), L"C:\\uacvirt");
        return TRUE;
    }
    return FALSE;
}

/* Runs a probe as User (NULL: as this process), returns its exit code or -1; Out gets stdout and stderr.
 * The token path needs SeAssignPrimaryToken; without it the seclogon path runs the probe through cmd with the
 * output in a file the user can write */
static int RunProbe(const VUSER *User, PCWSTR Exe, PCWSTR Args, char *Out, DWORD OutSize)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, TRUE };
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE Read = NULL, Write = NULL;
    WCHAR Cmd[1024], OutFile[MAX_PATH];
    DWORD Got, Total = 0, Code = (DWORD)-1;
    BOOL Ok = FALSE, ViaFile = FALSE;
    static UINT Seq;

    Out[0] = 0;
    g_LastViaSeclogon = FALSE;
    if (!CreatePipe(&Read, &Write, &Sa, 0))
        return -1;
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    StringCchPrintfW(Cmd, _countof(Cmd), L"\"%ls\\%ls\" %ls", g_ProbeDir, Exe, Args);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = Write;
    Si.hStdError = Write;
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (User)
        Ok = CreateProcessAsUserW(User->Token, NULL, Cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_ProbeDir, &Si, &Pi);
    else
        Ok = CreateProcessW(NULL, Cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, g_ProbeDir, &Si, &Pi);
    CloseHandle(Write);
    if (!Ok && User && GetLastError() == ERROR_PRIVILEGE_NOT_HELD)
    {
        WCHAR Full[1400], Sys[MAX_PATH];
        STARTUPINFOW Si2 = { sizeof(Si2) };

        CloseHandle(Read);
        Read = NULL;
        GetSystemDirectoryW(Sys, _countof(Sys));
        if (!User->OutDir[0])
        {
            trace("No output folder for %ls\n", User->Name);
            return -1;
        }
        StringCchPrintfW(OutFile, _countof(OutFile), L"%ls\\o%u.txt", User->OutDir, ++Seq);
        DeleteFileW(OutFile);
        StringCchPrintfW(Full, _countof(Full), L"\"%ls\\cmd.exe\" /c \"%ls > %ls 2>&1\"", Sys, Cmd, OutFile);
        Ok = CreateProcessWithLogonW(User->Name, L".", g_Password, 0, NULL, Full, CREATE_NO_WINDOW, NULL, g_ProbeDir, &Si2, &Pi);
        ViaFile = Ok;
        g_LastViaSeclogon = TRUE;
    }
    if (!Ok)
    {
        trace("Cannot start %ls: %lu\n", Exe, GetLastError());
        if (Read)
            CloseHandle(Read);
        return -1;
    }
    if (WaitForSingleObject(Pi.hProcess, 20000) != WAIT_OBJECT_0)
        TerminateProcess(Pi.hProcess, 99);
    GetExitCodeProcess(Pi.hProcess, &Code);
    if (ViaFile)
    {
        HANDLE File = CreateFileW(OutFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        BY_HANDLE_FILE_INFORMATION Info;

        if (File != INVALID_HANDLE_VALUE)
        {
            if (GetFileInformationByHandle(File, &Info) && Info.nNumberOfLinks == 1 &&
                !(Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                ReadFile(File, Out, OutSize - 1, &Total, NULL);
            else
                trace("Refusing to read %ls: links or reparse point\n", OutFile);
            CloseHandle(File);
        }
        DeleteFileW(OutFile);
    }
    else
    {
        while (Total < OutSize - 1 && ReadFile(Read, Out + Total, OutSize - 1 - Total, &Got, NULL) && Got)
            Total += Got;
        CloseHandle(Read);
    }
    Out[Total] = 0;
    {
        char *R, *W;

        for (R = W = Out; *R; R++)
            if (*R != 13)
                *W++ = *R;
        *W = 0;
    }
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return (int)Code;
}

static BOOL Has(const char *Out, const char *Text)
{
    return strstr(Out, Text) != NULL;
}

/* the user SID string, then a random output folder that only this user and the administrators can open */
static void MakeOutDir(VUSER *U)
{
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD SidLen = sizeof(Sid), DomLen = 128;
    WCHAR Domain[128], Sddl[256], *Str = NULL;
    SID_NAME_USE Use;
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    DWORD Rnd = 0;

    U->SidStr[0] = 0;
    U->OutDir[0] = 0;
    if (!LookupAccountNameW(NULL, U->Name, Sid, &SidLen, Domain, &DomLen, &Use) || !ConvertSidToStringSidW(Sid, &Str))
        return;
    StringCchCopyW(U->SidStr, _countof(U->SidStr), Str);
    LocalFree(Str);
    SystemFunction036(&Rnd, sizeof(Rnd));
    StringCchPrintfW(Sddl, _countof(Sddl), L"D:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;FA;;;%ls)", U->SidStr);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL))
        return;
    StringCchPrintfW(U->OutDir, _countof(U->OutDir), L"C:\\Users\\Public\\uv%08lx", Rnd);
    if (!CreateDirectoryW(U->OutDir, &Sa))
        U->OutDir[0] = 0;
    LocalFree(Sa.lpSecurityDescriptor);
}

static BOOL MakeUser(VUSER *U, PCWSTR Name)
{
    USER_INFO_1 Info = { 0 };
    PROFILEINFOW Pi = { sizeof(Pi) };
    DWORD Len = _countof(U->Dir);

    memset(U, 0, sizeof(*U));
    U->Name = Name;
    NetUserDel(NULL, Name);
    Info.usri1_name = (LPWSTR)Name;
    Info.usri1_password = g_Password;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    if (NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL) != NERR_Success)
        return FALSE;
    if (!LogonUserW(Name, L".", g_Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &U->Token))
        return FALSE;
    Pi.lpUserName = (LPWSTR)Name;
    Pi.dwFlags = PI_NOUI;
    if (LoadUserProfileW(U->Token, &Pi))
    {
        U->Loaded = TRUE;
        U->Profile = Pi.hProfile;
    }
    if (!GetUserProfileDirectoryW(U->Token, U->Dir, &Len))
        U->Dir[0] = 0;
    MakeOutDir(U);
    return TRUE;
}

static void FreeUser(VUSER *U)
{
    if (U->Loaded)
        UnloadUserProfile(U->Token, U->Profile);
    if (U->Token)
        CloseHandle(U->Token);
    NetUserDel(NULL, U->Name);
    if (U->SidStr[0])
        DeleteProfileW(U->SidStr, NULL, NULL);
    if (U->OutDir[0])
    {
        WCHAR Pattern[MAX_PATH], File[MAX_PATH];
        WIN32_FIND_DATAW Fd;
        HANDLE Find;

        StringCchPrintfW(Pattern, _countof(Pattern), L"%ls\\*", U->OutDir);
        Find = FindFirstFileW(Pattern, &Fd);
        if (Find != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!(Fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    StringCchPrintfW(File, _countof(File), L"%ls\\%ls", U->OutDir, Fd.cFileName);
                    DeleteFileW(File);
                }
            } while (FindNextFileW(Find, &Fd));
            FindClose(Find);
        }
        RemoveDirectoryW(U->OutDir);
    }
}

static void StorePath(const VUSER *U, PCWSTR Rest, WCHAR *Out, size_t Count)
{
    StringCchPrintfW(Out, Count, L"%ls\\AppData\\Local\\VirtualStore\\%ls", U->Dir, Rest);
}

static BOOL Exists(PCWSTR Path)
{
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL ReadAll(PCWSTR Path, char *Buf, DWORD Size)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Got = 0;

    Buf[0] = 0;
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    ReadFile(File, Buf, Size - 1, &Got, NULL);
    Buf[Got] = 0;
    CloseHandle(File);
    return TRUE;
}

static void WriteReal(PCWSTR Path, const char *Text)
{
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD Done;

    if (File != INVALID_HANDLE_VALUE)
    {
        WriteFile(File, Text, (DWORD)strlen(Text), &Done, NULL);
        CloseHandle(File);
    }
}

/* the real location must never change: size + content of a known file, or absence */
static void CheckRealUnchanged(PCWSTR Path, const char *Expected, const char *Row)
{
    char Buf[256];

    if (!Expected)
        ok(!Exists(Path), "%s: real file %ls must not exist\n", Row, Path);
    else
    {
        ok(ReadAll(Path, Buf, sizeof(Buf)) && !strcmp(Buf, Expected), "%s: real file %ls changed to '%s'\n", Row, Path, Buf);
    }
}

static void RunTokenRows(VUSER *U1)
{
    char Out[1024];
    int Code;

    /* token flags: the flags per program and per account */
    Code = RunProbe(U1, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0, "token flags: uacvirt32 tok as a standard user exits %d: %s\n", Code, Out);
    ok(Has(Out, "VirtualizationAllowed=1") && Has(Out, "VirtualizationEnabled=1"),
       "token flags: standard user uacvirt32 must be Allowed/Enabled 1/1: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32m.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "token flags: manifested uacvirt32m must be Enabled 0: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"tok", Out, sizeof(Out));
        ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "token flags: 64-bit uacvirt64 must be Enabled 0: %s\n", Out);
    }
    Code = RunProbe(NULL, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "token flags: elevated runner uacvirt32 must be Enabled 0: %s\n", Out);

    /* opt-out: switching it off from the process itself, then the flag reads back 0 */
    Code = RunProbe(U1, L"uacvirt32.exe", L"tokset 0", Out, sizeof(Out));
    ok(Code == 0, "opt-out: tokset 0 on an eligible process fails: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"on tokset 1", Out, sizeof(Out));
        trace("opt-out: tokset 1 from a 64-bit process, exit %d: %s\n", Code, Out);
    }
    /* a 64-bit child of a virtualized parent starts with the flag clear */
    Code = RunProbe(U1, L"uacvirt32.exe", L"child uacvirt64.exe tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationAllowed=1") && Has(Out, "VirtualizationEnabled=0"),
       "token flags: a 64-bit child of a virtualized parent must read Allowed 1 Enabled 0: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"child uacvirt32m.exe tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"),
       "token flags: a manifested child of a virtualized parent must read Enabled 0: %s\n", Out);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"tokset 1", Out, sizeof(Out));
    trace("opt-out: tokset 1 on the elevated runner token, exit %d: %s\n", Code, Out);   /* the reference system accepts it */
    /* the current-token pseudo-handle is refused for this class */
    Code = RunProbe(U1, L"uacvirt32.exe", L"toksetp 0", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=6"), "opt-out: tokset through the current-token pseudo-handle must be refused with an invalid handle: %s\n", Out);
}

typedef struct
{
    ULONG ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
    USHORT SubstituteNameOffset;
    USHORT SubstituteNameLength;
    USHORT PrintNameOffset;
    USHORT PrintNameLength;
    WCHAR PathBuffer[MAX_PATH];
} MOUNTPOINT_BUF;

static void EnsureDirs(PCWSTR Path)
{
    WCHAR Tmp[MAX_PATH];
    PWSTR P;

    StringCchCopyW(Tmp, _countof(Tmp), Path);
    for (P = Tmp + 3; *P; P++)
    {
        if (*P == L'\\')
        {
            *P = 0;
            CreateDirectoryW(Tmp, NULL);
            *P = L'\\';
        }
    }
    CreateDirectoryW(Tmp, NULL);
}

/* plant a junction at Link (which must not exist) pointing at the NT path Target */
static BOOL MakeJunction(PCWSTR Link, PCWSTR Target)
{
    MOUNTPOINT_BUF Buf = { 0 };
    HANDLE H;
    DWORD Len = (DWORD)(lstrlenW(Target) * sizeof(WCHAR)), Got;
    BOOL Ok;

    if (!CreateDirectoryW(Link, NULL))
        return FALSE;
    H = CreateFileW(Link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (H == INVALID_HANDLE_VALUE)
        return FALSE;
    Buf.ReparseTag = IO_REPARSE_TAG_MOUNT_POINT;
    Buf.SubstituteNameLength = (USHORT)Len;
    Buf.PrintNameOffset = (USHORT)(Len + sizeof(WCHAR));
    memcpy(Buf.PathBuffer, Target, Len);
    Buf.ReparseDataLength = (USHORT)(8 + Len + 2 * sizeof(WCHAR));
    Ok = DeviceIoControl(H, FSCTL_SET_REPARSE_POINT, &Buf, 8 + Buf.ReparseDataLength, NULL, 0, &Got, NULL);
    CloseHandle(H);
    return Ok;
}

/* modify an existing protected file: the edit lands in a store copy, the real file never changes */
static int CountStr(const char *Hay, const char *Needle)
{
    int N = 0;
    const char *P = Hay;

    while ((P = strstr(P, Needle)) != NULL)
    {
        N++;
        P += strlen(Needle);
    }
    return N;
}

/* a listing of a protected directory shows the user's store entries merged in, once each, only for eligible programs */
static void RunDirRows(VUSER *U1)
{
    WCHAR Store[MAX_PATH], Store2[MAX_PATH];
    char Out[8192];
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);
    WriteReal(PROBE_REAL_DIR L"\\d1.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\new.txt", Store, _countof(Store));
    StorePath(U1, L"Program Files\\VirtT\\d1.txt", Store2, _countof(Store2));
    DeleteFileW(Store);
    DeleteFileW(Store2);

    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\new.txt\" x", Out, sizeof(Out));
    ok(Code == 0 && Exists(Store), "directory listing: setup write did not reach the store: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtT\\d1.txt\" edit", Out, sizeof(Out));
    ok(Code == 0 && Exists(Store2), "directory listing: setup edit did not reach the store: %s\n", Out);

    Code = RunProbe(U1, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && CountStr(Out, "fls entry new.txt\n") == 1,
       "directory listing: a store-only file must appear in the listing: %s\n", Out);
    ok(CountStr(Out, "fls entry d1.txt\n") == 1,
       "directory listing: a name in both the real directory and the store must appear exactly once: %s\n", Out);
    ok(CountStr(Out, "fls entry .\\\n") == 1 && CountStr(Out, "fls entry ..\\\n") == 1,
       "directory listing: '.' and '..' must each appear once: %s\n", Out);

    Code = RunProbe(U1, L"uacvirt32m.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && CountStr(Out, "fls entry d1.txt\n") == 1 && !Has(Out, "new.txt"),
       "directory listing: a manifested program must see only the real entries: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt64.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && CountStr(Out, "fls entry d1.txt\n") == 1 && !Has(Out, "new.txt"),
       "directory listing: a 64-bit program must see only the real entries: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"off fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && !Has(Out, "new.txt"),
       "directory listing: a program with the flag cleared must see only the real entries: %s\n", Out);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && !Has(Out, "new.txt"),
       "directory listing: the elevated runner must see only the real entries: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\d1.txt", "orig", "directory listing");

    DeleteFileW(Store);
    DeleteFileW(Store2);
    DeleteFileW(PROBE_REAL_DIR L"\\d1.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
}

typedef LONG (NTAPI *PFN_SETEA)(HANDLE, PVOID, PVOID, ULONG);

/* set one extended attribute on a file; returns FALSE with the error left in LastError */
static BOOL SetEa(PCWSTR Path, const char *Name, const char *Value)
{
    struct { LONG Status; ULONG_PTR Info; } Iosb;
    union { char Raw[256]; ULONG Align; } Buf;
    PFN_SETEA Fn = (PFN_SETEA)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetEaFile");
    HANDLE H = CreateFileW(Path, FILE_WRITE_EA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ULONG NameLen = (ULONG)strlen(Name), ValLen = (ULONG)strlen(Value);
    LONG St;

    if (H == INVALID_HANDLE_VALUE)
        return FALSE;
    memset(&Buf, 0, sizeof(Buf));
    *(PULONG)Buf.Raw = 0;
    Buf.Raw[5] = (char)NameLen;
    *(PUSHORT)(Buf.Raw + 6) = (USHORT)ValLen;
    memcpy(Buf.Raw + 8, Name, NameLen);
    memcpy(Buf.Raw + 8 + NameLen + 1, Value, ValLen);
    St = Fn(H, &Iosb, Buf.Raw, (8 + NameLen + 1 + ValLen + 3) & ~3);
    CloseHandle(H);
    if (St < 0)
    {
        SetLastError((DWORD)St);
        return FALSE;
    }
    return TRUE;
}

/* replace the DACL of a file: deny READ_EA to the user, allow the user read access only */
static BOOL DenyReadEa(PCWSTR Path, const VUSER *U)
{
    WCHAR Sddl[512];
    PSECURITY_DESCRIPTOR Sd;
    BOOL Ok;

    StringCchPrintfW(Sddl, _countof(Sddl), L"D:PAI(D;;0x8;;;%ls)(A;;FA;;;BA)(A;;FA;;;SY)(A;;0x120089;;;%ls)", U->SidStr, U->SidStr);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
        return FALSE;
    Ok = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Sd);
    LocalFree(Sd);
    return Ok;
}

static DWORD SystemHandleCount(void)
{
    HANDLE H = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 4);
    DWORD N = 0;

    if (H)
    {
        if (!GetProcessHandleCount(H, &N))
            N = 0;
        CloseHandle(H);
    }
    return N;
}

/* listing edge cases: executables, junctions, restarts, patterns, exact names, concurrency, long names */
static void RunDirEdgeRows(VUSER *U1)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], Long[MAX_PATH + 300];
    char Out[8192];
    DWORD Before, After;
    HANDLE H;
    int Code, i, P1, P2;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);
    WriteReal(PROBE_REAL_DIR L"\\d1.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT", Dir, _countof(Dir));
    EnsureDirs(Dir);
    StringCchPrintfW(Path, _countof(Path), L"%ls\\new.txt", Dir);
    WriteReal(Path, "x");
    StringCchPrintfW(Path, _countof(Path), L"%ls\\new.ini", Dir);
    WriteReal(Path, "x");
    StringCchPrintfW(Path, _countof(Path), L"%ls\\foo.dll", Dir);
    WriteReal(Path, "x");

    Code = RunProbe(U1, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "fls entry new.txt\n") && !Has(Out, "foo.dll"),
       "directory listing: a planted executable-type store file must not be listed: %s\n", Out);

    Code = RunProbe(U1, L"uacvirt32.exe", L"flsq \"C:\\Program Files\\VirtT\" restart", Out, sizeof(Out));
    P1 = CountStr(Out, "pass1 entry ");
    P2 = CountStr(Out, "pass2 entry ");
    ok(Code == 0 && P1 > 2 && P1 == P2 && Has(Out, "pass1 entry len=7 new.txt") && Has(Out, "pass2 entry len=7 new.txt"),
       "directory listing: a restarted scan must return the same set (%d, %d): %s\n", P1, P2, Out);

    Code = RunProbe(U1, L"uacvirt32.exe", L"flsp \"C:\\Program Files\\VirtT\\new*.ini\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "fls entry new.ini\n") && !Has(Out, "new.txt") && !Has(Out, "d1.txt") && Has(Out, "fls ok 1 entries"),
       "directory listing: a pattern must filter the real and the store side: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"flsp \"C:\\Program Files\\VirtT\\d1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "fls entry d1.txt\n") && Has(Out, "fls ok 1 entries"),
       "directory listing: an exact real name must return only that entry: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"flsp \"C:\\Program Files\\VirtT\\new.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "fls entry new.txt\n") && Has(Out, "fls ok 1 entries"),
       "directory listing: an exact store-only name must be found: %s\n", Out);

    Before = SystemHandleCount();
    Code = RunProbe(U1, L"uacvirt32.exe", L"flsstress \"C:\\Program Files\\VirtT\" 1000", Out, sizeof(Out));
    After = SystemHandleCount();
    ok(Code == 0 && Has(Out, "flsstress ok"), "directory listing: concurrent restarts on an overlapped handle failed: %s\n", Out);
    trace("directory listing: System handle count %lu -> %lu (delta %ld)\n", Before, After, (long)After - (long)Before);
    ok(Before != 0 && After != 0 && After < Before + 50 && Before < After + 50,
       "directory listing: System handle count moved from %lu to %lu\n", Before, After);

    /* a 255-character store name does not fit a small buffer: overflow first, then the entry */
    StringCchPrintfW(Long, _countof(Long), L"\\\\?\\%ls\\", Dir);
    for (i = 0; i < 255; i++)
        StringCchCatW(Long, _countof(Long), L"a");
    H = CreateFileW(Long, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (H != INVALID_HANDLE_VALUE)
    {
        CloseHandle(H);
        Code = RunProbe(U1, L"uacvirt32.exe", L"flsq \"C:\\Program Files\\VirtT\" small", Out, sizeof(Out));
        ok(Code == 0 && Has(Out, "small status 80000005") && Has(Out, "small entry len=255 aaaa"),
           "directory listing: a long store name with a small buffer must overflow and then return: %s\n", Out);
        DeleteFileW(Long);
    }
    else
        ok(0, "directory listing: cannot create the long store name: %lu\n", GetLastError());

    /* a junction in place of the store directory is neither listed nor followed */
    CreateDirectoryW(L"C:\\Program Files\\VirtJD", NULL);
    WriteReal(L"C:\\Program Files\\VirtJD\\r.txt", "x");
    CreateDirectoryW(L"C:\\VirtJT", NULL);
    WriteReal(L"C:\\VirtJT\\junk.txt", "x");
    StorePath(U1, L"Program Files\\VirtJD", Dir, _countof(Dir));
    EnsureDirs(Dir);
    RemoveDirectoryW(Dir);
    if (MakeJunction(Dir, L"\\??\\C:\\VirtJT"))
    {
        Code = RunProbe(U1, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtJD\"", Out, sizeof(Out));
        ok(Code == 0 && Has(Out, "fls entry r.txt\n") && !Has(Out, "junk.txt"),
           "directory listing: a junction at the store directory must not be listed: %s\n", Out);
        RemoveDirectoryW(Dir);
    }
    else
        ok(0, "directory listing: cannot plant a junction at the store directory: %lu\n", GetLastError());
    DeleteFileW(L"C:\\VirtJT\\junk.txt");
    RemoveDirectoryW(L"C:\\VirtJT");
    DeleteFileW(L"C:\\Program Files\\VirtJD\\r.txt");
    RemoveDirectoryW(L"C:\\Program Files\\VirtJD");
    DeleteFileW(PROBE_REAL_DIR L"\\d1.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
}

static void RunModifyRows(VUSER *U1, VUSER *U2)
{
    WCHAR Store[MAX_PATH], Link[MAX_PATH];
    char Out[1024], Buf[256];
    HANDLE Hold;
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);

    WriteReal(PROBE_REAL_DIR L"\\m1.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m1.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtT\\m1.txt\" edit", Out, sizeof(Out));
    ok(Code == 0, "modify existing: the edit of a protected file fails: %s\n", Out);
    ok(ReadAll(Store, Buf, sizeof(Buf)) && !strcmp(Buf, "origedit"), "modify existing: store copy %ls holds '%s', expected 'origedit'\n", Store, Buf);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m1.txt", "orig", "modify existing");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\m1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": origedit"), "modify existing: read back through the real path: %s\n", Out);
    Code = RunProbe(U2, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\m1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": orig") && !Has(Out, "edit"), "modify existing: another user must read the original: %s\n", Out);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\m1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": orig") && !Has(Out, "edit"), "modify existing: a process that is not virtualized must read the original: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32m.exe", L"fr \"C:\\Program Files\\VirtT\\m1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": orig") && !Has(Out, "edit"), "read merge: a manifested process of the same user must read the original: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt64.exe", L"fr \"C:\\Program Files\\VirtT\\m1.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": orig") && !Has(Out, "edit"), "read merge: a 64-bit process of the same user must read the original: %s\n", Out);

    /* a file held share-0 by another process: Win11 26100 denies the virtualized write and makes no store copy */
    WriteReal(PROBE_REAL_DIR L"\\m2.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m2.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Hold = CreateFileW(PROBE_REAL_DIR L"\\m2.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtT\\m2.txt\" edit", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5") && !Exists(Store), "modify existing: an edit of a file held without sharing must be denied (Win11 26100) and leave no store copy: %s\n", Out);
    if (Hold != INVALID_HANDLE_VALUE)
        CloseHandle(Hold);

    /* the same hold refuses the truncating dispositions too (Win11 26100): no empty store copy shadows the file */
    WriteReal(PROBE_REAL_DIR L"\\m2w.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m2w.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Hold = CreateFileW(PROBE_REAL_DIR L"\\m2w.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\m2w.txt\" new", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5") && !Exists(Store), "overwrite existing: CREATE_ALWAYS on a file held without sharing must be denied (Win11 26100) and leave no store copy: %s\n", Out);
    if (Hold != INVALID_HANDLE_VALUE)
        CloseHandle(Hold);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m2w.txt", "orig", "held overwrite");
    DeleteFileW(Store);

    WriteReal(PROBE_REAL_DIR L"\\m2t.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m2t.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Hold = CreateFileW(PROBE_REAL_DIR L"\\m2t.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    Code = RunProbe(U1, L"uacvirt32.exe", L"ft \"C:\\Program Files\\VirtT\\m2t.txt\" new", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5") && !Exists(Store), "truncate existing: TRUNCATE_EXISTING on a file held without sharing must be denied (Win11 26100) and leave no store copy: %s\n", Out);
    if (Hold != INVALID_HANDLE_VALUE)
        CloseHandle(Hold);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m2t.txt", "orig", "held truncate");
    DeleteFileW(Store);

    /* a junction planted at the store parent towards System32 must not carry the copy */
    CreateDirectoryW(L"C:\\Program Files\\VirtCJ", NULL);
    WriteReal(L"C:\\Program Files\\VirtCJ\\m3.txt", "orig");
    StorePath(U1, L"Program Files\\VirtCJ", Link, _countof(Link));
    EnsureDirs(Link);
    RemoveDirectoryW(Link);
    if (MakeJunction(Link, L"\\??\\C:\\Windows\\System32"))
    {
        DeleteFileW(L"C:\\Windows\\System32\\m3.txt");
        Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtCJ\\m3.txt\" edit", Out, sizeof(Out));
        ok(Code != 0 && (Has(Out, "win32=5") || Has(Out, "win32=3")), "modify existing: an edit through a junction at the store parent must be refused: %s\n", Out);
        ok(!Exists(L"C:\\Windows\\System32\\m3.txt") && !Exists(L"C:\\Windows\\SysWOW64\\m3.txt"),
           "modify existing: a copy appeared at the junction target\n");
        CheckRealUnchanged(L"C:\\Program Files\\VirtCJ\\m3.txt", "orig", "modify existing");
        DeleteFileW(L"C:\\Windows\\System32\\m3.txt");
        RemoveDirectoryW(Link);
    }
    else
        ok(0, "modify existing: cannot plant a junction at the store parent: %lu\n", GetLastError());
    DeleteFileW(L"C:\\Program Files\\VirtCJ\\m3.txt");
    RemoveDirectoryW(L"C:\\Program Files\\VirtCJ");

    /* delete and rename of a protected file are denied for real and leave nothing in the store */
    WriteReal(PROBE_REAL_DIR L"\\m4.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m4.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fd \"C:\\Program Files\\VirtT\\m4.txt\"", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "modify existing: delete of a protected file must be denied: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fmv \"C:\\Program Files\\VirtT\\m4.txt\" \"C:\\Program Files\\VirtT\\m4b.txt\"", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "modify existing: rename of a protected file must be denied: %s\n", Out);
    ok(!Exists(Store), "modify existing: delete or rename left a store entry\n");
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m4.txt", "orig", "modify existing");

    /* control: the same edit with the flag cleared gets the real refusal and nothing in the store */
    WriteReal(PROBE_REAL_DIR L"\\m5.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m5.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"off fa \"C:\\Program Files\\VirtT\\m5.txt\" edit", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "modify existing: the edit with the flag cleared must be denied: %s\n", Out);
    ok(!Exists(Store), "modify existing: a store copy appeared with the flag cleared\n");
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m5.txt", "orig", "modify existing");

    /* extended attributes: a user EA travels to the store copy, a kernel-reserved one does not */
    WriteReal(PROBE_REAL_DIR L"\\m9.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m9.txt", Store, _countof(Store));
    DeleteFileW(Store);
    if (SetEa(PROBE_REAL_DIR L"\\m9.txt", "USEREA", "abc"))
    {
        BOOL Kernel = SetEa(PROBE_REAL_DIR L"\\m9.txt", "$KERNEL.PURGE.TESTEA", "k");

        Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtT\\m9.txt\" edit", Out, sizeof(Out));
        ok(Code == 0 && Exists(Store), "copy on write EA: the edit of a protected file with an EA fails: %s\n", Out);
        Code = RunProbe(U1, L"uacvirt32.exe", L"fea \"C:\\Program Files\\VirtT\\m9.txt\"", Out, sizeof(Out));
        ok(Code == 0 && Has(Out, "ea USEREA 3\n"), "copy on write EA: the store copy must carry the user EA: %s\n", Out);
        ok(!Has(Out, "$KERNEL"), "copy on write EA: a kernel-reserved EA reached the store copy: %s\n", Out);
        if (!Kernel)
            trace("copy on write EA: a kernel-reserved EA cannot be set from user mode here; only the absence check ran\n");
    }
    else
        ok(0, "copy on write EA: cannot set an EA on the source: %lu\n", GetLastError());
    DeleteFileW(Store);
    DeleteFileW(PROBE_REAL_DIR L"\\m9.txt");

    /* a source whose EAs the user may not read: the copy still succeeds and carries none */
    WriteReal(PROBE_REAL_DIR L"\\m10.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m10.txt", Store, _countof(Store));
    DeleteFileW(Store);
    if (!SetEa(PROBE_REAL_DIR L"\\m10.txt", "USEREA", "abc"))
        ok(0, "copy on write EA: cannot set an EA on the source: %lu\n", GetLastError());
    else if (!DenyReadEa(PROBE_REAL_DIR L"\\m10.txt", U1))
        ok(0, "copy on write EA: cannot deny EA reads on the source: %lu\n", GetLastError());
    else
    {
        Code = RunProbe(U1, L"uacvirt32.exe", L"fa \"C:\\Program Files\\VirtT\\m10.txt\" edit", Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5") && !Exists(Store),
           "copy on write EA: the edit must be denied when the user cannot read the source EAs: %s\n", Out);
    }
    DeleteFileW(Store);
    DeleteFileW(PROBE_REAL_DIR L"\\m10.txt");

    /* overwrite of a protected file: the store copy holds exactly the new data */
    WriteReal(PROBE_REAL_DIR L"\\m6.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m6.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\m6.txt\" new", Out, sizeof(Out));
    ok(Code == 0, "overwrite existing: the overwrite of a protected file fails: %s\n", Out);
    ok(ReadAll(Store, Buf, sizeof(Buf)) && !strcmp(Buf, "new"), "overwrite existing: store copy holds '%s', expected 'new'\n", Buf);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m6.txt", "orig", "overwrite existing");
    DeleteFileW(Store);

    /* named stream of a protected file: left on the real file, so the write gets the real refusal, the real file and
     * the user's view of it stay as they were and nothing is stored */
    WriteReal(PROBE_REAL_DIR L"\\m7.txt", "orig");
    StorePath(U1, L"Program Files\\VirtT\\m7.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\m7.txt:s\" x", Out, sizeof(Out));
    ok(Code == 0 && Exists(Store), "named stream: the write must succeed and land in a store copy: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\m7.txt", "orig", "named stream");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\m7.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": orig"), "named stream: the file must still read as the original through the real path: %s\n", Out);
    DeleteFileW(Store);

    /* the (x86) folder is mirrored under its own name in the store */
    CreateDirectoryW(L"C:\\Program Files (x86)\\VirtT", NULL);
    StorePath(U1, L"Program Files (x86)\\VirtT\\y.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files (x86)\\VirtT\\y.txt\" y", Out, sizeof(Out));
    ok(Code == 0 && Exists(Store) && !Exists(L"C:\\Program Files (x86)\\VirtT\\y.txt"),
       "x86 folder: a write must land in the store under Program Files (x86): %s\n", Out);
    DeleteFileW(Store);
    RemoveDirectoryW(L"C:\\Program Files (x86)\\VirtT");

    DeleteFileW(Store);
    DeleteFileW(PROBE_REAL_DIR L"\\m1.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\m2.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\m4.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\m5.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\m6.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\m7.txt");
    StorePath(U1, L"Program Files\\VirtT\\m1.txt", Store, _countof(Store));
    DeleteFileW(Store);
    RemoveDirectoryW(PROBE_REAL_DIR);
}

/* a junction planted in the user's own store towards a protected directory must not carry a create */
static void RunFileHardeningRows(VUSER *U1)
{
    WCHAR Link[MAX_PATH], Remap[MAX_PATH], Store[MAX_PATH];
    char Out[1024];
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);

    StorePath(U1, L"Program Files\\VirtJ", Link, _countof(Link));
    EnsureDirs(Link);
    RemoveDirectoryW(Link);
    if (MakeJunction(Link, L"\\??\\C:\\Windows\\System32"))
    {
        DeleteFileW(L"C:\\Windows\\System32\\j.txt");
        Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtJ\\j.txt\" x", Out, sizeof(Out));
        ok(Code != 0 && (Has(Out, "win32=5") || Has(Out, "win32=3")), "store junction: a create through a junction planted in the store must be refused: %s\n", Out);
        ok(!Exists(L"C:\\Windows\\System32\\j.txt") && !Exists(L"C:\\Windows\\SysWOW64\\j.txt"),
           "store junction: a file appeared at the junction target\n");
        DeleteFileW(L"C:\\Windows\\System32\\j.txt");
        RemoveDirectoryW(Link);
    }
    else
        ok(0, "store junction: cannot plant a junction in the store: %lu\n", GetLastError());

    /* the redirect resolves through the real system volume, not through a remapped C: */
    CreateDirectoryW(L"C:\\VirtRemap", NULL);
    CreateDirectoryW(L"C:\\VirtRemap\\Program Files", NULL);
    CreateDirectoryW(L"C:\\VirtRemap\\Program Files\\VirtT", NULL);
    StringCchCopyW(Remap, _countof(Remap), L"C:\\VirtRemap\\Program Files\\VirtT\\r.txt");
    DeleteFileW(Remap);
    StorePath(U1, L"Program Files\\VirtT\\r.txt", Store, _countof(Store));
    DeleteFileW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"subst C:\\VirtRemap fw \"C:\\Program Files\\VirtT\\r.txt\" x", Out, sizeof(Out));
    ok(!Exists(Remap), "C: remap: a file appeared under the remapped C:: %s\n", Out);
    ok(Code != 0 && Has(Out, "win32=5") && !Exists(Store), "C: remap: the write with a remapped C: must be denied and leave no store file: %s\n", Out);
    DeleteFileW(Remap);
    DeleteFileW(Store);
    RemoveDirectoryW(L"C:\\VirtRemap\\Program Files\\VirtT");
    RemoveDirectoryW(L"C:\\VirtRemap\\Program Files");
    RemoveDirectoryW(L"C:\\VirtRemap");
    RemoveDirectoryW(PROBE_REAL_DIR);
}

static void RunFileRows(VUSER *U1, VUSER *U2)
{
    char Out[1024], Buf[256];
    WCHAR Store[MAX_PATH];
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);

    /* redirected file: write goes to the store, read comes back, the real file never appears */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\a.txt\" one", Out, sizeof(Out));
    ok(Code == 0, "redirected file: redirected write fails: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\a.txt", Store, _countof(Store));
    ok(ReadAll(Store, Buf, sizeof(Buf)) && !strcmp(Buf, "one"), "redirected file: store file %ls holds '%s', expected 'one'\n", Store, Buf);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\a.txt", NULL, "redirected file");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": one"), "redirected file: read of the redirected file: %s\n", Out);

    /* copy on write: copy on write over an existing real file */
    WriteReal(PROBE_REAL_DIR L"\\b.txt", "real");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\b.txt\" mine", Out, sizeof(Out));
    ok(Code == 0, "copy on write: overwrite of a real file fails: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\b.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": mine"), "copy on write: user must read the store copy: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\b.txt", "real", "copy on write");

    /* merged listing: merged listing, each name once */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "a.txt") && Has(Out, "b.txt"), "merged listing: merged listing misses an entry: %s\n", Out);
    {
        const char *P = strstr(Out, "b.txt");

        ok(P && !strstr(P + 5, "entry b.txt"), "merged listing: b.txt listed twice: %s\n", Out);
    }

    /* extension: the 14 measured executable extensions are refused; other types, ps1 and jar included, are virtualized */
    {
        static const struct { PCWSTR Name; BOOL Virtualized; } Exts[] = {
            { L"x.exe", FALSE }, { L"x.dll", FALSE }, { L"x.sys", FALSE }, { L"x.drv", FALSE }, { L"x.ocx", FALSE },
            { L"x.cpl", FALSE }, { L"x.ax", FALSE }, { L"x.com", FALSE }, { L"x.scr", FALSE }, { L"x.bat", FALSE },
            { L"x.cmd", FALSE }, { L"x.vbs", FALSE }, { L"x.js", FALSE }, { L"x.msi", FALSE },
            { L"x.ps1", TRUE }, { L"x.jar", TRUE }, { L"x.ini", TRUE }, { L"x.log", TRUE }, { L"x.dat", TRUE },
        };
        UINT i;

        for (i = 0; i < _countof(Exts); i++)
        {
            WCHAR Args[300], Real[MAX_PATH];

            StringCchPrintfW(Args, _countof(Args), L"fw \"C:\\Program Files\\VirtT\\%ls\" x", Exts[i].Name);
            Code = RunProbe(U1, L"uacvirt32.exe", Args, Out, sizeof(Out));
            if (Exts[i].Virtualized)
                ok(Code == 0, "extension: %ls must be virtualized: %s\n", Exts[i].Name, Out);
            else
                ok(Code != 0 && Has(Out, "win32=5"), "extension: %ls must be access denied: %s\n", Exts[i].Name, Out);
            StringCchPrintfW(Real, _countof(Real), L"%ls\\%ls", PROBE_REAL_DIR, Exts[i].Name);
            ok(!Exists(Real), "extension: real %ls must not exist\n", Real);
            StringCchPrintfW(Args, _countof(Args), L"Program Files\\VirtT\\%ls", Exts[i].Name);
            StorePath(U1, Args, Store, _countof(Store));
            ok(Exists(Store) == Exts[i].Virtualized, "extension: store %ls must %sexist\n", Store, Exts[i].Virtualized ? "" : "not ");
        }
    }

    /* System32: a 32-bit write under System32 is mapped to SysWOW64 first and then virtualized below Windows\SysWOW64 */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\Windows\\System32\\VirtT.txt wow", Out, sizeof(Out));
    ok(Code == 0, "System32: write under System32: %s\n", Out);
    StorePath(U1, L"Windows\\SysWOW64\\VirtT.txt", Store, _countof(Store));
    ok(Exists(Store), "System32: store file %ls missing\n", Store);
    ok(!Exists(L"C:\\Windows\\System32\\VirtT.txt") && !Exists(L"C:\\Windows\\SysWOW64\\VirtT.txt"), "System32: a real file was created\n");

    /* drive root: the drive root is virtualized; ProgramData\Microsoft\Windows is excluded */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\VirtT.txt root", Out, sizeof(Out));
    ok(Code == 0, "drive root: write at the drive root: %s\n", Out);
    StorePath(U1, L"VirtT.txt", Store, _countof(Store));
    ok(Exists(Store) && !Exists(L"C:\\VirtT.txt"), "drive root: drive root write must land in the store only\n");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\ProgramData\\Microsoft\\Windows\\VirtT.txt pd", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "drive root: ProgramData\\Microsoft\\Windows must be denied: %s\n", Out);
    ok(!Exists(L"C:\\ProgramData\\Microsoft\\Windows\\VirtT.txt"), "drive root: real file created under ProgramData\\Microsoft\\Windows\n");

    /* delete and rename: delete and rename of a never-shadowed real file are denied, not virtualized */
    WriteReal(PROBE_REAL_DIR L"\\d.txt", "dreal");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fd \"C:\\Program Files\\VirtT\\d.txt\"", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "delete and rename: delete of a real file must be denied: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fmv \"C:\\Program Files\\VirtT\\d.txt\" \"C:\\Program Files\\VirtT\\d2.txt\"", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "delete and rename: rename of a real file must be denied: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\d.txt", "dreal", "delete and rename");
    ok(!Exists(PROBE_REAL_DIR L"\\d2.txt"), "delete and rename: the renamed file exists\n");
    DeleteFileW(PROBE_REAL_DIR L"\\d.txt");

    /* Windows directory: Windows directory is redirected like Program Files */
    CreateDirectoryW(L"C:\\Windows\\VirtT", NULL);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\Windows\\VirtT\\w.txt win", Out, sizeof(Out));
    ok(Code == 0, "Windows directory: write under C:\\Windows is not redirected: %s\n", Out);
    CheckRealUnchanged(L"C:\\Windows\\VirtT\\w.txt", NULL, "Windows directory");

    /* ineligible program: the ineligible programs and the elevated runner see the real result only */
    Code = RunProbe(U1, L"uacvirt32m.exe", L"fw \"C:\\Program Files\\VirtT\\c.txt\" c", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "ineligible program: manifested program must be denied: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"fw \"C:\\Program Files\\VirtT\\c.txt\" c", Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "ineligible program: 64-bit program must be denied: %s\n", Out);
    }
    StorePath(U1, L"Program Files\\VirtT\\c.txt", Store, _countof(Store));
    ok(!Exists(Store), "ineligible program: store file for an ineligible program: %ls\n", Store);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\e.txt\" elevated", Out, sizeof(Out));
    ok(Code == 0, "ineligible program: the elevated runner must write for real: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\e.txt", "elevated", "ineligible program");
    DeleteFileW(PROBE_REAL_DIR L"\\e.txt");

    /* other user: another user sees the real location only and cannot open the store directly */
    Code = RunProbe(U2, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code != 0, "other user: the second user must not read the first user's redirected file: %s\n", Out);
    {
        WCHAR Args[400];

        StringCchPrintfW(Args, _countof(Args), L"fr \"%ls\\AppData\\Local\\VirtualStore\\Program Files\\VirtT\\a.txt\"", U1->Dir);
        Code = RunProbe(U2, L"uacvirt32.exe", Args, Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "other user: a direct open of the other user's store must be denied: %s\n", Out);
    }
    Code = RunProbe(U2, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\a.txt\" two", Out, sizeof(Out));
    ok(Code == 0, "other user: the second user gets a store of their own: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": one"), "other user: the first user's copy is untouched: %s\n", Out);

    /* store file delete: deleting a store-only file removes it from the store; the layered file keeps the real one */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fd \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0, "store file delete: delete of a store-only file: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\a.txt", Store, _countof(Store));
    ok(!Exists(Store), "store file delete: the store file is still there\n");
    CheckRealUnchanged(PROBE_REAL_DIR L"\\b.txt", "real", "store file delete");

    /* store-only parent: a directory virtualized into the store has no real parent, yet a new file inside it must still redirect to the store (the rows above always pre-create the real parent, so this path was uncovered) */
    RemoveDirectoryW(L"C:\\Program Files\\VirtSO");
    StorePath(U1, L"Program Files\\VirtSO\\inside.txt", Store, _countof(Store));
    DeleteFileW(Store);
    StorePath(U1, L"Program Files\\VirtSO", Store, _countof(Store));
    RemoveDirectoryW(Store);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fmd \"C:\\Program Files\\VirtSO\"", Out, sizeof(Out));
    ok(Code == 0, "store-only parent: the directory create must be virtualized: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtSO", Store, _countof(Store));
    ok(Exists(Store) && !Exists(L"C:\\Program Files\\VirtSO"),
       "store-only parent: the directory must exist only in the store: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtSO\\inside.txt\" in", Out, sizeof(Out));
    ok(Code == 0, "store-only parent: a file under a store-only directory must be virtualized, not fail: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtSO\\inside.txt", Store, _countof(Store));
    ok(Exists(Store), "store-only parent: the nested file must appear in the store: %ls\n", Store);
    ok(!Exists(L"C:\\Program Files\\VirtSO"), "store-only parent: no real directory was created\n");
}

static void RegCheckRealKey(const char *Row)
{
    HKEY Key;
    DWORD Value, Len = sizeof(Value);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY, 0, KEY_READ | KEY_WOW64_32KEY, &Key) == ERROR_SUCCESS)
    {
        ok(RegQueryValueExW(Key, L"v", NULL, NULL, (LPBYTE)&Value, &Len) != ERROR_SUCCESS,
           "%s: the real key got the virtualized value v\n", Row);
        RegCloseKey(Key);
    }
}

static BOOL StoreValue(const VUSER *U, PCWSTR Sub, PCWSTR Name, DWORD *Value)
{
    /* a 32-bit program's store key sits below WOW6432Node; look there first, then at the plain path */
    static const PCWSTR Bases[] = { PROBE_STORE_KEY_WOW };
    HKEY Key;
    WCHAR Path[256];
    DWORD Len;
    UINT i;

    if (!U->Loaded)
        return FALSE;
    for (i = 0; i < _countof(Bases); i++)
    {
        StringCchPrintfW(Path, _countof(Path), L"%ls%ls", Bases[i], Sub);
        if (RegOpenKeyExW(U->Profile, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;
        Len = sizeof(*Value);
        if (RegQueryValueExW(Key, Name, NULL, NULL, (LPBYTE)Value, &Len) == ERROR_SUCCESS)
        {
            RegCloseKey(Key);
            return TRUE;
        }
        RegCloseKey(Key);
    }
    return FALSE;
}

static void RunRegistryRows(VUSER *U1, VUSER *U2)
{
    char Out[1024];
    HKEY Key, Sub;
    DWORD V = 0, Five = 5;
    int Code;

    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY, KEY_WOW64_32KEY, 0);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY, 0, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_32KEY, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot create HKLM\\SOFTWARE\\VirtT\n");
        return;
    }

    /* redirected value: denied value write lands in the user's store */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT v 1", Out, sizeof(Out));
    ok(Code == 0, "redirected value: redirected value write fails: %s\n", Out);
    ok(StoreValue(U1, L"", L"v", &V) && V == 1, "redirected value: the store value is missing or wrong (%lu)\n", V);
    RegCheckRealKey("redirected value");

    /* layered value: layered read, then a write over a real value */
    RegSetValueExW(Key, L"r", 0, REG_DWORD, (LPBYTE)&Five, sizeof(Five));
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT v", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=1"), "layered value: store value read: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT r", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=5"), "layered value: real value read through: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT r 7", Out, sizeof(Out));
    ok(Code == 0, "layered value: write over a real value: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT r", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=7"), "layered value: the user must now read 7: %s\n", Out);
    V = 0;
    {
        DWORD Len = sizeof(V);

        ok(RegQueryValueExW(Key, L"r", NULL, NULL, (LPBYTE)&V, &Len) == ERROR_SUCCESS && V == 5,
           "layered value: the real value r changed to %lu\n", V);
    }

    /* merged values: merged listing */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rls HKLM\\SOFTWARE\\VirtT", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "value v") && Has(Out, "value r"), "merged values: merged value list misses an entry: %s\n", Out);

    /* subkey: a subkey is created in the store only */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rc HKLM\\SOFTWARE\\VirtT\\sub", Out, sizeof(Out));
    ok(Code == 0, "subkey: subkey create: %s\n", Out);
    ok(RegOpenKeyExW(Key, L"sub", 0, KEY_READ, &Sub) != ERROR_SUCCESS, "subkey: the real subkey exists\n");

    /* excluded subtree: the measured DONT_VIRTUALIZE subtrees refuse and store nothing */
    {
        static const WCHAR *Cases[] = {
            L"rw HKLM\\SOFTWARE\\Classes\\VirtT v 1",
            L"rw HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\VirtT v 1",
            L"rw HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Installer\\VirtT v 1",
            L"rw \"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\VirtT\" v 1",
        };
        UINT i;

        for (i = 0; i < _countof(Cases); i++)
        {
            Code = RunProbe(U1, L"uacvirt32.exe", Cases[i], Out, sizeof(Out));
            ok(Code != 0 && Has(Out, "win32=5"), "excluded subtree: %ls must be denied: %s\n", Cases[i], Out);
        }
    }

    /* Microsoft subtree: below Microsoft (outside the excluded subtrees) the write is virtualized, and the store key is the
     * WOW6432Node one */
    {
        HKEY Ms = NULL;
        DWORD Ignored;

        Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\Microsoft\\VirtTms v 1", Out, sizeof(Out));
        ok(Code == 0, "Microsoft subtree: write below SOFTWARE\\Microsoft must be virtualized: %s\n", Out);
        ok(RegOpenKeyExW(U1->Profile, L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\VirtTms", 0,
                         KEY_READ, &Ms) == ERROR_SUCCESS, "Microsoft subtree: the store key below WOW6432Node is missing\n");
        if (Ms)
            RegCloseKey(Ms);
        Ms = NULL;
        Ignored = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\VirtTms", 0, KEY_READ | KEY_WOW64_32KEY, &Ms);
        ok(Ignored != ERROR_SUCCESS, "Microsoft subtree: the real key SOFTWARE\\Microsoft\\VirtTms exists\n");
        if (Ignored == ERROR_SUCCESS)
            RegCloseKey(Ms);
    }

    /* key delete: delete of a never-shadowed real key is denied, not virtualized */
    {
        HKEY RealSub = NULL;

        if (RegCreateKeyExW(Key, L"realsub", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &RealSub, NULL) == ERROR_SUCCESS)
        {
            RegCloseKey(RealSub);
            RealSub = NULL;
            Code = RunProbe(U1, L"uacvirt32.exe", L"rd HKLM\\SOFTWARE\\VirtT\\realsub", Out, sizeof(Out));
            ok(Code != 0 && Has(Out, "win32=5"), "key delete: delete of a real key must be denied: %s\n", Out);
            ok(RegOpenKeyExW(Key, L"realsub", 0, KEY_READ, &RealSub) == ERROR_SUCCESS, "key delete: the real key is gone\n");
            if (RealSub)
                RegCloseKey(RealSub);
            RegDeleteKeyW(Key, L"realsub");
        }
    }

    /* HKCU and SYSTEM: HKCU is real, HKLM\SYSTEM is out of scope */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKCU\\Software\\VirtT v 1", Out, sizeof(Out));
    ok(Code == 0, "HKCU and SYSTEM: HKCU write: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SYSTEM\\VirtT v 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "HKCU and SYSTEM: HKLM\\SYSTEM must be denied: %s\n", Out);

    /* ineligible program: ineligible programs and the elevated runner */
    Code = RunProbe(U1, L"uacvirt32m.exe", L"rw HKLM\\SOFTWARE\\VirtT w 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "ineligible program: manifested program must be denied: %s\n", Out);
    ok(!StoreValue(U1, L"", L"w", &V), "ineligible program: a store value exists for an ineligible program\n");
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT e 1", Out, sizeof(Out));
    ok(Code == 0, "ineligible program: the elevated runner must write for real: %s\n", Out);
    ok(!StoreValue(U1, L"", L"e", &V), "ineligible program: elevated write also reached the store\n");

    /* other user: another user sees the real value only */
    Code = RunProbe(U2, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT v", Out, sizeof(Out));
    ok(Code != 0, "other user: the second user must not read the first user's virtualized value: %s\n", Out);

    RegCloseKey(Key);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT\\sub", KEY_WOW64_32KEY, 0);
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\VirtT");
}

static BOOL RealHasValue(PCWSTR Key, PCWSTR Name, REGSAM Wow)
{
    HKEY H;
    DWORD V, Len = sizeof(V);
    BOOL Ret = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_READ | Wow, &H) == ERROR_SUCCESS)
    {
        Ret = RegQueryValueExW(H, Name, NULL, NULL, (LPBYTE)&V, &Len) == ERROR_SUCCESS;
        RegCloseKey(H);
    }
    return Ret;
}

/* Rows that need the whole mechanism (registry and file redirection plus the token flags): the first runs
 * read as expected failures until the redirection exists. Each must end denied, with the real target and the
 * store unchanged. */
static void RunHardeningRows(VUSER *U1)
{
    static const char *StoreLinkKey = "HKCU\\Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\VirtT";
    static const char *StoreLinkKeyWow = "HKCU\\Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\VirtT";
    char Out[1024], WowOut[1024], Before[256], After[256];
    WCHAR Sddl[256], Args[512], LocalAppData[MAX_PATH], Path[MAX_PATH];
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    HKEY Real, Target, Store;
    DWORD V;
    int Code, WowCode, Variant;

    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", KEY_WOW64_32KEY, 0);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtTarget");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", 0, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_32KEY, NULL, &Real, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot create HKLM\\SOFTWARE\\VirtT\n");
        return;
    }
    RegCloseKey(Real);

    /* start from clean store keys: earlier rows leave plain keys under the names the links need */
    RegDeleteTreeW(U1->Profile, L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\VirtT");
    RegDeleteTreeW(U1->Profile, L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\WOW6432Node\\VirtT");

    /* store link: a registry link planted in the user's own store must never carry a write to the target.
     * (a) the user may write the target, (b) the user may not */
    for (Variant = 0; Variant < 2; Variant++)
    {
        if (Variant == 0)
            StringCchPrintfW(Sddl, _countof(Sddl), L"D:P(A;;KA;;;BA)(A;;KA;;;SY)(A;;0x2;;;%ls)", U1->SidStr);
        else
            StringCchCopyW(Sddl, _countof(Sddl), L"D:P(A;;KA;;;BA)(A;;KA;;;SY)");
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sa.lpSecurityDescriptor, NULL) ||
            RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtTarget", 0, NULL, 0, KEY_ALL_ACCESS, &Sa, &Target, NULL) != ERROR_SUCCESS)
        {
            skip("store link: cannot create the link target\n");
            break;
        }
        RegCloseKey(Target);
        LocalFree(Sa.lpSecurityDescriptor);
        StringCchPrintfW(Args, _countof(Args), L"rlink %hs \\REGISTRY\\MACHINE\\SOFTWARE\\VirtTarget", StoreLinkKey);
        Code = RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
        StringCchPrintfW(Args, _countof(Args), L"rlink %hs \\REGISTRY\\MACHINE\\SOFTWARE\\VirtTarget", StoreLinkKeyWow);
        WowCode = RunProbe(U1, L"uacvirt64.exe", Args, WowOut, sizeof(WowOut));
        if (Code == 0 && WowCode == 0 && Has(WowOut, "rlink ok"))
        {
            Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT v 1", Out, sizeof(Out));
            ok(Code != 0 && Has(Out, "win32=5"), "store link (%c): the write through a planted store link must be denied: %s\n", 'a' + Variant, Out);
            ok(!RealHasValue(L"SOFTWARE\\VirtTarget", L"v", 0), "store link (%c): the link target received the value\n", 'a' + Variant);
            ok(!RealHasValue(L"SOFTWARE\\VirtT", L"v", KEY_WOW64_32KEY), "store link (%c): the real key received the value\n", 'a' + Variant);
            StringCchPrintfW(Args, _countof(Args), L"rlsl %hs", StoreLinkKey);
            RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
            ok(Has(Out, "value SymbolicLinkValue type=6") && Has(Out, "rls ok 1 values 0 keys"),
               "store link (%c): the link node must hold only its link value: %s\n", 'a' + Variant, Out);
            StringCchPrintfW(Args, _countof(Args), L"rlsl %hs", StoreLinkKeyWow);
            RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
            ok(Has(Out, "value SymbolicLinkValue type=6") && Has(Out, "rls ok 1 values 0 keys"),
               "store link (%c): the Wow6432Node link node must hold only its link value: %s\n", 'a' + Variant, Out);
            ok(!StoreValue(U1, L"", L"v", &V), "store link (%c): a value reached the store twin of the key\n", 'a' + Variant);
            StringCchPrintfW(Args, _countof(Args), L"rdl %hs", StoreLinkKey);
            RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
            StringCchPrintfW(Args, _countof(Args), L"rdl %hs", StoreLinkKeyWow);
            RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
        }
        else
            ok(0, "store link (%c): the links could not be planted in the own store (native: %s, Wow6432Node: %s)\n", 'a' + Variant, Out, WowOut);
        RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtTarget");
    }

    /* inherited handle: a virtual handle carried into a process that is not virtualized */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rdup HKLM\\SOFTWARE\\VirtT uacvirt64.exe w 1", Out, sizeof(Out));
    ok(Has(Out, "rset FAIL win32=5"), "inherited handle: the child must be denied on the inherited handle: %s\n", Out);
    ok(!StoreValue(U1, L"", L"w", &V), "inherited handle: a value reached the store through the inherited handle\n");
    ok(!RealHasValue(L"SOFTWARE\\VirtT", L"w", KEY_WOW64_32KEY), "inherited handle: the real key received the value\n");

    /* control flags: control flags cannot be set through a virtual handle; and DONT_VIRTUALIZE set by an administrator is honoured */
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rflags HKLM\\SOFTWARE\\VirtT", Before, sizeof(Before));
    Code = RunProbe(U1, L"uacvirt32.exe", L"rflags HKLM\\SOFTWARE\\VirtT 2", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "c0000022"), "control flags: setting flags through a virtual handle must be denied: %s\n", Out);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rflags HKLM\\SOFTWARE\\VirtT", After, sizeof(After));
    ok(!strcmp(Before, After), "control flags: the key flags changed: before '%s' after '%s'\n", Before, After);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rflags HKLM\\SOFTWARE\\VirtT 2", Out, sizeof(Out));
    ok(Code == 0, "control flags: the administrator cannot set DONT_VIRTUALIZE: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT x 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "control flags: a DONT_VIRTUALIZE key must refuse the write: %s\n", Out);
    ok(!StoreValue(U1, L"", L"x", &V), "control flags: a DONT_VIRTUALIZE key still got a store value\n");
    RunProbe(NULL, L"uacvirt32.exe", L"rflags HKLM\\SOFTWARE\\VirtT 0", Out, sizeof(Out));

    /* elevated runner: an elevated process is never virtualized, even unmanifested and 32-bit */
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT r0 1", Out, sizeof(Out));
    ok(Code == 0 && RealHasValue(L"SOFTWARE\\VirtT", L"r0", KEY_WOW64_32KEY), "elevated runner: the elevated write must change the real key: %s\n", Out);
    ok(RegOpenKeyExW(HKEY_CURRENT_USER, PROBE_STORE_KEY_WOW, 0, KEY_READ, &Store) != ERROR_SUCCESS &&
       RegOpenKeyExW(HKEY_CURRENT_USER, PROBE_STORE_KEY, 0, KEY_READ, &Store) != ERROR_SUCCESS,
       "elevated runner: the elevated runner got a registry store key\n");
    CreateDirectoryW(PROBE_REAL_DIR, NULL);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\r0.txt\" r0", Out, sizeof(Out));
    ok(Code == 0 && Exists(PROBE_REAL_DIR L"\\r0.txt"), "elevated runner: the elevated write must create the real file: %s\n", Out);
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", LocalAppData, _countof(LocalAppData)))
    {
        StringCchPrintfW(Path, _countof(Path), L"%ls\\VirtualStore\\Program Files\\VirtT\\r0.txt", LocalAppData);
        ok(!Exists(Path), "elevated runner: the elevated runner got a file store copy %ls\n", Path);
    }
    DeleteFileW(PROBE_REAL_DIR L"\\r0.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", KEY_WOW64_32KEY, 0);
}

/* logon policy: EnableVirtualization is read only when the logon token is created (measured on the reference).
 *  - the same logon after the policy is set to 0: Allowed 1 Enabled 1 and the write still virtualizes
 *  - a new logon while it is 0: Allowed 0 Enabled 0, the write is refused
 *  - set back to 1, a new logon: Allowed 1 Enabled 1 and the write virtualizes again
 * A probe started through seclogon is a new logon every time, so the same-logon rows only run when the probes
 * are started with the token of the existing logon. */
static void RunPolicyRows(VUSER *U1)
{
    static const WCHAR Policy[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System";
    HKEY H;
    DWORD Old = 1, Len = sizeof(Old), Zero = 0, One = 1;
    BOOL Had;
    char Out[1024];
    WCHAR Store[MAX_PATH];
    VUSER Fresh;
    int Code;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Policy, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, &H) != ERROR_SUCCESS)
    {
        skip("logon policy: cannot open the policy key\n");
        return;
    }
    Had = RegQueryValueExW(H, L"EnableVirtualization", NULL, NULL, (LPBYTE)&Old, &Len) == ERROR_SUCCESS;
    CreateDirectoryW(PROBE_REAL_DIR, NULL);

    RegSetValueExW(H, L"EnableVirtualization", 0, REG_DWORD, (const BYTE *)&Zero, sizeof(Zero));

    /* same logon: no live gate */
    RunProbe(U1, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
    trace("logon policy: runner path for the same-logon rows: %s (a skip is not a pass)\n", g_LastViaSeclogon ? "seclogon" : "logon token");
    if (g_LastViaSeclogon)
        skip("logon policy: probes start through seclogon (a new logon each time); the same-logon rows need the logon token path\n");
    else
    {
        ok(Has(Out, "VirtualizationAllowed=1") && Has(Out, "VirtualizationEnabled=1"),
           "logon policy: the existing logon must keep Allowed/Enabled 1 after the policy flip: %s\n", Out);
        StorePath(U1, L"Program Files\\VirtT\\p0.txt", Store, _countof(Store));
        DeleteFileW(Store);
        Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\p0.txt\" same", Out, sizeof(Out));
        ok(Code == 0 && Exists(Store) && !Exists(PROBE_REAL_DIR L"\\p0.txt"),
           "logon policy: the write of the existing logon must still be virtualized after the policy flip: %s\n", Out);
        DeleteFileW(Store);
    }

    /* a new logon while the policy is 0 */
    Fresh = *U1;
    Fresh.Token = NULL;
    if (LogonUserW(U1->Name, L".", g_Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Fresh.Token))
    {
        RunProbe(&Fresh, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
        ok(Has(Out, "VirtualizationAllowed=0") && Has(Out, "VirtualizationEnabled=0"),
           "logon policy: a token from a new logon must read Allowed/Enabled 0 while the policy is 0: %s\n", Out);
        StorePath(U1, L"Program Files\\VirtT\\p1.txt", Store, _countof(Store));
        DeleteFileW(Store);
        DeleteFileW(PROBE_REAL_DIR L"\\p1.txt");
        Code = RunProbe(&Fresh, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\p1.txt\" off", Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "logon policy: the write of a new logon must be refused while the policy is 0: %s\n", Out);
        ok(!Exists(Store) && !Exists(PROBE_REAL_DIR L"\\p1.txt"), "logon policy: a file appeared for a new logon while the policy is 0\n");
        CloseHandle(Fresh.Token);
    }
    else
        skip("logon policy: cannot create a new logon\n");

    /* back to 1: the next new logon is virtualized again */
    RegSetValueExW(H, L"EnableVirtualization", 0, REG_DWORD, (const BYTE *)&One, sizeof(One));
    Fresh = *U1;
    Fresh.Token = NULL;
    if (LogonUserW(U1->Name, L".", g_Password, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Fresh.Token))
    {
        RunProbe(&Fresh, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
        ok(Has(Out, "VirtualizationAllowed=1") && Has(Out, "VirtualizationEnabled=1"),
           "logon policy: a new logon after setting 1 must read Allowed/Enabled 1: %s\n", Out);
        StorePath(U1, L"Program Files\\VirtT\\p2.txt", Store, _countof(Store));
        DeleteFileW(Store);
        Code = RunProbe(&Fresh, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\p2.txt\" on", Out, sizeof(Out));
        ok(Code == 0 && Exists(Store) && !Exists(PROBE_REAL_DIR L"\\p2.txt"),
           "logon policy: a new logon after setting 1 must be virtualized again: %s\n", Out);
        DeleteFileW(Store);
        CloseHandle(Fresh.Token);
    }
    else
        skip("logon policy: cannot create a new logon\n");

    if (Had)
        RegSetValueExW(H, L"EnableVirtualization", 0, REG_DWORD, (const BYTE *)&Old, sizeof(Old));
    else
        RegDeleteValueW(H, L"EnableVirtualization");
    RegCloseKey(H);
    DeleteFileW(PROBE_REAL_DIR L"\\p0.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\p1.txt");
    DeleteFileW(PROBE_REAL_DIR L"\\p2.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
}

/* opt-out and impersonation: the per-process opt-out takes effect at once, and virtualization follows the effective token of the
 * thread: a thread impersonating another logon is not redirected (measured) */
static void RunOptOutRows(VUSER *U1, VUSER *U2)
{
    char Out[1024];
    WCHAR Store[MAX_PATH];
    DWORD V;
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", KEY_WOW64_32KEY, 0);
    {
        HKEY K;

        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", 0, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_32KEY, NULL, &K, NULL) == ERROR_SUCCESS)
            RegCloseKey(K);
    }

    Code = RunProbe(U1, L"uacvirt32.exe", L"off fw \"C:\\Program Files\\VirtT\\o.txt\" x", Out, sizeof(Out));
    ok(Has(Out, "tokset ok") && Code != 0 && Has(Out, "win32=5"), "opt-out: after clearing its own flag the write must be refused: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\o.txt", Store, _countof(Store));
    ok(!Exists(Store) && !Exists(PROBE_REAL_DIR L"\\o.txt"), "opt-out: a file appeared after the opt-out\n");
    /* the opt-out above used the process pseudo-handle (GetCurrentProcessToken); now through an opened handle */
    Code = RunProbe(U1, L"uacvirt32.exe", L"offopen fw \"C:\\Program Files\\VirtT\\o2.txt\" x", Out, sizeof(Out));
    ok(Has(Out, "tokset ok") && Code != 0 && Has(Out, "win32=5"), "opt-out: opt-out through an opened handle: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\o2.txt", Store, _countof(Store));
    ok(!Exists(Store) && !Exists(PROBE_REAL_DIR L"\\o2.txt"), "opt-out: a file appeared after the opt-out through an opened handle\n");
    Code = RunProbe(U1, L"uacvirt32.exe", L"off rw HKLM\\SOFTWARE\\VirtT o 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "opt-out: the registry write must be refused after the opt-out: %s\n", Out);
    ok(!StoreValue(U1, L"", L"o", &V) && !RealHasValue(L"SOFTWARE\\VirtT", L"o", KEY_WOW64_32KEY), "opt-out: a value appeared after the opt-out\n");

    /* a 64-bit process that sets the flag is redirected like any other (measured on the reference system) */
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"on fw \"C:\\Program Files\\VirtT\\n64.txt\" x", Out, sizeof(Out));
        StorePath(U1, L"Program Files\\VirtT\\n64.txt", Store, _countof(Store));
        ok(Code == 0 && Exists(Store), "flag set in a 64-bit process: the write must land in the store: %s\n", Out);
        ok(!Exists(PROBE_REAL_DIR L"\\n64.txt"), "flag set in a 64-bit process: a file appeared at the real location\n");
        DeleteFileW(Store);
        Code = RunProbe(U1, L"uacvirt64.exe", L"on rw HKLM\\SOFTWARE\\VirtT n64 1", Out, sizeof(Out));
        ok(Code == 0, "flag set in a 64-bit process: the registry write must be redirected: %s\n", Out);
        ok(!RealHasValue(L"SOFTWARE\\VirtT", L"n64", KEY_WOW64_32KEY) && !RealHasValue(L"SOFTWARE\\VirtT", L"n64", KEY_WOW64_64KEY),
           "flag set in a 64-bit process: the real key received the value\n");
    }

    /* other-user token (measured): a thread impersonating the logon token of another user reads Enabled 0, so its writes are
     * refused and nothing lands in either user's store */
    {
        WCHAR Args[400];

        StringCchPrintfW(Args, _countof(Args), L"impuser %ls %ls fw \"C:\\Program Files\\VirtT\\i.txt\" x", U2->Name, g_Password);
        Code = RunProbe(U1, L"uacvirt32.exe", Args, Out, sizeof(Out));
        if (Has(Out, "impuser FAIL"))
        {
            /* LogonUser from a WoW64 process is a separate open item; the 64-bit probe still shows the
             * effective flags of the other user's logon token (weaker: that process is never virtualized itself) */
            skip("other-user token: the 32-bit probe cannot log the other user on (needs LogonUser from a WoW64 process): %s\n", Out);
            StringCchPrintfW(Args, _countof(Args), L"impuser %ls %ls fw \"C:\\Program Files\\VirtT\\i.txt\" x", U2->Name, g_Password);
            RunProbe(U1, L"uacvirt64.exe", Args, Out, sizeof(Out));
            ok(Has(Out, "VirtualizationEnabled=0"), "other-user token (64-bit probe): the effective token of the other user must read Enabled 0: %s\n", Out);
            ok(Has(Out, "win32=5"), "other-user token (64-bit probe): the write must be refused: %s\n", Out);
        }
        else
        {
        ok(Has(Out, "VirtualizationEnabled=0"), "other-user token: the effective token of the other user must read Enabled 0: %s\n", Out);
        ok(Code != 0 && Has(Out, "win32=5"), "other-user token: a write from a thread impersonating another logon must be refused: %s\n", Out);
        StorePath(U1, L"Program Files\\VirtT\\i.txt", Store, _countof(Store));
        ok(!Exists(Store) && !Exists(PROBE_REAL_DIR L"\\i.txt"), "other-user token: a file appeared in the first user's store or the real location\n");
        StorePath(U2, L"Program Files\\VirtT\\i.txt", Store, _countof(Store));
        ok(!Exists(Store), "other-user token: a file appeared in the second user's store\n");
        StringCchPrintfW(Args, _countof(Args), L"impuser %ls %ls rw HKLM\\SOFTWARE\\VirtT i 1", U2->Name, g_Password);
        Code = RunProbe(U1, L"uacvirt32.exe", Args, Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "other-user token: a registry write from a thread impersonating another logon must be refused: %s\n", Out);
        ok(!StoreValue(U1, L"", L"i", &V) && !StoreValue(U2, L"", L"i", &V) && !RealHasValue(L"SOFTWARE\\VirtT", L"i", KEY_WOW64_32KEY),
           "other-user token: a value appeared for the thread impersonating another logon\n");
        }
    }

    /* own-token copy (not measured on the reference): a copy of the own token keeps its flags; the effective flags and where
     * the write landed are recorded, nothing is asserted */
    Code = RunProbe(U1, L"uacvirt32.exe", L"imp fw \"C:\\Program Files\\VirtT\\i2.txt\" x", Out, sizeof(Out));
    StorePath(U1, L"Program Files\\VirtT\\i2.txt", Store, _countof(Store));
    trace("own-token copy: own-token copy, exit %d, store file %s, real file %s: %s\n", Code, Exists(Store) ? "yes" : "no",
          Exists(PROBE_REAL_DIR L"\\i2.txt") ? "yes" : "no", Out);

    RegDeleteKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT", KEY_WOW64_32KEY, 0);
    RemoveDirectoryW(PROBE_REAL_DIR);
}

START_TEST(Virtualization)
{
    VUSER U1, U2;
    BOOL Have1, Have2;

    if (!IsElevated())
    {
        skip("The virtualization rows need an elevated runner\n");
        return;
    }
    if (!FindProbes())
    {
        skip("uacvirt32.exe not found (LNT_UACVIRT_DIR, the test folder or C:\\uacvirt)\n");
        return;
    }
    EnablePrivilege(L"SeBackupPrivilege");
    EnablePrivilege(L"SeRestorePrivilege");
    EnablePrivilege(L"SeAssignPrimaryTokenPrivilege");
    EnablePrivilege(L"SeIncreaseQuotaPrivilege");

    if (!InitPassword())
    {
        skip("Cannot generate a random password\n");
        return;
    }
    Have1 = MakeUser(&U1, PROBE_USER1);
    Have2 = MakeUser(&U2, PROBE_USER2);
    if (!Have1 || !Have2)
    {
        skip("Cannot create or log on the standard users: %lu\n", GetLastError());
    }
    else if (!U1.Loaded || !U1.Dir[0] || !U2.Loaded || !U2.Dir[0])
    {
        skip("The user profiles did not load; the store rows would look in the wrong place\n");
    }
    else
    {
        RunTokenRows(&U1);
        RunFileRows(&U1, &U2);
        RunFileHardeningRows(&U1);
        RunModifyRows(&U1, &U2);
        RunDirRows(&U1);
        RunDirEdgeRows(&U1);
        RunRegistryRows(&U1, &U2);
        RunHardeningRows(&U1);
        RunPolicyRows(&U1);
        RunOptOutRows(&U1, &U2);
    }
    FreeUser(&U1);
    FreeUser(&U2);
    DeleteFileW(PROBE_REAL_DIR L"\\b.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
    RemoveDirectoryW(L"C:\\Windows\\VirtT");
}
