/*
 * PROJECT:     Orosi UAC recovery tool
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Reads or sets EnableLUA in an installation that is not running
 *              (setup, recovery or WinPE shell) or in the running system
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdio.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnt.h>

#define POLICY_KEY      L"Microsoft\\Windows\\CurrentVersion\\Policies\\System"
#define LOADED_NAME     L"LNTUAC_OFFLINE"
#define HIVE_REL        L"\\System32\\config\\SOFTWARE"
#define SYSHIVE_REL     L"\\System32\\config\\SYSTEM"
#define LOADED_SYS      L"LNTUAC_OFFSYS"

enum { EXIT_OK = 0, EXIT_USAGE = 1, EXIT_NOTFOUND = 2, EXIT_PRIV = 3, EXIT_LOAD = 4, EXIT_WRITE = 5 };

typedef enum { ActStatus, ActDisable, ActEnable } ACTION;

static void
Usage(void)
{
    wprintf(L"Usage: lntuac <where> <action>\n\n"
            L"  where:   /target <Windows folder or drive>   an installation that is not running\n"
            L"                                                (D:, D:\\, D:\\Windows)\n"
            L"           /auto                               find the one installation on the fixed drives\n"
            L"           /online                             the running system\n"
            L"  action:  status      show EnableLUA\n"
            L"           disable     set EnableLUA to 0 (the recovery path when UAC locks you out)\n"
            L"           enable      set EnableLUA to 1\n\n"
            L"The change takes effect at the next start. Exit codes: 0 ok, 1 usage, 2 no\n"
            L"installation found, 3 privilege, 4 hive load failed, 5 write failed.\n");
}

static BOOL
EnablePrivilege(PCWSTR Name)
{
    HANDLE Token;
    TOKEN_PRIVILEGES Tp;
    BOOL Ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
        return FALSE;
    Tp.PrivilegeCount = 1;
    Tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    Ok = LookupPrivilegeValueW(NULL, Name, &Tp.Privileges[0].Luid) &&
         AdjustTokenPrivileges(Token, FALSE, &Tp, 0, NULL, NULL) &&
         GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Ok;
}

static BOOL
FileExists(PCWSTR Path)
{
    DWORD A = GetFileAttributesW(Path);
    return A != INVALID_FILE_ATTRIBUTES && !(A & FILE_ATTRIBUTE_DIRECTORY);
}

/* Same file on the same volume, whatever the spelling (8.3, \?\, subst, mount points). */
static BOOL
SameFile(PCWSTR A, PCWSTR B)
{
    BY_HANDLE_FILE_INFORMATION Ia, Ib;
    HANDLE Ha, Hb;
    BOOL Same = FALSE;

    Ha = CreateFileW(A, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL, NULL);
    Hb = CreateFileW(B, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                     FILE_ATTRIBUTE_NORMAL, NULL);
    if (Ha != INVALID_HANDLE_VALUE && Hb != INVALID_HANDLE_VALUE &&
        GetFileInformationByHandle(Ha, &Ia) && GetFileInformationByHandle(Hb, &Ib))
    {
        Same = Ia.dwVolumeSerialNumber == Ib.dwVolumeSerialNumber &&
               Ia.nFileIndexHigh == Ib.nFileIndexHigh && Ia.nFileIndexLow == Ib.nFileIndexLow;
    }
    if (Ha != INVALID_HANDLE_VALUE) CloseHandle(Ha);
    if (Hb != INVALID_HANDLE_VALUE) CloseHandle(Hb);
    return Same;
}

static BOOL
IsRunningSystem(PCWSTR Dir)
{
    WCHAR Running[MAX_PATH], P1[MAX_PATH + 32], P2[MAX_PATH + 32];

    if (!GetWindowsDirectoryW(Running, ARRAYSIZE(Running)))
        return FALSE;
    if (!_wcsicmp(Running, Dir))
        return TRUE;
    _snwprintf(P1, ARRAYSIZE(P1), L"%s%s", Running, HIVE_REL);
    _snwprintf(P2, ARRAYSIZE(P2), L"%s%s", Dir, HIVE_REL);
    return SameFile(P1, P2);
}

/* Accepts "D:", "D:\" or "D:\Windows" (any folder that holds System32\config\SOFTWARE). */
static BOOL
ResolveWindowsDir(PCWSTR Arg, WCHAR *Out, SIZE_T Count)
{
    WCHAR Probe[MAX_PATH + 32];
    SIZE_T Len;

    Len = wcslen(Arg);
    if (Len == 0 || Len >= MAX_PATH || Count < MAX_PATH)
        return FALSE;
    wcscpy(Out, Arg);
    while (Len > 3 && (Out[Len - 1] == L'\\' || Out[Len - 1] == L'/'))
        Out[--Len] = 0;

    _snwprintf(Probe, ARRAYSIZE(Probe), L"%s%s", Out, HIVE_REL);
    if (FileExists(Probe))
        return TRUE;
    if (Len == 2 || (Len == 3 && Out[2] == L'\\'))
    {
        _snwprintf(Out, Count, L"%c:\\Windows", Arg[0]);
        _snwprintf(Probe, ARRAYSIZE(Probe), L"%s%s", Out, HIVE_REL);
        return FileExists(Probe);
    }
    return FALSE;
}

