/*
 * PROJECT:     Orosi EventLog Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Channel logs (Applications and Services Logs): hosts the Admin and
 *              Operational channels registered under WINEVT\Channels, and routes the
 *              events of the publishers registered under WINEVT\Publishers into them
 *              through a real-time ETW session.
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "eventlog.h"
#include "evtxstore.h"

#include <wmistr.h>
#include <evntrace.h>
#include <evntcons.h>
#include <evtchannel.h>
#include <ntwmi.h>
#include <ndk/kefuncs.h>
#include <sddl.h>

#define NDEBUG
#include <debug.h>

#define WINEVT_KEY          EVT_WINEVT_KEY
#define CHANNEL_SESSION     L"EventLog-Application"
#define CHANNEL_DEFAULT_MAX 1052672     /* Win11 default channel MaxSize */
#define CHANNEL_MAX_STRINGS 256

/* Channel types (WINEVT\Channels\<name>\Type) */
#define CHANNEL_TYPE_ADMIN          EVT_CHANNEL_TYPE_ADMIN
#define CHANNEL_TYPE_OPERATIONAL    EVT_CHANNEL_TYPE_OPERATIONAL

typedef struct _CHANNEL
{
    LIST_ENTRY ListEntry;
    PLOGFILE LogFile;
    BOOLEAN Enabled;
    UCHAR Level;                /* publishing Level; 0 = no limit */
    ULONGLONG Keywords;         /* publishing Keywords; 0 = no limit */
    WCHAR Name[ANYSIZE_ARRAY];
} CHANNEL, *PCHANNEL;

typedef struct _CHANNEL_REF
{
    UCHAR Value;                /* EVENT_DESCRIPTOR.Channel */
    PLOGFILE LogFile;           /* hosted channel or classic log; NULL = not hosted */
    PCHANNEL Channel;           /* NULL for a classic log (always enabled) */
} CHANNEL_REF, *PCHANNEL_REF;

typedef struct _PUBLISHER
{
    GUID Guid;
    PWSTR Name;
    BOOLEAN Enabled;            /* enabled into the session */
    ULONG RefCount;
    PCHANNEL_REF Refs;
} PUBLISHER, *PPUBLISHER;

/*
 * Channel store: winevt\Logs\<name>.evtx. evtlib hands a .evtx file to the evtxlib store,
 * so the rest of the service (reads, notifications, rate limit) is the same for every log.
 */
static NTSTATUS ChannelStoreOpen(PCWSTR Name, PCWSTR FilePath, ULONG MaxSize, ULONG Retention, PLOGFILE *LogFile);
static NTSTATUS ChannelStoreWrite(PLOGFILE LogFile, PEVENTLOGRECORD Record, SIZE_T Size);

static LIST_ENTRY ChannelListHead;          /* never shrinks: hosted logs are permanent */
static SRWLOCK ChannelLock = SRWLOCK_INIT;  /* channel list and publisher table */
static PPUBLISHER Publishers;
static ULONG PublisherCount;
static TRACEHANDLE SessionHandle;
static WCHAR ComputerName[MAX_COMPUTERNAME_LENGTH + 1];

/* ------------------------------------------------------------------------ */
/* Channel names and files                                                  */

/*
 * winevt is created with the Win11 DACL: full control for the EventLog service SID, SYSTEM
 * and Administrators, and read for Authenticated Users on the folders (CI, not OI).
 * winevt\Logs inherits it.
 */
#define WINEVT_DIR_SDDL L"D:P(A;OICI;FA;;;S-1-5-80-880578595-1860270145-482643319-2788375705-1540778122)" \
                        L"(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;CI;FR;;;AU)"

VOID
EvtPrepareLogDirectory(VOID)
{
    SECURITY_ATTRIBUTES Sa = { sizeof(Sa), NULL, FALSE };
    WCHAR Path[MAX_PATH];
    DWORD Length;

    Length = ExpandEnvironmentStringsW(L"%SystemRoot%\\System32\\winevt", Path, ARRAYSIZE(Path));
    if (!Length || Length > ARRAYSIZE(Path))
        return;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(WINEVT_DIR_SDDL, SDDL_REVISION_1,
                                                              &Sa.lpSecurityDescriptor, NULL))
        Sa.lpSecurityDescriptor = NULL;
    CreateDirectoryW(Path, Sa.lpSecurityDescriptor ? &Sa : NULL);
    if (Sa.lpSecurityDescriptor)
        LocalFree(Sa.lpSecurityDescriptor);
    if (SUCCEEDED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\Logs")))
        CreateDirectoryW(Path, NULL);
}

