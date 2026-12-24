/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     CreateProcessWithLogonW starts the process as the named user, or as the caller with LOGON_NETCREDENTIALS_ONLY
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <lm.h>
#include <sddl.h>
#include <winuser.h>

#define TEST_USER     L"LntWithLogonTest"
#define TEST_PASSWORD L"Lnt!WithLogon#2026q"

/* What the child reports about its own token (bit mask in the exit code) */
#define CHILD_OTHER_USER      0x1
#define CHILD_NO_LEVEL        0x2
#define CHILD_NO_LABEL_GROUP  0x4
#define CHILD_BROKEN          0x8
#define CHILD_NO_PROFILE_DIR  0x10
#define CHILD_NO_HIVE         0x20
#define CHILD_HKCU_NOT_USER   0x40

static
DWORD
RunChild(
    _In_ PCSTR ExpectedSid)
{
    union
    {
        TOKEN_USER User;
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } User;
    union
    {
        TOKEN_MANDATORY_LABEL Label;
        BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    } Label;
    BYTE GroupBuffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    HANDLE hToken;
    LPSTR Sid = NULL;
    DWORD Length, i, Result = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return CHILD_BROKEN;
    if (!GetTokenInformation(hToken, TokenUser, &User, sizeof(User), &Length) ||
        !ConvertSidToStringSidA(User.User.User.Sid, &Sid))
    {
        CloseHandle(hToken);
        return CHILD_BROKEN;
    }
    if (strcmp(Sid, ExpectedSid) != 0)
        Result |= CHILD_OTHER_USER;
    LocalFree(Sid);

    if (!GetTokenInformation(hToken, TokenIntegrityLevel, &Label, sizeof(Label), &Length))
        Result |= CHILD_NO_LEVEL;

    Result |= CHILD_NO_LABEL_GROUP;
    if (GetTokenInformation(hToken, TokenGroups, Groups, sizeof(GroupBuffer), &Length))
    {
        for (i = 0; i < Groups->GroupCount; i++)
        {
            if (Groups->Groups[i].Attributes & SE_GROUP_INTEGRITY)
                Result &= ~CHILD_NO_LABEL_GROUP;
        }
    }
    CloseHandle(hToken);
    return Result;
}

/* What the child sees of its own profile: the directory, the loaded hive under the user's SID, and that HKCU is that hive */
static
DWORD
RunProfileChild(
    _In_ PCSTR ExpectedSid)
{
    WCHAR Profile[MAX_PATH], Name[128];
    HKEY hUser, hCurrent;
    DWORD Attr, Result = 0, Value = 0x4C4E54, Read = 0, Size = sizeof(Read), Type;

    /* Long enough for the service to have dropped the profile if it does not hold it for the child */
    Sleep(3000);

    if (!GetEnvironmentVariableW(L"USERPROFILE", Profile, ARRAYSIZE(Profile)) ||
        (Attr = GetFileAttributesW(Profile)) == INVALID_FILE_ATTRIBUTES || !(Attr & FILE_ATTRIBUTE_DIRECTORY) ||
        wcsstr(Profile, TEST_USER) == NULL)
        Result |= CHILD_NO_PROFILE_DIR;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"%hs", ExpectedSid);
    if (RegOpenKeyExW(HKEY_USERS, Name, 0, KEY_ALL_ACCESS, &hUser) != ERROR_SUCCESS)
        return Result | CHILD_NO_HIVE | CHILD_HKCU_NOT_USER;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\LntProfileMark", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hCurrent, NULL) != ERROR_SUCCESS ||
        RegSetValueExW(hCurrent, L"Mark", 0, REG_DWORD, (PBYTE)&Value, sizeof(Value)) != ERROR_SUCCESS)
        Result |= CHILD_HKCU_NOT_USER;
    else
    {
        RegCloseKey(hCurrent);
        if (RegGetValueW(hUser, L"Software\\LntProfileMark", L"Mark", RRF_RT_REG_DWORD, &Type, &Read, &Size) != ERROR_SUCCESS ||
            Read != Value)
            Result |= CHILD_HKCU_NOT_USER;
    }
    RegCloseKey(hUser);
    return Result;
}

