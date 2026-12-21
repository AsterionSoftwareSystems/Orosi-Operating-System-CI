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
#include <stdlib.h>

#define PROBE_TOKEN_VIRT_ALLOWED 23
#define PROBE_TOKEN_VIRT_ENABLED 24

typedef LONG (NTAPI *PFN_LASTNT)(VOID);
typedef LONG (NTAPI *PFN_QUERYKEY)(HANDLE, ULONG, PVOID, ULONG, PULONG);
typedef LONG (NTAPI *PFN_SETINFO)(HANDLE, PVOID, PVOID, ULONG, ULONG);
typedef DWORD (WINAPI *PFN_FINALPATH)(HANDLE, LPSTR, DWORD, DWORD);
typedef LONG (NTAPI *PFN_SETKEY)(HANDLE, ULONG, PVOID, ULONG);
typedef LONG (NTAPI *PFN_DELKEY)(HANDLE);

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

/* Pseudo selects the process pseudo-handle (-4), the handle GetCurrentProcessToken returns; otherwise the
 * token is opened with TOKEN_ADJUST_DEFAULT */
static int TokSet(const char *Arg, int Pseudo)
{
    HANDLE Token = (HANDLE)(LONG_PTR)-4;
    DWORD Value = (DWORD)atoi(Arg);

    if (!Pseudo && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &Token))
        return Fail("tokset", GetLastError());
    if (!SetTokenInformation(Token, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ENABLED, &Value, sizeof(Value)))
    {
        DWORD Err = GetLastError();

        if (!Pseudo)
            CloseHandle(Token);
        return Fail("tokset", Err);
    }
    if (!Pseudo)
        CloseHandle(Token);
    printf("tokset ok enabled=%lu via %s\n", Value, Pseudo ? "pseudo-handle" : "opened handle");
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

/* ft <path> <text>: truncate an existing file and write, as TRUNCATE_EXISTING does */
static int FileTruncate(const char *Path, const char *Text)
{
    HANDLE File = CreateFileA(Path, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD Done;

    if (File == INVALID_HANDLE_VALUE)
        return Fail("ft", GetLastError());
    if (!WriteFile(File, Text, (DWORD)strlen(Text), &Done, NULL))
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("ft", Err);
    }
    CloseHandle(File);
    printf("ft ok %lu bytes\n", Done);
    return 0;
}