static NTSTATUS
ChannelLogOpen(PCWSTR Name, PCWSTR FilePath, ULONG MaxSize, ULONG Retention, BOOLEAN Permanent, BOOLEAN ReadOnly,
               PLOGFILE *LogFile)
{
    UNICODE_STRING FileName;
    NTSTATUS Status;

    if (!RtlDosPathNameToNtPathName_U(FilePath, &FileName, NULL, NULL))
        return STATUS_OBJECT_PATH_INVALID;
    Status = LogfCreate(LogFile, Name, &FileName, MaxSize, Retention, Permanent, ReadOnly);
    RtlFreeHeap(RtlGetProcessHeap(), 0, FileName.Buffer);
    return Status;
}

/* The old file's owner, group and DACL on the new one */
static VOID
ChannelCopySecurity(PCWSTR From, PCWSTR To)
{
    SECURITY_INFORMATION Info = OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    PSECURITY_DESCRIPTOR Sd;
    DWORD Needed = 0;

    GetFileSecurityW(From, Info, NULL, 0, &Needed);
    if (!Needed || !(Sd = HeapAlloc(GetProcessHeap(), 0, Needed)))
        return;
    if (GetFileSecurityW(From, Info, Sd, Needed, &Needed) && !SetFileSecurityW(To, Info, Sd))
        DPRINT1("Cannot copy the security of %S to %S (%lu)\n", From, To, GetLastError());
    HeapFree(GetProcessHeap(), 0, Sd);
}

/* Copies every record of the classic log at Legacy, in order and with its number, into Target */
static NTSTATUS
ChannelCopyRecords(PCWSTR Name, PCWSTR Legacy, PCWSTR Target, PULONG Copied)
{
    PLOGFILE Old = NULL, New = NULL;
    PEVENTLOGRECORD Record = NULL;
    SIZE_T Size = 0x10000, Read, Needed;
    ULONG Number, Current;
    NTSTATUS Status;

    *Copied = 0;
    Status = ChannelLogOpen(L"$EvtxMigrationSource", Legacy, 0, 0, FALSE, TRUE, &Old);
    if (!NT_SUCCESS(Status))
        return Status;
    /* no wrap while copying: a channel file larger than MaxSize keeps its size on later opens */
    Status = ChannelLogOpen(L"$EvtxMigrationTarget", Target, 0x40000000, 0, FALSE, FALSE, &New);
    if (NT_SUCCESS(Status) && New->LogFile.Evtx)
        Status = EvtxStoreSetNextRecord(New->LogFile.Evtx, ElfGetOldestRecord(&Old->LogFile));
    else if (NT_SUCCESS(Status))
        Status = STATUS_OBJECT_TYPE_MISMATCH;
    Record = NT_SUCCESS(Status) ? HeapAlloc(GetProcessHeap(), 0, Size) : NULL;
    if (NT_SUCCESS(Status) && !Record)
        Status = STATUS_NO_MEMORY;

    Current = ElfGetCurrentRecord(&Old->LogFile);
    for (Number = ElfGetOldestRecord(&Old->LogFile); NT_SUCCESS(Status) && Number && Number < Current; Number++)
    {
        Status = ElfReadRecord(&Old->LogFile, Number, Record, Size, &Read, &Needed);
        if (Status == STATUS_BUFFER_TOO_SMALL && Needed > Size && Needed <= ELF_MAX_RECORD_SIZE)
        {
            PEVENTLOGRECORD Grown = HeapReAlloc(GetProcessHeap(), 0, Record, Needed);
            if (!Grown)
            {
                Status = STATUS_NO_MEMORY;
                break;
            }
            Record = Grown;
            Size = Needed;
            Status = ElfReadRecord(&Old->LogFile, Number, Record, Size, &Read, &Needed);
        }
        if (Status == STATUS_NOT_FOUND)
        {
            Status = STATUS_SUCCESS;                /* a gap in the old log */
            continue;
        }
        if (NT_SUCCESS(Status))
            Status = ElfWriteRecord(&New->LogFile, Record, Read);
        if (NT_SUCCESS(Status))
            (*Copied)++;
    }
    if (Record)
        HeapFree(GetProcessHeap(), 0, Record);
    if (New)
        LogfClose(New, TRUE);                       /* flushed on close */
    LogfClose(Old, TRUE);
    if (!NT_SUCCESS(Status))
        DPRINT1("Channel %S: copying %S failed (0x%08lx)\n", Name, Legacy, Status);
    return Status;
}