/* 0: the only logon SID is Expected, 1: another one, 2: several or none, 3: unreadable token */
static
DWORD
CompareLogonSid(
    _In_ HANDLE hToken,
    _In_opt_ PCSTR Expected)
{
    BYTE GroupBuffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    DWORD Length, i, Count = 0, Result = 1;
    LPSTR Sid;

    if (!GetTokenInformation(hToken, TokenGroups, Groups, sizeof(GroupBuffer), &Length))
        return 3;
    for (i = 0; i < Groups->GroupCount; i++)
    {
        if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) != SE_GROUP_LOGON_ID)
            continue;
        Count++;
        if (Expected && ConvertSidToStringSidA(Groups->Groups[i].Sid, &Sid))
        {
            if (!strcmp(Sid, Expected))
                Result = 0;
            LocalFree(Sid);
        }
    }
    return Count == 1 ? Result : 2;
}

static
LPSTR
CallerLogonSidString(VOID)
{
    BYTE GroupBuffer[4096];
    PTOKEN_GROUPS Groups = (PTOKEN_GROUPS)GroupBuffer;
    HANDLE hToken;
    DWORD Length, i;
    LPSTR Sid = NULL;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return NULL;
    if (GetTokenInformation(hToken, TokenGroups, Groups, sizeof(GroupBuffer), &Length))
    {
        for (i = 0; i < Groups->GroupCount && !Sid; i++)
        {
            if ((Groups->Groups[i].Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID)
                ConvertSidToStringSidA(Groups->Groups[i].Sid, &Sid);
        }
    }
    CloseHandle(hToken);
    return Sid;
}

static
DWORD
RunLogonSidChild(
    _In_ PCSTR Expected)
{
    HANDLE hToken;
    DWORD Result;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
        return 3;
    Result = CompareLogonSid(hToken, Expected);
    CloseHandle(hToken);
    return Result;
}

/* Stages of the bootstrapper chain: each one leaves a file in a directory every user may write */
#define BOOT_STAGES 4

static
VOID
StageFile(
    _In_ PCWSTR Directory,
    _In_ ULONG Stage,
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    StringCchPrintfW(Path, MAX_PATH, L"%ls\\stage%lu", Directory, Stage);
}

static
VOID
SignalStage(
    _In_ PCWSTR Directory,
    _In_ ULONG Stage)
{
    WCHAR Path[MAX_PATH];
    HANDLE hFile;

    StageFile(Directory, Stage, Path);
    hFile = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
}

static
BOOL
StartRole(
    _In_ PCWSTR Role,
    _In_ PCWSTR Directory)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION ProcessInfo;
    WCHAR CommandLine[2 * MAX_PATH + 64], Exe[MAX_PATH];

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\" CreateProcessWithLogon %ls \"%ls\"", Exe, Role, Directory);
    if (!CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &ProcessInfo))
        return FALSE;
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return TRUE;
}

/* boot exits at once; mid waits until boot is gone, so late connects to the desktop only after that */
static
DWORD
RunBootChild(
    _In_ PCSTR Role,
    _In_ PCSTR DirectoryA)
{
    WCHAR Directory[MAX_PATH];
    HWND hWnd;

    StringCchPrintfW(Directory, ARRAYSIZE(Directory), L"%hs", DirectoryA);
    if (!strcmp(Role, "boot"))
    {
        SignalStage(Directory, 0);
        return StartRole(L"mid", Directory) ? 0 : 1;
    }
    if (!strcmp(Role, "mid"))
    {
        Sleep(3000);
        if (!StartRole(L"late", Directory))
            return 1;
        SignalStage(Directory, 1);
        return 0;
    }
    SignalStage(Directory, 2);
    hWnd = CreateWindowExW(0, L"STATIC", L"late", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    if (hWnd)
    {
        SignalStage(Directory, 3);
        DestroyWindow(hWnd);
    }
    return 0;
}

static
BOOL
StartAs(
    _In_ PCWSTR User,
    _In_ PCWSTR Password,
    _In_ DWORD LogonFlags,
    _In_ PCSTR ExpectedSid,
    _Out_ PDWORD ExitCode)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION ProcessInfo = {0};
    WCHAR CommandLine[MAX_PATH + 128], Exe[MAX_PATH];
    BOOL Result;
    PCWSTR Mode = (LogonFlags & LOGON_WITH_PROFILE) ? L"profile" : L"child";

    *ExitCode = MAXDWORD;
    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\" CreateProcessWithLogon %ls %hs", Exe, Mode, ExpectedSid);
    Result = CreateProcessWithLogonW(User, L".", Password, LogonFlags, NULL, CommandLine, CREATE_NO_WINDOW,
                                     NULL, NULL, &StartupInfo, &ProcessInfo);
    if (!Result)
        return FALSE;
    if (WaitForSingleObject(ProcessInfo.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(ProcessInfo.hProcess, ExitCode);
    else
        TerminateProcess(ProcessInfo.hProcess, 0);
    CloseHandle(ProcessInfo.hThread);
    CloseHandle(ProcessInfo.hProcess);
    return TRUE;
}

static
VOID
EnableDebugPrivilege(VOID)
{
    TOKEN_PRIVILEGES Privileges = {1};
    HANDLE hToken;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken))
        return;
    LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &Privileges.Privileges[0].Luid);
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(hToken, FALSE, &Privileges, 0, NULL, NULL);
    CloseHandle(hToken);
}

