/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for FSCTL_FIND_FILES_BY_SID
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winioctl.h>
#include <sddl.h>

#ifndef FSCTL_FIND_FILES_BY_SID
#define FSCTL_FIND_FILES_BY_SID CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 35, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

typedef struct { ULONG Restart; UCHAR Sid[SECURITY_MAX_SID_SIZE]; } T_FIND_INPUT;
typedef struct { ULONG NextEntryOffset, FileIndex, FileNameLength; WCHAR FileName[1]; } T_FIND_OUTPUT;

static NTSTATUS Find(HANDLE h, T_FIND_INPUT *In, ULONG InLength, PVOID Out, ULONG OutLength, size_t *Returned)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    Iosb.Information = 0xDEADBEEF;
    Status = NtFsControlFile(h, NULL, NULL, NULL, &Iosb, FSCTL_FIND_FILES_BY_SID, In, InLength, Out, OutLength);
    *Returned = Iosb.Information;
    return Status;
}

static void Dump(PUCHAR Buffer, size_t Returned)
{
    ULONG Offset = 0;
    while (Offset + FIELD_OFFSET(T_FIND_OUTPUT, FileName) <= Returned)
    {
        T_FIND_OUTPUT *Entry = (T_FIND_OUTPUT *)(Buffer + Offset);
        trace("  entry @%lu next %lu index %lx len %lu '%.*ls'\n", Offset, Entry->NextEntryOffset, Entry->FileIndex,
              Entry->FileNameLength, (int)(Entry->FileNameLength / 2), Entry->FileName);
        if (!Entry->NextEntryOffset) break;
        Offset += Entry->NextEntryOffset;
    }
}

static BOOL SetOwner(PCWSTR Path, PSID Sid)
{
    SECURITY_DESCRIPTOR Sd;
    InitializeSecurityDescriptor(&Sd, SECURITY_DESCRIPTOR_REVISION);
    SetSecurityDescriptorOwner(&Sd, Sid, FALSE);
    return SetFileSecurityW(Path, OWNER_SECURITY_INFORMATION, &Sd);
}

static HANDLE OpenDir(PCWSTR Path, DWORD Access)
{
    return CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}