/*
 * A classic .evt log (an EVT-2 hosted channel's <name>.evt, or a classic log's
 * config\*.Evt) is migrated to EvtxPath in steps that each leave one valid log, so a
 * crash at any point is redone or finished at the next start:
 *   1. copy the records into Logs\Migration\<name>.evtx (the same file name keeps the
 *      channel name the store derives from it), with the old file's security;
 *   2. rename it to Logs\<name>.evtx;
 *   3. rename the old file to <old name>.migrated (kept, never deleted).
 * A copy left in Logs\Migration is incomplete and is redone. With both the .evtx and the
 * old file present, step 3 is finished. TRUE: use EvtxPath (migrated now or before, or
 * there was nothing to migrate). FALSE: the copy failed and the log stays on Legacy.
 */
BOOL
EvtMigrateLogFile(PCWSTR Name, PCWSTR Legacy, PCWSTR EvtxPath)
{
    WCHAR Kept[MAX_PATH + 16], Staging[MAX_PATH + 16];
    PCWSTR Base;
    ULONG Copied;

    /* Paths too long to stage: stay on Legacy when it has records to keep */
    if (FAILED(StringCchPrintfW(Kept, ARRAYSIZE(Kept), L"%s.migrated", Legacy)))
        return GetFileAttributesW(Legacy) == INVALID_FILE_ATTRIBUTES;
    Base = wcsrchr(EvtxPath, L'\\');
    if (!Base || FAILED(StringCchCopyNW(Staging, ARRAYSIZE(Staging), EvtxPath, Base - EvtxPath)) ||
        FAILED(StringCchCatW(Staging, ARRAYSIZE(Staging), L"\\Migration")))
        return GetFileAttributesW(Legacy) == INVALID_FILE_ATTRIBUTES;
    CreateDirectoryW(Staging, NULL);
    if (FAILED(StringCchCatW(Staging, ARRAYSIZE(Staging), Base)))
        return GetFileAttributesW(Legacy) == INVALID_FILE_ATTRIBUTES;

    if (GetFileAttributesW(Staging) != INVALID_FILE_ATTRIBUTES)
        DeleteFileW(Staging);                       /* an interrupted copy: redo it */
    if (GetFileAttributesW(EvtxPath) != INVALID_FILE_ATTRIBUTES)
    {
        /* migrated before; an interrupted run left the old file in place: finish step 3 */
        if (GetFileAttributesW(Legacy) != INVALID_FILE_ATTRIBUTES)
            MoveFileExW(Legacy, Kept, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        return TRUE;
    }
    if (GetFileAttributesW(Legacy) == INVALID_FILE_ATTRIBUTES)
        return TRUE;

    if (!NT_SUCCESS(ChannelCopyRecords(Name, Legacy, Staging, &Copied)))
    {
        DeleteFileW(Staging);
        DPRINT1("Channel %S: staying on %S\n", Name, Legacy);
        return FALSE;
    }
    ChannelCopySecurity(Legacy, Staging);
    if (!MoveFileExW(Staging, EvtxPath, MOVEFILE_WRITE_THROUGH))
    {
        DPRINT1("Channel %S: cannot move %S into place (%lu); staying on %S\n", Name, Staging, GetLastError(), Legacy);
        DeleteFileW(Staging);
        return FALSE;
    }
    MoveFileExW(Legacy, Kept, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    DPRINT1("Log %S: %lu records migrated from %S to %S\n", Name, Copied, Legacy, EvtxPath);
    return TRUE;
}

/* EVT-2 stored hosted channels as <name>.evt next to <name>.evtx. FALSE: stay on Legacy. */
static BOOL
ChannelMigrateLegacyFile(PCWSTR Name, PCWSTR EvtxPath, PWSTR Legacy, DWORD LegacyCount)
{
    SIZE_T Length = wcslen(EvtxPath);

    if (Length < 6 || FAILED(StringCchCopyW(Legacy, LegacyCount, EvtxPath)))
        return TRUE;
    Legacy[Length - 1] = 0;                         /* "x.evtx" -> "x.evt" */
    return EvtMigrateLogFile(Name, Legacy, EvtxPath);
}

static NTSTATUS
ChannelStoreOpen(PCWSTR Name, PCWSTR FilePath, ULONG MaxSize, ULONG Retention, PLOGFILE *LogFile)
{
    WCHAR Legacy[MAX_PATH];

    if (!ChannelMigrateLegacyFile(Name, FilePath, Legacy, ARRAYSIZE(Legacy)))
        FilePath = Legacy;
    return ChannelLogOpen(Name, FilePath, MaxSize, Retention, TRUE, FALSE, LogFile);
}

static NTSTATUS
ChannelStoreWrite(PLOGFILE LogFile, PEVENTLOGRECORD Record, SIZE_T Size)
{
    return LogfWriteRecord(LogFile, Record, Size);
}

static DWORD
RegDword(HKEY Key, PCWSTR Value, DWORD Default)
{
    DWORD Data, Size = sizeof(Data);

    if (RegGetValueW(Key, NULL, Value, RRF_RT_REG_DWORD, NULL, &Data, &Size) != ERROR_SUCCESS)
        return Default;
    return Data;
}

static ULONGLONG
RegQword(HKEY Key, PCWSTR Value)
{
    ULONGLONG Data;
    DWORD Length = sizeof(Data);

    if (RegGetValueW(Key, NULL, Value, RRF_RT_REG_QWORD, NULL, &Data, &Length) != ERROR_SUCCESS)
        return 0;
    return Data;
}

/* The Level and Keywords wevtutil sl sets: events above the level or outside the keywords are not stored */
static VOID
ChannelLoadFilter(PCHANNEL Channel, HKEY Key)
{
    DWORD Level = RegDword(Key, L"Level", 0);

    Channel->Level = Level > 255 ? 255 : (UCHAR)Level;
    Channel->Keywords = RegQword(Key, L"Keywords");
}

static PCHANNEL
ChannelFind(PCWSTR Name)
{
    PLIST_ENTRY Entry;
    PCHANNEL Channel;

    for (Entry = ChannelListHead.Flink; Entry != &ChannelListHead; Entry = Entry->Flink)
    {
        Channel = CONTAINING_RECORD(Entry, CHANNEL, ListEntry);
        if (!_wcsicmp(Channel->Name, Name))
            return Channel;
    }
    return NULL;
}

/* Hosts the new Admin/Operational channels and refreshes Enabled; called with ChannelLock exclusive */
static VOID
ChannelLoadChannels(HKEY WinevtKey)
{
    WCHAR Name[256], Path[MAX_PATH];
    DWORD Length, Index, Type;
    PCHANNEL Channel;
    HKEY Channels, Key;
    NTSTATUS Status;

    if (RegOpenKeyExW(WinevtKey, L"Channels", 0, KEY_READ, &Channels) != ERROR_SUCCESS)
        return;

    for (Index = 0;; Index++)
    {
        Length = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Channels, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(Channels, Name, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;

        Type = RegDword(Key, L"Type", CHANNEL_TYPE_ADMIN);
        Channel = ChannelFind(Name);
        if (Channel)
        {
            Channel->Enabled = RegDword(Key, L"Enabled", 0) != 0;
            ChannelLoadFilter(Channel, Key);
        }
        else if ((Type == CHANNEL_TYPE_ADMIN || Type == CHANNEL_TYPE_OPERATIONAL) &&
                 !LogfListItemByName(Name) &&      /* a classic log keeps its classic backing */
                 EvtChannelNameIsHostable(Name) &&
                 EvtChannelConfiguredFilePath(Key, Name, Path, ARRAYSIZE(Path)))
        {
            Channel = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                FIELD_OFFSET(CHANNEL, Name[wcslen(Name) + 1]));
            if (Channel)
            {
                StringCchCopyW(Channel->Name, wcslen(Name) + 1, Name);
                Status = ChannelStoreOpen(Name, Path,
                                          RegDword(Key, L"MaxSize", CHANNEL_DEFAULT_MAX),
                                          /* WINEVT Retention is a flag; the store takes classic seconds */
                                          RegDword(Key, L"Retention", 0) ? MAXULONG : 0,
                                          &Channel->LogFile);
                if (NT_SUCCESS(Status))
                {
                    Channel->Enabled = RegDword(Key, L"Enabled", 0) != 0;
                    ChannelLoadFilter(Channel, Key);
                    InsertTailList(&ChannelListHead, &Channel->ListEntry);
                    DPRINT("Hosting channel %S (%S)\n", Name, Path);
                }
                else
                {
                    DPRINT1("Cannot host channel %S (Status 0x%08lx)\n", Name, Status);
                    HeapFree(GetProcessHeap(), 0, Channel);
                }
            }
        }
        else if (!LogfListItemByName(Name))
        {
            DPRINT("Channel %S is listed but not hosted (type %lu)\n", Name, Type);
        }
        RegCloseKey(Key);
    }
    RegCloseKey(Channels);
}

/* ------------------------------------------------------------------------ */
/* Publishers                                                               */

static VOID
ChannelFreePublishers(PPUBLISHER Table, ULONG Count)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        HeapFree(GetProcessHeap(), 0, Table[i].Name);
        HeapFree(GetProcessHeap(), 0, Table[i].Refs);
    }
    HeapFree(GetProcessHeap(), 0, Table);
}

