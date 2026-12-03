/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Legacy-application probe for file and registry virtualization: writes, reads, lists and
 *              deletes under protected locations and prints what the system answered
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>

#define PROBE_TOKEN_VIRT_ALLOWED 24
#define PROBE_TOKEN_VIRT_ENABLED 25

typedef LONG (NTAPI *PFN_LASTNT)(VOID);
typedef LONG (NTAPI *PFN_QUERYKEY)(HANDLE, ULONG, PVOID, ULONG, PULONG);
typedef LONG (NTAPI *PFN_SETINFO)(HANDLE, PVOID, PVOID, ULONG, ULONG);
typedef DWORD (WINAPI *PFN_FINALPATH)(HANDLE, LPSTR, DWORD, DWORD);

typedef struct { LONG Status; ULONG_PTR Information; } PROBE_IOSB;
typedef struct
{
    BOOLEAN ReplaceIfExists;
    HANDLE RootDirectory;
    ULONG FileNameLength;
    WCHAR FileName[260];
} PROBE_RENAME;

static LONG LastNt(void)
{
    PFN_LASTNT Fn = (PFN_LASTNT)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetLastNtStatus");
    return Fn ? Fn() : 0;
}

static int Fail(const char *Cmd, DWORD Err)
{
    printf("%s FAIL win32=%lu nt=0x%08lx\n", Cmd, Err, (ULONG)LastNt());
    return 1;
}

static HKEY ParseRoot(const char *Key, const char **Sub)
{
    static const struct { const char *Name; HKEY Root; } Roots[] = {
        { "HKLM", HKEY_LOCAL_MACHINE }, { "HKCU", HKEY_CURRENT_USER },
        { "HKCR", HKEY_CLASSES_ROOT }, { "HKU", HKEY_USERS },
    };
    size_t i, n;

    for (i = 0; i < sizeof(Roots) / sizeof(Roots[0]); i++)
    {
        n = strlen(Roots[i].Name);
        if (!_strnicmp(Key, Roots[i].Name, n) && (Key[n] == '\\' || !Key[n]))
        {
            *Sub = Key[n] ? Key + n + 1 : Key + n;
            return Roots[i].Root;
        }
    }
    return NULL;
}

static int Tok(void)
{
    HANDLE Token;
    DWORD Allowed = 0, Enabled = 0, Len, Rid = 0, Type = 0, Session = 0;
    TOKEN_ELEVATION El = { 0 };
    UCHAR Buf[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buf;
    BOOL Wow = FALSE, OkA, OkE;
    typedef BOOL (WINAPI *PFN_WOW)(HANDLE, PBOOL);
    PFN_WOW IsWow = (PFN_WOW)GetProcAddress(GetModuleHandleA("kernel32.dll"), "IsWow64Process");

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return Fail("tok", GetLastError());
    OkA = GetTokenInformation(Token, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ALLOWED, &Allowed, sizeof(Allowed), &Len);
    OkE = GetTokenInformation(Token, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ENABLED, &Enabled, sizeof(Enabled), &Len);
    if (GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Buf), &Len))
        Rid = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
    GetTokenInformation(Token, TokenElevation, &El, sizeof(El), &Len);
    GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Len);
    GetTokenInformation(Token, TokenSessionId, &Session, sizeof(Session), &Len);
    CloseHandle(Token);
    if (IsWow)
        IsWow(GetCurrentProcess(), &Wow);
    printf("tok bits=%u wow64=%d session=%lu VirtualizationAllowed=%lu%s VirtualizationEnabled=%lu%s "
           "integrity=0x%lx elevated=%lu elevationtype=%lu\n",
           (unsigned)(sizeof(void *) * 8), Wow, Session, Allowed, OkA ? "" : "(query failed)",
           Enabled, OkE ? "" : "(query failed)", Rid, El.TokenIsElevated, Type);
    return 0;
}