static BOOL
FindInstallation(WCHAR *Out, SIZE_T Count)
{
    WCHAR Root[4] = L"A:\\";
    WCHAR Candidate[MAX_PATH];
    WCHAR First[MAX_PATH] = L"";
    DWORD Found = 0;
    WCHAR Drive;

    for (Drive = L'A'; Drive <= L'Z'; Drive++)
    {
        Root[0] = Drive;
        if (GetDriveTypeW(Root) != DRIVE_FIXED)
            continue;
        _snwprintf(Candidate, ARRAYSIZE(Candidate), L"%c:\\Windows", Drive);
        if (!ResolveWindowsDir(Candidate, Candidate, ARRAYSIZE(Candidate)))
            continue;
        if (IsRunningSystem(Candidate))
            continue;
        Found++;
        wprintf(L"found installation: %s\n", Candidate);
        if (Found == 1)
            wcscpy(First, Candidate);
    }
    if (Found != 1)
    {
        if (Found > 1)
            wprintf(L"more than one installation: pick one with /target\n");
        return FALSE;
    }
    wcsncpy(Out, First, Count);
    return TRUE;
}

static int
Apply(HKEY Software, ACTION Action)
{
    HKEY Key;
    DWORD Value = 1, Size = sizeof(Value), Type;
    LONG Err;
    BOOL Have;

    Err = RegOpenKeyExW(Software, POLICY_KEY, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
    if (Err == ERROR_FILE_NOT_FOUND && Action != ActStatus)
        Err = RegCreateKeyExW(Software, POLICY_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &Key, NULL);
    if (Err == ERROR_FILE_NOT_FOUND)
    {
        wprintf(L"EnableLUA is not set (the default is on).\n");
        return EXIT_OK;
    }
    if (Err != ERROR_SUCCESS)
    {
        wprintf(L"cannot open the policy key (error %lu)\n", (ULONG)Err);
        return EXIT_WRITE;
    }

    Have = RegQueryValueExW(Key, L"EnableLUA", NULL, &Type, (BYTE *)&Value, &Size) == ERROR_SUCCESS &&
           Type == REG_DWORD;
    if (Action == ActStatus)
    {
        if (Have)
            wprintf(L"EnableLUA = %lu (%s)\n", Value, Value ? L"on" : L"off");
        else
            wprintf(L"EnableLUA is not set (the default is on).\n");
        RegCloseKey(Key);
        return EXIT_OK;
    }

    Value = (Action == ActEnable) ? 1 : 0;
    Err = RegSetValueExW(Key, L"EnableLUA", 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
    if (Err == ERROR_SUCCESS)
        Err = RegFlushKey(Key);
    if (Err == ERROR_SUCCESS)
    {
        DWORD Check = 99;
        Size = sizeof(Check);
        if (RegQueryValueExW(Key, L"EnableLUA", NULL, &Type, (BYTE *)&Check, &Size) != ERROR_SUCCESS ||
            Check != Value)
            Err = ERROR_WRITE_FAULT;
    }
    RegCloseKey(Key);
    if (Err != ERROR_SUCCESS)
    {
        wprintf(L"writing EnableLUA failed (error %lu)\n", (ULONG)Err);
        return EXIT_WRITE;
    }
    wprintf(L"EnableLUA = %lu (%s). It takes effect at the next start.\n", Value, Value ? L"on" : L"off");
    return EXIT_OK;
}

/* After a disable the UAC upgrade rule must not turn UAC back on at the next start, so the
   pending mark and its attempt counter are removed. Offline, EnableLUABoot is set to the
   new value as well, so Settings reads truthfully before the first boot. */
static void
ApplySystem(HKEY System, ACTION Action, BOOL Offline)
{
    HKEY Key;
    DWORD Current = 1, Size = sizeof(Current), Value = (Action == ActEnable) ? 1 : 0;
    WCHAR Path[96];

    if (Action == ActStatus)
        return;
    if (Action == ActDisable &&
        RegOpenKeyExW(System, Offline ? L"Setup" : L"SYSTEM\\Setup", 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        LONG A = RegDeleteValueW(Key, L"OrosiUacUpgradePending");
        LONG B = RegDeleteValueW(Key, L"OrosiUacUpgradeAttempts");

        RegCloseKey(Key);
        if ((A != ERROR_SUCCESS && A != ERROR_FILE_NOT_FOUND) || (B != ERROR_SUCCESS && B != ERROR_FILE_NOT_FOUND))
            wprintf(L"note: the UAC upgrade mark could not be cleared; the upgrade rule may turn UAC back on\n");
    }
    if (!Offline)
        return;
    if (RegOpenKeyExW(System, L"Select", 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegQueryValueExW(Key, L"Current", NULL, NULL, (BYTE *)&Current, &Size);
        RegCloseKey(Key);
    }
    _snwprintf(Path, ARRAYSIZE(Path), L"ControlSet%03lu\\Control\\Session Manager", Current);
    if (RegOpenKeyExW(System, Path, 0, KEY_SET_VALUE, &Key) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, L"EnableLUABoot", 0, REG_DWORD, (BYTE *)&Value, sizeof(Value));
        RegFlushKey(Key);
        RegCloseKey(Key);
    }
}

int wmain(int argc, WCHAR **argv)
{
    ACTION Action;
    WCHAR Dir[MAX_PATH], Hive[MAX_PATH + 32];
    BOOL Online = FALSE, Auto = FALSE;
    PCWSTR Target = NULL;
    HKEY Software;
    LONG Err;
    int Rc, i;

    if (argc < 3)
    {
        Usage();
        return EXIT_USAGE;
    }
    i = 1;
    if (!_wcsicmp(argv[i], L"/online"))
        Online = TRUE, i++;
    else if (!_wcsicmp(argv[i], L"/auto"))
        Auto = TRUE, i++;
    else if (!_wcsicmp(argv[i], L"/target") && argc >= 4)
        Target = argv[i + 1], i += 2;
    else
    {
        Usage();
        return EXIT_USAGE;
    }
    if (i != argc - 1)
    {
        Usage();
        return EXIT_USAGE;
    }
    if (!_wcsicmp(argv[i], L"status"))
        Action = ActStatus;
    else if (!_wcsicmp(argv[i], L"disable"))
        Action = ActDisable;
    else if (!_wcsicmp(argv[i], L"enable"))
        Action = ActEnable;
    else
    {
        Usage();
        return EXIT_USAGE;
    }

    if (Online)
    {
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE", 0,
                          KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, &Software) != ERROR_SUCCESS)
        {
            wprintf(L"cannot open HKLM\\SOFTWARE (run as administrator)\n");
            return EXIT_PRIV;
        }
        Rc = Apply(Software, Action);
        RegCloseKey(Software);
        if (Rc == EXIT_OK &&
            RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"", 0, KEY_SET_VALUE, &Software) == ERROR_SUCCESS)
        {
            ApplySystem(Software, Action, FALSE);
            RegCloseKey(Software);
        }
        return Rc;
    }

    if (Auto)
    {
        if (!FindInstallation(Dir, ARRAYSIZE(Dir)))
        {
            wprintf(L"no single installation found\n");
            return EXIT_NOTFOUND;
        }
    }
    else if (!ResolveWindowsDir(Target, Dir, ARRAYSIZE(Dir)))
    {
        wprintf(L"%s does not hold System32\\config\\SOFTWARE\n", Target);
        return EXIT_NOTFOUND;
    }

    /* Never load the hive of the system this tool runs in: it is already loaded. */
    if (IsRunningSystem(Dir))
    {
        wprintf(L"%s is the running system; use /online\n", Dir);
        return EXIT_USAGE;
    }

    if (!EnablePrivilege(L"SeRestorePrivilege") || !EnablePrivilege(L"SeBackupPrivilege"))
    {
        wprintf(L"needs the backup and restore privileges (run as administrator)\n");
        return EXIT_PRIV;
    }

    _snwprintf(Hive, ARRAYSIZE(Hive), L"%s%s", Dir, HIVE_REL);
    wprintf(L"installation: %s\n", Dir);
    /* A run killed between load and unload leaves the fixed name mounted until reboot. */
    RegUnLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_NAME);
    RegUnLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_SYS);
    Err = RegLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_NAME, Hive);
    if (Err != ERROR_SUCCESS)
    {
        wprintf(L"cannot load %s (error %lu)\n", Hive, (ULONG)Err);
        return EXIT_LOAD;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, LOADED_NAME, 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, &Software) != ERROR_SUCCESS)
    {
        RegUnLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_NAME);
        wprintf(L"cannot open the loaded hive\n");
        return EXIT_LOAD;
    }
    Rc = Apply(Software, Action);
    RegFlushKey(Software);
    RegCloseKey(Software);
    if (Rc == EXIT_OK && Action != ActStatus)
    {
        WCHAR SysHive[MAX_PATH + 32];

        _snwprintf(SysHive, ARRAYSIZE(SysHive), L"%s%s", Dir, SYSHIVE_REL);
        if (RegLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_SYS, SysHive) == ERROR_SUCCESS)
        {
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, LOADED_SYS, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &Software) == ERROR_SUCCESS)
            {
                ApplySystem(Software, Action, TRUE);
                RegFlushKey(Software);
                RegCloseKey(Software);
            }
            RegUnLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_SYS);
        }
        else
        {
            wprintf(L"note: the SYSTEM hive could not be loaded; the UAC upgrade mark was not cleared\n");
        }
    }
    /* Every path unloads, so a failure never leaves the hive locked for the next run. */
    Err = RegUnLoadKeyW(HKEY_LOCAL_MACHINE, LOADED_NAME);
    if (Err != ERROR_SUCCESS)
    {
        wprintf(L"unloading the hive failed (error %lu); restart before booting the installation\n", (ULONG)Err);
        if (Rc == EXIT_OK)
            Rc = EXIT_WRITE;
    }
    return Rc;
}
