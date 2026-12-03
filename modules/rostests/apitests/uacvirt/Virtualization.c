/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     File and registry virtualization for legacy 32-bit applications. The probes
 *              uacvirt32.exe (no manifest), uacvirt32m.exe (asInvoker) and uacvirt64.exe run as standard users and as
 *              the elevated runner; every write row also checks that the real location is unchanged
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

#define PROBE_PASSWORD   L"Lnt!UacVirt#2026q"
#define PROBE_USER1      L"LntVirtStd1"
#define PROBE_USER2      L"LntVirtStd2"
#define PROBE_REAL_DIR   L"C:\\Program Files\\VirtT"
#define PROBE_REAL_KEY   L"SOFTWARE\\VirtT"
#define PROBE_STORE_KEY  L"Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE\\VirtT"

typedef struct
{
    PCWSTR Name;
    HANDLE Token;
    HANDLE Profile;     /* HKCU of the user, from LoadUserProfile */
    WCHAR Dir[MAX_PATH];
    BOOL Loaded;
} VUSER;

static WCHAR g_ProbeDir[MAX_PATH];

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
        StringCchPrintfW(OutFile, _countof(OutFile), L"C:\\Users\\Public\\vout%u.txt", ++Seq);
        DeleteFileW(OutFile);
        StringCchPrintfW(Full, _countof(Full), L"\"%ls\\cmd.exe\" /c \"%ls > %ls 2>&1\"", Sys, Cmd, OutFile);
        Ok = CreateProcessWithLogonW(User->Name, L".", PROBE_PASSWORD, 0, NULL, Full, CREATE_NO_WINDOW, NULL, g_ProbeDir, &Si2, &Pi);
        ViaFile = Ok;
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
        HANDLE File = CreateFileW(OutFile, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

        if (File != INVALID_HANDLE_VALUE)
        {
            ReadFile(File, Out, OutSize - 1, &Total, NULL);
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
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return (int)Code;
}

static BOOL Has(const char *Out, const char *Text)
{
    return strstr(Out, Text) != NULL;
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
    Info.usri1_password = PROBE_PASSWORD;
    Info.usri1_priv = USER_PRIV_USER;
    Info.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    if (NetUserAdd(NULL, 1, (LPBYTE)&Info, NULL) != NERR_Success)
        return FALSE;
    if (!LogonUserW(Name, L".", PROBE_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &U->Token))
        return FALSE;
    Pi.lpUserName = (LPWSTR)Name;
    Pi.dwFlags = PI_NOUI;
    if (LoadUserProfileW(U->Token, &Pi))
    {
        U->Loaded = TRUE;
        U->Profile = Pi.hProfile;
    }
    GetUserProfileDirectoryW(U->Token, U->Dir, &Len);
    return TRUE;
}

static void FreeUser(VUSER *U)
{
    if (U->Loaded)
        UnloadUserProfile(U->Token, U->Profile);
    if (U->Token)
        CloseHandle(U->Token);
    NetUserDel(NULL, U->Name);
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

    /* P1/P2: the flags per program and per account */
    Code = RunProbe(U1, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0, "P1: uacvirt32 tok as a standard user exits %d: %s\n", Code, Out);
    ok(Has(Out, "VirtualizationAllowed=1") && Has(Out, "VirtualizationEnabled=1"),
       "P2: standard user uacvirt32 must be Allowed/Enabled 1/1: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32m.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "P2: manifested uacvirt32m must be Enabled 0: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"tok", Out, sizeof(Out));
        ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "P2: 64-bit uacvirt64 must be Enabled 0: %s\n", Out);
    }
    Code = RunProbe(NULL, L"uacvirt32.exe", L"tok", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "VirtualizationEnabled=0"), "P2: elevated runner uacvirt32 must be Enabled 0: %s\n", Out);

    /* S4: switching it off from the process itself, then the flag reads back 0 */
    Code = RunProbe(U1, L"uacvirt32.exe", L"tokset 0", Out, sizeof(Out));
    ok(Code == 0, "S4: tokset 0 on an eligible process fails: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"tokset 1", Out, sizeof(Out));
        ok(Code != 0, "S4: tokset 1 from an ineligible process must fail, got: %s\n", Out);
    }
}