static
DWORD
RunLeaveChild(VOID)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Exe[MAX_PATH];

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    if (!CreateProcessW(Exe, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &ProcessInfo))
        return 0;
    return ProcessInfo.dwProcessId;
}

static
VOID
WaitForHive(
    _In_ PCSTR UserSid)
{
    LONG Error = ERROR_SUCCESS;
    HKEY hKey;
    DWORD i;

    for (i = 0; i < 50; i++)
    {
        Error = RegOpenKeyExA(HKEY_USERS, UserSid, 0, KEY_READ, &hKey);
        if (Error != ERROR_SUCCESS)
            break;
        RegCloseKey(hKey);
        Sleep(200);
    }
    ok(Error == ERROR_FILE_NOT_FOUND, "the hive is still loaded 10 s after the last process ended (error %ld)\n", Error);
}

/* A suspended process opens no key of its own, so only the service can keep the hive loaded */
static
VOID
TestProfileLifetime(
    _In_ PCSTR UserSid)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION First, Second;
    WCHAR CommandLine[MAX_PATH], Exe[MAX_PATH];
    HKEY hKey;
    HANDLE hChild;
    LONG Error;
    DWORD i;
    BOOL Result, InJob = FALSE;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\"", Exe);
    Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, LOGON_WITH_PROFILE, NULL, CommandLine,
                                     CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &First);
    ok(Result, "CreateProcessWithLogonW(suspended) failed %lu\n", GetLastError());
    if (!Result)
        return;
    Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, LOGON_WITH_PROFILE, NULL, CommandLine,
                                     CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &Second);
    ok(Result, "CreateProcessWithLogonW(second) failed %lu\n", GetLastError());

    for (i = 0; i < (Result ? 2 : 1); i++)
    {
        PPROCESS_INFORMATION Info = i ? &Second : &First;

        Sleep(1000);
        Error = RegOpenKeyExA(HKEY_USERS, UserSid, 0, KEY_READ, &hKey);
        ok(Error == ERROR_SUCCESS, "the hive of the user is gone while process %lu exists (error %ld)\n", i + 1, Error);
        if (Error == ERROR_SUCCESS)
            RegCloseKey(hKey);
        TerminateProcess(Info->hProcess, 0);
        WaitForSingleObject(Info->hProcess, 10000);
        CloseHandle(Info->hThread);
        CloseHandle(Info->hProcess);
    }

    WaitForHive(UserSid);

    /* The process leaves a suspended child behind and ends; its exit code is the id of the child */
    StringCchCatW(CommandLine, ARRAYSIZE(CommandLine), L" CreateProcessWithLogon leave");
    Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, LOGON_WITH_PROFILE, NULL, CommandLine,
                                     CREATE_NO_WINDOW, NULL, NULL, &StartupInfo, &First);
    ok(Result, "CreateProcessWithLogonW(leave) failed %lu\n", GetLastError());
    if (!Result)
        return;
    ok(IsProcessInJob(First.hProcess, NULL, &InJob) && InJob, "a process with a profile is in no job\n");
    ok(WaitForSingleObject(First.hProcess, 30000) == WAIT_OBJECT_0, "the first process does not end\n");
    GetExitCodeProcess(First.hProcess, &i);
    CloseHandle(First.hThread);
    CloseHandle(First.hProcess);
    EnableDebugPrivilege();
    hChild = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, i);
    ok(hChild != NULL, "opening child %lu failed %lu\n", i, GetLastError());
    if (hChild == NULL)
        return;
    Sleep(1000);
    Error = RegOpenKeyExA(HKEY_USERS, UserSid, 0, KEY_READ, &hKey);
    ok(Error == ERROR_SUCCESS, "the hive of the user is gone while the child exists (error %ld)\n", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(hKey);
    TerminateProcess(hChild, 0);
    CloseHandle(hChild);
    WaitForHive(UserSid);
}