static int FileAppend(const char *Path, const char *Text)
{
    HANDLE File = CreateFileA(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD Done;

    if (File == INVALID_HANDLE_VALUE)
        return Fail("fa", GetLastError());
    SetFilePointer(File, 0, NULL, FILE_END);
    if (!WriteFile(File, Text, (DWORD)strlen(Text), &Done, NULL))
    {
        DWORD Err = GetLastError();

        CloseHandle(File);
        return Fail("fa", Err);
    }
    CloseHandle(File);
    printf("fa ok %lu bytes\n", Done);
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

static int FileMakeDir(const char *Path)
{
    if (!CreateDirectoryA(Path, NULL))
        return Fail("fmd", GetLastError());
    printf("fmd ok\n");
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

typedef LONG (NTAPI *PFN_QDIR)(HANDLE, HANDLE, PVOID, PVOID, PROBE_IOSB *, PVOID, ULONG, ULONG, BOOLEAN, PVOID, BOOLEAN);

static LONG DirQuery(HANDLE Dir, HANDLE Event, PVOID Buf, ULONG Len, BOOLEAN Single, BOOLEAN Restart, PROBE_IOSB *Iosb)
{
    PFN_QDIR Fn = (PFN_QDIR)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryDirectoryFile");
    LONG St = Fn(Dir, Event, NULL, NULL, Iosb, Buf, Len, 3, Single, NULL, Restart);

    if (St == 0x103)
    {
        WaitForSingleObject(Event ? Event : Dir, INFINITE);
        St = Iosb->Status;
    }
    return St;
}

static void PrintEntryName(const char *Tag, const unsigned char *E)
{
    char Name[600];
    ULONG Len = *(const ULONG *)(E + 60);
    int N = WideCharToMultiByte(CP_ACP, 0, (const WCHAR *)(E + 94), Len / 2, Name, sizeof(Name) - 1, NULL, NULL);

    Name[N > 0 ? N : 0] = 0;
    printf("%s entry len=%d %s\n", Tag, N, Name);
}

static HANDLE OpenDirList(const char *Dir, DWORD Flags)
{
    return CreateFileA(Dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | Flags, NULL);
}

static void DrainDir(HANDLE Dir, const char *Tag, BOOLEAN Restart)
{
    unsigned char Buf[8192];
    PROBE_IOSB Iosb;
    LONG St = DirQuery(Dir, NULL, Buf, sizeof(Buf), FALSE, Restart, &Iosb);

    while (St >= 0)
    {
        const unsigned char *E = Buf;

        for (;;)
        {
            ULONG Next = *(const ULONG *)E;

            PrintEntryName(Tag, E);
            if (!Next)
                break;
            E += Next;
        }
        St = DirQuery(Dir, NULL, Buf, sizeof(Buf), FALSE, FALSE, &Iosb);
    }
}

/* flsq <dir> restart: two full passes, the second after a restart; small: one entry at a time with a 512-byte buffer */
static int FileListRaw(const char *DirName, const char *Mode)
{
    HANDLE Dir = OpenDirList(DirName, 0);
    unsigned char Buf[8192];
    PROBE_IOSB Iosb;
    LONG St;

    if (Dir == INVALID_HANDLE_VALUE)
        return Fail("flsq", GetLastError());
    if (!strcmp(Mode, "restart"))
    {
        DrainDir(Dir, "pass1", TRUE);
        DrainDir(Dir, "pass2", TRUE);
    }
    else
    {
        for (;;)
        {
            St = DirQuery(Dir, NULL, Buf, 512, TRUE, FALSE, &Iosb);
            if (St == (LONG)0x80000005)
            {
                printf("small status 80000005\n");
                St = DirQuery(Dir, NULL, Buf, sizeof(Buf), TRUE, FALSE, &Iosb);
                printf("small retry status %08lx\n", (ULONG)St);
            }
            if (St < 0)
                break;
            PrintEntryName("small", Buf);
        }
    }
    CloseHandle(Dir);
    printf("flsq ok\n");
    return 0;
}

typedef struct { HANDLE Dir; volatile LONG *Arrived; LONG Target; } STRESS;

static DWORD WINAPI StressThread(PVOID Arg)
{
    STRESS *S = Arg;
    HANDLE Event = CreateEventA(NULL, TRUE, FALSE, NULL);
    unsigned char Buf[4096];
    PROBE_IOSB Iosb;
    LONG St;

    InterlockedIncrement(S->Arrived);
    while (*S->Arrived < S->Target)
        Sleep(0);
    /* first query of a fresh handle, no restart, then drain the real and the store side */
    St = DirQuery(S->Dir, Event, Buf, sizeof(Buf), FALSE, FALSE, &Iosb);
    while (St >= 0)
    {
        ResetEvent(Event);
        St = DirQuery(S->Dir, Event, Buf, sizeof(Buf), FALSE, FALSE, &Iosb);
    }
    CloseHandle(Event);
    return 0;
}

/* flsstress <dir> <loops>: each loop opens a new overlapped handle; two threads meet at a barrier, issue the first
   query together and drain to the end */
static int FileListStress(const char *DirName, int Loops)
{
    int i;

    for (i = 0; i < Loops; i++)
    {
        volatile LONG Arrived = 0;
        STRESS S;
        HANDLE T[2];

        S.Dir = OpenDirList(DirName, FILE_FLAG_OVERLAPPED);
        S.Arrived = &Arrived;
        S.Target = 2;
        if (S.Dir == INVALID_HANDLE_VALUE)
            return Fail("flsstress", GetLastError());
        T[0] = CreateThread(NULL, 0, StressThread, &S, 0, NULL);
        T[1] = CreateThread(NULL, 0, StressThread, &S, 0, NULL);
        WaitForMultipleObjects(2, T, TRUE, 60000);
        CloseHandle(T[0]);
        CloseHandle(T[1]);
        CloseHandle(S.Dir);
    }
    printf("flsstress ok\n");
    return 0;
}

typedef LONG (NTAPI *PFN_QEA)(HANDLE, PVOID, PVOID, ULONG, BOOLEAN, PVOID, ULONG, PVOID, BOOLEAN);

/* fea <path>: list the extended attributes of a file */
static int FileEa(const char *Path)
{
    PFN_QEA Fn = (PFN_QEA)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryEaFile");
    HANDLE H = CreateFileA(Path, GENERIC_READ | FILE_READ_EA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    union { char Raw[2048]; ULONG Align; } Buf;
    PROBE_IOSB Iosb;
    LONG St;
    const char *E = Buf.Raw;

    if (H == INVALID_HANDLE_VALUE)
        return Fail("fea", GetLastError());
    St = Fn(H, &Iosb, Buf.Raw, sizeof(Buf.Raw), FALSE, NULL, 0, NULL, TRUE);
    CloseHandle(H);
    if (St < 0)
    {
        printf("fea none nt=0x%08lx\n", (ULONG)St);
        return 0;
    }
    for (;;)
    {
        ULONG Next = *(const ULONG *)E;
        UCHAR NameLen = (UCHAR)E[5];
        USHORT ValLen = *(const USHORT *)(E + 6);

        printf("ea %.*s %u\n", NameLen, E + 8, ValLen);
        if (!Next)
            break;
        E += Next;
    }
    printf("fea ok\n");
    return 0;
}

/* flsp <pattern>: list what FindFirstFile returns for the pattern or exact name */
static int FileFind(const char *Pattern)
{
    WIN32_FIND_DATAA Fd;
    HANDLE Find = FindFirstFileA(Pattern, &Fd);
    unsigned Count = 0;

    if (Find == INVALID_HANDLE_VALUE)
        return Fail("flsp", GetLastError());
    do
    {
        printf("fls entry %s\n", Fd.cFileName);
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

static int RegList(const char *Key, DWORD Options)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    DWORD i, Type, NameLen, Values = 0, Keys = 0;
    char Name[256];

    if (!Root)
        return Fail("rls", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, Options, KEY_READ, &H);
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

static int RegLink(const char *Key, const char *Target)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    WCHAR Wide[260];
    int Len;

    if (!Root)
        return Fail("rlink", ERROR_INVALID_PARAMETER);
    Len = MultiByteToWideChar(CP_ACP, 0, Target, -1, Wide, 260);
    if (!Len)
        return Fail("rlink", GetLastError());
    Err = RegCreateKeyExA(Root, Sub, 0, NULL, REG_OPTION_CREATE_LINK, KEY_ALL_ACCESS | KEY_CREATE_LINK, NULL, &H, NULL);
    if (Err)
        return Fail("rlink", (DWORD)Err);
    Err = RegSetValueExW(H, L"SymbolicLinkValue", 0, REG_LINK, (const BYTE *)Wide, (DWORD)(Len - 1) * sizeof(WCHAR));
    RegCloseKey(H);
    if (Err)
        return Fail("rlink", (DWORD)Err);
    printf("rlink ok\n");
    return 0;
}

static int RegDeleteLink(const char *Key)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err, St;
    PFN_DELKEY DelKey = (PFN_DELKEY)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtDeleteKey");

    if (!Root || !DelKey)
        return Fail("rdl", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, REG_OPTION_OPEN_LINK, DELETE, &H);
    if (Err)
        return Fail("rdl", (DWORD)Err);
    St = DelKey(H);
    RegCloseKey(H);
    if (St < 0)
    {
        printf("rdl FAIL nt=0x%08lx\n", (ULONG)St);
        return 1;
    }
    printf("rdl ok\n");
    return 0;
}

/* rflags <key> [flags]: set the key control flags through an open handle, or print the flags and
 * virtualization information the handle reports (two classes, raw words) */
static int RegFlags(const char *Key, const char *Flags)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err, St;
    PFN_SETKEY SetKey = (PFN_SETKEY)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationKey");
    PFN_QUERYKEY QueryKey = (PFN_QUERYKEY)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryKey");
    ULONG Buf[8], Len = 0, i;

    if (!Root || !SetKey || !QueryKey)
        return Fail("rflags", ERROR_INVALID_PARAMETER);
    Err = RegOpenKeyExA(Root, Sub, 0, Flags ? (KEY_READ | KEY_SET_VALUE) : KEY_READ, &H);
    if (Err)
        return Fail("rflags", (DWORD)Err);
    if (Flags)
    {
        ULONG Value = strtoul(Flags, NULL, 0);

        St = SetKey(H, 2 /* KeyControlFlagsInformation */, &Value, sizeof(Value));
        RegCloseKey(H);
        if (St < 0)
        {
            printf("rflags FAIL nt=0x%08lx\n", (ULONG)St);
            return 1;
        }
        printf("rflags ok set 0x%lx\n", Value);
        return 0;
    }
    memset(Buf, 0, sizeof(Buf));
    St = QueryKey(H, 5 /* KeyFlagsInformation */, Buf, sizeof(Buf), &Len);
    printf("rflags flags nt=0x%08lx len=%lu:", (ULONG)St, Len);
    for (i = 0; i < Len / 4 && i < 8; i++)
        printf(" 0x%lx", Buf[i]);
    printf("\n");
    memset(Buf, 0, sizeof(Buf));
    St = QueryKey(H, 6 /* KeyVirtualizationInformation */, Buf, sizeof(Buf), &Len);
    printf("rflags virtualization nt=0x%08lx len=%lu:", (ULONG)St, Len);
    for (i = 0; i < Len / 4 && i < 8; i++)
        printf(" 0x%lx", Buf[i]);
    printf("\n");
    RegCloseKey(H);
    return 0;
}

/* rdup <key> <child exe> <name> <dword>: open the key for writing, let a child (in this folder) inherit the
 * handle and set a value through it; the child prints what it got */
static int RegDup(const char *Key, const char *Child, const char *Name, const char *Value)
{
    const char *Sub;
    HKEY Root = ParseRoot(Key, &Sub), H;
    LONG Err;
    char Dir[MAX_PATH], Cmd[1024];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Code = (DWORD)-1;
    char *Slash;

    if (!Root || !GetModuleFileNameA(NULL, Dir, sizeof(Dir)) || !(Slash = strrchr(Dir, '\\')))
        return Fail("rdup", ERROR_INVALID_PARAMETER);
    *Slash = 0;
    Err = RegOpenKeyExA(Root, Sub, 0, KEY_READ | KEY_SET_VALUE, &H);
    if (Err)
        return Fail("rdup", (DWORD)Err);
    printf("rdup open ok handle=0x%lx\n", (ULONG)(ULONG_PTR)H);
    SetHandleInformation(H, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    _snprintf(Cmd, sizeof(Cmd), "\"%s\\%s\" rset 0x%lx %s %s", Dir, Child, (ULONG)(ULONG_PTR)H, Name, Value);
    Cmd[sizeof(Cmd) - 1] = 0;
    fflush(stdout);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, Dir, &Si, &Pi))
    {
        DWORD E = GetLastError();

        RegCloseKey(H);
        return Fail("rdup", E);
    }
    WaitForSingleObject(Pi.hProcess, 15000);
    GetExitCodeProcess(Pi.hProcess, &Code);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    RegCloseKey(H);
    printf("rdup child exit=%lu\n", Code);
    return Code ? 1 : 0;
}

/* rset <handle> <name> <dword>: write a value through a handle inherited from the parent */
static int RegSetHandle(const char *Handle, const char *Name, const char *Value)
{
    HKEY H = (HKEY)(ULONG_PTR)strtoul(Handle, NULL, 0);
    DWORD V = (DWORD)strtoul(Value, NULL, 0);
    LONG Err = RegSetValueExA(H, Name, 0, REG_DWORD, (const BYTE *)&V, sizeof(V));

    if (Err)
        return Fail("rset", (DWORD)Err);
    printf("rset ok\n");
    return 0;
}

static int Usage(void)
{
    printf("uacvirt: tok | tokset <0|1> | toksetp <0|1> | fw <path> <text> | ft <path> <text> | fr <path> | fd <path> | fmv <a> <b> | frn <path> <newname> |\n"
           "        fls <dir> | fn <path> | rw <key> <name> <dword> | rc <key> | rr <key> <name|(default)> |\n"
           "        rd <key> [name] | rls <key> | rnotify <key> <ms>\n");
    return 1;
}

/* child <exe> <args...>: start another probe from this folder and wait for it (its output goes to the same pipe) */
static int RunChild(int argc, char **argv)
{
    char Dir[MAX_PATH], Cmd[1024];
    STARTUPINFOA Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    DWORD Code = 1;
    int i;
    char *Slash;

    GetModuleFileNameA(NULL, Dir, sizeof(Dir));
    Slash = strrchr(Dir, 92);
    if (Slash)
        *Slash = 0;
    _snprintf(Cmd, sizeof(Cmd), "\"%s\\%s\"", Dir, argv[2]);
    Cmd[sizeof(Cmd) - 1] = 0;
    for (i = 3; i < argc; i++)
    {
        strncat(Cmd, " ", sizeof(Cmd) - strlen(Cmd) - 1);
        strncat(Cmd, argv[i], sizeof(Cmd) - strlen(Cmd) - 1);
    }
    fflush(stdout);
    Si.dwFlags = STARTF_USESTDHANDLES;
    Si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    Si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    Si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    if (!CreateProcessA(NULL, Cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, Dir, &Si, &Pi))
        return Fail("child", GetLastError());
    WaitForSingleObject(Pi.hProcess, 15000);
    GetExitCodeProcess(Pi.hProcess, &Code);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    return Code ? 1 : 0;
}

static int Dispatch(int argc, char **argv);

/* off <command...>: clear the virtualization flag of this process first, then run the command.
 * imp <command...>: run the command on a thread that impersonates a copy of the process token; the flags of
 * that effective token are printed first */
int main(int argc, char **argv)
{
    if (argc > 2 && (!strcmp(argv[1], "off") || !strcmp(argv[1], "offopen") || !strcmp(argv[1], "offp")))
    {
        if (TokSet("0", !strcmp(argv[1], "offp")))
            return 1;
        return Dispatch(argc - 1, argv + 1);
    }
    if (argc > 2 && !strcmp(argv[1], "child"))
        return RunChild(argc, argv);
    if (argc > 3 && !strcmp(argv[1], "subst"))
    {
        /* subst <dir> <command...>: map C: to <dir> for this logon session while the command runs */
        char Raw[300];
        int Rc;

        snprintf(Raw, sizeof(Raw), "%c%c??%c%s", 92, 92, 92, argv[2]);
        if (!DefineDosDeviceA(DDD_RAW_TARGET_PATH, "C:", Raw))
            return Fail("subst", GetLastError());
        Rc = Dispatch(argc - 2, argv + 2);
        DefineDosDeviceA(DDD_REMOVE_DEFINITION | DDD_RAW_TARGET_PATH | DDD_EXACT_MATCH_ON_REMOVE, "C:", Raw);
        return Rc;
    }
    if (argc > 2 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "onp")))
    {
        if (TokSet("1", !strcmp(argv[1], "onp")))
            return 1;
        return Dispatch(argc - 1, argv + 1);
    }
    if (argc > 4 && !strcmp(argv[1], "impuser"))
    {
        /* impuser <user> <password> <command...>: log another user on and run the command on a thread that
         * impersonates that token (the test accounts are throwaway ones with a random password) */
        HANDLE Logon, Thread = NULL;
        DWORD Allowed = 9, Enabled = 9, Len;

        if (!LogonUserA(argv[2], ".", argv[3], LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &Logon))
            return Fail("impuser", GetLastError());
        if (!ImpersonateLoggedOnUser(Logon))
            return Fail("impuser", GetLastError());
        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Thread))
        {
            GetTokenInformation(Thread, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ALLOWED, &Allowed, sizeof(Allowed), &Len);
            GetTokenInformation(Thread, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ENABLED, &Enabled, sizeof(Enabled), &Len);
            CloseHandle(Thread);
        }
        printf("impuser effective token VirtualizationAllowed=%lu VirtualizationEnabled=%lu\n", Allowed, Enabled);
        return Dispatch(argc - 3, argv + 3);
    }
    if (argc > 2 && !strcmp(argv[1], "imp"))
    {
        HANDLE Token, Dup;
        DWORD Allowed = 9, Enabled = 9, Len;

        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &Token))
            return Fail("imp", GetLastError());
        if (!DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenImpersonation, &Dup))
        {
            DWORD Err = GetLastError();

            CloseHandle(Token);
            return Fail("imp", Err);
        }
        CloseHandle(Token);
        if (!SetThreadToken(NULL, Dup))
            return Fail("imp", GetLastError());
        GetTokenInformation(Dup, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ALLOWED, &Allowed, sizeof(Allowed), &Len);
        GetTokenInformation(Dup, (TOKEN_INFORMATION_CLASS)PROBE_TOKEN_VIRT_ENABLED, &Enabled, sizeof(Enabled), &Len);
        printf("imp effective token VirtualizationAllowed=%lu VirtualizationEnabled=%lu\n", Allowed, Enabled);
        return Dispatch(argc - 1, argv + 1);
    }
    return Dispatch(argc, argv);
}

