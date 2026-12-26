/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Diagnostic: files created on FAT volumes as setup creates the boot store, kept for an offline check
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

static BOOLEAN EnablePrivilege(PCWSTR Name)
{
    TOKEN_PRIVILEGES Privileges = { 1 };
    HANDLE Token;
    BOOL Done;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &Token))
        return FALSE;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    Done = LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
           AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(Token);
    return Done;
}

/* Writes the template the way setup's file copy does: one write without intermediate buffering */
static BOOL CopyUnbuffered(PCWSTR From, PCWSTR To)
{
    static UCHAR Data[256 * 1024];
    HANDLE In, Out;
    DWORD Read = 0, Written = 0;
    BOOL Done;

    In = CreateFileW(From, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (In == INVALID_HANDLE_VALUE)
        return FALSE;
    Done = ReadFile(In, Data, sizeof(Data), &Read, NULL);
    CloseHandle(In);
    if (!Done || Read == 0)
        return FALSE;
    Out = CreateFileW(To, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (Out == INVALID_HANDLE_VALUE)
        return FALSE;
    Done = WriteFile(Out, Data, (Read + 511) & ~511, &Written, NULL);
    CloseHandle(Out);
    return Done;
}

static void Rounds(PCWSTR Volume, PCWSTR Template, ULONG Count)
{
    static const UCHAR Value[16] = { 0x4F, 0x72, 0x6F, 0x73, 0x69, 0x46, 0x41, 0x54 };
    WCHAR Dir[MAX_PATH], Path[MAX_PATH], NtPath[MAX_PATH];
    ULONG i, Failed = 0;

    StringCchPrintfW(Dir, ARRAYSIZE(Dir), L"%lsfatchain", Volume);
    CreateDirectoryW(Dir, NULL);
    for (i = 0; i < Count; i++)
    {
        UNICODE_STRING KeyName, FileName, Name;
        OBJECT_ATTRIBUTES KeyAttributes, FileAttributes, Attributes;
        HANDLE Key;
        NTSTATUS Status;

        StringCchPrintfW(Dir, ARRAYSIZE(Dir), L"%lsfatchain\\r%02lu", Volume, i);
        CreateDirectoryW(Dir, NULL);
        StringCchPrintfW(Dir, ARRAYSIZE(Dir), L"%lsfatchain\\r%02lu\\Boot", Volume, i);
        CreateDirectoryW(Dir, NULL);
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%ls\\BCD", Dir);
        if (!((i & 1) ? CopyFileW(Template, Path, FALSE) : CopyUnbuffered(Template, Path)))
        {
            Failed++;
            trace("round %lu: copy failed %lu\n", i, GetLastError());
            continue;
        }
        StringCchPrintfW(NtPath, ARRAYSIZE(NtPath), L"\\??\\%ls", Path + 4);
        RtlInitUnicodeString(&KeyName, L"\\Registry\\Machine\\OrosiFatTest");
        RtlInitUnicodeString(&FileName, NtPath);
        InitializeObjectAttributes(&KeyAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        InitializeObjectAttributes(&FileAttributes, &FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtLoadKey(&KeyAttributes, &FileAttributes);
        if (!NT_SUCCESS(Status))
        {
            Failed++;
            trace("round %lu: load 0x%lx\n", i, Status);
            continue;
        }
        RtlInitUnicodeString(&Name, L"\\Registry\\Machine\\OrosiFatTest\\FatChain");
        InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
        Status = NtCreateKey(&Key, KEY_ALL_ACCESS, &Attributes, 0, NULL, REG_OPTION_BACKUP_RESTORE, NULL);
        if (NT_SUCCESS(Status))
        {
            RtlInitUnicodeString(&Name, L"Value");
            NtSetValueKey(Key, &Name, 0, 3 /* REG_BINARY */, (PVOID)Value, sizeof(Value));
            NtClose(Key);
        }
        Status = NtUnloadKey(&KeyAttributes);
        if (!NT_SUCCESS(Status))
        {
            Failed++;
            trace("round %lu: unload 0x%lx\n", i, Status);
        }
    }
    trace("%ls: %lu rounds, %lu failed\n", Volume, Count, Failed);
    ok(Failed == 0, "%ls: %lu rounds failed\n", Volume, Failed);
}

START_TEST(FatChainWrite)
{
    WCHAR Windows[MAX_PATH], Template[MAX_PATH], Volume[MAX_PATH], FsName[32];
    HANDLE Find;
    ULONG Volumes = 0;

    GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
    StringCchPrintfW(Template, MAX_PATH, L"%ls\\System32\\config\\BCD-Template", Windows);
    ok(EnablePrivilege(L"SeRestorePrivilege") && EnablePrivilege(L"SeBackupPrivilege"), "privileges\n");
    Find = FindFirstVolumeW(Volume, ARRAYSIZE(Volume));
    if (Find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (GetVolumeInformationW(Volume, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)) && !_wcsnicmp(FsName, L"FAT", 3))
        {
            trace("FAT volume %ls (%ls)\n", Volume, FsName);
            Rounds(Volume, Template, 60);
            Volumes++;
        }
    } while (FindNextVolumeW(Find, Volume, ARRAYSIZE(Volume)));
    FindVolumeClose(Find);
    ok(Volumes != 0, "no FAT volume\n");
}