static
BOOL
StartSuspended(
    _Out_ PPROCESS_INFORMATION ProcessInfo)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    WCHAR CommandLine[MAX_PATH], Exe[MAX_PATH];
    BOOL Result;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\"", Exe);
    Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, LOGON_WITH_PROFILE, NULL, CommandLine,
                                     CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &StartupInfo, ProcessInfo);
    ok(Result, "CreateProcessWithLogonW(suspended) failed %lu\n", GetLastError());
    return Result;
}

static
VOID
EndProcess(
    _In_ HANDLE hProcess)
{
    TerminateProcess(hProcess, 0);
    ok(WaitForSingleObject(hProcess, 10000) == WAIT_OBJECT_0, "the process does not end\n");
}

/* A process of the caller joins after the last one of the start has ended; the next start must not notice */
static
VOID
TestLateProcess(
    _In_ PCSTR UserSid,
    _In_ BOOL InnerJob)
{
    STARTUPINFOEXW StartupInfo = {{sizeof(StartupInfo)}};
    PROCESS_INFORMATION First, Late, Next;
    WCHAR Exe[MAX_PATH];
    HANDLE hJob = NULL;
    SIZE_T Size = 0;
    HKEY hKey;
    LONG Error;
    BOOL Result;

    if (!StartSuspended(&First))
        return;
    if (InnerJob)
    {
        hJob = CreateJobObjectW(NULL, NULL);
        ok(AssignProcessToJobObject(hJob, First.hProcess), "assigning the first process failed %lu\n", GetLastError());
    }
    EndProcess(First.hProcess);
    WaitForHive(UserSid);
    if (!StartSuspended(&Next))
        goto Cleanup;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    InitializeProcThreadAttributeList(NULL, 1, 0, &Size);
    StartupInfo.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, Size);
    InitializeProcThreadAttributeList(StartupInfo.lpAttributeList, 1, 0, &Size);
    if (!InnerJob)
    {
        UpdateProcThreadAttribute(StartupInfo.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS,
                                  &First.hProcess, sizeof(HANDLE), NULL, NULL);
    }
    Result = CreateProcessW(Exe, NULL, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                            NULL, NULL, &StartupInfo.StartupInfo, &Late);
    trace("late process, %s: started %d, error %lu\n", InnerJob ? "inner job" : "ended parent", Result, Result ? 0 : GetLastError());
    if (Result)
    {
        if (InnerJob)
        {
            Result = AssignProcessToJobObject(hJob, Late.hProcess);
            trace("late process joins the inner job: %d, error %lu\n", Result, Result ? 0 : GetLastError());
        }
        EndProcess(Late.hProcess);
        CloseHandle(Late.hThread);
        CloseHandle(Late.hProcess);
    }
    DeleteProcThreadAttributeList(StartupInfo.lpAttributeList);
    HeapFree(GetProcessHeap(), 0, StartupInfo.lpAttributeList);

    Sleep(500);
    Error = RegOpenKeyExA(HKEY_USERS, UserSid, 0, KEY_READ, &hKey);
    ok(Error == ERROR_SUCCESS, "%s: the late process took the hive of the next start (error %ld)\n",
       InnerJob ? "inner job" : "ended parent", Error);
    if (Error == ERROR_SUCCESS)
        RegCloseKey(hKey);
    EndProcess(Next.hProcess);
    CloseHandle(Next.hThread);
    CloseHandle(Next.hProcess);
    WaitForHive(UserSid);

Cleanup:
    CloseHandle(First.hThread);
    CloseHandle(First.hProcess);
    if (hJob)
        CloseHandle(hJob);
}

/* Runs in the job of TestCallerInJob; the exit code is the id of the started process */
static
DWORD
RunTokenChild(VOID)
{
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION ProcessInfo;
    WCHAR Exe[MAX_PATH];
    HANDLE hToken;

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    if (!LogonUserW(TEST_USER, L".", TEST_PASSWORD, LOGON32_LOGON_INTERACTIVE, LOGON32_PROVIDER_DEFAULT, &hToken))
        return 0;
    if (!CreateProcessWithTokenW(hToken, LOGON_WITH_PROFILE, Exe, NULL, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                 NULL, NULL, &StartupInfo, &ProcessInfo))
        return 0;
    return ProcessInfo.dwProcessId;
}