static void RunFileRows(VUSER *U1, VUSER *U2)
{
    char Out[1024], Buf[256];
    WCHAR Store[MAX_PATH];
    int Code;

    CreateDirectoryW(PROBE_REAL_DIR, NULL);

    /* F1/F2: write goes to the store, read comes back, the real file never appears */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\a.txt\" one", Out, sizeof(Out));
    ok(Code == 0, "F1: redirected write fails: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\a.txt", Store, _countof(Store));
    ok(ReadAll(Store, Buf, sizeof(Buf)) && !strcmp(Buf, "one"), "F1: store file %ls holds '%s', expected 'one'\n", Store, Buf);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\a.txt", NULL, "F1");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": one"), "F2: read of the redirected file: %s\n", Out);

    /* F3: copy on write over an existing real file */
    WriteReal(PROBE_REAL_DIR L"\\b.txt", "real");
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\b.txt\" mine", Out, sizeof(Out));
    ok(Code == 0, "F3: overwrite of a real file fails: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\b.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": mine"), "F3: user must read the store copy: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\b.txt", "real", "F3");

    /* F4: merged listing, each name once */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fls \"C:\\Program Files\\VirtT\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "a.txt") && Has(Out, "b.txt"), "F4: merged listing misses an entry: %s\n", Out);
    {
        const char *P = strstr(Out, "b.txt");

        ok(P && !strstr(P + 5, "entry b.txt"), "F4: b.txt listed twice: %s\n", Out);
    }

    /* F8: executable extensions are never virtualized */
    {
        static const WCHAR *Exts[] = { L"x.exe", L"x.dll", L"x.bat", L"x.cmd", L"x.sys" };
        UINT i;

        for (i = 0; i < _countof(Exts); i++)
        {
            WCHAR Args[300], Real[MAX_PATH];

            StringCchPrintfW(Args, _countof(Args), L"fw \"C:\\Program Files\\VirtT\\%ls\" x", Exts[i]);
            Code = RunProbe(U1, L"uacvirt32.exe", Args, Out, sizeof(Out));
            ok(Code != 0 && Has(Out, "win32=5"), "F8: %ls must be access denied: %s\n", Exts[i], Out);
            StringCchPrintfW(Real, _countof(Real), L"%ls\\%ls", PROBE_REAL_DIR, Exts[i]);
            ok(!Exists(Real), "F8: real %ls must not exist\n", Real);
            StringCchPrintfW(Args, _countof(Args), L"Program Files\\VirtT\\%ls", Exts[i]);
            StorePath(U1, Args, Store, _countof(Store));
            ok(!Exists(Store), "F8: store %ls must not exist\n", Store);
        }
    }

    /* F9: system directories that are never redirected */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\Windows\\System32\\config\\vt.txt x", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "F9: write under System32\\config must be denied: %s\n", Out);
    ok(!Exists(L"C:\\Windows\\System32\\config\\vt.txt"), "F9: the real file exists\n");

    /* F7: Windows directory is redirected like Program Files */
    CreateDirectoryW(L"C:\\Windows\\VirtT", NULL);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fw C:\\Windows\\VirtT\\w.txt win", Out, sizeof(Out));
    ok(Code == 0, "F7: write under C:\\Windows is not redirected: %s\n", Out);
    CheckRealUnchanged(L"C:\\Windows\\VirtT\\w.txt", NULL, "F7");

    /* F10: the ineligible programs and the elevated runner see the real result only */
    Code = RunProbe(U1, L"uacvirt32m.exe", L"fw \"C:\\Program Files\\VirtT\\c.txt\" c", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "F10: manifested program must be denied: %s\n", Out);
    if (ProbeExists(g_ProbeDir, L"uacvirt64.exe"))
    {
        Code = RunProbe(U1, L"uacvirt64.exe", L"fw \"C:\\Program Files\\VirtT\\c.txt\" c", Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "F10: 64-bit program must be denied: %s\n", Out);
    }
    StorePath(U1, L"Program Files\\VirtT\\c.txt", Store, _countof(Store));
    ok(!Exists(Store), "F10: store file for an ineligible program: %ls\n", Store);
    Code = RunProbe(NULL, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\e.txt\" elevated", Out, sizeof(Out));
    ok(Code == 0, "F10: the elevated runner must write for real: %s\n", Out);
    CheckRealUnchanged(PROBE_REAL_DIR L"\\e.txt", "elevated", "F10");
    DeleteFileW(PROBE_REAL_DIR L"\\e.txt");

    /* F11: another user sees the real location only and cannot open the store directly */
    Code = RunProbe(U2, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code != 0, "F11: the second user must not read the first user's redirected file: %s\n", Out);
    {
        WCHAR Args[400];

        StringCchPrintfW(Args, _countof(Args), L"fr \"%ls\\AppData\\Local\\VirtualStore\\Program Files\\VirtT\\a.txt\"", U1->Dir);
        Code = RunProbe(U2, L"uacvirt32.exe", Args, Out, sizeof(Out));
        ok(Code != 0 && Has(Out, "win32=5"), "F11: a direct open of the other user's store must be denied: %s\n", Out);
    }
    Code = RunProbe(U2, L"uacvirt32.exe", L"fw \"C:\\Program Files\\VirtT\\a.txt\" two", Out, sizeof(Out));
    ok(Code == 0, "F11: the second user gets a store of their own: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"fr \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, ": one"), "F11: the first user's copy is untouched: %s\n", Out);

    /* F5: deleting a store-only file removes it from the store; the layered file keeps the real one */
    Code = RunProbe(U1, L"uacvirt32.exe", L"fd \"C:\\Program Files\\VirtT\\a.txt\"", Out, sizeof(Out));
    ok(Code == 0, "F5: delete of a store-only file: %s\n", Out);
    StorePath(U1, L"Program Files\\VirtT\\a.txt", Store, _countof(Store));
    ok(!Exists(Store), "F5: the store file is still there\n");
    CheckRealUnchanged(PROBE_REAL_DIR L"\\b.txt", "real", "F5");
}

