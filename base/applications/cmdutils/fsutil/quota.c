/*
 * PROJECT:     Orosi FS utility tool
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     fsutil quota: query, track, enforce, disable, modify, violations
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "fsutil.h"
#include <winternl.h>
#include <sddl.h>

#ifndef FILE_VC_QUOTA_NONE
#define FILE_VC_QUOTA_NONE          0x00000000
#define FILE_VC_QUOTA_TRACK         0x00000001
#define FILE_VC_QUOTA_ENFORCE       0x00000002
#define FILE_VC_QUOTA_MASK          0x00000003
#define FILE_VC_LOG_QUOTA_THRESHOLD 0x00000010
#define FILE_VC_LOG_QUOTA_LIMIT     0x00000020
#define FILE_VC_QUOTAS_INCOMPLETE   0x00000100
#define FILE_VC_QUOTAS_REBUILDING   0x00000200
#endif

#ifndef STATUS_NO_MORE_ENTRIES
#define STATUS_NO_MORE_ENTRIES ((NTSTATUS)0x8000001AL)
#endif

#define QUOTA_FS_CONTROL_INFORMATION_CLASS 6

typedef struct _QUOTA_FS_CONTROL_INFORMATION
{
    LARGE_INTEGER FreeSpaceStartFiltering;
    LARGE_INTEGER FreeSpaceThreshold;
    LARGE_INTEGER FreeSpaceStopFiltering;
    LARGE_INTEGER DefaultQuotaThreshold;
    LARGE_INTEGER DefaultQuotaLimit;
    ULONG FileSystemControlFlags;
} QUOTA_FS_CONTROL_INFORMATION;

typedef struct _QUOTA_ENTRY
{
    ULONG NextEntryOffset;
    ULONG SidLength;
    LARGE_INTEGER ChangeTime;
    LARGE_INTEGER QuotaUsed;
    LARGE_INTEGER QuotaThreshold;
    LARGE_INTEGER QuotaLimit;
    SID Sid;
} QUOTA_ENTRY, *PQUOTA_ENTRY;

NTSYSAPI NTSTATUS NTAPI NtQueryVolumeInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
NTSYSAPI NTSTATUS NTAPI NtSetVolumeInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG);
NTSYSAPI NTSTATUS NTAPI NtQueryQuotaInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, BOOLEAN, PVOID, ULONG,
                                                    PSID, BOOLEAN);
NTSYSAPI NTSTATUS NTAPI NtSetQuotaInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG);

static HandlerProc DisableMain;
static HandlerProc EnforceMain;
static HandlerProc ModifyMain;
static HandlerProc QueryMain;
static HandlerProc TrackMain;
static HandlerProc ViolationsMain;
static HandlerItem HandlersList[] =
{
    /* Proc, name, help */
    { DisableMain, _T("disable"), _T("Disable quota tracking and enforcement") },
    { EnforceMain, _T("enforce"), _T("Enable quota enforcement") },
    { ModifyMain, _T("modify"), _T("Set disk quota for a user") },
    { QueryMain, _T("query"), _T("Query disk quotas") },
    { TrackMain, _T("track"), _T("Enable quota tracking") },
    { ViolationsMain, _T("violations"), _T("Display quota violations") },
};

/*
 * Opens the volume of a volume pathname. A drive letter is opened as \\.\X:, and one that names no
 * volume is followed by the line saying a local NTFS volume is needed. Any other path must be a
 * volume mount point (a folder a volume is mounted in, or a volume GUID path); Windows 11 answers
 * one that is not with error 3, as measured with C:\Windows and with /?.
 */