/* The job of the profile lies inside the job of the caller, whose limits still apply */
static
VOID
TestCallerInJob(
    _In_ PCSTR UserSid,
    _In_ BOOL KillOnClose)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {{{0}}};
    JOBOBJECT_BASIC_UI_RESTRICTIONS UiLimits = {JOB_OBJECT_UILIMIT_HANDLES};
    STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
    PROCESS_INFORMATION Caller;
    WCHAR CommandLine[MAX_PATH + 64], Exe[MAX_PATH];
    PCSTR Name = KillOnClose ? "kill on close" : "user interface limits";
    HANDLE hJob, hChild;
    BOOL Result, InJob = FALSE;
    DWORD ProcessId = 0;
    LONG Error;
    HKEY hKey;

    hJob = CreateJobObjectW(NULL, NULL);
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (KillOnClose)
        Result = SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits));
    else
        Result = SetInformationJobObject(hJob, JobObjectBasicUIRestrictions, &UiLimits, sizeof(UiLimits));
    ok(Result, "%s: setting the limits failed %lu\n", Name, GetLastError());

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\" CreateProcessWithLogon token", Exe);
    Result = CreateProcessW(NULL, CommandLine, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &StartupInfo, &Caller);
    ok(Result, "%s: starting the caller failed %lu\n", Name, GetLastError());
    if (!Result)
    {
        CloseHandle(hJob);
        return;
    }
    ok(AssignProcessToJobObject(hJob, Caller.hProcess), "%s: assigning the caller failed %lu\n", Name, GetLastError());
    ResumeThread(Caller.hThread);
    ok(WaitForSingleObject(Caller.hProcess, 30000) == WAIT_OBJECT_0, "%s: the caller does not end\n", Name);
    GetExitCodeProcess(Caller.hProcess, &ProcessId);
    CloseHandle(Caller.hThread);
    CloseHandle(Caller.hProcess);

    hChild = ProcessId ? OpenProcess(PROCESS_ALL_ACCESS, FALSE, ProcessId) : NULL;
    ok(hChild != NULL, "%s: no process was started (id %lu)\n", Name, ProcessId);
    if (hChild)
    {
        ok(IsProcessInJob(hChild, hJob, &InJob) && InJob, "%s: the process left the job of its caller\n", Name);
        Sleep(500);
        Error = RegOpenKeyExA(HKEY_USERS, UserSid, 0, KEY_READ, &hKey);
        ok(Error == ERROR_SUCCESS, "%s: the hive of the user is not loaded (error %ld)\n", Name, Error);
        if (Error == ERROR_SUCCESS)
            RegCloseKey(hKey);
        if (!KillOnClose)
            TerminateProcess(hChild, 0);
    }
    CloseHandle(hJob);
    if (hChild)
    {
        ok(WaitForSingleObject(hChild, 10000) == WAIT_OBJECT_0, "%s: the process does not end\n", Name);
        CloseHandle(hChild);
    }
    WaitForHive(UserSid);
}

