/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/crashdmp.c
 * PURPOSE:         Main SMSS Code
 * PROGRAMMERS:     Alex Ionescu
 */

/* INCLUDES *******************************************************************/

#include "smss.h"
#include <reactos/dump.h>

#define NDEBUG
#include <debug.h>

#define SMP_DUMP_COPY_SIZE (1024 * 1024)
#define SMP_DUMP_COMPLETE 1
#define SMP_DUMP_AUTOMATIC 7
#define SMP_COMPLETE_DUMP_OVERHEAD (257ULL * 1024 * 1024)
#define SMP_LARGE_PAGEFILE_PERIOD (28LL * 24 * 60 * 60 * 10000000)
#define SMP_VOLUME_PREFIX_LENGTH (6 * sizeof(WCHAR))

typedef struct _SMP_DUMP_SECURITY
{
    SECURITY_DESCRIPTOR Descriptor;
    /* Room for the two entries */
    ULONG Acl[(sizeof(ACL) + 2 * sizeof(ACCESS_ALLOWED_ACE) + 2 * SECURITY_MAX_SID_SIZE) / sizeof(ULONG)];
} SMP_DUMP_SECURITY, *PSMP_DUMP_SECURITY;

/* FUNCTIONS ******************************************************************/

/* The descriptor Windows gives its crash dumps */
static NTSTATUS SmpInitializeDumpSecurity(_Out_ PSMP_DUMP_SECURITY Security, _In_ ULONG AceFlags)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    ULONG SystemSid[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    ULONG AdminsSid[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PACL Acl = (PACL)Security->Acl;
    NTSTATUS Status;

    RtlInitializeSid(SystemSid, &NtAuthority, 1);
    *RtlSubAuthoritySid(SystemSid, 0) = SECURITY_LOCAL_SYSTEM_RID;
    RtlInitializeSid(AdminsSid, &NtAuthority, 2);
    *RtlSubAuthoritySid(AdminsSid, 0) = SECURITY_BUILTIN_DOMAIN_RID;
    *RtlSubAuthoritySid(AdminsSid, 1) = DOMAIN_ALIAS_RID_ADMINS;

    Status = RtlCreateSecurityDescriptor(&Security->Descriptor, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlCreateAcl(Acl, sizeof(Security->Acl), ACL_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAceEx(Acl, ACL_REVISION, AceFlags, FILE_ALL_ACCESS, SystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAceEx(Acl, ACL_REVISION, AceFlags, FILE_ALL_ACCESS, AdminsSid);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Security->Descriptor, TRUE, Acl, FALSE);
    if (NT_SUCCESS(Status))
        Status = RtlSetControlSecurityDescriptor(&Security->Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    return Status;
}

/* A volume without security has nothing to set, that is no error. */
static NTSTATUS SmpProtectDumpFile(_In_ HANDLE FileHandle)
{
    SMP_DUMP_SECURITY Security;
    NTSTATUS Status;

    Status = SmpInitializeDumpSecurity(&Security, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtSetSecurityObject(FileHandle, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, &Security.Descriptor);
    if (Status == STATUS_INVALID_DEVICE_REQUEST || Status == STATUS_NOT_SUPPORTED)
        Status = STATUS_SUCCESS;
    return Status;
}

/* Give a file of an earlier start the same descriptor, unless an administrator has protected it already. */
static VOID SmpProtectExistingFile(_In_ PUNICODE_STRING FilePath)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK IoStatus;
    SECURITY_DESCRIPTOR_CONTROL Control;
    HANDLE FileHandle;
    ULONG Length;
    ULONG Revision;
    NTSTATUS Status;
    PSECURITY_DESCRIPTOR Descriptor;

    InitializeObjectAttributes(&ObjectAttributes, FilePath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&FileHandle, READ_CONTROL | WRITE_DAC | SYNCHRONIZE, &ObjectAttributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtQuerySecurityObject(FileHandle, DACL_SECURITY_INFORMATION, NULL, 0, &Length);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Descriptor = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
        if (Descriptor != NULL)
        {
            Status = NtQuerySecurityObject(FileHandle, DACL_SECURITY_INFORMATION, Descriptor, Length, &Length);
            if (NT_SUCCESS(Status))
                Status = RtlGetControlSecurityDescriptor(Descriptor, &Control, &Revision);
            if (NT_SUCCESS(Status) && !(Control & SE_DACL_PROTECTED))
                Status = SmpProtectDumpFile(FileHandle);
            if (!NT_SUCCESS(Status))
                DPRINT1("SMSS: The descriptor of %wZ was not set (0x%08lx)\n", FilePath, Status);
            RtlFreeHeap(RtlGetProcessHeap(), 0, Descriptor);
        }
    }
    NtClose(FileHandle);
}

static BOOLEAN SmpIsDedicatedCrashDumpActive(VOID)
{
    static const UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\CrashControl");
    static const UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"DedicatedDumpActive");
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE KeyHandle;
    ULONG Length;
    NTSTATUS Status;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Information;
        ULONG Value;
    } ValueBuffer;

    InitializeObjectAttributes(&ObjectAttributes, (PUNICODE_STRING)&KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = NtQueryValueKey(KeyHandle, (PUNICODE_STRING)&ValueName, KeyValuePartialInformation, &ValueBuffer, sizeof(ValueBuffer), &Length);
    NtClose(KeyHandle);
    if (!NT_SUCCESS(Status) || (ValueBuffer.Information.Type != REG_DWORD) || (ValueBuffer.Information.DataLength != sizeof(ULONG)))
        return FALSE;

    return *(PULONG)ValueBuffer.Information.Data != 0;
}

static NTSTATUS SmpQueryCrashControlValue(_In_ PCWSTR Name, _In_ ULONG Type, _Out_writes_bytes_(DataSize) PVOID Data, _In_ ULONG DataSize)
{
    static const UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\CrashControl");
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING ValueName;
    HANDLE KeyHandle;
    ULONG Length;
    NTSTATUS Status;
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Information;
        ULONG64 Value;
    } ValueBuffer;

    InitializeObjectAttributes(&ObjectAttributes, (PUNICODE_STRING)&KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&ValueName, Name);
    Status = NtQueryValueKey(KeyHandle, &ValueName, KeyValuePartialInformation, &ValueBuffer, sizeof(ValueBuffer), &Length);
    NtClose(KeyHandle);
    if (!NT_SUCCESS(Status))
        return Status;
    if ((ValueBuffer.Information.Type != Type) || (ValueBuffer.Information.DataLength != DataSize))
        return STATUS_OBJECT_TYPE_MISMATCH;

    RtlCopyMemory(Data, ValueBuffer.Information.Data, DataSize);
    return STATUS_SUCCESS;
}

ULONGLONG
NTAPI
SmpQueryCrashDumpPageFileSize(IN ULONGLONG Ram)
{
    LARGE_INTEGER LastCrashTime, Now;
    ULONG CrashDumpEnabled;

    if (!NT_SUCCESS(SmpQueryCrashControlValue(L"CrashDumpEnabled", REG_DWORD, &CrashDumpEnabled, sizeof(CrashDumpEnabled))))
        CrashDumpEnabled = SMP_DUMP_AUTOMATIC;

    if (CrashDumpEnabled == SMP_DUMP_COMPLETE)
        return Ram + SMP_COMPLETE_DUMP_OVERHEAD;
    if (CrashDumpEnabled != SMP_DUMP_AUTOMATIC)
        return 0;

    if (!NT_SUCCESS(SmpQueryCrashControlValue(L"LastCrashTime", REG_QWORD, &LastCrashTime, sizeof(LastCrashTime))))
        return 0;

    NtQuerySystemTime(&Now);
    if ((Now.QuadPart < LastCrashTime.QuadPart) || (Now.QuadPart - LastCrashTime.QuadPart >= SMP_LARGE_PAGEFILE_PERIOD))
        return 0;

    return Ram;
}

static VOID SmpRecordInsufficientDumpFile(VOID)
{
    static const UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\CrashControl");
    static const UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"LastCrashTime");
    static const UNICODE_STRING TooSmallName = RTL_CONSTANT_STRING(L"PagefileTooSmall");
    OBJECT_ATTRIBUTES ObjectAttributes;
    LARGE_INTEGER Now;
    HANDLE KeyHandle;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, (PUNICODE_STRING)&KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_SET_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return;

    NtQuerySystemTime(&Now);
    NtSetValueKey(KeyHandle, (PUNICODE_STRING)&TooSmallName, 0, REG_QWORD, &Now, sizeof(Now));
    Status = NtSetValueKey(KeyHandle, (PUNICODE_STRING)&ValueName, 0, REG_QWORD, &Now, sizeof(Now));
    NtClose(KeyHandle);
    if (NT_SUCCESS(Status))
        DPRINT1("SMSS: The paging file was too small for the crash dump; the next paging file covers physical memory\n");
}

static BOOLEAN SmpIsSameVolume(_In_ PUNICODE_STRING FirstPath, _In_ PUNICODE_STRING SecondPath)
{
    UNICODE_STRING Prefix;

    if ((FirstPath->Length < SMP_VOLUME_PREFIX_LENGTH) || (SecondPath->Length < SMP_VOLUME_PREFIX_LENGTH))
        return FALSE;

    Prefix.Buffer = FirstPath->Buffer;
    Prefix.Length = SMP_VOLUME_PREFIX_LENGTH;
    Prefix.MaximumLength = SMP_VOLUME_PREFIX_LENGTH;
    return RtlPrefixUnicodeString(&Prefix, SecondPath, TRUE);
}

static NTSTATUS SmpRenamePageFileToDump(_In_ PUNICODE_STRING FileName, _In_ PUNICODE_STRING DumpPath, _In_ LARGE_INTEGER DumpSize)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    FILE_END_OF_FILE_INFORMATION EndOfFile;
    FILE_BASIC_INFORMATION BasicInfo;
    PFILE_RENAME_INFORMATION RenameInfo;
    IO_STATUS_BLOCK IoStatus;
    HANDLE FileHandle;
    ULONG RenameSize;
    NTSTATUS Status;

    RenameSize = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + DumpPath->Length;
    RenameInfo = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, RenameSize);
    if (!RenameInfo)
        return STATUS_NO_MEMORY;

    InitializeObjectAttributes(&ObjectAttributes, FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&FileHandle, FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | WRITE_DAC | DELETE | SYNCHRONIZE, &ObjectAttributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, RenameInfo);
        return Status;
    }

    EndOfFile.EndOfFile = DumpSize;
    Status = SmpProtectDumpFile(FileHandle);
    if (NT_SUCCESS(Status))
        Status = NtSetInformationFile(FileHandle, &IoStatus, &EndOfFile, sizeof(EndOfFile), FileEndOfFileInformation);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(&BasicInfo, sizeof(BasicInfo));
        BasicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        Status = NtSetInformationFile(FileHandle, &IoStatus, &BasicInfo, sizeof(BasicInfo), FileBasicInformation);
    }
    if (NT_SUCCESS(Status))
    {
        RenameInfo->ReplaceIfExists = TRUE;
        RenameInfo->RootDirectory = NULL;
        RenameInfo->FileNameLength = DumpPath->Length;
        RtlCopyMemory(RenameInfo->FileName, DumpPath->Buffer, DumpPath->Length);
        Status = NtSetInformationFile(FileHandle, &IoStatus, RenameInfo, RenameSize, FileRenameInformation);
    }
    if (NT_SUCCESS(Status))
        Status = NtFlushBuffersFile(FileHandle, &IoStatus);

    NtClose(FileHandle);
    RtlFreeHeap(RtlGetProcessHeap(), 0, RenameInfo);
    return Status;
}