static int TokSet(const char *Arg)
{
    HANDLE Token;
    DWORD Value = (DWORD)atoi(Arg);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token))
        return Fail("tokset", GetLastError());
    if (!SetTokenInformation(Token, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ENABLED, &Value, sizeof(Value)))
    {
        DWORD Err = GetLastError();

        CloseHandle(Token);
        return Fail("tokset", Err);
    }
    CloseHandle(Token);
    printf("tokset ok enabled=%lu\n", Value);
    return 0;
}

static int FileWrite(const char *Path, const char *Text)
{
    HANDLE File = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD Done;

    if (File == INVALID_HANDLE_VALUE)
        return Fail("fw", GetLastError());
    if (!WriteFile(File, Text, (DWORD)strlen(Text), &Done, NULL))
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("fw", Err);
    }
    CloseHandle(File);
    printf("fw ok %lu bytes\n", Done);
    return 0;
}

static int FileRead(const char *Path)
{
    HANDLE File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    char Buf[4096];
    DWORD Got = 0;

    if (File == INVALID_HANDLE_VALUE)
        return Fail("fr", GetLastError());
    if (!ReadFile(File, Buf, sizeof(Buf) - 1, &Got, NULL))
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("fr", Err);
    }
    CloseHandle(File);
    Buf[Got] = 0;
    printf("fr ok %lu bytes: %s\n", Got, Buf);
    return 0;
}

static int FileDelete(const char *Path)
{
    if (!DeleteFileA(Path))
        return Fail("fd", GetLastError());
    printf("fd ok\n");
    return 0;
}

static int FileMove(const char *A, const char *B)
{
    if (!MoveFileExA(A, B, MOVEFILE_REPLACE_EXISTING))
        return Fail("fmv", GetLastError());
    printf("fmv ok\n");
    return 0;
}

/* handle-relative rename: the name is relative to a handle on the parent directory */
static int FileRenameRel(const char *Path, const char *NewName)
{
    char Dir[MAX_PATH];
    char *Slash;
    HANDLE File, Parent;
    int Got;
    PROBE_RENAME Ren;
    PROBE_IOSB Iosb;
    LONG St;
    PFN_SETINFO SetInfo = (PFN_SETINFO)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationFile");

    strncpy(Dir, Path, sizeof(Dir) - 1);
    Dir[sizeof(Dir) - 1] = 0;
    Slash = strrchr(Dir, '\\');
    if (!Slash || !SetInfo)
        return Fail("frn", ERROR_INVALID_PARAMETER);
    *Slash = 0;
    File = CreateFileA(Path, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return Fail("frn", GetLastError());
    Parent = CreateFileA(Dir, FILE_TRAVERSE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (Parent == INVALID_HANDLE_VALUE)
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("frn", Err);
    }
    memset(&Ren, 0, sizeof(Ren));
    Ren.RootDirectory = Parent;
    Got = MultiByteToWideChar(CP_ACP, 0, NewName, -1, Ren.FileName, 260);
    if (!Got)
    {
        DWORD Err = GetLastError();

        CloseHandle(Parent);
        CloseHandle(File);
        return Fail("frn", Err);
    }
    Ren.FileNameLength = (Got - 1) * 2;
    St = SetInfo(File, &Iosb, &Ren, sizeof(Ren), 10 /* FileRenameInformation */);
    CloseHandle(Parent);
    CloseHandle(File);
    if (St < 0)
    {
        printf("frn FAIL nt=0x%08lx\n", (ULONG)St);
        return 1;
    }
    printf("frn ok\n");
    return 0;
}

static int FileList(const char *Dir)
{
    char Pattern[MAX_PATH];
    WIN32_FIND_DATAA Fd;
    HANDLE Find;
    unsigned Count = 0;

    _snprintf(Pattern, sizeof(Pattern), "%s\\*", Dir);
    Pattern[sizeof(Pattern) - 1] = 0;
    Find = FindFirstFileA(Pattern, &Fd);
    if (Find == INVALID_HANDLE_VALUE)
        return Fail("fls", GetLastError());
    do
    {
        printf("fls entry %s%s\n", Fd.cFileName, (Fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? "\\" : "");
        Count++;
    } while (FindNextFileA(Find, &Fd));
    FindClose(Find);
    printf("fls ok %u entries\n", Count);
    return 0;
}

static int FileName(const char *Path)
{
    HANDLE File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    char Name[MAX_PATH];
    PFN_FINALPATH Fn = (PFN_FINALPATH)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetFinalPathNameByHandleA");

    if (File == INVALID_HANDLE_VALUE)
        return Fail("fn", GetLastError());
    if (!Fn || !Fn(File, Name, sizeof(Name), 0))
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("fn", Err);
    }
    CloseHandle(File);
    printf("fn ok %s\n", Name);
    return 0;
}

static int RegWriteDword(const char *Key, const char *Name, const char *Value)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    DWORD V = (DWORD)strtoul(Value, NULL, 0);

    if (!Root)
        return Fail("rw", ERROR_INVALID_PARAMETER);
    Err = RegCreateKeyExA(Root, Sub, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &H, NULL);
    if (Err)
        return Fail("rw", (DWORD)Err);
    Err = RegSetValueExA(H, Name, 0, REG_DWORD, (const BYTE *)&V, sizeof(V));
    RegCloseKey(H);
    if (Err)
        return Fail("rw", (DWORD)Err);
    printf("rw ok\n");
    return 0;
}