static int Dispatch(int argc, char **argv)
{
    const char *C = argc > 1 ? argv[1] : "";

    if (!strcmp(C, "tok"))
        return Tok();
    if (!strcmp(C, "tokset") && argc == 3)
        return TokSet(argv[2], 0);
    if (!strcmp(C, "toksetp") && argc == 3)
        return TokSet(argv[2], 1);
    if (!strcmp(C, "fw") && argc == 4)
        return FileWrite(argv[2], argv[3]);
    if (!strcmp(C, "fr") && argc == 3)
        return FileRead(argv[2]);
    if (!strcmp(C, "fa") && argc == 4)
        return FileAppend(argv[2], argv[3]);
    if (!strcmp(C, "ft") && argc == 4)
        return FileTruncate(argv[2], argv[3]);
    if (!strcmp(C, "fd") && argc == 3)
        return FileDelete(argv[2]);
    if (!strcmp(C, "fmv") && argc == 4)
        return FileMove(argv[2], argv[3]);
    if (!strcmp(C, "fmd") && argc == 3)
        return FileMakeDir(argv[2]);
    if (!strcmp(C, "frn") && argc == 4)
        return FileRenameRel(argv[2], argv[3]);
    if (!strcmp(C, "flsq") && argc == 4)
        return FileListRaw(argv[2], argv[3]);
    if (!strcmp(C, "flsstress") && argc == 4)
        return FileListStress(argv[2], atoi(argv[3]));
    if (!strcmp(C, "fea") && argc == 3)
        return FileEa(argv[2]);
    if (!strcmp(C, "flsp") && argc == 3)
        return FileFind(argv[2]);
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
        return RegList(argv[2], 0);
    if (!strcmp(C, "rlsl") && argc == 3)
        return RegList(argv[2], REG_OPTION_OPEN_LINK);
    if (!strcmp(C, "rnotify") && argc == 4)
        return RegNotify(argv[2], argv[3]);
    if (!strcmp(C, "rlink") && argc == 4)
        return RegLink(argv[2], argv[3]);
    if (!strcmp(C, "rdl") && argc == 3)
        return RegDeleteLink(argv[2]);
    if (!strcmp(C, "rflags") && (argc == 3 || argc == 4))
        return RegFlags(argv[2], argc == 4 ? argv[3] : NULL);
    if (!strcmp(C, "rdup") && argc == 6)
        return RegDup(argv[2], argv[3], argv[4], argv[5]);
    if (!strcmp(C, "rset") && argc == 5)
        return RegSetHandle(argv[2], argv[3], argv[4]);
    return Usage();
}