static BOOL
ChannelPublisherWanted(PPUBLISHER Publisher)
{
    ULONG i;

    for (i = 0; i < Publisher->RefCount; i++)
    {
        if (Publisher->Refs[i].LogFile &&
            (!Publisher->Refs[i].Channel || Publisher->Refs[i].Channel->Enabled))
            return TRUE;
    }
    return FALSE;
}

static VOID
ChannelLoadReferences(HKEY PublisherKey, PPUBLISHER Publisher)
{
    WCHAR Sub[16], Channel[256];
    DWORD Length, Index, Count = 0, Size;
    HKEY Refs, Key;
    PCHANNEL Hosted;
    PLOGFILE Classic;

    if (RegOpenKeyExW(PublisherKey, L"ChannelReferences", 0, KEY_READ, &Refs) != ERROR_SUCCESS)
        return;
    RegQueryInfoKeyW(Refs, NULL, NULL, NULL, &Count, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    if (!Count || Count > 255)
        goto done;
    Publisher->Refs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Count * sizeof(CHANNEL_REF));
    if (!Publisher->Refs)
        goto done;

    for (Index = 0; Index < Count; Index++)
    {
        Length = ARRAYSIZE(Sub);
        if (RegEnumKeyExW(Refs, Index, Sub, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(Refs, Sub, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            continue;
        Size = sizeof(Channel);
        if (RegGetValueW(Key, NULL, NULL, RRF_RT_REG_SZ, NULL, Channel, &Size) == ERROR_SUCCESS)
        {
            PCHANNEL_REF Ref = &Publisher->Refs[Publisher->RefCount++];

            Ref->Value = (UCHAR)RegDword(Key, L"Id", 0);
            Hosted = ChannelFind(Channel);
            if (Hosted)
            {
                Ref->Channel = Hosted;
                Ref->LogFile = Hosted->LogFile;
            }
            else if (!wcschr(Channel, L'/') && (Classic = LogfListItemByName(Channel)))
            {
                Ref->LogFile = Classic;     /* System, Application, ... */
            }
        }
        RegCloseKey(Key);
    }
done:
    RegCloseKey(Refs);
}

/* Rebuilds the publisher table and the session's enabled providers; ChannelLock exclusive */
static VOID
ChannelLoadPublishers(HKEY WinevtKey)
{
    PPUBLISHER Table = NULL, Old = Publishers;
    ULONG Count = 0, OldCount = PublisherCount, i, j;
    WCHAR Name[64];
    DWORD Length, Index, SubKeys = 0, Size;
    HKEY Key, Sub;

    if (RegOpenKeyExW(WinevtKey, L"Publishers", 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        RegQueryInfoKeyW(Key, NULL, NULL, NULL, &SubKeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        if (SubKeys)
            Table = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, SubKeys * sizeof(PUBLISHER));
        for (Index = 0; Table && Index < SubKeys; Index++)
        {
            PPUBLISHER Publisher = &Table[Count];
            UNICODE_STRING GuidString;

            Length = ARRAYSIZE(Name);
            if (RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            RtlInitUnicodeString(&GuidString, Name);
            if (!NT_SUCCESS(RtlGUIDFromString(&GuidString, &Publisher->Guid)))
                continue;
            if (RegOpenKeyExW(Key, Name, 0, KEY_READ, &Sub) != ERROR_SUCCESS)
                continue;
            Size = 0;
            if (RegGetValueW(Sub, NULL, NULL, RRF_RT_REG_SZ, NULL, NULL, &Size) == ERROR_SUCCESS && Size)
            {
                Publisher->Name = HeapAlloc(GetProcessHeap(), 0, Size);
                if (Publisher->Name &&
                    RegGetValueW(Sub, NULL, NULL, RRF_RT_REG_SZ, NULL, Publisher->Name, &Size) != ERROR_SUCCESS)
                {
                    HeapFree(GetProcessHeap(), 0, Publisher->Name);
                    Publisher->Name = NULL;
                }
            }
            ChannelLoadReferences(Sub, Publisher);
            RegCloseKey(Sub);
            Count++;
        }
        RegCloseKey(Key);
    }

    /* enable what is wanted now, disable what no longer is */
    for (i = 0; i < Count; i++)
    {
        if (!SessionHandle || !ChannelPublisherWanted(&Table[i]))
            continue;
        if (EnableTraceEx2(SessionHandle, &Table[i].Guid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                           0xFF, 0, 0, 0, NULL) == ERROR_SUCCESS)
            Table[i].Enabled = TRUE;
    }
    for (i = 0; i < OldCount; i++)
    {
        BOOL Keep = FALSE;

        if (!Old[i].Enabled)
            continue;
        for (j = 0; j < Count && !Keep; j++)
            Keep = Table[j].Enabled && IsEqualGUID(&Table[j].Guid, &Old[i].Guid);
        if (!Keep && SessionHandle)
            EnableTraceEx2(SessionHandle, &Old[i].Guid, EVENT_CONTROL_CODE_DISABLE_PROVIDER, 0, 0, 0, 0, NULL);
    }

    Publishers = Table;
    PublisherCount = Count;
    if (Old)
        ChannelFreePublishers(Old, OldCount);
}

static VOID
ChannelRescan(VOID)
{
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WINEVT_KEY, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return;
    AcquireSRWLockExclusive(&ChannelLock);
    ChannelLoadChannels(Key);
    ChannelLoadPublishers(Key);
    ReleaseSRWLockExclusive(&ChannelLock);
    RegCloseKey(Key);
}

/* ------------------------------------------------------------------------ */
/* Event routing                                                            */

/* The payload as insertion strings when it is exactly a run of NUL-terminated UTF-16 strings */
static USHORT
ChannelPayloadStrings(PCWSTR Data, USHORT Bytes)
{
    USHORT Count = 0, i, Chars = Bytes / sizeof(WCHAR);

    if (!Bytes || (Bytes & 1) || Data[Chars - 1] != 0)
        return 0;
    for (i = 0; i < Chars; i++)
    {
        if (Data[i] == 0)
        {
            if (++Count > CHANNEL_MAX_STRINGS)
                return 0;
        }
        else if (Data[i] < 0x20 && Data[i] != L'\t' && Data[i] != L'\r' && Data[i] != L'\n')
        {
            return 0;
        }
    }
    return Count;
}

static USHORT
ChannelLevelToType(UCHAR Level)
{
    switch (Level)
    {
        case 1: /* critical */
        case 2: return EVENTLOG_ERROR_TYPE;
        case 3: return EVENTLOG_WARNING_TYPE;
        default: return EVENTLOG_INFORMATION_TYPE;
    }
}

static VOID WINAPI
ChannelEventCallback(PEVENT_RECORD Event)
{
    PCEVENT_DESCRIPTOR Descriptor = &Event->EventHeader.EventDescriptor;
    UNICODE_STRING SourceName, Computer;
    PLOGFILE Target = NULL;
    PEVENTLOGRECORD Record;
    LARGE_INTEGER Time;
    SIZE_T RecordSize;
    USHORT Strings;
    ULONG Seconds, DataSize, i;
    PUCHAR Data;
    struct { ULONG ProcessId; ULONG ThreadId; } Trailer;
    EVT_CHANNEL_EXTRA Extra;
    static const GUID NoActivity;
    WCHAR Source[128];

    if (!Event->UserData && Event->UserDataLength)
        return;

    AcquireSRWLockShared(&ChannelLock);
    for (i = 0; i < PublisherCount && !Target; i++)
    {
        ULONG r;

        if (!IsEqualGUID(&Publishers[i].Guid, &Event->EventHeader.ProviderId))
            continue;
        for (r = 0; r < Publishers[i].RefCount; r++)
        {
            PCHANNEL_REF Ref = &Publishers[i].Refs[r];

            if (Ref->Value == Descriptor->Channel && Ref->LogFile &&
                (!Ref->Channel || Ref->Channel->Enabled))
            {
                PCHANNEL Channel = Ref->Channel;

                /* level 0 and keyword 0 events always pass, as on Windows */
                if (Channel && ((Channel->Level && Descriptor->Level > Channel->Level) ||
                                (Channel->Keywords && Descriptor->Keyword && !(Descriptor->Keyword & Channel->Keywords))))
                    continue;
                Target = Ref->LogFile;
                break;
            }
        }
        StringCchCopyW(Source, ARRAYSIZE(Source), Publishers[i].Name ? Publishers[i].Name : L"");
    }
    ReleaseSRWLockShared(&ChannelLock);
    if (!Target)
        return;

    /* Strings when the payload is text; otherwise the payload is record data. PID/TID always trail
     * the data, then the modern fields (evtchannel.h). */
    Strings = ChannelPayloadStrings(Event->UserData, Event->UserDataLength);
    DataSize = (Strings ? 0 : Event->UserDataLength) + sizeof(Trailer) + sizeof(Extra);
    Data = HeapAlloc(GetProcessHeap(), 0, DataSize);
    if (!Data)
        return;
    if (!Strings && Event->UserDataLength)
        RtlCopyMemory(Data, Event->UserData, Event->UserDataLength);
    Trailer.ProcessId = Event->EventHeader.ProcessId;
    Trailer.ThreadId = Event->EventHeader.ThreadId;
    RtlCopyMemory(Data + DataSize - sizeof(Extra) - sizeof(Trailer), &Trailer, sizeof(Trailer));
    RtlZeroMemory(&Extra, sizeof(Extra));
    Extra.Version = Descriptor->Version;
    Extra.Opcode = Descriptor->Opcode;
    Extra.Keywords = Descriptor->Keyword;
    Extra.ProcessId = Event->EventHeader.ProcessId;
    Extra.ThreadId = Event->EventHeader.ThreadId;
    if (!IsEqualGUID(&Event->EventHeader.ActivityId, &NoActivity))
    {
        Extra.ActivityId = Event->EventHeader.ActivityId;
        Extra.Flags |= EVT_CHANNEL_EXTRA_ACTIVITY;
    }
    for (i = 0; i < Event->ExtendedDataCount && Event->ExtendedData; i++)
    {
        PEVENT_HEADER_EXTENDED_DATA_ITEM Item = &Event->ExtendedData[i];

        if (Item->ExtType == EVENT_HEADER_EXT_TYPE_RELATED_ACTIVITYID && Item->DataSize >= sizeof(GUID) && Item->DataPtr)
        {
            RtlCopyMemory(&Extra.RelatedActivityId, (PVOID)(ULONG_PTR)Item->DataPtr, sizeof(GUID));
            Extra.Flags |= EVT_CHANNEL_EXTRA_RELATED;
        }
    }
    Extra.Length = sizeof(Extra);
    Extra.Magic = EVT_CHANNEL_EXTRA_MAGIC;
    RtlCopyMemory(Data + DataSize - sizeof(Extra), &Extra, sizeof(Extra));

    Time.QuadPart = Event->EventHeader.TimeStamp.QuadPart;
    if (!RtlTimeToSecondsSince1970(&Time, &Seconds))
    {
        NtQuerySystemTime(&Time);
        RtlTimeToSecondsSince1970(&Time, &Seconds);
    }
    RtlInitUnicodeString(&SourceName, Source);
    RtlInitUnicodeString(&Computer, ComputerName);

    Record = LogfAllocAndBuildNewRecord(&RecordSize, Seconds,
                                        ChannelLevelToType(Descriptor->Level),
                                        Descriptor->Task,
                                        Descriptor->Id,
                                        &SourceName, &Computer,
                                        0, NULL,
                                        Strings, Strings ? (PWSTR)Event->UserData : NULL,
                                        DataSize, Data);
    HeapFree(GetProcessHeap(), 0, Data);
    if (!Record)
        return;
    ChannelStoreWrite(Target, Record, RecordSize);
    LogfFreeRecord(Record);
}

/* ------------------------------------------------------------------------ */
/* Session, consumer and registry watch                                     */

static ULONG
ChannelStartSession(VOID)
{
    PEVENT_TRACE_PROPERTIES Properties;
    ULONG Size, Error;

    Size = sizeof(*Properties) + sizeof(CHANNEL_SESSION) + 1024 * sizeof(WCHAR);
    Properties = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!Properties)
        return ERROR_NOT_ENOUGH_MEMORY;

    /* A session left by an earlier instance of the service would keep its consumer binding */
    Properties->Wnode.BufferSize = Size;
    Properties->LoggerNameOffset = sizeof(*Properties);
    Properties->LogFileNameOffset = sizeof(*Properties) + sizeof(CHANNEL_SESSION);
    ControlTraceW(0, CHANNEL_SESSION, Properties, EVENT_TRACE_CONTROL_STOP);

    RtlZeroMemory(Properties, Size);
    Properties->Wnode.BufferSize = Size;
    Properties->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    Properties->Wnode.ClientContext = EVENT_TRACE_CLOCK_SYSTEMTIME;
    Properties->BufferSize = 64;
    Properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    Properties->FlushTimer = 1;
    Properties->LoggerNameOffset = sizeof(*Properties);
    Error = StartTraceW(&SessionHandle, CHANNEL_SESSION, Properties);
    HeapFree(GetProcessHeap(), 0, Properties);
    if (Error != ERROR_SUCCESS)
        SessionHandle = 0;
    return Error;
}

static DWORD WINAPI
ChannelConsumerThread(PVOID Parameter)
{
    EVENT_TRACE_LOGFILEW Logfile;
    TRACEHANDLE Trace;
    ULONG Error;

    UNREFERENCED_PARAMETER(Parameter);

    RtlZeroMemory(&Logfile, sizeof(Logfile));
    Logfile.LoggerName = (PWSTR)CHANNEL_SESSION;
    Logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    Logfile.EventRecordCallback = ChannelEventCallback;
    Trace = OpenTraceW(&Logfile);
    if (Trace == INVALID_PROCESSTRACE_HANDLE)
    {
        DPRINT1("OpenTraceW(%S) failed: %lu\n", CHANNEL_SESSION, GetLastError());
        return GetLastError();
    }
    Error = ProcessTrace(&Trace, 1, NULL, NULL);
    DPRINT1("Channel consumer stopped: %lu\n", Error);
    CloseTrace(Trace);
    return Error;
}

static DWORD WINAPI
ChannelWatchThread(PVOID Parameter)
{
    HANDLE Changed;
    HKEY Key;

    UNREFERENCED_PARAMETER(Parameter);

    Changed = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Changed)
        return GetLastError();
    /* the WINEVT key may not exist yet: wait for SOFTWARE\...\CurrentVersion to grow it */
    while (RegOpenKeyExW(HKEY_LOCAL_MACHINE, WINEVT_KEY, 0, KEY_NOTIFY | KEY_READ, &Key) != ERROR_SUCCESS)
        Sleep(5000);

    if (RegNotifyChangeKeyValue(Key, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                Changed, TRUE) != ERROR_SUCCESS)
        goto out;
    for (;;)
    {
        WaitForSingleObject(Changed, INFINITE);
        /* a manifest install writes many values: re-arm until it has been quiet for 500 ms */
        do
        {
            if (RegNotifyChangeKeyValue(Key, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                        Changed, TRUE) != ERROR_SUCCESS)
                goto out;
        } while (WaitForSingleObject(Changed, 500) == WAIT_OBJECT_0);
        /* the last arm stays pending for the next change */
        ChannelRescan();
    }
out:
    RegCloseKey(Key);
    CloseHandle(Changed);
    return 0;
}

VOID
ChannelInitialize(VOID)
{
    DWORD Length = ARRAYSIZE(ComputerName);
    HANDLE Thread;
    ULONG Error;

    InitializeListHead(&ChannelListHead);
    if (!GetComputerNameW(ComputerName, &Length))
        ComputerName[0] = 0;

    EvtPrepareLogDirectory();
    Error = ChannelStartSession();
    if (Error != ERROR_SUCCESS)
        DPRINT1("Cannot start the %S session: %lu (channel logs get no events)\n", CHANNEL_SESSION, Error);

    ChannelRescan();

    if (SessionHandle)
    {
        Thread = CreateThread(NULL, 0, ChannelConsumerThread, NULL, 0, NULL);
        if (Thread)
            CloseHandle(Thread);
    }
    Thread = CreateThread(NULL, 0, ChannelWatchThread, NULL, 0, NULL);
    if (Thread)
        CloseHandle(Thread);
}

VOID
ChannelShutdown(VOID)
{
    PEVENT_TRACE_PROPERTIES Properties;
    ULONG Size;

    if (!SessionHandle)
        return;
    Size = sizeof(*Properties) + 2 * 1024 * sizeof(WCHAR);
    Properties = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!Properties)
        return;
    Properties->Wnode.BufferSize = Size;
    Properties->LoggerNameOffset = sizeof(*Properties);
    Properties->LogFileNameOffset = sizeof(*Properties) + 1024 * sizeof(WCHAR);
    ControlTraceW(SessionHandle, NULL, Properties, EVENT_TRACE_CONTROL_STOP);
    HeapFree(GetProcessHeap(), 0, Properties);
    SessionHandle = 0;
}