static int RegCreateOnly(const char *Key)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    DWORD Disp = 0;

    if (!Root)
        return Fail("rc", ERROR_INVALID_PARAMETER);
    Err = RegCreateKeyExA(Root, Sub, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &H, &Disp);
    if (Err)
        return Fail("rc", (DWORD)Err);
    RegCloseKey(H);
    printf("rc ok disposition=%lu\n", Disp);
    return 0;
}

static int RegRead(const char *Key, const char *Name)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    DWORD Type = 0, Len = 0;
    BYTE Data[1024];

    if (!Root)
        return Fail("rr", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, 0, KEY_READ, &H);
    if (Err)
        return Fail("rr", (DWORD)Err);
    Len = sizeof(Data) - 1;
    Err = RegQueryValueExA(H, strcmp(Name, "(default)") ? Name : NULL, NULL, &Type, Data, &Len);
    RegCloseKey(H);
    if (Err)
        return Fail("rr", (DWORD)Err);
    if (Type == REG_DWORD && Len == 4)
        printf("rr ok type=%lu data=%lu\n", Type, *(DWORD *)Data);
    else
    {
        Data[Len] = 0;
        printf("rr ok type=%lu len=%lu data=%s\n", Type, Len, (Type == REG_SZ || Type == REG_EXPAND_SZ) ? (char *)Data : "(binary)");
    }
    return 0;
}

static int RegDelete(const char *Key, const char *Name)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;

    if (!Root)
        return Fail("rd", ERROR_INVALID_PARAMETER);
    if (Name)
    {
        Err = RegOpenKeyExA(Root, Sub, 0, KEY_READ | KEY_WRITE, &H);
        if (Err)
            return Fail("rd", (DWORD)Err);
        Err = RegDeleteValueA(H, Name);
        RegCloseKey(H);
    }
    else
    {
        char Parent[MAX_PATH];
        const char *Leaf;
        char *Slash;

        strncpy(Parent, Sub, sizeof(Parent) - 1);
        Parent[sizeof(Parent) - 1] = 0;
        Slash = strrchr(Parent, '\\');
        if (!Slash)
            return Fail("rd", ERROR_INVALID_PARAMETER);
        *Slash = 0;
        Leaf = Slash + 1;
        Err = RegOpenKeyExA(Root, Parent, 0, KEY_READ | KEY_WRITE, &H);
        if (Err)
            return Fail("rd", (DWORD)Err);
        Err = RegDeleteKeyA(H, Leaf);
        RegCloseKey(H);
    }
    if (Err)
        return Fail("rd", (DWORD)Err);
    printf("rd ok\n");
    return 0;
}