static NTSTATUS SmpQueryCrashControlPath(_In_ PCWSTR Name, _Out_ PUNICODE_STRING NtPath)
{
    static const UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\CrashControl");
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING ValueName;
    UNICODE_STRING Source;
    UNICODE_STRING Expanded;
    HANDLE KeyHandle;
    ULONG Length;
    NTSTATUS Status;
    WCHAR ExpandedBuffer[MAX_PATH];
    struct
    {
        KEY_VALUE_PARTIAL_INFORMATION Information;
        WCHAR Buffer[MAX_PATH];
    } ValueBuffer;

    InitializeObjectAttributes(&ObjectAttributes, (PUNICODE_STRING)&KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitUnicodeString(&ValueName, Name);
    Status = NtQueryValueKey(KeyHandle, &ValueName, KeyValuePartialInformation, &ValueBuffer, sizeof(ValueBuffer), &Length);
    NtClose(KeyHandle);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((ValueBuffer.Information.Type != REG_SZ) && (ValueBuffer.Information.Type != REG_EXPAND_SZ))
    {
        return STATUS_OBJECT_TYPE_MISMATCH;
    }
    if ((ValueBuffer.Information.DataLength == 0) || (ValueBuffer.Information.DataLength > sizeof(ValueBuffer.Buffer)))
    {
        return STATUS_OBJECT_NAME_INVALID;
    }

    Source.Buffer = (PWCHAR)ValueBuffer.Information.Data;
    Source.Length = (USHORT)ValueBuffer.Information.DataLength;
    if (Source.Buffer[(Source.Length / sizeof(WCHAR)) - 1] == UNICODE_NULL)
        Source.Length -= sizeof(WCHAR);
    Source.MaximumLength = Source.Length;

    RtlInitEmptyUnicodeString(&Expanded, ExpandedBuffer, sizeof(ExpandedBuffer));
    Status = RtlExpandEnvironmentStrings_U(SmpDefaultEnvironment, &Source, &Expanded, &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!RtlDosPathNameToNtPathName_U(Expanded.Buffer, NtPath, NULL, NULL))
        return STATUS_OBJECT_PATH_INVALID;

    return STATUS_SUCCESS;
}

VOID NTAPI SmpProtectCrashFiles(VOID)
{
    static const PCWSTR LogNames[] = {L"\\??\\C:\\KDWATCHDOG.LOG", L"\\??\\C:\\lastboot.log", L"\\??\\C:\\lastboot.prev.log"};
    WCHAR Buffer[32];
    UNICODE_STRING Path;
    ULONG Index;

    if (NT_SUCCESS(SmpQueryCrashControlPath(L"DumpFile", &Path)))
    {
        SmpProtectExistingFile(&Path);
        RtlFreeHeap(RtlGetProcessHeap(), 0, Path.Buffer);
    }

    for (Index = 0; Index < RTL_NUMBER_OF(LogNames); Index++)
    {
        wcscpy(Buffer, LogNames[Index]);
        Buffer[4] = SharedUserData->NtSystemRoot[0];
        RtlInitUnicodeString(&Path, Buffer);
        SmpProtectExistingFile(&Path);
    }
}

/* Small dumps are kept side by side: MinidumpDir\MMDDYY-<uptime in ms>-NN.dmp */
static NTSTATUS SmpCreateSmallDumpFile(_In_ PDUMP_HEADER64 Header, _Out_ PUNICODE_STRING DumpPath, _Out_ PHANDLE DumpFileHandle)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    SMP_DUMP_SECURITY Security;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Directory;
    LARGE_INTEGER LocalTime;
    TIME_FIELDS Time;
    HANDLE DirectoryHandle;
    SIZE_T Characters;
    PWSTR Buffer;
    ULONG Number;
    NTSTATUS Status;

    Status = SmpQueryCrashControlPath(L"MinidumpDir", &Directory);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = SmpInitializeDumpSecurity(&Security, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE);
    if (!NT_SUCCESS(Status))
        goto Exit;

    InitializeObjectAttributes(&ObjectAttributes, &Directory, OBJ_CASE_INSENSITIVE, NULL, &Security.Descriptor);
    Status = NtCreateFile(&DirectoryHandle, FILE_LIST_DIRECTORY | SYNCHRONIZE, &ObjectAttributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(Status))
        goto Exit;
    NtClose(DirectoryHandle);

    Status = SmpInitializeDumpSecurity(&Security, 0);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Characters = Directory.Length / sizeof(WCHAR) + sizeof("\\MMDDYY-4294967295-99.dmp");
    Buffer = RtlAllocateHeap(RtlGetProcessHeap(), 0, Characters * sizeof(WCHAR));
    if (!Buffer)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    if (!NT_SUCCESS(RtlSystemTimeToLocalTime(&Header->SystemTime, &LocalTime)))
        LocalTime = Header->SystemTime;
    RtlTimeToTimeFields(&LocalTime, &Time);

    for (Number = 1; Number < 100; Number++)
    {
        _snwprintf(Buffer, Characters, L"%wZ\\%02u%02u%02u-%lu-%02lu.dmp", &Directory, Time.Month, Time.Day, Time.Year % 100, NtGetTickCount(), Number);
        Buffer[Characters - 1] = UNICODE_NULL;
        RtlInitUnicodeString(DumpPath, Buffer);
        InitializeObjectAttributes(&ObjectAttributes, DumpPath, OBJ_CASE_INSENSITIVE, NULL, &Security.Descriptor);
        Status = NtCreateFile(DumpFileHandle, FILE_WRITE_DATA | DELETE | SYNCHRONIZE, &ObjectAttributes, &IoStatus, &Header->RequiredDumpSpace, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_CREATE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NO_INTERMEDIATE_BUFFERING, NULL, 0);
        if (Status != STATUS_OBJECT_NAME_COLLISION)
            break;
    }

    if (!NT_SUCCESS(Status))
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, Buffer);
        RtlZeroMemory(DumpPath, sizeof(*DumpPath));
        *DumpFileHandle = NULL;
    }