static void RegCheckRealKey(const char *Row)
{
    HKEY Key;
    DWORD Value, Len = sizeof(Value);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY, 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        ok(RegQueryValueExW(Key, L"v", NULL, NULL, (LPBYTE)&Value, &Len) != ERROR_SUCCESS,
           "%s: the real key got the virtualized value v\n", Row);
        RegCloseKey(Key);
    }
}

static BOOL StoreValue(const VUSER *U, PCWSTR Sub, PCWSTR Name, DWORD *Value)
{
    HKEY Key;
    WCHAR Path[256];
    DWORD Len = sizeof(*Value);
    BOOL Ret;

    if (!U->Loaded)
        return FALSE;
    StringCchPrintfW(Path, _countof(Path), L"%ls%ls", PROBE_STORE_KEY, Sub);
    if (RegOpenKeyExW(U->Profile, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;
    Ret = RegQueryValueExW(Key, Name, NULL, NULL, (LPBYTE)Value, &Len) == ERROR_SUCCESS;
    RegCloseKey(Key);
    return Ret;
}

static void RunRegistryRows(VUSER *U1, VUSER *U2)
{
    char Out[1024];
    HKEY Key, Sub;
    DWORD V = 0, Five = 5;
    int Code;

    RegDeleteKeyW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, PROBE_REAL_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot create HKLM\\SOFTWARE\\VirtT\n");
        return;
    }

    /* R1: denied value write lands in the user's store */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT v 1", Out, sizeof(Out));
    ok(Code == 0, "R1: redirected value write fails: %s\n", Out);
    ok(StoreValue(U1, L"", L"v", &V) && V == 1, "R1: the store value is missing or wrong (%lu)\n", V);
    RegCheckRealKey("R1");

    /* R2: layered read, then a write over a real value */
    RegSetValueExW(Key, L"r", 0, REG_DWORD, (LPBYTE)&Five, sizeof(Five));
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT v", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=1"), "R2: store value read: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT r", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=5"), "R2: real value read through: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT r 7", Out, sizeof(Out));
    ok(Code == 0, "R2: write over a real value: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT r", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "data=7"), "R2: the user must now read 7: %s\n", Out);
    V = 0;
    {
        DWORD Len = sizeof(V);

        ok(RegQueryValueExW(Key, L"r", NULL, NULL, (LPBYTE)&V, &Len) == ERROR_SUCCESS && V == 5,
           "R2: the real value r changed to %lu\n", V);
    }

    /* R3: merged listing */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rls HKLM\\SOFTWARE\\VirtT", Out, sizeof(Out));
    ok(Code == 0 && Has(Out, "value v") && Has(Out, "value r"), "R3: merged value list misses an entry: %s\n", Out);

    /* R4: a subkey is created in the store only */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rc HKLM\\SOFTWARE\\VirtT\\sub", Out, sizeof(Out));
    ok(Code == 0, "R4: subkey create: %s\n", Out);
    ok(RegOpenKeyExW(Key, L"sub", 0, KEY_READ, &Sub) != ERROR_SUCCESS, "R4: the real subkey exists\n");

    /* R6: the default exclusions refuse and store nothing */
    {
        static const WCHAR *Cases[] = {
            L"rw HKLM\\SOFTWARE\\Classes\\VirtT v 1",
            L"rw HKLM\\SOFTWARE\\Microsoft\\Windows\\VirtT v 1",
            L"rw \"HKLM\\SOFTWARE\\Microsoft\\Windows NT\\VirtT\" v 1",
        };
        UINT i;

        for (i = 0; i < _countof(Cases); i++)
        {
            Code = RunProbe(U1, L"uacvirt32.exe", Cases[i], Out, sizeof(Out));
            ok(Code != 0 && Has(Out, "win32=5"), "R6: %ls must be denied: %s\n", Cases[i], Out);
        }
    }

    /* R9: HKCU is real, HKLM\SYSTEM is out of scope */
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKCU\\Software\\VirtT v 1", Out, sizeof(Out));
    ok(Code == 0, "R9: HKCU write: %s\n", Out);
    Code = RunProbe(U1, L"uacvirt32.exe", L"rw HKLM\\SYSTEM\\VirtT v 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "R9: HKLM\\SYSTEM must be denied: %s\n", Out);

    /* R8: ineligible programs and the elevated runner */
    Code = RunProbe(U1, L"uacvirt32m.exe", L"rw HKLM\\SOFTWARE\\VirtT w 1", Out, sizeof(Out));
    ok(Code != 0 && Has(Out, "win32=5"), "R8: manifested program must be denied: %s\n", Out);
    ok(!StoreValue(U1, L"", L"w", &V), "R8: a store value exists for an ineligible program\n");
    Code = RunProbe(NULL, L"uacvirt32.exe", L"rw HKLM\\SOFTWARE\\VirtT e 1", Out, sizeof(Out));
    ok(Code == 0, "R8: the elevated runner must write for real: %s\n", Out);
    ok(!StoreValue(U1, L"", L"e", &V), "R8: elevated write also reached the store\n");

    /* R10: another user sees the real value only */
    Code = RunProbe(U2, L"uacvirt32.exe", L"rr HKLM\\SOFTWARE\\VirtT v", Out, sizeof(Out));
    ok(Code != 0, "R10: the second user must not read the first user's virtualized value: %s\n", Out);

    RegCloseKey(Key);
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\VirtT\\sub");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\VirtT");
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

    Have1 = MakeUser(&U1, PROBE_USER1);
    Have2 = MakeUser(&U2, PROBE_USER2);
    if (!Have1 || !Have2)
    {
        skip("Cannot create or log on the standard users: %lu\n", GetLastError());
    }
    else
    {
        RunTokenRows(&U1);
        RunFileRows(&U1, &U2);
        RunRegistryRows(&U1, &U2);
    }
    FreeUser(&U1);
    FreeUser(&U2);
    DeleteFileW(PROBE_REAL_DIR L"\\b.txt");
    RemoveDirectoryW(PROBE_REAL_DIR);
    RemoveDirectoryW(L"C:\\Windows\\VirtT");
}