static int RegList(const char *Key)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    DWORD i, Type, NameLen, Values = 0, Keys = 0;
    char Name[256];

    if (!Root)
        return Fail("rls", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, 0, KEY_READ, &H);
    if (Err)
        return Fail("rls", (DWORD)Err);
    for (i = 0;; i++)
    {
        NameLen = sizeof(Name);
        if (RegEnumValueA(H, i, Name, &NameLen, NULL, &Type, NULL, NULL))
            break;
        printf("rls value %s type=%lu\n", Name, Type);
        Values++;
    }
    for (i = 0;; i++)
    {
        NameLen = sizeof(Name);
        if (RegEnumKeyExA(H, i, Name, &NameLen, NULL, NULL, NULL, NULL))
            break;
        printf("rls key %s\n", Name);
        Keys++;
    }
    RegCloseKey(H);
    printf("rls ok %lu values %lu keys\n", Values, Keys);
    return 0;
}

/* wait for a change notification on the key and report the key name the handle resolves to */
static int RegNotify(const char *Key, const char *Ms)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    HANDLE Event = CreateEventA(NULL, TRUE, FALSE, NULL);
    PFN_QUERYKEY QueryKey = (PFN_QUERYKEY)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryKey");
    UCHAR Buf[1024];
    ULONG Len = 0;
    DWORD Wait;

    if (!Root)
        return Fail("rnotify", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, 0, KEY_READ | KEY_NOTIFY, &H);
    if (Err)
        return Fail("rnotify", (DWORD)Err);
    if (QueryKey && QueryKey(H, 3 /* KeyNameInformation */, Buf, sizeof(Buf), &Len) >= 0 && Len > 4)
        printf("rnotify name %.*ls\n", (int)(*(ULONG *)Buf / 2), (WCHAR *)(Buf + 4));
    Err = RegNotifyChangeKeyValue(H, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, Event, TRUE);
    if (Err)
    {
        RegCloseKey(H);
        return Fail("rnotify", (DWORD)Err);
    }
    printf("rnotify armed\n");
    fflush(stdout);
    Wait = WaitForSingleObject(Event, (DWORD)strtoul(Ms, NULL, 0));
    printf("rnotify %s\n", Wait == WAIT_OBJECT_0 ? "fired" : "timeout");
    RegCloseKey(H);
    return 0;
}

static int Usage(void)
{
    printf("uacvirt: tok | tokset <0|1> | fw <path> <text> | fr <path> | fd <path> | fmv <a> <b> | frn <path> <newname> |\n"
           "        fls <dir> | fn <path> | rw <key> <name> <dword> | rc <key> | rr <key> <name|(default)> |\n"
           "        rd <key> [name] | rls <key> | rnotify <key> <ms>\n");
    return 1;
}

int main(int argc, char **argv)
{
    const char *C = argc > 1 ? argv[1] : "";

    if (!strcmp(C, "tok"))
        return Tok();
    if (!strcmp(C, "tokset") && argc == 3)
        return TokSet(argv[2]);
    if (!strcmp(C, "fw") && argc == 4)
        return FileWrite(argv[2], argv[3]);
    if (!strcmp(C, "fr") && argc == 3)
        return FileRead(argv[2]);
    if (!strcmp(C, "fd") && argc == 3)
        return FileDelete(argv[2]);
    if (!strcmp(C, "fmv") && argc == 4)
        return FileMove(argv[2], argv[3]);
    if (!strcmp(C, "frn") && argc == 4)
        return FileRenameRel(argv[2], argv[3]);
    if (!strcmp(C, "fls") && argc == 3)
        return FileList(argv[2]);
    if (!strcmp(C, "fn") && argc == 3)
        return FileName(argv[2]);
    if (!strcmp(C, "rw") && argc == 5)
        return RegWriteDword(argv[2], argv[3], argv[4]);
    if (!strcmp(C, "rc") && argc == 3)
        return RegCreateOnly(argv[2]);
    if (!strcmp(C, "rr") && argc == 4)
        return RegRead(argv[2], argv[3]);
    if (!strcmp(C, "rd") && (argc == 3 || argc == 4))
        return RegDelete(argv[2], argc == 4 ? argv[3] : NULL);
    if (!strcmp(C, "rls") && argc == 3)
        return RegList(argv[2]);
    if (!strcmp(C, "rnotify") && argc == 4)
        return RegNotify(argv[2], argv[3]);
    return Usage();
}