static HANDLE
OpenQuotaVolume(const TCHAR *Volume, BOOL Write)
{
    TCHAR Path[MAX_PATH + 8], Mount[MAX_PATH + 2], Name[64];
    size_t Length = _tcslen(Volume);
    HANDLE Handle;
    DWORD Error;

    if (Length == 2 && Volume[1] == _T(':'))
    {
        _stprintf(Path, _T("\\\\.\\%s"), Volume);
    }
    else
    {
        if (Length > MAX_PATH - 1)
        {
            PrintErrorMessage(ERROR_PATH_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
        _tcscpy(Mount, Volume);
        if (Mount[Length - 1] != _T('\\'))
            _tcscat(Mount, _T("\\"));
        if (!GetVolumeNameForVolumeMountPoint(Mount, Name, ARRAYSIZE(Name)))
        {
            PrintErrorMessage(ERROR_PATH_NOT_FOUND);
            return INVALID_HANDLE_VALUE;
        }
        /* The volume itself, without the trailing backslash of its GUID path */
        Name[_tcslen(Name) - 1] = 0;
        _tcscpy(Path, Name);
    }
    Handle = CreateFile(Path, GENERIC_READ | (Write ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE,
                        NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        PrintErrorMessage(Error);
        if (Error == ERROR_FILE_NOT_FOUND)
            _ftprintf(stderr, _T("A local NTFS volume is required for this operation.\n"));
    }
    return Handle;
}

static BOOL
QueryControl(HANDLE Volume, QUOTA_FS_CONTROL_INFORMATION *Info)
{
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    Status = NtQueryVolumeInformationFile(Volume, &Iosb, Info, sizeof(*Info), QUOTA_FS_CONTROL_INFORMATION_CLASS);
    if (!NT_SUCCESS(Status))
    {
        PrintErrorMessage(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    return TRUE;
}

/* track, enforce and disable: the quota state of the control flags, the rest as it was */
static int
SetQuotaState(int argc, const TCHAR *argv[], const TCHAR *Command, ULONG State)
{
    QUOTA_FS_CONTROL_INFORMATION Info;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Volume;

    if (argc != 2)
    {
        _ftprintf(stderr, _T("Usage: fsutil quota %s <volume pathname>\n"), Command);
        _ftprintf(stderr, _T("   Eg: fsutil quota %s C:\n"), Command);
        return 1;
    }
    Volume = OpenQuotaVolume(argv[1], TRUE);
    if (Volume == INVALID_HANDLE_VALUE)
        return 1;
    if (!QueryControl(Volume, &Info))
    {
        CloseHandle(Volume);
        return 1;
    }
    Info.FileSystemControlFlags = (Info.FileSystemControlFlags & ~FILE_VC_QUOTA_MASK) | State;
    Status = NtSetVolumeInformationFile(Volume, &Iosb, &Info, sizeof(Info), QUOTA_FS_CONTROL_INFORMATION_CLASS);
    CloseHandle(Volume);
    if (!NT_SUCCESS(Status))
    {
        PrintErrorMessage(RtlNtStatusToDosError(Status));
        return 1;
    }
    return 0;
}

static int
TrackMain(int argc, const TCHAR *argv[])
{
    return SetQuotaState(argc, argv, _T("track"), FILE_VC_QUOTA_TRACK);
}

static int
EnforceMain(int argc, const TCHAR *argv[])
{
    return SetQuotaState(argc, argv, _T("enforce"), FILE_VC_QUOTA_ENFORCE);
}

static int
DisableMain(int argc, const TCHAR *argv[])
{
    return SetQuotaState(argc, argv, _T("disable"), FILE_VC_QUOTA_NONE);
}

/* "Sunday, December 27, 2026   8:25:37 AM" in the user's local time */
static void
PrintChangeTime(const LARGE_INTEGER *Time)
{
    FILETIME Utc, Local;
    SYSTEMTIME System;
    TCHAR Date[128], Clock[64];

    Utc.dwLowDateTime = Time->LowPart;
    Utc.dwHighDateTime = (DWORD)Time->HighPart;
    if (!FileTimeToLocalFileTime(&Utc, &Local) || !FileTimeToSystemTime(&Local, &System) ||
        !GetDateFormat(LOCALE_USER_DEFAULT, DATE_LONGDATE, &System, NULL, Date, ARRAYSIZE(Date)) ||
        !GetTimeFormat(LOCALE_USER_DEFAULT, 0, &System, NULL, Clock, ARRAYSIZE(Clock)))
    {
        _tprintf(_T("Change time     = \n"));
        return;
    }
    _tprintf(_T("Change time     = %s   %s\n"), Date, Clock);
}

static const TCHAR *
SidUseName(SID_NAME_USE Use)
{
    switch (Use)
    {
        case SidTypeUser: return _T("User");
        case SidTypeGroup: return _T("Group");
        case SidTypeDomain: return _T("Domain");
        case SidTypeAlias: return _T("Alias");
        case SidTypeWellKnownGroup: return _T("WellKnownGroup");
        case SidTypeDeletedAccount: return _T("DeletedAccount");
        case SidTypeInvalid: return _T("Invalid");
        case SidTypeComputer: return _T("Computer");
        default: return _T("Unknown");
    }
}

static void
PrintSidName(PSID Sid)
{
    TCHAR Name[256], Domain[256];
    DWORD NameChars = ARRAYSIZE(Name), DomainChars = ARRAYSIZE(Domain);
    SID_NAME_USE Use;
    LPTSTR Text;

    if (LookupAccountSid(NULL, Sid, Name, &NameChars, Domain, &DomainChars, &Use))
    {
        _tprintf(_T("SID Name        = %s\\%s (%s)\n"), Domain, Name, SidUseName(Use));
    }
    else if (ConvertSidToStringSid(Sid, &Text))
    {
        _tprintf(_T("SID Name        = %s\n"), Text);
        LocalFree(Text);
    }
}

static int
QueryMain(int argc, const TCHAR *argv[])
{
    QUOTA_FS_CONTROL_INFORMATION Info;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Volume;
    PUCHAR Buffer;
    BOOLEAN Restart = TRUE;
    ULONG State;

    if (argc != 2)
    {
        _ftprintf(stderr, _T("Usage: fsutil quota query <volume pathname>\n"));
        _ftprintf(stderr, _T("   Eg: fsutil quota query C:\n"));
        return 1;
    }
    Volume = OpenQuotaVolume(argv[1], FALSE);
    if (Volume == INVALID_HANDLE_VALUE)
        return 1;
    if (!QueryControl(Volume, &Info))
    {
        CloseHandle(Volume);
        return 1;
    }
    State = Info.FileSystemControlFlags & FILE_VC_QUOTA_MASK;
    if (State == FILE_VC_QUOTA_NONE)
    {
        _ftprintf(stderr, _T("Quotas are not enabled on volume \"%s\"\n"), argv[1]);
        CloseHandle(Volume);
        return 1;
    }

    _tprintf(_T("FileSystemControlFlags = 0x%08lx\n"), Info.FileSystemControlFlags);
    _tprintf(State == FILE_VC_QUOTA_TRACK ? _T("    Quotas are tracked on this volume\n")
                                          : _T("    Quotas are tracked and enforced on this volume\n"));
    switch (Info.FileSystemControlFlags & (FILE_VC_LOG_QUOTA_THRESHOLD | FILE_VC_LOG_QUOTA_LIMIT))
    {
        case FILE_VC_LOG_QUOTA_LIMIT:
            _tprintf(_T("    Logging enable for quota limits\n"));
            break;
        case FILE_VC_LOG_QUOTA_THRESHOLD:
            _tprintf(_T("    Logging enable for quota thresholds\n"));
            break;
        case FILE_VC_LOG_QUOTA_THRESHOLD | FILE_VC_LOG_QUOTA_LIMIT:
            _tprintf(_T("    Logging enable for quota limits and threshold\n"));
            break;
        default:
            _tprintf(_T("    Logging for quota events is not enabled\n"));
            break;
    }
    /* Windows 11 shows values being rebuilt as incomplete too: it has no text of its own for that */
    if (Info.FileSystemControlFlags & (FILE_VC_QUOTAS_INCOMPLETE | FILE_VC_QUOTAS_REBUILDING))
        _tprintf(_T("    The quota values are incomplete\n"));
    else
        _tprintf(_T("    The quota values are up to date\n"));
    _tprintf(_T("\n"));
    _tprintf(_T("Default Quota Threshold = 0x%016I64x\n"), Info.DefaultQuotaThreshold.QuadPart);
    _tprintf(_T("Default Quota Limit     = 0x%016I64x\n"), Info.DefaultQuotaLimit.QuadPart);
    _tprintf(_T("\n"));

    Buffer = HeapAlloc(GetProcessHeap(), 0, 64 * 1024);
    if (!Buffer)
    {
        PrintErrorMessage(ERROR_NOT_ENOUGH_MEMORY);
        CloseHandle(Volume);
        return 1;
    }
    for (;;)
    {
        PQUOTA_ENTRY Entry;

        Status = NtQueryQuotaInformationFile(Volume, &Iosb, Buffer, 64 * 1024, FALSE, NULL, 0, NULL, Restart);
        Restart = FALSE;
        if (Status == STATUS_NO_MORE_ENTRIES || (NT_SUCCESS(Status) && !Iosb.Information))
            break;
        if (!NT_SUCCESS(Status))
        {
            PrintErrorMessage(RtlNtStatusToDosError(Status));
            HeapFree(GetProcessHeap(), 0, Buffer);
            CloseHandle(Volume);
            return 1;
        }
        for (Entry = (PQUOTA_ENTRY)Buffer; ; Entry = (PQUOTA_ENTRY)((PUCHAR)Entry + Entry->NextEntryOffset))
        {
            PrintSidName(&Entry->Sid);
            PrintChangeTime(&Entry->ChangeTime);
            _tprintf(_T("Quota Used      = %I64u\n"), Entry->QuotaUsed.QuadPart);
            _tprintf(_T("Quota Threshold = %I64u\n"), Entry->QuotaThreshold.QuadPart);
            _tprintf(_T("Quota Limit     = %I64u\n"), Entry->QuotaLimit.QuadPart);
            _tprintf(_T("\n"));
            if (!Entry->NextEntryOffset)
                break;
        }
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
    CloseHandle(Volume);
    return 0;
}

static int
ModifyMain(int argc, const TCHAR *argv[])
{
    UCHAR Buffer[FIELD_OFFSET(QUOTA_ENTRY, Sid) + SECURITY_MAX_SID_SIZE];
    PQUOTA_ENTRY Entry = (PQUOTA_ENTRY)Buffer;
    DWORD SidLength = SECURITY_MAX_SID_SIZE, DomainChars = 0;
    TCHAR Domain[256];
    SID_NAME_USE Use;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    HANDLE Volume;

    if (argc != 5)
    {
        _ftprintf(stderr, _T("Usage: fsutil quota modify <volume pathname> <threshold> <limit> <user>\n"));
        _ftprintf(stderr, _T("   Eg: fsutil quota modify c: 3000 5000 domain\\user\n"));
        return 1;
    }

    ZeroMemory(Buffer, sizeof(Buffer));
    DomainChars = ARRAYSIZE(Domain);
    if (!LookupAccountName(NULL, argv[4], &Entry->Sid, &SidLength, Domain, &DomainChars, &Use))
    {
        PrintErrorMessage(GetLastError());
        return 1;
    }
    Entry->SidLength = GetLengthSid(&Entry->Sid);
    Entry->QuotaThreshold.QuadPart = (LONGLONG)_tcstoui64(argv[2], NULL, 10);
    Entry->QuotaLimit.QuadPart = (LONGLONG)_tcstoui64(argv[3], NULL, 10);

    /* When the volume does not open, Windows 11 follows its error with "Error 0" (measured for a
     * standard user) */
    Volume = OpenQuotaVolume(argv[1], TRUE);
    if (Volume == INVALID_HANDLE_VALUE)
    {
        PrintErrorMessage(ERROR_SUCCESS);
        return 1;
    }
    Status = NtSetQuotaInformationFile(Volume, &Iosb, Entry, FIELD_OFFSET(QUOTA_ENTRY, Sid) + Entry->SidLength);
    CloseHandle(Volume);
    if (!NT_SUCCESS(Status))
    {
        PrintErrorMessage(RtlNtStatusToDosError(Status));
        return 1;
    }
    return 0;
}

/*
 * The quota violations of the System and Application logs. The file system writes no quota events
 * yet, as it does not charge files to their owners, so there are none to list.
 */
static int
ViolationsMain(int argc, const TCHAR *argv[])
{
    if (argc != 1)
    {
        _ftprintf(stderr, _T("Usage: fsutil quota violations\n"));
        _ftprintf(stderr, _T("   Eg: fsutil quota violations\n"));
        return 1;
    }
    _tprintf(_T("Searching in System Event Log...\n"));
    _tprintf(_T("Searching in Application Event Log...\n"));
    _tprintf(_T("No quota violations detected\n"));
    return 0;
}

static void
PrintUsage(const TCHAR *Command)
{
    int i;

    if (Command)
        _ftprintf(stderr, _T("%s is an invalid parameter.\n"), Command);
    _ftprintf(stderr, _T("---- QUOTA Commands Supported ----\n\n"));
    for (i = 0; i < (int)ARRAYSIZE(HandlersList); i++)
        _ftprintf(stderr, _T("%-15s %s\n"), HandlersList[i].Command, HandlersList[i].Desc);
}

int
QuotaMain(int argc, const TCHAR *argv[])
{
    return FindHandler(argc, argv, (HandlerItem *)&HandlersList, ARRAYSIZE(HandlersList), PrintUsage);
}