START_TEST(CreateProcessWithLogon)
{
    USER_INFO_1 UserInfo = {0};
    union
    {
        TOKEN_USER User;
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Caller;
    BYTE SidBuffer[SECURITY_MAX_SID_SIZE];
    WCHAR Domain[256];
    SID_NAME_USE Use;
    DWORD SidSize = sizeof(SidBuffer), DomainSize = ARRAYSIZE(Domain), Length, ExitCode;
    LPSTR UserSid = NULL, CallerSid = NULL;
    HANDLE hToken;
    NET_API_STATUS Status;
    char **argv;
    BOOL Result;
    ULONG i;

    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "child"))
        ExitProcess(RunChild(argv[3]));
    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "profile"))
        ExitProcess(RunProfileChild(argv[3]));
    if (winetest_get_mainargs(&argv) >= 3 && !strcmp(argv[2], "leave"))
        ExitProcess(RunLeaveChild());
    if (winetest_get_mainargs(&argv) >= 3 && !strcmp(argv[2], "token"))
        ExitProcess(RunTokenChild());
    if (winetest_get_mainargs(&argv) >= 4 && !strcmp(argv[2], "logonsid"))
        ExitProcess(RunLogonSidChild(argv[3]));
    if (winetest_get_mainargs(&argv) >= 4 &&
        (!strcmp(argv[2], "boot") || !strcmp(argv[2], "mid") || !strcmp(argv[2], "late")))
        ExitProcess(RunBootChild(argv[2], argv[3]));

    UserInfo.usri1_name = TEST_USER;
    UserInfo.usri1_password = TEST_PASSWORD;
    UserInfo.usri1_priv = USER_PRIV_USER;
    UserInfo.usri1_flags = UF_SCRIPT | UF_DONT_EXPIRE_PASSWD;
    NetUserDel(NULL, TEST_USER);
    Status = NetUserAdd(NULL, 1, (LPBYTE)&UserInfo, NULL);
    if (Status != NERR_Success)
    {
        skip("NetUserAdd failed %lu; this test needs to create a local user\n", Status);
        return;
    }

    Result = LookupAccountNameW(NULL, TEST_USER, SidBuffer, &SidSize, Domain, &DomainSize, &Use) &&
             ConvertSidToStringSidA(SidBuffer, &UserSid) &&
             OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken);
    ok(Result, "Resolving the test user and the caller failed %lu\n", GetLastError());
    if (!Result)
        goto Cleanup;
    Result = GetTokenInformation(hToken, TokenUser, &Caller, sizeof(Caller), &Length) &&
             ConvertSidToStringSidA(Caller.User.User.Sid, &CallerSid);
    CloseHandle(hToken);
    ok(Result, "Reading the caller's user failed %lu\n", GetLastError());
    if (!Result)
        goto Cleanup;

    /* The named user, with the credentials checked */
    Result = StartAs(TEST_USER, TEST_PASSWORD, 0, UserSid, &ExitCode);
    ok(Result, "CreateProcessWithLogonW(%ls) failed %lu\n", TEST_USER, GetLastError());
    if (Result)
    {
        ok(!(ExitCode & CHILD_OTHER_USER), "the child does not run as %ls (child code 0x%lx)\n", TEST_USER, ExitCode);
        ok(!(ExitCode & (CHILD_NO_LEVEL | CHILD_NO_LABEL_GROUP)), "the child's token has no integrity label (child code 0x%lx)\n", ExitCode);
        ok(!(ExitCode & CHILD_BROKEN) && ExitCode != MAXDWORD, "the child could not look at its token (0x%lx)\n", ExitCode);
    }

    /* LOGON_WITH_PROFILE: the user's profile directory and hive are loaded, and HKCU is that hive */
    Result = StartAs(TEST_USER, TEST_PASSWORD, LOGON_WITH_PROFILE, UserSid, &ExitCode);
    ok(Result, "CreateProcessWithLogonW(LOGON_WITH_PROFILE) failed %lu\n", GetLastError());
    if (Result)
    {
        ok(!(ExitCode & CHILD_NO_PROFILE_DIR), "USERPROFILE of the child is not an existing directory of %ls (child code 0x%lx)\n", TEST_USER, ExitCode);
        ok(!(ExitCode & CHILD_NO_HIVE), "the user's hive is not loaded under its SID (child code 0x%lx)\n", ExitCode);
        ok(!(ExitCode & CHILD_HKCU_NOT_USER), "HKCU of the child is not the user's hive (child code 0x%lx)\n", ExitCode);
    }

    TestProfileLifetime(UserSid);
    for (i = 0; i < 6; i++)
        TestLateProcess(UserSid, i & 1);
    TestCallerInJob(UserSid, TRUE);
    TestCallerInJob(UserSid, FALSE);

    /* As on Windows, the new logon carries the caller's logon SID and no logon SID of its own */
    {
        STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
        PROCESS_INFORMATION ProcessInfo;
        WCHAR CommandLine[MAX_PATH + 160], Exe[MAX_PATH];
        LPSTR CallerLogonSid = CallerLogonSidString();

        ok(CallerLogonSid != NULL, "the caller has no logon SID\n");
        if (CallerLogonSid)
        {
            GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
            StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\" CreateProcessWithLogon logonsid %hs", Exe, CallerLogonSid);
            ExitCode = MAXDWORD;
            Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, 0, NULL, CommandLine, CREATE_NO_WINDOW,
                                             NULL, NULL, &StartupInfo, &ProcessInfo);
            ok(Result, "CreateProcessWithLogonW(logonsid) failed %lu\n", GetLastError());
            if (Result)
            {
                if (WaitForSingleObject(ProcessInfo.hProcess, 60000) == WAIT_OBJECT_0)
                    GetExitCodeProcess(ProcessInfo.hProcess, &ExitCode);
                CloseHandle(ProcessInfo.hThread);
                CloseHandle(ProcessInfo.hProcess);
                ok(ExitCode == 0, "the child's logon SID is not only the caller's %hs (child code %lu)\n",
                   CallerLogonSid, ExitCode);
            }
            LocalFree(CallerLogonSid);
        }
    }

    /* The new logon keeps the window station and desktop while any of its processes runs, not only the first */
    {
        static const PCSTR StageText[BOOT_STAGES] =
        {
            "the bootstrapper did not run",
            "the bootstrapper's child did not start the late process",
            "the process started after the bootstrapper exited did not run",
            "a process started after the bootstrapper exited could not create a window",
        };
        STARTUPINFOW StartupInfo = {sizeof(StartupInfo)};
        PROCESS_INFORMATION ProcessInfo;
        SECURITY_ATTRIBUTES Attributes = {sizeof(Attributes), NULL, FALSE};
        WCHAR CommandLine[2 * MAX_PATH + 64], Exe[MAX_PATH], Directory[MAX_PATH], Path[MAX_PATH];
        ULONG i, Wait;

        GetTempPathW(ARRAYSIZE(Directory), Directory);
        StringCchCatW(Directory, ARRAYSIZE(Directory), L"LntWithLogonStages");
        for (i = 0; i < BOOT_STAGES; i++)
        {
            StageFile(Directory, i, Path);
            DeleteFileW(Path);
        }
        Result = ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1,
                                                                      &Attributes.lpSecurityDescriptor, NULL) &&
                 (CreateDirectoryW(Directory, &Attributes) || GetLastError() == ERROR_ALREADY_EXISTS);
        if (Attributes.lpSecurityDescriptor)
            LocalFree(Attributes.lpSecurityDescriptor);
        ok(Result, "Creating %ls failed %lu\n", Directory, GetLastError());
        if (Result)
        {
            GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
            StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%ls\" CreateProcessWithLogon boot \"%ls\"", Exe, Directory);
            Result = CreateProcessWithLogonW(TEST_USER, L".", TEST_PASSWORD, 0, NULL, CommandLine, CREATE_NO_WINDOW,
                                             NULL, NULL, &StartupInfo, &ProcessInfo);
            ok(Result, "CreateProcessWithLogonW(bootstrapper) failed %lu\n", GetLastError());
        }
        if (Result)
        {
            CloseHandle(ProcessInfo.hThread);
            CloseHandle(ProcessInfo.hProcess);
            /* The first stage that never comes is the failure */
            for (i = 0; i < BOOT_STAGES; i++)
            {
                StageFile(Directory, i, Path);
                for (Wait = 0; Wait < 300 && GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES; Wait++)
                    Sleep(100);
                if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
                    break;
            }
            ok(i == BOOT_STAGES, "%s\n", i < BOOT_STAGES ? StageText[i] : "");
        }
        for (i = 0; i < BOOT_STAGES; i++)
        {
            StageFile(Directory, i, Path);
            DeleteFileW(Path);
        }
        RemoveDirectoryW(Directory);
    }

    Result = StartAs(TEST_USER, L"not the password", 0, UserSid, &ExitCode);
    ok(!Result && GetLastError() == ERROR_LOGON_FAILURE, "wrong password: %d, error %lu\n", Result, GetLastError());

    /* Network-only credentials: the process is the caller's, the credentials are for the network */
    Result = StartAs(TEST_USER, TEST_PASSWORD, LOGON_NETCREDENTIALS_ONLY, CallerSid, &ExitCode);
    ok(Result, "CreateProcessWithLogonW(LOGON_NETCREDENTIALS_ONLY) failed %lu\n", GetLastError());
    if (Result)
    {
        ok(!(ExitCode & CHILD_OTHER_USER), "with LOGON_NETCREDENTIALS_ONLY the child is not the caller (child code 0x%lx)\n", ExitCode);
        ok(!(ExitCode & (CHILD_NO_LEVEL | CHILD_NO_LABEL_GROUP)), "the caller's copy lost its integrity label (child code 0x%lx)\n", ExitCode);
    }

Cleanup:
    if (UserSid) LocalFree(UserSid);
    if (CallerSid) LocalFree(CallerSid);
    NetUserDel(NULL, TEST_USER);
}