Exit:
    RtlFreeUnicodeString(&Directory);
    return Status;
}

BOOLEAN
NTAPI
SmpCheckForCrashDump(IN PUNICODE_STRING FileName)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    FILE_STANDARD_INFORMATION StandardInfo;
    IO_STATUS_BLOCK IoStatus;
    PDUMP_HEADER64 Header = NULL;
    PVOID Buffer = NULL;
    PVOID HeaderAllocation = NULL;
    PVOID BufferAllocation = NULL;
    UNICODE_STRING DumpPath = {0};
    LARGE_INTEGER Offset;
    LARGE_INTEGER Remaining;
    HANDLE PageFileHandle = NULL;
    HANDLE DumpFileHandle = NULL;
    ULONG Length;
    NTSTATUS Status;
    BOOLEAN DumpSaved = FALSE;

    if (SmpIsDedicatedCrashDumpActive())
        return FALSE;

    DPRINT1("SMSS: Inspecting `%wZ' for a crash dump\n", FileName);

    InitializeObjectAttributes(&ObjectAttributes, FileName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&PageFileHandle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &ObjectAttributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NO_INTERMEDIATE_BUFFERING);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Failed to open crash dump pagefile `%wZ' (0x%08lx)\n", FileName, Status);
        return FALSE;
    }

    HeaderAllocation = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, DUMP_HEADER64_SIZE + PAGE_SIZE - 1);
    if (!HeaderAllocation)
    {
        DPRINT1("SMSS: Failed to allocate the crash dump header buffer\n");
        goto Cleanup;
    }
    Header = (PDUMP_HEADER64)ALIGN_UP_BY(HeaderAllocation, PAGE_SIZE);

    Offset.QuadPart = 0;
    Status = NtReadFile(PageFileHandle, NULL, NULL, NULL, &IoStatus, Header, DUMP_HEADER64_SIZE, &Offset, NULL);
    if (!NT_SUCCESS(Status) || (IoStatus.Information != DUMP_HEADER64_SIZE))
    {
        DPRINT1("SMSS: Failed to read crash dump header from `%wZ' (0x%08lx, %Iu bytes)\n", FileName, Status, IoStatus.Information);
        goto Cleanup;
    }

    if ((Header->Signature != DUMP_SIGNATURE64) ||
        (Header->ValidDump != DUMP_VALID_DUMP64) ||
        ((Header->DumpType != DUMP_TYPE_FULL) &&
         (Header->DumpType != DUMP_TYPE_BITMAP_FULL) &&
         (Header->DumpType != DUMP_TYPE_BITMAP_KERNEL) &&
         (Header->DumpType != DUMP_TYPE_TRIAGE)) ||
        (Header->RequiredDumpSpace.QuadPart < DUMP_HEADER64_SIZE))
    {
        DPRINT1("SMSS: No valid crash dump in `%wZ' (%08lx/%08lx, type %lu, size %I64d)\n", FileName, Header->Signature, Header->ValidDump, Header->DumpType, Header->RequiredDumpSpace.QuadPart);
        goto Cleanup;
    }

    DPRINT1("SMSS: Found a valid crash dump in `%wZ'\n", FileName);

    Status = NtQueryInformationFile(PageFileHandle, &IoStatus, &StandardInfo, sizeof(StandardInfo), FileStandardInformation);
    if (!NT_SUCCESS(Status) || (Header->RequiredDumpSpace.QuadPart > StandardInfo.EndOfFile.QuadPart))
    {
        goto Cleanup;
    }

    if (Header->DumpType == DUMP_TYPE_TRIAGE)
    {
        Status = SmpCreateSmallDumpFile(Header, &DumpPath, &DumpFileHandle);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("SMSS: Failed to create a small crash dump file (0x%08lx)\n", Status);
            goto Cleanup;
        }
        goto CopyDump;
    }

    Status = SmpQueryCrashControlPath(L"DumpFile", &DumpPath);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Failed to query the crash dump path (0x%08lx)\n", Status);
        goto Cleanup;
    }

    if (SmpIsSameVolume(FileName, &DumpPath))
    {
        Status = SmpRenamePageFileToDump(FileName, &DumpPath, Header->RequiredDumpSpace);
        if (NT_SUCCESS(Status))
        {
            DumpSaved = TRUE;
            DPRINT1("SMSS: Saved crash dump `%wZ' as `%wZ'\n", FileName, &DumpPath);
            goto Cleanup;
        }
        DPRINT1("SMSS: Failed to rename crash dump `%wZ' (0x%08lx), copying it\n", FileName, Status);
    }

    InitializeObjectAttributes(&ObjectAttributes, &DumpPath, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtCreateFile(&DumpFileHandle, FILE_WRITE_DATA | WRITE_DAC | DELETE | SYNCHRONIZE, &ObjectAttributes, &IoStatus, &Header->RequiredDumpSpace, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_NO_INTERMEDIATE_BUFFERING, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Failed to create crash dump `%wZ' (0x%08lx)\n", &DumpPath, Status);
        goto Cleanup;
    }

    Status = SmpProtectDumpFile(DumpFileHandle);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SMSS: Failed to protect crash dump `%wZ' (0x%08lx)\n", &DumpPath, Status);
        goto Cleanup;
    }

CopyDump:
    BufferAllocation = RtlAllocateHeap(RtlGetProcessHeap(), 0, SMP_DUMP_COPY_SIZE + PAGE_SIZE - 1);
    if (!BufferAllocation)
    {
        Status = STATUS_NO_MEMORY;
        goto Cleanup;
    }
    Buffer = (PVOID)ALIGN_UP_BY(BufferAllocation, PAGE_SIZE);

    Offset.QuadPart = 0;
    Remaining = Header->RequiredDumpSpace;
    while (Remaining.QuadPart)
    {
        Length = (ULONG)min(Remaining.QuadPart, SMP_DUMP_COPY_SIZE);
        Status = NtReadFile(PageFileHandle, NULL, NULL, NULL, &IoStatus, Buffer, Length, &Offset, NULL);
        if (!NT_SUCCESS(Status) || (IoStatus.Information != Length))
            goto Cleanup;

        Status = NtWriteFile(DumpFileHandle, NULL, NULL, NULL, &IoStatus, Buffer, Length, &Offset, NULL);
        if (!NT_SUCCESS(Status) || (IoStatus.Information != Length))
            goto Cleanup;

        Offset.QuadPart += Length;
        Remaining.QuadPart -= Length;
    }

    Status = NtFlushBuffersFile(DumpFileHandle, &IoStatus);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    /*
     * The destination is complete at this point. Invalidating the pagefile
     * header only prevents another copy on the next boot.
     */
    DumpSaved = TRUE;

    Header->ValidDump = 0;
    Offset.QuadPart = 0;
    Status = NtWriteFile(PageFileHandle, NULL, NULL, NULL, &IoStatus, Header, DUMP_HEADER64_SIZE, &Offset, NULL);
    if (!NT_SUCCESS(Status) || (IoStatus.Information != DUMP_HEADER64_SIZE))
        goto Cleanup;

    Status = NtFlushBuffersFile(PageFileHandle, &IoStatus);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    DPRINT1("SMSS: Saved crash dump from `%wZ' to `%wZ'\n", FileName, &DumpPath);

Cleanup:
    if (DumpSaved && Header->Attributes.InsufficientDumpfileSize)
        SmpRecordInsufficientDumpFile();
    if (BufferAllocation)
        RtlFreeHeap(RtlGetProcessHeap(), 0, BufferAllocation);
    if (DumpFileHandle)
    {
        if (!DumpSaved)
        {
            FILE_DISPOSITION_INFORMATION Disposition;

            Disposition.DeleteFile = TRUE;
            NtSetInformationFile(DumpFileHandle, &IoStatus, &Disposition, sizeof(Disposition), FileDispositionInformation);
        }
        NtClose(DumpFileHandle);
    }
    if (DumpPath.Buffer)
        RtlFreeUnicodeString(&DumpPath);
    if (HeaderAllocation)
        RtlFreeHeap(RtlGetProcessHeap(), 0, HeaderAllocation);
    if (PageFileHandle)
        NtClose(PageFileHandle);

    return DumpSaved;
}