START_TEST(FindFilesBySid)
{
    static UCHAR Buffer[16384];
    WCHAR Temp[MAX_PATH], Dir[MAX_PATH], Sub[MAX_PATH], A[MAX_PATH], B[MAX_PATH], C[MAX_PATH];
    UCHAR UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    TOKEN_USER *User = (TOKEN_USER *)UserBuffer;
    T_FIND_INPUT In;
    ULONG SidLength, Calls;
    size_t Returned;
    NTSTATUS Status;
    HANDLE Token, hDir, hFile;
    DWORD Length;
    LPWSTR SidText = NULL;

    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token);
    ok(GetTokenInformation(Token, TokenUser, User, sizeof(UserBuffer), &Length), "TokenUser failed\n");
    CloseHandle(Token);
    SidLength = GetLengthSid(User->User.Sid);
    ConvertSidToStringSidW(User->User.Sid, &SidText);
    trace("user %ls\n", SidText ? SidText : L"?");

    GetTempPathW(MAX_PATH, Temp);
    GetLongPathNameW(Temp, Temp, MAX_PATH);
    StringCchPrintfW(Dir, MAX_PATH, L"%lsfbsid_%lu", Temp, GetCurrentProcessId());
    StringCchPrintfW(Sub, MAX_PATH, L"%ls\\sub", Dir);
    StringCchPrintfW(A, MAX_PATH, L"%ls\\mine.txt", Dir);
    StringCchPrintfW(B, MAX_PATH, L"%ls\\other.txt", Dir);
    StringCchPrintfW(C, MAX_PATH, L"%ls\\deep.txt", Sub);
    CreateDirectoryW(Dir, NULL);
    CreateDirectoryW(Sub, NULL);
    CloseHandle(CreateFileW(A, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    CloseHandle(CreateFileW(B, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    CloseHandle(CreateFileW(C, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
    /* Own mine.txt, deep.txt and the sub directory; other.txt keeps the default owner */
    trace("owner set: mine %d deep %d sub %d\n", SetOwner(A, User->User.Sid), SetOwner(C, User->User.Sid), SetOwner(Sub, User->User.Sid));

    hDir = OpenDir(Dir, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    ok(hDir != INVALID_HANDLE_VALUE, "open dir failed: %lu\n", GetLastError());
    if (hDir == INVALID_HANDLE_VALUE) goto Cleanup;

    RtlZeroMemory(&In, sizeof(In));
    In.Restart = 1;
    RtlCopyMemory(In.Sid, User->User.Sid, SidLength);

    /* Whole answer, then the next call */
    for (Calls = 0; Calls < 8; Calls++)
    {
        Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, sizeof(Buffer), &Returned);
        trace("call %lu restart %lu: 0x%lx info %Iu\n", Calls, In.Restart, Status, Returned);
        /* The caller's own SID has no quota entry on a volume without quota tracking */
        ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
        ok(Returned == 0, "info %Iu\n", Returned);
        if (!NT_SUCCESS(Status)) break;
        Dump(Buffer, Returned);
        if (Returned == 0) break;
        In.Restart = 0;
    }

    /* Short buffers */
    In.Restart = 1;
    Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, 8, &Returned);
    trace("output 8 bytes: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
    Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, 24, &Returned);
    trace("output 24 bytes: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
    if (NT_SUCCESS(Status)) Dump(Buffer, Returned);
    In.Restart = 0;
    Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, 24, &Returned);
    trace("output 24 bytes again: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
    if (NT_SUCCESS(Status)) Dump(Buffer, Returned);
    In.Restart = 1;
    Status = Find(hDir, &In, 4, Buffer, sizeof(Buffer), &Returned);
    trace("input 4 bytes: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
    Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + 8, Buffer, sizeof(Buffer), &Returned);
    trace("input cuts the SID: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
    CloseHandle(hDir);

    /* Other handles: without FILE_READ_DATA, a file, the sub directory */
    hDir = OpenDir(Dir, FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    if (hDir != INVALID_HANDLE_VALUE)
    {
        Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, sizeof(Buffer), &Returned);
        trace("dir without read data: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
        CloseHandle(hDir);
    }
    hFile = CreateFileW(A, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        Status = Find(hFile, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, sizeof(Buffer), &Returned);
        trace("file handle: 0x%lx info %Iu\n", Status, Returned);
        ok_hex(Status, STATUS_INVALID_PARAMETER);
        CloseHandle(hFile);
    }
    hDir = OpenDir(Sub, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    if (hDir != INVALID_HANDLE_VALUE)
    {
        Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + SidLength, Buffer, sizeof(Buffer), &Returned);
        trace("sub directory: 0x%lx info %Iu\n", Status, Returned);
    ok_hex(Status, STATUS_NO_QUOTAS_FOR_ACCOUNT);
        if (NT_SUCCESS(Status)) Dump(Buffer, Returned);
        CloseHandle(hDir);
    }

    /* Administrators has a quota entry; files keep owner id 0 without quota tracking */
    hDir = OpenDir(Dir, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE);
    if (hDir != INVALID_HANDLE_VALUE)
    {
        static SID_IDENTIFIER_AUTHORITY Nt = { SECURITY_NT_AUTHORITY };
        PSID Admins;

        if (AllocateAndInitializeSid(&Nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins))
        {
            In.Restart = 1;
            RtlCopyMemory(In.Sid, Admins, GetLengthSid(Admins));
            Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + GetLengthSid(Admins), Buffer, sizeof(Buffer), &Returned);
            trace("Administrators: 0x%lx info %Iu\n", Status, Returned);
            if (NT_SUCCESS(Status) && Status != STATUS_NO_QUOTAS_FOR_ACCOUNT)
                Dump(Buffer, Returned);
            Status = Find(hDir, &In, FIELD_OFFSET(T_FIND_INPUT, Sid) + GetLengthSid(Admins), Buffer, 8, &Returned);
            trace("Administrators, output 8 bytes: 0x%lx info %Iu\n", Status, Returned);
            FreeSid(Admins);
        }
        CloseHandle(hDir);
    }

Cleanup:
    DeleteFileW(C);
    DeleteFileW(B);
    DeleteFileW(A);
    RemoveDirectoryW(Sub);
    RemoveDirectoryW(Dir);
    if (SidText) LocalFree(SidText);
}
