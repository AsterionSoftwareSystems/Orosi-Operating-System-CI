/*
 * PROJECT:     LiberNT user-account-control file virtualization filter
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     File virtualization minifilter: for a virtualization-enabled
 *              token, a write denied under a protected root is redirected to
 *              the per-user virtual store (a new file is created there, an
 *              existing one is copied on write) and a later open merges the
 *              store over the original. Delete and rename of a protected file
 *              keep the real denial. Eligibility, the protected-root and
 *              executable-extension scope, the store resolver and the pre-create
 *              redirect are all here.
 */

#include "luafv.h"
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug.h>

PFLT_FILTER gLuafvFilter = NULL;

/* Copy-on-write chunk size for populating a store copy from the real file. */
#define LUAFV_COPY_CHUNK (64 * 1024)

/* Upper bound on a single directory-enumeration entry (class header plus a
 * 255-WCHAR name, rounded), so the store query always captures one whole entry
 * even when the caller buffer is tiny. */
#define LUAFV_DIR_ENTRY_MAX 0x400

/* Volume-relative prefixes of the protected roots. The exact set of protected
 * ProgramData subtrees and the final non-virtualized extension list are pinned
 * by the Win11 26100 reference measurements and refined there. */
static
BOOLEAN
LuafvRelativeStartsWith(
    _In_ PCUNICODE_STRING Relative,
    _In_ PCWSTR Prefix)
{
    UNICODE_STRING PrefixString;
    UNICODE_STRING Head;

    RtlInitUnicodeString(&PrefixString, Prefix);
    if (Relative->Length < PrefixString.Length)
        return FALSE;

    Head.Buffer = Relative->Buffer;
    Head.Length = Head.MaximumLength = PrefixString.Length;
    return RtlEqualUnicodeString(&Head, &PrefixString, TRUE);
}

static
BOOLEAN
LuafvRelativeContains(
    _In_ PCUNICODE_STRING Relative,
    _In_ PCWSTR Needle)
{
    UNICODE_STRING NeedleString;
    UNICODE_STRING Window;
    USHORT Chars, NeedleChars, i;

    RtlInitUnicodeString(&NeedleString, Needle);
    if (NeedleString.Length == 0 || Relative->Length < NeedleString.Length)
        return FALSE;

    NeedleChars = NeedleString.Length / sizeof(WCHAR);
    Chars = Relative->Length / sizeof(WCHAR);
    Window.Length = Window.MaximumLength = NeedleString.Length;
    for (i = 0; i + NeedleChars <= Chars; i++)
    {
        Window.Buffer = &Relative->Buffer[i];
        if (RtlEqualUnicodeString(&Window, &NeedleString, TRUE))
            return TRUE;
    }
    return FALSE;
}

static
BOOLEAN
LuafvPathInScope(
    _In_ PCUNICODE_STRING Relative)
{
    /* The virtual store covers the system drive except the per-user profiles and
     * the measured excluded subtree; redirection itself is triggered only by a
     * real access denial (in the write path). */
    if (LuafvRelativeStartsWith(Relative, L"\\Users\\"))
        return FALSE;
    if (LuafvRelativeStartsWith(Relative, L"\\ProgramData\\Microsoft\\Windows\\"))
        return FALSE;
    /* The system registry hives, held exclusively here, must never be copied
     * into the user-readable store (a HiveNightmare-class leak; see commit). */
    if (LuafvRelativeStartsWith(Relative, L"\\Windows\\System32\\config\\"))
        return FALSE;
    /* The paging files are held exclusively and must never reach the store. */
    if (LuafvRelativeStartsWith(Relative, L"\\pagefile.sys") ||
        LuafvRelativeStartsWith(Relative, L"\\hiberfil.sys") ||
        LuafvRelativeStartsWith(Relative, L"\\swapfile.sys"))
        return FALSE;
    /* Never treat a path that is already inside a virtual store as a candidate,
     * so a redirected create cannot nest a store within a store even when the
     * profile lives outside \Users. */
    if (LuafvRelativeContains(Relative, L"\\AppData\\Local\\VirtualStore\\"))
        return FALSE;
    return TRUE;
}

static
BOOLEAN
LuafvComponentHasSuffix(
    _In_ PCUNICODE_STRING Component,
    _In_ PCWSTR Suffix)
{
    UNICODE_STRING SuffixString;
    UNICODE_STRING Tail;

    RtlInitUnicodeString(&SuffixString, Suffix);
    if (Component->Length < SuffixString.Length)
        return FALSE;

    Tail.Length = Tail.MaximumLength = SuffixString.Length;
    Tail.Buffer = (PWCH)((PUCHAR)Component->Buffer + Component->Length - SuffixString.Length);
    return RtlEqualUnicodeString(&Tail, &SuffixString, TRUE);
}

static
BOOLEAN
LuafvIsExecutableExtension(
    _In_ PCUNICODE_STRING FinalComponent)
{
    static CONST PCWSTR Excluded[] =
    {
        L".exe", L".dll", L".sys", L".drv", L".ocx", L".cpl",
        L".ax", L".com", L".scr", L".bat", L".cmd", L".vbs",
        L".js", L".msi"
    };
    UNICODE_STRING Bare = *FinalComponent;
    USHORT Chars = (USHORT)(Bare.Length / sizeof(WCHAR));
    USHORT Pos;
    ULONG Index;

    /* A data-stream suffix (name:stream or name::$DATA) must not hide the real
     * extension from the exclusion, so trim at the first colon. */
    for (Pos = 0; Pos < Chars; Pos++)
    {
        if (Bare.Buffer[Pos] == L':')
        {
            Bare.Length = (USHORT)(Pos * sizeof(WCHAR));
            break;
        }
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Excluded); Index++)
    {
        if (LuafvComponentHasSuffix(&Bare, Excluded[Index]))
            return TRUE;
    }
    return FALSE;
}

/* Defence in depth: never virtualize an elevated or high-integrity token even
 * if its enabled flag were set, matching the registry virtualization side. The
 * level is read fail-safe: an unreadable level is treated as high. */
static
BOOLEAN
LuafvTokenIsHighIntegrity(
    _In_ PACCESS_TOKEN Token)
{
    PTOKEN_MANDATORY_LABEL Label = NULL;
    BOOLEAN High = TRUE;
    PUCHAR Count;
    NTSTATUS Status;

    Status = SeQueryInformationToken(Token, TokenIntegrityLevel, (PVOID *)&Label);
    if (NT_SUCCESS(Status) && Label != NULL)
    {
        Count = RtlSubAuthorityCountSid(Label->Label.Sid);
        if (Count != NULL && *Count > 0)
        {
            ULONG Rid = *RtlSubAuthoritySid(Label->Label.Sid, (ULONG)(*Count - 1));
            High = (Rid >= SECURITY_MANDATORY_HIGH_RID);
        }
        ExFreePool(Label);
    }
    return High;
}

/* Eligibility: the thread effective token must be virtualization-enabled and not
 * high-integrity. The effective token excludes impersonated and anonymous clients
 * (rationale in the commit history). */
static
BOOLEAN
LuafvRequestorIsVirtualizationEnabled(
    _In_ PFLT_CALLBACK_DATA Data)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    PACCESS_TOKEN Token;
    PULONG Enabled = NULL;
    NTSTATUS Status;
    BOOLEAN Result = FALSE;

    UNREFERENCED_PARAMETER(Data);

    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);

    if (Subject.ClientToken == NULL ||
        Subject.ImpersonationLevel >= SecurityImpersonation)
    {
        Token = SeQuerySubjectContextToken(&Subject);
        Status = SeQueryInformationToken(Token, TokenVirtualizationEnabled, (PVOID *)&Enabled);
        if (NT_SUCCESS(Status) && Enabled != NULL)
        {
            if (*Enabled != 0)
                Result = !LuafvTokenIsHighIntegrity(Token);
            ExFreePool(Enabled);
        }
    }

    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);
    return Result;
}

/* A create carries write intent when it requests write/append/delete access or
 * will create, overwrite or supersede the file. Only such a create can need a
 * redirect; a pure read is served by the read-merge path. */
static
BOOLEAN
LuafvCreateHasWriteIntent(
    _In_ PFLT_CALLBACK_DATA Data)
{
    ACCESS_MASK DesiredAccess = 0;
    ULONG Disposition;

    if (Data->Iopb->Parameters.Create.SecurityContext != NULL)
        DesiredAccess = Data->Iopb->Parameters.Create.SecurityContext->DesiredAccess;

    if (DesiredAccess & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
                         FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER |
                         GENERIC_WRITE | GENERIC_ALL))
    {
        return TRUE;
    }

    Disposition = (Data->Iopb->Parameters.Create.Options >> 24) & 0xFF;
    if (Disposition == FILE_CREATE || Disposition == FILE_OVERWRITE ||
        Disposition == FILE_OVERWRITE_IF || Disposition == FILE_SUPERSEDE)
    {
        return TRUE;
    }

    return FALSE;
}

static
VOID
FLTAPI
LuafvStreamContextCleanup(
    _In_ PFLT_CONTEXT Context,
    _In_ FLT_CONTEXT_TYPE ContextType)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(ContextType);
}

static
VOID
FLTAPI
LuafvDirEnumContextCleanup(
    _In_ PFLT_CONTEXT Context,
    _In_ FLT_CONTEXT_TYPE ContextType)
{
    PLUAFV_DIRENUM_CONTEXT Ctx = (PLUAFV_DIRENUM_CONTEXT)Context;

    UNREFERENCED_PARAMETER(ContextType);

    if (Ctx->StoreDirObj != NULL)
        ObDereferenceObject(Ctx->StoreDirObj);
    if (Ctx->StoreDir != NULL)
        FltClose(Ctx->StoreDir);
    if (Ctx->StorePath.Buffer != NULL)
        ExFreePoolWithTag(Ctx->StorePath.Buffer, LUAFV_POOL_TAG);
    if (Ctx->RealDir.Buffer != NULL)
        ExFreePoolWithTag(Ctx->RealDir.Buffer, LUAFV_POOL_TAG);
    if (Ctx->Pattern.Buffer != NULL)
        ExFreePoolWithTag(Ctx->Pattern.Buffer, LUAFV_POOL_TAG);
    if (Ctx->Pending != NULL)
        ExFreePoolWithTag(Ctx->Pending, LUAFV_POOL_TAG);
    FltDeletePushLock(&Ctx->Lock);
}

static
NTSTATUS
FLTAPI
LuafvInstanceSetup(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_SETUP_FLAGS Flags,
    _In_ DEVICE_TYPE VolumeDeviceType,
    _In_ FLT_FILESYSTEM_TYPE VolumeFilesystemType)
{
    PDEVICE_OBJECT DiskDevice = NULL;
    UNICODE_STRING DosName = { 0, 0, NULL };
    NTSTATUS Status;
    BOOLEAN IsSystemVolume = FALSE;

    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(VolumeFilesystemType);

    /* Only local disk filesystems host a virtual store. */
    if (VolumeDeviceType != FILE_DEVICE_DISK_FILE_SYSTEM)
        return STATUS_FLT_DO_NOT_ATTACH;

    /* Attach only to the system volume. The store lives under the system-drive
     * profile, and anchoring every store path and probe to this one volume's
     * device name (not a per-session drive letter) is what keeps a redirect off
     * the caller's device map. Compare the volume's DOS name with the system
     * root drive letter. */
    Status = FltGetDiskDeviceObject(FltObjects->Volume, &DiskDevice);
    if (!NT_SUCCESS(Status))
        return STATUS_FLT_DO_NOT_ATTACH;
    Status = IoVolumeDeviceToDosName(DiskDevice, &DosName);
    ObDereferenceObject(DiskDevice);
    if (!NT_SUCCESS(Status))
        return STATUS_FLT_DO_NOT_ATTACH;

    if (DosName.Length >= 2 * sizeof(WCHAR) &&
        DosName.Buffer[1] == L':' &&
        RtlUpcaseUnicodeChar(DosName.Buffer[0]) ==
            RtlUpcaseUnicodeChar(SharedUserData->NtSystemRoot[0]))
    {
        IsSystemVolume = TRUE;
    }
    ExFreePool(DosName.Buffer);

    return IsSystemVolume ? STATUS_SUCCESS : STATUS_FLT_DO_NOT_ATTACH;
}

static
NTSTATUS
FLTAPI
LuafvInstanceQueryTeardown(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_QUERY_TEARDOWN_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(Flags);
    return STATUS_SUCCESS;
}

/* Build the per-user virtual store path for a volume-relative path:
 * <Volume>\<profile-tail>\AppData\Local\VirtualStore<relative>, where <Volume>
 * is the system volume's device name (NameInfo->Volume) and <profile-tail> is
 * the caller's ProfileImagePath from ProfileList with its drive specifier (a
 * leading %SystemDrive% or "X:") removed. Anchoring to the device name rather
 * than a "\??\" drive keeps the resolved target off the caller's per-session
 * device map, so the store opens and the reparse cannot be steered elsewhere.
 * On success the caller frees StorePath->Buffer with
 * ExFreePoolWithTag(.., LUAFV_POOL_TAG). */
static
NTSTATUS
LuafvBuildStorePath(
    _In_ PCUNICODE_STRING Volume,
    _In_ PSID Sid,
    _In_ PCUNICODE_STRING Relative,
    _Out_ PUNICODE_STRING StorePath)
{
    static CONST UNICODE_STRING ListPrefix =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    static CONST UNICODE_STRING StoreSubPath = RTL_CONSTANT_STRING(L"\\AppData\\Local\\VirtualStore");
    static CONST UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"ProfileImagePath");
    static CONST UNICODE_STRING SystemDriveVar = RTL_CONSTANT_STRING(L"%SystemDrive%");

    NTSTATUS Status;
    UNICODE_STRING SidString = { 0, 0, NULL };
    UNICODE_STRING KeyPath = { 0, 0, NULL };
    OBJECT_ATTRIBUTES ObjAttr;
    HANDLE KeyHandle = NULL;
    PKEY_VALUE_PARTIAL_INFORMATION ValueInfo = NULL;
    ULONG ValueLen = 0;
    ULONG Total;
    UNICODE_STRING Profile, ProfileTail;

    StorePath->Length = 0;
    StorePath->MaximumLength = 0;
    StorePath->Buffer = NULL;

    /* Caller SID as a string (the caller captured the SID under the token lock
     * and released it, so no lock is held across the registry work below). */
    Status = RtlConvertSidToUnicodeString(&SidString, Sid, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Open HKLM ...\ProfileList\<SID>. */
    KeyPath.MaximumLength = ListPrefix.Length + SidString.Length;
    KeyPath.Buffer = ExAllocatePoolWithTag(PagedPool, KeyPath.MaximumLength, LUAFV_POOL_TAG);
    if (KeyPath.Buffer == NULL)
    {
        RtlFreeUnicodeString(&SidString);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyUnicodeString(&KeyPath, (PCUNICODE_STRING)&ListPrefix);
    RtlAppendUnicodeStringToString(&KeyPath, &SidString);
    RtlFreeUnicodeString(&SidString);

    InitializeObjectAttributes(&ObjAttr, &KeyPath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenKey(&KeyHandle, KEY_QUERY_VALUE, &ObjAttr);
    ExFreePoolWithTag(KeyPath.Buffer, LUAFV_POOL_TAG);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Read ProfileImagePath. */
    Status = ZwQueryValueKey(KeyHandle, (PUNICODE_STRING)&ValueName,
                             KeyValuePartialInformation, NULL, 0, &ValueLen);
    if (Status != STATUS_BUFFER_TOO_SMALL && Status != STATUS_BUFFER_OVERFLOW)
    {
        ZwClose(KeyHandle);
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    }
    ValueInfo = ExAllocatePoolWithTag(PagedPool, ValueLen, LUAFV_POOL_TAG);
    if (ValueInfo == NULL)
    {
        ZwClose(KeyHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Status = ZwQueryValueKey(KeyHandle, (PUNICODE_STRING)&ValueName,
                             KeyValuePartialInformation, ValueInfo, ValueLen, &ValueLen);
    ZwClose(KeyHandle);
    if (!NT_SUCCESS(Status) ||
        (ValueInfo->Type != REG_EXPAND_SZ && ValueInfo->Type != REG_SZ) ||
        ValueInfo->DataLength < sizeof(WCHAR) ||
        ValueInfo->DataLength > UNICODE_STRING_MAX_BYTES)
    {
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return NT_SUCCESS(Status) ? STATUS_OBJECT_TYPE_MISMATCH : Status;
    }

    Profile.Buffer = (PWCH)ValueInfo->Data;
    Profile.Length = (USHORT)(ValueInfo->DataLength - sizeof(WCHAR));
    Profile.MaximumLength = Profile.Length;
    while (Profile.Length >= sizeof(WCHAR) &&
           Profile.Buffer[Profile.Length / sizeof(WCHAR) - 1] == UNICODE_NULL)
        Profile.Length -= sizeof(WCHAR);

    /* Strip the profile's drive specifier so the tail can be anchored to the
     * volume device name. A leading %SystemDrive% or an explicit "X:" drive is
     * removed; anything else cannot be anchored, so the path will not resolve
     * (no redirect). The tail must keep its leading separator. */
    if (Profile.Length >= SystemDriveVar.Length &&
        RtlPrefixUnicodeString((PCUNICODE_STRING)&SystemDriveVar, &Profile, TRUE))
    {
        ProfileTail.Buffer = (PWCH)((PUCHAR)Profile.Buffer + SystemDriveVar.Length);
        ProfileTail.Length = Profile.Length - SystemDriveVar.Length;
    }
    else if (Profile.Length >= 2 * sizeof(WCHAR) && Profile.Buffer[1] == L':' &&
             RtlUpcaseUnicodeChar(Profile.Buffer[0]) ==
                 RtlUpcaseUnicodeChar(SharedUserData->NtSystemRoot[0]))
    {
        /* Anchor only a profile on the system drive: the filter attaches to the
         * system volume alone, so a profile on another drive must not be mapped
         * onto it. */
        ProfileTail.Buffer = (PWCH)((PUCHAR)Profile.Buffer + 2 * sizeof(WCHAR));
        ProfileTail.Length = Profile.Length - 2 * sizeof(WCHAR);
    }
    else
    {
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return STATUS_OBJECT_PATH_INVALID;
    }
    ProfileTail.MaximumLength = ProfileTail.Length;
    if (ProfileTail.Length < sizeof(WCHAR) || ProfileTail.Buffer[0] != L'\\')
    {
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return STATUS_OBJECT_PATH_INVALID;
    }

    /* <volume device name> + profile tail + \AppData\Local\VirtualStore +
     * relative. Sum in ULONG and bound to a UNICODE_STRING so a long profile or
     * relative path cannot wrap the length and silently truncate the target. */
    Total = (ULONG)Volume->Length + ProfileTail.Length +
            (ULONG)StoreSubPath.Length + Relative->Length;
    if (Total > UNICODE_STRING_MAX_BYTES - sizeof(WCHAR))
    {
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return STATUS_NAME_TOO_LONG;
    }
    StorePath->Buffer = ExAllocatePoolWithTag(PagedPool, Total + sizeof(WCHAR), LUAFV_POOL_TAG);
    if (StorePath->Buffer == NULL)
    {
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    StorePath->Length = 0;
    StorePath->MaximumLength = (USHORT)(Total + sizeof(WCHAR));
    RtlAppendUnicodeStringToString(StorePath, (PCUNICODE_STRING)Volume);
    RtlAppendUnicodeStringToString(StorePath, &ProfileTail);
    RtlAppendUnicodeStringToString(StorePath, (PCUNICODE_STRING)&StoreSubPath);
    RtlAppendUnicodeStringToString(StorePath, (PCUNICODE_STRING)Relative);

    /* Exact-fit buffer: if any component did not append, the target is wrong. */
    if (StorePath->Length != (USHORT)Total)
    {
        ExFreePoolWithTag(StorePath->Buffer, LUAFV_POOL_TAG);
        StorePath->Buffer = NULL;
        ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
        return STATUS_UNSUCCESSFUL;
    }
    StorePath->Buffer[StorePath->Length / sizeof(WCHAR)] = UNICODE_NULL;

    ExFreePoolWithTag(ValueInfo, LUAFV_POOL_TAG);
    return STATUS_SUCCESS;
}

/* Whether a virtualized copy already exists in the store. The probe open is
 * issued below our own instance so it does not re-enter this callback. */
static
BOOLEAN
LuafvStoreExists(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING StorePath)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    HANDLE Handle = NULL;
    PFILE_OBJECT FileObj = NULL;
    NTSTATUS Status;
    ULONG Returned;
    BOOLEAN Usable = FALSE;

    InitializeObjectAttributes(&ObjAttr, (PUNICODE_STRING)StorePath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, &FileObj,
                             FILE_READ_ATTRIBUTES, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (NT_SUCCESS(Status))
    {
        /* Never redirect to a store entry that is itself a reparse point. Query
         * below our instance so the request does not re-enter filters above us. */
        Status = FltQueryInformationFile(Instance, FileObj, &TagInfo, sizeof(TagInfo),
                                         FileAttributeTagInformation, &Returned);
        Usable = NT_SUCCESS(Status) &&
                 !(TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        ObDereferenceObject(FileObj);
        FltClose(Handle);
    }
    return Usable;
}

/* Redirect the create to the store path with STATUS_REPARSE. */
static
FLT_PREOP_CALLBACK_STATUS
LuafvReparseToStore(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCUNICODE_STRING StorePath)
{
    NTSTATUS Status;

    Status = IoReplaceFileObjectName(Data->Iopb->TargetFileObject,
                                     StorePath->Buffer, StorePath->Length);
    if (!NT_SUCCESS(Status))
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    Data->IoStatus.Status = STATUS_REPARSE;
    Data->IoStatus.Information = IO_REPARSE;
    return FLT_PREOP_COMPLETE;
}

/* A single probe open that ENFORCES the real ACL in the caller's context
 * (OBJ_FORCE_ACCESS_CHECK) and is issued below our own instance so it never
 * re-enters this callback. It can only observe access the caller already has; it
 * never weakens or grants access. Returns the open status; closes any handle. */
static
NTSTATUS
LuafvProbeOpen(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING Name,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ ULONG CreateOptions)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjAttr, (PUNICODE_STRING)Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, NULL, DesiredAccess, &ObjAttr,
                             &Iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN, CreateOptions, NULL, 0, 0);
    if (NT_SUCCESS(Status))
        FltClose(Handle);
    return Status;
}

/* Whether the store copy of the new file's PARENT directory exists: an earlier
 * create virtualized the directory into the store, so it is absent from the real
 * tree. The store path is the file's; its parent is the span up to the last
 * separator. Opened below our own instance and refused if it is a reparse point,
 * exactly as LuafvStoreExists guards the file case. */
static
BOOLEAN
LuafvStoreParentExists(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING StorePath)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    UNICODE_STRING Parent;
    HANDLE Handle = NULL;
    PFILE_OBJECT FileObj = NULL;
    NTSTATUS Status;
    ULONG Returned;
    USHORT i, Chars, LastSep = 0;
    BOOLEAN Usable = FALSE;

    Chars = StorePath->Length / sizeof(WCHAR);
    for (i = 0; i < Chars; i++)
    {
        if (StorePath->Buffer[i] == L'\\')
            LastSep = i;
    }
    if (LastSep == 0)
        return FALSE;

    Parent.Buffer = StorePath->Buffer;
    Parent.Length = Parent.MaximumLength = (USHORT)(LastSep * sizeof(WCHAR));

    InitializeObjectAttributes(&ObjAttr, &Parent,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, &FileObj,
                             FILE_READ_ATTRIBUTES, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (NT_SUCCESS(Status))
    {
        Status = FltQueryInformationFile(Instance, FileObj, &TagInfo, sizeof(TagInfo),
                                         FileAttributeTagInformation, &Returned);
        Usable = NT_SUCCESS(Status) &&
                 !(TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        ObDereferenceObject(FileObj);
        FltClose(Handle);
    }
    return Usable;
}

/* Whether the caller cannot create a NEW file at the real path: the file does
 * not exist and either the real parent directory denies add access, or the real
 * parent does not exist because an earlier create virtualized it into the store
 * (its store copy exists). Without the second case a file created under a
 * previously virtualized directory would fall through to the real filesystem and
 * fail with PATH_NOT_FOUND though the merged view shows the parent. An existing
 * file whose write is denied is deliberately NOT reported here - redirecting it
 * to an empty store copy before copy-on-write would hide the real contents (data
 * loss), so that case keeps the real result until copy-on-write lands. */
static
BOOLEAN
LuafvNewFileWriteDenied(
    _In_ PFLT_INSTANCE Instance,
    _In_ PFLT_FILE_NAME_INFORMATION NameInfo,
    _In_ PCUNICODE_STRING StorePath)
{
    NTSTATUS Status;
    UNICODE_STRING Parent;
    ULONG Total;

    Status = LuafvProbeOpen(Instance, &NameInfo->Name, FILE_WRITE_DATA,
                            FILE_NON_DIRECTORY_FILE);
    if (Status != STATUS_OBJECT_NAME_NOT_FOUND &&
        Status != STATUS_OBJECT_PATH_NOT_FOUND)
        return FALSE;  /* file exists (allowed or denied) or some other error */

    /* The file does not exist: a new create. ParentDir is volume-relative, so the
     * parent must be probed as the full Volume + ParentDir path. Sum in ULONG so
     * the two lengths cannot wrap a USHORT. */
    if (NameInfo->Volume.Length == 0 || NameInfo->ParentDir.Length == 0)
        return FALSE;
    Total = (ULONG)NameInfo->Volume.Length + NameInfo->ParentDir.Length;
    if (Total > UNICODE_STRING_MAX_BYTES)
        return FALSE;
    Parent.Buffer = ExAllocatePoolWithTag(PagedPool, Total, LUAFV_POOL_TAG);
    if (Parent.Buffer == NULL)
        return FALSE;
    Parent.Length = 0;
    Parent.MaximumLength = (USHORT)Total;
    RtlAppendUnicodeStringToString(&Parent, &NameInfo->Volume);
    RtlAppendUnicodeStringToString(&Parent, &NameInfo->ParentDir);
    /* Strip a trailing separator only when the parent is more than the volume
     * root: a root-level new file has ParentDir "\", and the bare volume device
     * name must keep its "\" to open as the root directory. */
    if (Parent.Length > NameInfo->Volume.Length + sizeof(WCHAR) &&
        Parent.Buffer[Parent.Length / sizeof(WCHAR) - 1] == L'\\')
        Parent.Length -= sizeof(WCHAR);

    Status = LuafvProbeOpen(Instance, &Parent, FILE_ADD_FILE, FILE_DIRECTORY_FILE);
    ExFreePoolWithTag(Parent.Buffer, LUAFV_POOL_TAG);
    if (Status == STATUS_ACCESS_DENIED)
        return TRUE;
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return LuafvStoreParentExists(Instance, StorePath);
    return FALSE;
}

/* A disposition that creates the file when it is absent, so the redirected
 * create can itself populate the store. Open/overwrite of an existing file needs
 * a copy-on-write first and is handled in a later commit. */
static
BOOLEAN
LuafvDispositionCreates(
    _In_ PFLT_CALLBACK_DATA Data)
{
    ULONG Disposition = (Data->Iopb->Parameters.Create.Options >> 24) & 0xFF;

    return (Disposition == FILE_CREATE ||
            Disposition == FILE_OPEN_IF ||
            Disposition == FILE_OVERWRITE_IF ||
            Disposition == FILE_SUPERSEDE);
}

/* Create the store directory tree up to the file's parent, in the caller's
 * context, so the redirected create lands in the per-user store. The walk opens
 * the volume root by its device name and then each component RELATIVE to its
 * parent handle, so no full path is re-parsed between the per-level reparse
 * checks: a component that is a reparse point (a planted junction aimed outside
 * the store) stops the walk and fails the redirect rather than being traversed.
 * Existing levels (the profile) just open. Returns the first failure status. */
static
NTSTATUS
LuafvCreateStoreTree(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING Volume,
    _In_ PCUNICODE_STRING StorePath,
    _Out_opt_ PHANDLE FinalDir)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    HANDLE Parent = NULL;
    HANDLE Child;
    PFILE_OBJECT ChildObj;
    UNICODE_STRING Component;
    UNICODE_STRING VolumeRoot;
    NTSTATUS Status;
    ULONG Returned;
    USHORT Chars = StorePath->Length / sizeof(WCHAR);
    USHORT VolChars = Volume->Length / sizeof(WCHAR);
    USHORT LastSep = 0;
    USHORT i, SegStart;

    /* When requested, the final directory handle is returned open so the caller
     * can create the store file relative to it (no re-parse of the full path). */
    if (FinalDir != NULL)
        *FinalDir = NULL;

    for (i = 0; i < Chars; i++)
    {
        if (StorePath->Buffer[i] == L'\\')
            LastSep = i;
    }
    /* The store path must extend past the volume root for there to be a tree,
     * and the separator between the device name and the profile tail must be the
     * character at VolChars (it anchors both the root open and the walk). */
    if (VolChars == 0 || VolChars >= Chars || LastSep <= VolChars ||
        StorePath->Buffer[VolChars] != L'\\')
        return STATUS_OBJECT_PATH_INVALID;

    /* Open the volume ROOT directory (device name + the trailing separator the
     * store path carries); the bare device name is a volume object, not a dir. */
    VolumeRoot.Buffer = StorePath->Buffer;
    VolumeRoot.Length = VolumeRoot.MaximumLength = (USHORT)((VolChars + 1) * sizeof(WCHAR));
    InitializeObjectAttributes(&ObjAttr, &VolumeRoot,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Parent, NULL,
                             FILE_LIST_DIRECTORY | FILE_TRAVERSE, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Create each component between the volume root and the final component. */
    i = VolChars;
    while (i < LastSep)
    {
        while (i < LastSep && StorePath->Buffer[i] == L'\\')
            i++;
        SegStart = i;
        while (i < LastSep && StorePath->Buffer[i] != L'\\')
            i++;
        if (i == SegStart)
            break;

        Component.Buffer = &StorePath->Buffer[SegStart];
        Component.Length = Component.MaximumLength = (USHORT)((i - SegStart) * sizeof(WCHAR));

        InitializeObjectAttributes(&ObjAttr, &Component,
                                   OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                                   Parent, NULL);
        Child = NULL;
        ChildObj = NULL;
        Status = FltCreateFileEx(gLuafvFilter, Instance, &Child, &ChildObj,
                                 FILE_LIST_DIRECTORY | FILE_TRAVERSE, &ObjAttr, &Iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 FILE_OPEN_IF,
                                 FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
        FltClose(Parent);
        if (!NT_SUCCESS(Status))
            return Status;  /* a level could not be created in the caller's store */

        /* Fail closed: a failed query or a reparse-point level stops the walk, so
         * a planted junction is never descended (query below our instance). */
        Status = FltQueryInformationFile(Instance, ChildObj, &TagInfo, sizeof(TagInfo),
                                         FileAttributeTagInformation, &Returned);
        ObDereferenceObject(ChildObj);
        if (!NT_SUCCESS(Status))
        {
            FltClose(Child);
            return Status;
        }
        if (TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        {
            FltClose(Child);
            return STATUS_REPARSE_POINT_ENCOUNTERED;
        }

        Parent = Child;
    }

    if (FinalDir != NULL)
        *FinalDir = Parent;  /* caller closes it after the relative create */
    else
        FltClose(Parent);
    return STATUS_SUCCESS;
}

/* Whether the create targets a named (non-default) data stream. Such a write is
 * left on the real file: shadowing only the stream would leave the base data
 * empty in the store and later read back as empty. */
static
BOOLEAN
LuafvIsNamedStream(
    _In_ PFLT_FILE_NAME_INFORMATION NameInfo)
{
    PCUNICODE_STRING Stream = &NameInfo->Stream;

    return (Stream->Length >= 2 * sizeof(WCHAR) &&
            Stream->Buffer[0] == L':' &&
            Stream->Buffer[1] != L':');
}

/* A disposition that opens or replaces an existing file, so a denied write to it
 * needs a copy-on-write rather than a fresh store file. */
static
BOOLEAN
LuafvDispositionOpensExisting(
    _In_ PFLT_CALLBACK_DATA Data)
{
    ULONG Disposition = (Data->Iopb->Parameters.Create.Options >> 24) & 0xFF;

    return (Disposition == FILE_OPEN ||
            Disposition == FILE_OPEN_IF ||
            Disposition == FILE_OVERWRITE ||
            Disposition == FILE_OVERWRITE_IF ||
            Disposition == FILE_SUPERSEDE);
}

/* Whether the caller's requested write to an existing real file is denied, so a
 * modify must copy-on-write into the store. The decision is SeAccessCheck on the
 * real file's security descriptor against the create's own AccessState, with no
 * write open, so no oplock or sharing side effect. FALSE if the file is absent,
 * its descriptor cannot be read, or the write is actually granted. */
static
BOOLEAN
LuafvExistingWriteDenied(
    _In_ PFLT_INSTANCE Instance,
    _In_ PFLT_CALLBACK_DATA Data,
    _In_ PFLT_FILE_NAME_INFORMATION NameInfo)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle = NULL;
    NTSTATUS Status, AccessStatus = STATUS_SUCCESS;
    PSECURITY_DESCRIPTOR Sd = NULL;
    ULONG SdLen = 0;
    PACCESS_STATE AccessState;
    ACCESS_MASK WriteBits, Granted = 0;
    ULONG Disposition;
    BOOLEAN Checked = FALSE;

    if (Data->Iopb->Parameters.Create.SecurityContext == NULL ||
        Data->Iopb->Parameters.Create.SecurityContext->AccessState == NULL)
        return FALSE;
    AccessState = Data->Iopb->Parameters.Create.SecurityContext->AccessState;

    /* The concrete content write the create wants; only a data modify is
     * virtualized. Delete and permission changes are intentionally excluded, so a
     * delete/rename of a protected file falls through to the real file-system
     * denial rather than being copied into the store. */
    WriteBits = Data->Iopb->Parameters.Create.SecurityContext->DesiredAccess &
                (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES);
    if (Data->Iopb->Parameters.Create.SecurityContext->DesiredAccess &
        (GENERIC_WRITE | GENERIC_ALL))
        WriteBits |= FILE_WRITE_DATA;
    Disposition = (Data->Iopb->Parameters.Create.Options >> 24) & 0xFF;
    if (Disposition == FILE_OVERWRITE || Disposition == FILE_OVERWRITE_IF ||
        Disposition == FILE_SUPERSEDE)
        WriteBits |= FILE_WRITE_DATA;
    if (WriteBits == 0)
        return FALSE;

    /* Read the descriptor in the caller's context; if the file is not there or
     * unreadable there is nothing to copy. */
    InitializeObjectAttributes(&ObjAttr, &NameInfo->Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, NULL,
                             READ_CONTROL | FILE_READ_ATTRIBUTES, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = ZwQuerySecurityObject(Handle,
                                   OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                   DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                   NULL, 0, &SdLen);
    if (Status == STATUS_BUFFER_TOO_SMALL && SdLen > 0)
    {
        Sd = ExAllocatePoolWithTag(PagedPool, SdLen, LUAFV_POOL_TAG);
        if (Sd != NULL)
        {
            Status = ZwQuerySecurityObject(Handle,
                                           OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                                           DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION,
                                           Sd, SdLen, &SdLen);
            if (NT_SUCCESS(Status))
            {
                SeLockSubjectContext(&AccessState->SubjectSecurityContext);
                SeAccessCheck(Sd, &AccessState->SubjectSecurityContext, TRUE, WriteBits,
                              0, NULL, IoGetFileObjectGenericMapping(), UserMode,
                              &Granted, &AccessStatus);
                SeUnlockSubjectContext(&AccessState->SubjectSecurityContext);
                Checked = TRUE;
            }
            ExFreePoolWithTag(Sd, LUAFV_POOL_TAG);
        }
    }

    FltClose(Handle);
    return Checked && (AccessStatus == STATUS_ACCESS_DENIED);
}

/* Open a copy-on-write source in the caller's context, honouring its share mode:
 * a source another process holds without sharing cannot be copied, so the write
 * that needed the copy is denied and nothing reaches the store. */
static
NTSTATUS
LuafvOpenCowSource(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING Name,
    _In_ ACCESS_MASK DesiredAccess,
    _Outptr_ PHANDLE Handle,
    _Outptr_ PFILE_OBJECT *FileObject)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    *Handle = NULL;
    *FileObject = NULL;

    InitializeObjectAttributes(&ObjAttr, (PUNICODE_STRING)Name,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, Handle, FileObject,
                             DesiredAccess | SYNCHRONIZE, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                             FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    /* A source held without sharing denies the copy as access denied, as Windows reports it */
    if (Status == STATUS_SHARING_VIOLATION)
        Status = STATUS_ACCESS_DENIED;
    return Status;
}

/* Carry the source EAs onto the copy. Returns STATUS_ACCESS_DENIED when the
 * caller cannot read them (deny the copy, never silently strip); else SUCCESS. */
static
NTSTATUS
LuafvCopyEas(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING SourceName,
    _In_ HANDLE Dest)
{
    IO_STATUS_BLOCK Iosb;
    FILE_EA_INFORMATION EaInfo;
    HANDLE Source = NULL;
    PFILE_OBJECT SourceObj = NULL;
    PVOID InBuf = NULL, OutBuf = NULL;
    NTSTATUS Status;
    ULONG Returned, Cap, InLen, InOff, OutLen, OutEnd;
    PFILE_FULL_EA_INFORMATION PrevOut = NULL;

    /* Open the source for FILE_READ_EA in the caller's context: a kernel-mode
     * ZwQueryEaFile does not re-check the handle, so without this a caller that
     * lacks read-EA on the real file would get its EAs copied into the store.
     * READ_ATTRIBUTES only lets file systems that reject a read-EA-only open accept it. */
    Status = LuafvOpenCowSource(Instance, SourceName, FILE_READ_EA | FILE_READ_ATTRIBUTES,
                                &Source, &SourceObj);
    if (!NT_SUCCESS(Status))
        return Status;  /* ACCESS_DENIED here = no read-EA right: deny the copy */

    /* Query regardless of the EA-size hint (it reads as zero on some file systems
     * even when EAs exist); size from it when present, with slack + one retry. */
    Status = FltQueryInformationFile(Instance, SourceObj, &EaInfo, sizeof(EaInfo),
                                     FileEaInformation, &Returned);
    Cap = (NT_SUCCESS(Status) && EaInfo.EaSize > 0) ? EaInfo.EaSize + 0x1000 : 0x1000;
    if (Cap > 0x10000)
        Cap = 0x10000;
    InBuf = ExAllocatePoolWithTag(PagedPool, Cap, LUAFV_POOL_TAG);
    if (InBuf == NULL)
        goto Cleanup;
    Status = ZwQueryEaFile(Source, &Iosb, InBuf, Cap, FALSE, NULL, 0, NULL, TRUE);
    if (Status == STATUS_BUFFER_OVERFLOW && Cap < 0x10000)
    {
        ExFreePoolWithTag(InBuf, LUAFV_POOL_TAG);
        Cap = 0x10000;
        InBuf = ExAllocatePoolWithTag(PagedPool, Cap, LUAFV_POOL_TAG);
        if (InBuf == NULL)
            goto Cleanup;
        Status = ZwQueryEaFile(Source, &Iosb, InBuf, Cap, FALSE, NULL, 0, NULL, TRUE);
    }
    if (!NT_SUCCESS(Status) || Iosb.Information == 0)
        goto Cleanup;
    InLen = (ULONG)Iosb.Information;

    /* Rebuild the list without any $KERNEL.* entry: a kernel-mode set would write
     * kernel-trusted EA state onto the user-writable copy. Bounds-check as we go. */
    OutBuf = ExAllocatePoolWithTag(PagedPool, InLen, LUAFV_POOL_TAG);
    if (OutBuf == NULL)
        goto Cleanup;
    RtlZeroMemory(OutBuf, InLen);

    InOff = 0;
    OutLen = 0;
    OutEnd = 0;
    for (;;)
    {
        PFILE_FULL_EA_INFORMATION Ea;
        ULONG EntryLen, Next;
        BOOLEAN IsKernel;

        if (InOff + FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) > InLen)
            break;
        Ea = (PFILE_FULL_EA_INFORMATION)((PUCHAR)InBuf + InOff);
        EntryLen = FIELD_OFFSET(FILE_FULL_EA_INFORMATION, EaName) +
                   Ea->EaNameLength + 1 + Ea->EaValueLength;
        if (InOff + EntryLen > InLen)
            break;
        Next = Ea->NextEntryOffset;

        IsKernel = (Ea->EaNameLength >= 8 &&
                    _strnicmp(Ea->EaName, "$KERNEL.", 8) == 0);
        if (!IsKernel)
        {
            PFILE_FULL_EA_INFORMATION Out;
            if (OutLen + EntryLen > InLen)
                break;  /* never write past OutBuf (guards an unaligned source) */
            Out = (PFILE_FULL_EA_INFORMATION)((PUCHAR)OutBuf + OutLen);
            RtlCopyMemory(Out, Ea, EntryLen);
            Out->NextEntryOffset = 0;
            if (PrevOut != NULL)
                PrevOut->NextEntryOffset = (ULONG)((PUCHAR)Out - (PUCHAR)PrevOut);
            PrevOut = Out;
            OutEnd = OutLen + EntryLen;       /* unpadded end of the last kept entry */
            OutLen += (EntryLen + 3) & ~3u;   /* 4-byte aligned start of the next */
        }

        if (Next == 0 || Next < EntryLen || InOff + Next > InLen)
            break;
        InOff += Next;
    }

    /* Set only up to the last entry's real end: the trailing 4-byte padding is
     * not part of the list and must not be read by NtSetEaFile. */
    if (PrevOut != NULL)
        (VOID)ZwSetEaFile(Dest, &Iosb, OutBuf, OutEnd);

Cleanup:
    if (OutBuf != NULL)
        ExFreePoolWithTag(OutBuf, LUAFV_POOL_TAG);
    if (InBuf != NULL)
        ExFreePoolWithTag(InBuf, LUAFV_POOL_TAG);
    if (SourceObj != NULL)
        ObDereferenceObject(SourceObj);
    if (Source != NULL)
        FltClose(Source);
    /* The source EAs were readable: the EA set above is best effort. */
    return STATUS_SUCCESS;
}

/* Copy the real file into a freshly created store copy, reading the source with
 * the caller's rights only and building the store tree with the same no-reparse
 * walk. A partial copy is removed so a later open never reads truncated data. */
static
NTSTATUS
LuafvCopyToStore(
    _In_ PFLT_INSTANCE Instance,
    _In_ PFLT_CALLBACK_DATA Data,
    _In_ PFLT_FILE_NAME_INFORMATION NameInfo,
    _In_ PCUNICODE_STRING Volume,
    _In_ PCUNICODE_STRING StorePath)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Source = NULL, Dest = NULL, FinalDir = NULL;
    PFILE_OBJECT SourceObj = NULL, DestObj = NULL;
    UNICODE_STRING Final;
    NTSTATUS Status;
    PVOID Buffer = NULL;
    LARGE_INTEGER Offset;
    ULONG Got;
    USHORT k, LastSep = 0;
    USHORT Chars = StorePath->Length / sizeof(WCHAR);
    ULONG Disposition = (Data->Iopb->Parameters.Create.Options >> 24) & 0xFF;
    /* Only open/open-if keep the existing content; overwrite and supersede
     * truncate it, so the store copy can start empty and skip the read-copy. */
    BOOLEAN CopyContents = (Disposition == FILE_OPEN || Disposition == FILE_OPEN_IF);

    /* Opened for every disposition: a truncating write needs no data, but a source
     * another process holds without sharing must still refuse the copy. */
    Status = LuafvOpenCowSource(Instance, &NameInfo->Name, FILE_READ_DATA,
                                &Source, &SourceObj);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = LuafvCreateStoreTree(Instance, Volume, StorePath, &FinalDir);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* Create the store copy fresh, relative to the walk's final directory handle
     * so the create itself re-parses no path. If another writer created it first,
     * use it only once it is a real (non-reparse) store file; otherwise keep the
     * real result rather than reparse to a planted entry. */
    for (k = 0; k < Chars; k++)
    {
        if (StorePath->Buffer[k] == L'\\')
            LastSep = k;
    }
    Final.Buffer = &StorePath->Buffer[LastSep + 1];
    Final.Length = Final.MaximumLength = (USHORT)((Chars - (LastSep + 1)) * sizeof(WCHAR));
    InitializeObjectAttributes(&ObjAttr, &Final,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               FinalDir, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Dest, &DestObj,
                             FILE_WRITE_DATA | FILE_WRITE_EA | DELETE | SYNCHRONIZE, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                             FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (Status == STATUS_OBJECT_NAME_COLLISION)
    {
        Status = LuafvStoreExists(Instance, StorePath) ? STATUS_SUCCESS
                                                       : STATUS_OBJECT_NAME_COLLISION;
        goto Done;
    }
    if (!NT_SUCCESS(Status))
        goto Done;

    if (CopyContents)
    {
        Buffer = ExAllocatePoolWithTag(PagedPool, LUAFV_COPY_CHUNK, LUAFV_POOL_TAG);
        if (Buffer == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Done;
        }

        Offset.QuadPart = 0;
        for (;;)
        {
            Got = 0;
            Status = FltReadFile(Instance, SourceObj, &Offset, LUAFV_COPY_CHUNK, Buffer,
                                 FLTFL_IO_OPERATION_DO_NOT_UPDATE_BYTE_OFFSET, &Got, NULL, NULL);
            if (Status == STATUS_END_OF_FILE)
            {
                Status = STATUS_SUCCESS;
                break;
            }
            if (!NT_SUCCESS(Status) || Got == 0)
                break;
            Status = FltWriteFile(Instance, DestObj, &Offset, Got, Buffer,
                                  FLTFL_IO_OPERATION_DO_NOT_UPDATE_BYTE_OFFSET, NULL, NULL, NULL);
            if (!NT_SUCCESS(Status))
                break;
            Offset.QuadPart += Got;
        }

        if (NT_SUCCESS(Status))
        {
            FILE_BASIC_INFORMATION Basic;
            ULONG BasicLen;

            /* Carry the source extended attributes first: setting EAs updates the
             * change/write time, so it must precede the timestamp carry-over. */
            Status = LuafvCopyEas(Instance, &NameInfo->Name, Dest);
            if (Status == STATUS_ACCESS_DENIED)
                goto Done;
            Status = STATUS_SUCCESS;

            /* Carry the original timestamps and attributes (best effort). Never
             * carry the read-only bit: a read-only copy would block the write. */
            if (NT_SUCCESS(FltQueryInformationFile(Instance, SourceObj, &Basic,
                                                   sizeof(Basic), FileBasicInformation,
                                                   &BasicLen)))
            {
                Basic.FileAttributes &= ~FILE_ATTRIBUTE_READONLY;
                if (Basic.FileAttributes == 0)
                    Basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
                (VOID)FltSetInformationFile(Instance, DestObj, &Basic, sizeof(Basic),
                                            FileBasicInformation);
            }
        }
    }

Done:
    if (Buffer != NULL)
        ExFreePoolWithTag(Buffer, LUAFV_POOL_TAG);
    if (DestObj != NULL)
    {
        /* On failure, delete the partial copy through its own handle (exact, no
         * path re-parse) so a later open never reads truncated data. */
        if (!NT_SUCCESS(Status))
        {
            FILE_DISPOSITION_INFORMATION Disp;
            NTSTATUS DelStatus;
            Disp.DeleteFile = TRUE;
            DelStatus = FltSetInformationFile(Instance, DestObj, &Disp, sizeof(Disp),
                                              FileDispositionInformation);
            if (!NT_SUCCESS(DelStatus))
            {
                /* Could not mark the partial copy for delete; truncate it so a
                 * later read-merge never serves half-copied data. */
                FILE_END_OF_FILE_INFORMATION Eof;
                DPRINT1("LUAFV: partial store copy delete failed (0x%08lx)\n", DelStatus);
                Eof.EndOfFile.QuadPart = 0;
                (VOID)FltSetInformationFile(Instance, DestObj, &Eof, sizeof(Eof),
                                            FileEndOfFileInformation);
            }
        }
        ObDereferenceObject(DestObj);
    }
    if (Dest != NULL)
        FltClose(Dest);
    if (SourceObj != NULL)
        ObDereferenceObject(SourceObj);
    if (Source != NULL)
        FltClose(Source);
    if (FinalDir != NULL)
        FltClose(FinalDir);
    return Status;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreCreate(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    PFLT_FILE_NAME_INFORMATION NameInfo = NULL;
    UNICODE_STRING Relative;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(CompletionContext);

    /* A create off the originating thread, by file id, or with no target cannot
     * be stamped here; it falls back to a first-query capture. */
    if (Data->RequestorMode != UserMode || Data->Thread != PsGetCurrentThread())
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    if (Data->Iopb->TargetFileObject == NULL ||
        (Data->Iopb->Parameters.Create.Options & FILE_OPEN_BY_FILE_ID))
    {
        return FLT_PREOP_SUCCESS_NO_CALLBACK;
    }

    /* Copy-on-write redirects only an eligible caller; either way the create
     * falls through to the post-op, which stamps enumeration eligibility. */
    if (!LuafvRequestorIsVirtualizationEnabled(Data))
        return FLT_PREOP_SUCCESS_WITH_CALLBACK;

    Status = FltGetFileNameInformation(Data,
                                       FLT_FILE_NAME_NORMALIZED |
                                       FLT_FILE_NAME_QUERY_DEFAULT,
                                       &NameInfo);
    if (!NT_SUCCESS(Status))
        return FLT_PREOP_SUCCESS_WITH_CALLBACK;

    FltParseFileNameInformation(NameInfo);

    if (NameInfo->Name.Length > NameInfo->Volume.Length)
    {
        Relative.Buffer = (PWCH)((PUCHAR)NameInfo->Name.Buffer + NameInfo->Volume.Length);
        Relative.Length = NameInfo->Name.Length - NameInfo->Volume.Length;
        Relative.MaximumLength = Relative.Length;

        if (LuafvPathInScope(&Relative) &&
            !LuafvIsExecutableExtension(&NameInfo->FinalComponent))
        {
            BOOLEAN WriteIntent = LuafvCreateHasWriteIntent(Data);
            BOOLEAN NamedStream = LuafvIsNamedStream(NameInfo);
            SECURITY_SUBJECT_CONTEXT Subject;
            PTOKEN_USER UserInfo = NULL;
            UNICODE_STRING StorePath;

            /* Capture the caller SID under the token lock, then release it and do
             * the registry work and store resolution without holding the lock. */
            SeCaptureSubjectContext(&Subject);
            SeLockSubjectContext(&Subject);
            Status = SeQueryInformationToken(SeQuerySubjectContextToken(&Subject),
                                             TokenUser, (PVOID *)&UserInfo);
            SeUnlockSubjectContext(&Subject);
            SeReleaseSubjectContext(&Subject);

            if (NT_SUCCESS(Status))
            {
                Status = LuafvBuildStorePath(&NameInfo->Volume, UserInfo->User.Sid,
                                             &Relative, &StorePath);
                ExFreePool(UserInfo);
                if (NT_SUCCESS(Status) && StorePath.Buffer != NULL)
                {
                    FLT_PREOP_CALLBACK_STATUS Callback = FLT_PREOP_SUCCESS_NO_CALLBACK;

                    /* An existing store copy serves reads and writes alike (the
                     * read merge). Otherwise only a write populates the store: a
                     * new denied file creates the tree, and a denied modify of an
                     * existing file is copied on write. A named-stream create is
                     * left on the real file so its base data is never shadowed
                     * empty. The exists-check and reparse are not atomic (accepted:
                     * the redirected open is the caller's own access-checked
                     * create). */
                    if (LuafvStoreExists(FltObjects->Instance, &StorePath))
                    {
                        Callback = LuafvReparseToStore(Data, &StorePath);
                    }
                    else if (WriteIntent && !NamedStream &&
                             LuafvDispositionCreates(Data) &&
                             LuafvNewFileWriteDenied(FltObjects->Instance, NameInfo, &StorePath))
                    {
                        if (NT_SUCCESS(LuafvCreateStoreTree(FltObjects->Instance,
                                                            &NameInfo->Volume, &StorePath, NULL)))
                        {
                            Callback = LuafvReparseToStore(Data, &StorePath);
                        }
                    }
                    else if (WriteIntent && !NamedStream &&
                             LuafvDispositionOpensExisting(Data) &&
                             LuafvExistingWriteDenied(FltObjects->Instance, Data, NameInfo))
                    {
                        if (NT_SUCCESS(LuafvCopyToStore(FltObjects->Instance, Data, NameInfo,
                                                        &NameInfo->Volume, &StorePath)))
                        {
                            Callback = LuafvReparseToStore(Data, &StorePath);
                        }
                    }

                    ExFreePoolWithTag(StorePath.Buffer, LUAFV_POOL_TAG);

                    if (Callback == FLT_PREOP_COMPLETE)
                    {
                        FltReleaseFileNameInformation(NameInfo);
                        return FLT_PREOP_COMPLETE;
                    }
                }
            }
        }
    }

    FltReleaseFileNameInformation(NameInfo);
    return FLT_PREOP_SUCCESS_WITH_CALLBACK;
}

/* Capture this handle's enumeration eligibility once, under the opening token,
 * so a later query on a reverted context cannot change the merge decision. */
static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
LuafvPostCreate(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    PLUAFV_DIRENUM_CONTEXT Ctx = NULL;
    PLUAFV_DIRENUM_CONTEXT NewCtx = NULL;
    PFLT_FILE_NAME_INFORMATION NameInfo = NULL;
    UNICODE_STRING Relative;
    BOOLEAN Eligible, IsDir;
    ULONG Options;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(CompletionContext);

    /* Only a fully opened file object is safe to touch: STATUS_REPARSE and other
     * informational success codes leave it unopened, so require STATUS_SUCCESS. */
    if (Flags & FLTFL_POST_OPERATION_DRAINING)
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (Data->IoStatus.Status != STATUS_SUCCESS || FltObjects->FileObject == NULL)
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (Data->RequestorMode != UserMode || Data->Thread != PsGetCurrentThread())
        return FLT_POSTOP_FINISHED_PROCESSING;

    /* Only directory handles enumerate; the open flags say so directly, else
     * FltIsDirectory resolves it (no information query on the hot path). */
    Options = Data->Iopb->Parameters.Create.Options;
    if (Options & FILE_NON_DIRECTORY_FILE)
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (Options & FILE_DIRECTORY_FILE)
        IsDir = TRUE;
    else if (!NT_SUCCESS(FltIsDirectory(FltObjects->FileObject, FltObjects->Instance, &IsDir)))
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (!IsDir)
        return FLT_POSTOP_FINISHED_PROCESSING;

    Status = FltGetFileNameInformation(Data,
                                       FLT_FILE_NAME_NORMALIZED | FLT_FILE_NAME_QUERY_DEFAULT,
                                       &NameInfo);
    if (!NT_SUCCESS(Status))
        return FLT_POSTOP_FINISHED_PROCESSING;
    FltParseFileNameInformation(NameInfo);
    if (NameInfo->Name.Length <= NameInfo->Volume.Length)
    {
        FltReleaseFileNameInformation(NameInfo);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }
    Relative.Buffer = (PWCH)((PUCHAR)NameInfo->Name.Buffer + NameInfo->Volume.Length);
    Relative.Length = Relative.MaximumLength = NameInfo->Name.Length - NameInfo->Volume.Length;
    if (!LuafvPathInScope(&Relative))
    {
        FltReleaseFileNameInformation(NameInfo);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }
    FltReleaseFileNameInformation(NameInfo);

    /* Same helper as the create redirect, so the two views cannot diverge. */
    Eligible = LuafvRequestorIsVirtualizationEnabled(Data);

    Status = FltGetStreamHandleContext(FltObjects->Instance, FltObjects->FileObject,
                                       (PFLT_CONTEXT *)&Ctx);
    if (!NT_SUCCESS(Status))
    {
        Status = FltAllocateContext(gLuafvFilter, FLT_STREAMHANDLE_CONTEXT,
                                    sizeof(LUAFV_DIRENUM_CONTEXT), PagedPool,
                                    (PFLT_CONTEXT *)&NewCtx);
        if (!NT_SUCCESS(Status))
            return FLT_POSTOP_FINISHED_PROCESSING;
        RtlZeroMemory(NewCtx, sizeof(LUAFV_DIRENUM_CONTEXT));
        FltInitializePushLock(&NewCtx->Lock);
        Status = FltSetStreamHandleContext(FltObjects->Instance, FltObjects->FileObject,
                                           FLT_SET_CONTEXT_KEEP_IF_EXISTS, NewCtx,
                                           (PFLT_CONTEXT *)&Ctx);
        if (NT_SUCCESS(Status))
            Ctx = NewCtx;
        else if (Status == STATUS_FLT_CONTEXT_ALREADY_DEFINED)
            FltReleaseContext(NewCtx);
        else
        {
            FltReleaseContext(NewCtx);
            return FLT_POSTOP_FINISHED_PROCESSING;
        }
    }

    FltAcquirePushLockExclusive(&Ctx->Lock);
    if (!Ctx->EligDecided)
    {
        Ctx->EligDecided = TRUE;
        Ctx->Eligible = Eligible;
    }
    FltReleasePushLock(&Ctx->Lock);
    FltReleaseContext(Ctx);
    return FLT_POSTOP_FINISHED_PROCESSING;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreRead(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreWrite(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreSetInformation(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

/* Extract the file name from a directory-enumeration entry for the supported
 * information classes. Returns FALSE for a class we do not merge. */
static
BOOLEAN
LuafvDirEntryFileName(
    _In_ FILE_INFORMATION_CLASS InfoClass,
    _In_ PVOID Entry,
    _Out_ PUNICODE_STRING Name)
{
    PWCH Buffer;
    ULONG Length;

    switch (InfoClass)
    {
    case FileDirectoryInformation:
        Buffer = ((PFILE_DIRECTORY_INFORMATION)Entry)->FileName;
        Length = ((PFILE_DIRECTORY_INFORMATION)Entry)->FileNameLength;
        break;
    case FileFullDirectoryInformation:
        Buffer = ((PFILE_FULL_DIR_INFORMATION)Entry)->FileName;
        Length = ((PFILE_FULL_DIR_INFORMATION)Entry)->FileNameLength;
        break;
    case FileBothDirectoryInformation:
        Buffer = ((PFILE_BOTH_DIR_INFORMATION)Entry)->FileName;
        Length = ((PFILE_BOTH_DIR_INFORMATION)Entry)->FileNameLength;
        break;
    case FileIdBothDirectoryInformation:
        Buffer = ((PFILE_ID_BOTH_DIR_INFORMATION)Entry)->FileName;
        Length = ((PFILE_ID_BOTH_DIR_INFORMATION)Entry)->FileNameLength;
        break;
    case FileIdFullDirectoryInformation:
        Buffer = ((PFILE_ID_FULL_DIR_INFORMATION)Entry)->FileName;
        Length = ((PFILE_ID_FULL_DIR_INFORMATION)Entry)->FileNameLength;
        break;
    case FileNamesInformation:
        Buffer = ((PFILE_NAMES_INFORMATION)Entry)->FileName;
        Length = ((PFILE_NAMES_INFORMATION)Entry)->FileNameLength;
        break;
    default:
        return FALSE;
    }

    if (Length > MAXUSHORT)
        return FALSE;
    Name->Buffer = Buffer;
    Name->Length = Name->MaximumLength = (USHORT)Length;
    return TRUE;
}

/* Whether a name is already present in the real directory (so a store entry of
 * the same name is a duplicate and must not be injected). "." and ".." count as
 * present. Fails closed: an unverifiable name is treated as present (skipped). */
static
BOOLEAN
LuafvRealHasEntry(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING RealDir,
    _In_ PCUNICODE_STRING Name)
{
    static CONST UNICODE_STRING Sep = RTL_CONSTANT_STRING(L"\\");
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING Full;
    HANDLE Handle = NULL;
    NTSTATUS Status;
    ULONG Total;

    if ((Name->Length == sizeof(WCHAR) && Name->Buffer[0] == L'.') ||
        (Name->Length == 2 * sizeof(WCHAR) && Name->Buffer[0] == L'.' &&
         Name->Buffer[1] == L'.'))
        return TRUE;

    Total = (ULONG)RealDir->Length + sizeof(WCHAR) + Name->Length;
    if (Total > UNICODE_STRING_MAX_BYTES)
        return TRUE;
    Full.Buffer = ExAllocatePoolWithTag(PagedPool, Total, LUAFV_POOL_TAG);
    if (Full.Buffer == NULL)
        return TRUE;
    Full.Length = 0;
    Full.MaximumLength = (USHORT)Total;
    RtlAppendUnicodeStringToString(&Full, RealDir);
    RtlAppendUnicodeStringToString(&Full, (PCUNICODE_STRING)&Sep);
    RtlAppendUnicodeStringToString(&Full, (PCUNICODE_STRING)Name);

    InitializeObjectAttributes(&ObjAttr, &Full,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, NULL,
                             FILE_READ_ATTRIBUTES, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN, FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (NT_SUCCESS(Status))
        FltClose(Handle);
    ExFreePoolWithTag(Full.Buffer, LUAFV_POOL_TAG);

    /* Anything but an explicit not-found means the name is already there. */
    return (Status != STATUS_OBJECT_NAME_NOT_FOUND &&
            Status != STATUS_OBJECT_PATH_NOT_FOUND);
}

/* Replace the captured search pattern (first query and every restart). */
static
VOID
LuafvCapturePattern(
    _Inout_ PLUAFV_DIRENUM_CONTEXT Ctx,
    _In_opt_ PUNICODE_STRING Src)
{
    if (Ctx->Pattern.Buffer != NULL)
    {
        ExFreePoolWithTag(Ctx->Pattern.Buffer, LUAFV_POOL_TAG);
        Ctx->Pattern.Buffer = NULL;
        Ctx->Pattern.Length = Ctx->Pattern.MaximumLength = 0;
    }
    if (Src == NULL || Src->Length == 0 || Src->Length > 512 * sizeof(WCHAR))
        return;
    Ctx->Pattern.Buffer = ExAllocatePoolWithTag(PagedPool, Src->Length, LUAFV_POOL_TAG);
    if (Ctx->Pattern.Buffer == NULL)
        return;
    RtlCopyMemory(Ctx->Pattern.Buffer, Src->Buffer, Src->Length);
    Ctx->Pattern.Length = Ctx->Pattern.MaximumLength = Src->Length;
}

/* The directory-entry information classes whose file name we can read and merge. */
static
BOOLEAN
LuafvDirClassSupported(
    _In_ FILE_INFORMATION_CLASS InfoClass)
{
    switch (InfoClass)
    {
    case FileDirectoryInformation:
    case FileFullDirectoryInformation:
    case FileBothDirectoryInformation:
    case FileIdBothDirectoryInformation:
    case FileIdFullDirectoryInformation:
    case FileNamesInformation:
        return TRUE;
    default:
        return FALSE;
    }
}

/* Decide once per handle whether its enumeration merges: the directory must be
 * in scope and a non-reparse store directory for it must exist. On success the
 * context owns the store directory handle and the store/real paths. The caller
 * has already confirmed the token is eligible. */
static
VOID
LuafvDirEnumDecide(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Inout_ PLUAFV_DIRENUM_CONTEXT Ctx)
{
    PFLT_FILE_NAME_INFORMATION NameInfo = NULL;
    SECURITY_SUBJECT_CONTEXT Subject;
    PTOKEN_USER UserInfo = NULL;
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    FILE_ATTRIBUTE_TAG_INFORMATION TagInfo;
    UNICODE_STRING Relative, StorePath = { 0, 0, NULL }, RealDir = { 0, 0, NULL };
    HANDLE DirHandle = NULL;
    PFILE_OBJECT DirObj = NULL;
    NTSTATUS Status;
    ULONG Total, Returned;

    Status = FltGetFileNameInformation(Data,
                                       FLT_FILE_NAME_NORMALIZED | FLT_FILE_NAME_QUERY_DEFAULT,
                                       &NameInfo);
    if (!NT_SUCCESS(Status))
        return;
    FltParseFileNameInformation(NameInfo);

    if (NameInfo->Name.Length <= NameInfo->Volume.Length)
        goto Cleanup;
    Relative.Buffer = (PWCH)((PUCHAR)NameInfo->Name.Buffer + NameInfo->Volume.Length);
    Relative.Length = Relative.MaximumLength = NameInfo->Name.Length - NameInfo->Volume.Length;

    if (!LuafvPathInScope(&Relative))
        goto Cleanup;

    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);
    Status = SeQueryInformationToken(SeQuerySubjectContextToken(&Subject),
                                     TokenUser, (PVOID *)&UserInfo);
    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Status = LuafvBuildStorePath(&NameInfo->Volume, UserInfo->User.Sid, &Relative, &StorePath);
    ExFreePool(UserInfo);
    if (!NT_SUCCESS(Status) || StorePath.Buffer == NULL)
        goto Cleanup;

    Total = (ULONG)NameInfo->Volume.Length + Relative.Length;
    if (Total == 0 || Total > UNICODE_STRING_MAX_BYTES)
        goto Cleanup;
    RealDir.Buffer = ExAllocatePoolWithTag(PagedPool, Total, LUAFV_POOL_TAG);
    if (RealDir.Buffer == NULL)
        goto Cleanup;
    RealDir.Length = 0;
    RealDir.MaximumLength = (USHORT)Total;
    RtlAppendUnicodeStringToString(&RealDir, &NameInfo->Volume);
    RtlAppendUnicodeStringToString(&RealDir, &Relative);

    /* Open the store directory for synchronous enumeration, in the caller's
     * context; if it is not there or is a reparse point, do not merge. */
    InitializeObjectAttributes(&ObjAttr, &StorePath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, FltObjects->Instance, &DirHandle, &DirObj,
                             FILE_LIST_DIRECTORY | SYNCHRONIZE, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = FltQueryInformationFile(FltObjects->Instance, DirObj, &TagInfo,
                                     sizeof(TagInfo), FileAttributeTagInformation, &Returned);
    if (!NT_SUCCESS(Status) || (TagInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        ObDereferenceObject(DirObj);
        FltClose(DirHandle);
        goto Cleanup;
    }

    /* Commit: the context takes ownership of the handle and both paths. */
    Ctx->StoreDir = DirHandle;
    Ctx->StoreDirObj = DirObj;
    Ctx->StorePath = StorePath;
    Ctx->RealDir = RealDir;
    LuafvCapturePattern(Ctx, Data->Iopb->Parameters.DirectoryControl.QueryDirectory.FileName);
    Ctx->RestartStore = TRUE;
    Ctx->NoMerge = FALSE;
    FltReleaseFileNameInformation(NameInfo);
    return;

Cleanup:
    if (StorePath.Buffer != NULL)
        ExFreePoolWithTag(StorePath.Buffer, LUAFV_POOL_TAG);
    if (RealDir.Buffer != NULL)
        ExFreePoolWithTag(RealDir.Buffer, LUAFV_POOL_TAG);
    FltReleaseFileNameInformation(NameInfo);
}

/* The directory-merge work, at passive level in a safe context: the pre-op made
 * the requester-context decision; this enumerates the store and injects entries. */
static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
LuafvDirMergeSafe(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    PLUAFV_DIRENUM_CONTEXT Ctx = NULL;
    FILE_INFORMATION_CLASS InfoClass;
    UNICODE_STRING Name;
    PUNICODE_STRING PatArg;
    PVOID UserBuffer;
    PVOID Scratch = NULL;
    PMDL Mdl;
    ULONG Length, ScratchLen, Returned;
    NTSTATUS Status;
    BOOLEAN First;

    UNREFERENCED_PARAMETER(CompletionContext);

    if (Flags & FLTFL_POST_OPERATION_DRAINING)
        return FLT_POSTOP_FINISHED_PROCESSING;
    /* The merge opens files and takes paged pool, so it must be passive. If it is
     * entered inline at APC level, leave the real result. */
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return FLT_POSTOP_FINISHED_PROCESSING;

    Status = FltGetStreamHandleContext(FltObjects->Instance, FltObjects->FileObject,
                                       (PFLT_CONTEXT *)&Ctx);
    if (!NT_SUCCESS(Status))
        return FLT_POSTOP_FINISHED_PROCESSING;

    FltAcquirePushLockExclusive(&Ctx->Lock);

    InfoClass = Data->Iopb->Parameters.DirectoryControl.QueryDirectory.FileInformationClass;
    if (Ctx->NoMerge || !LuafvDirClassSupported(InfoClass))
    {
        FltReleasePushLock(&Ctx->Lock);
        FltReleaseContext(Ctx);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }

    if (!Ctx->StorePhase)
    {
        /* The real side is finished for this pattern once it reports no more
         * files, or - for an exact name that has no real match - no such file;
         * both hand off to the store so a store-only name is still found. */
        if (Data->IoStatus.Status == STATUS_NO_MORE_FILES ||
            Data->IoStatus.Status == STATUS_NO_SUCH_FILE)
            Ctx->StorePhase = TRUE;
        else
        {
            FltReleasePushLock(&Ctx->Lock);
            FltReleaseContext(Ctx);
            return FLT_POSTOP_FINISHED_PROCESSING;
        }
    }

    Length = Data->Iopb->Parameters.DirectoryControl.QueryDirectory.Length;
    Mdl = Data->Iopb->Parameters.DirectoryControl.QueryDirectory.MdlAddress;
    if (Mdl != NULL)
        UserBuffer = MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
    else if (Data->Thread == PsGetCurrentThread())
        UserBuffer = Data->Iopb->Parameters.DirectoryControl.QueryDirectory.DirectoryBuffer;
    else
        UserBuffer = NULL;  /* deferred off the requester thread with no MDL */
    if (UserBuffer == NULL || Length < sizeof(FILE_NAMES_INFORMATION))
    {
        FltReleasePushLock(&Ctx->Lock);
        FltReleaseContext(Ctx);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }

    /* A held-over entry is formatted in the class of the query that produced it;
     * if the caller switched class, drop it and query the store fresh. */
    if (Ctx->Pending != NULL && Ctx->PendingClass != InfoClass)
    {
        ExFreePoolWithTag(Ctx->Pending, LUAFV_POOL_TAG);
        Ctx->Pending = NULL;
        Ctx->PendingLen = 0;
    }

    /* A store entry held over from a previous call (it did not fit then): return
     * it now if it fits, else report the overflow again. */
    if (Ctx->Pending != NULL)
    {
        if (Ctx->PendingLen <= Length)
        {
            _SEH2_TRY
            {
                RtlCopyMemory(UserBuffer, Ctx->Pending, Ctx->PendingLen);
                Data->IoStatus.Status = STATUS_SUCCESS;
                Data->IoStatus.Information = Ctx->PendingLen;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
            }
            _SEH2_END;
            ExFreePoolWithTag(Ctx->Pending, LUAFV_POOL_TAG);
            Ctx->Pending = NULL;
            Ctx->PendingLen = 0;
        }
        else
        {
            /* No partial entry: never report more bytes than the buffer holds. */
            Data->IoStatus.Status = STATUS_BUFFER_OVERFLOW;
            Data->IoStatus.Information = 0;
        }
        FltReleasePushLock(&Ctx->Lock);
        FltReleaseContext(Ctx);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }

    /* Query into a buffer big enough for one whole entry, so an entry larger than
     * the caller buffer is captured (and reported as an overflow) rather than
     * silently ending the listing. */
    ScratchLen = (Length >= LUAFV_DIR_ENTRY_MAX) ? Length : LUAFV_DIR_ENTRY_MAX;
    Scratch = ExAllocatePoolWithTag(PagedPool, ScratchLen, LUAFV_POOL_TAG);
    if (Scratch == NULL)
    {
        FltReleasePushLock(&Ctx->Lock);
        FltReleaseContext(Ctx);
        return FLT_POSTOP_FINISHED_PROCESSING;
    }

    First = Ctx->RestartStore;  /* is this the first store query of the scan? */
    for (;;)
    {
        /* The search pattern is applied on the restart (first) store query; the
         * store file object then keeps it for the rest of the scan. */
        PatArg = (Ctx->RestartStore && Ctx->Pattern.Length > 0) ? &Ctx->Pattern : NULL;
        Returned = 0;
        Status = FltQueryDirectoryFile(FltObjects->Instance, Ctx->StoreDirObj, Scratch,
                                       ScratchLen, InfoClass, TRUE, PatArg, Ctx->RestartStore,
                                       &Returned);
        Ctx->RestartStore = FALSE;
        if (!NT_SUCCESS(Status) || Returned == 0)
        {
            /* Store exhausted: end with no-more-files, unless this is the first
             * store query and nothing matched, in which case keep the real
             * status (e.g. no-such-file for an exact-name lookup). */
            if (!First)
            {
                Data->IoStatus.Status = STATUS_NO_MORE_FILES;
                Data->IoStatus.Information = 0;
            }
            break;
        }
        if (!LuafvDirEntryFileName(InfoClass, Scratch, &Name))
            break;  /* unsupported class: leave the real result */
        if (LuafvIsExecutableExtension(&Name))
            continue;  /* never surface a planted store executable in a listing */
        if (LuafvRealHasEntry(FltObjects->Instance, &Ctx->RealDir, &Name))
            continue;  /* already in the real listing: skip */

        *(PULONG)Scratch = 0;  /* single entry: NextEntryOffset = 0 */
        if (Returned <= Length)
        {
            _SEH2_TRY
            {
                RtlCopyMemory(UserBuffer, Scratch, Returned);
                Data->IoStatus.Status = STATUS_SUCCESS;
                Data->IoStatus.Information = Returned;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                /* Leave the real result if the caller buffer cannot be written. */
            }
            _SEH2_END;
        }
        else
        {
            /* The entry does not fit: hold it and report the overflow; the next
             * call returns it. */
            Ctx->Pending = ExAllocatePoolWithTag(PagedPool, Returned, LUAFV_POOL_TAG);
            if (Ctx->Pending != NULL)
            {
                RtlCopyMemory(Ctx->Pending, Scratch, Returned);
                Ctx->PendingLen = Returned;
                Ctx->PendingClass = InfoClass;
                /* No partial entry: never report more bytes than the buffer holds. */
                Data->IoStatus.Status = STATUS_BUFFER_OVERFLOW;
            }
            else
            {
                /* The store cursor already advanced past this entry and it cannot
                 * be held; fail the query rather than silently drop the entry. */
                Data->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            Data->IoStatus.Information = 0;
        }
        break;
    }

    ExFreePoolWithTag(Scratch, LUAFV_POOL_TAG);
    FltReleasePushLock(&Ctx->Lock);
    FltReleaseContext(Ctx);
    return FLT_POSTOP_FINISHED_PROCESSING;
}

/* The file system may complete a directory query at a raised IRQL or on a
 * worker thread. The merge must run at passive level, so run it inline when
 * safe, otherwise defer it; the requester-specific decision was already made in
 * the pre-op, so the deferred context is fine. */
static
FLT_POSTOP_CALLBACK_STATUS
FLTAPI
LuafvPostDirectoryControl(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_opt_ PVOID CompletionContext,
    _In_ FLT_POST_OPERATION_FLAGS Flags)
{
    FLT_POSTOP_CALLBACK_STATUS Ret;

    UNREFERENCED_PARAMETER(CompletionContext);

    if (Flags & FLTFL_POST_OPERATION_DRAINING)
        return FLT_POSTOP_FINISHED_PROCESSING;
    if (Data->Iopb->MinorFunction != IRP_MN_QUERY_DIRECTORY)
        return FLT_POSTOP_FINISHED_PROCESSING;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        return LuafvDirMergeSafe(Data, FltObjects, NULL, Flags);

    /* FltDoCompletionProcessingWhenSafe returns a BOOLEAN; the real post-op
     * status is in Ret. It runs the callback inline below DISPATCH (so the
     * callback itself bails if it is entered at APC level) and queues to a worker
     * at DISPATCH. */
    if (!FltDoCompletionProcessingWhenSafe(Data, FltObjects, NULL, Flags,
                                           LuafvDirMergeSafe, &Ret))
        return FLT_POSTOP_FINISHED_PROCESSING;
    return Ret;
}

/* Pre-operation for a directory query: make the requester-context decision
 * (eligibility, SID, store-dir open) here and cache it for the post-op merge. */
static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreDirectoryControl(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    PLUAFV_DIRENUM_CONTEXT Ctx = NULL;
    PLUAFV_DIRENUM_CONTEXT NewCtx = NULL;
    FILE_INFORMATION_CLASS InfoClass;
    NTSTATUS Status;
    BOOLEAN Merge;

    UNREFERENCED_PARAMETER(CompletionContext);

    if (Data->Iopb->MinorFunction != IRP_MN_QUERY_DIRECTORY)
        return FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (Data->RequestorMode != UserMode || Data->Thread != PsGetCurrentThread())
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    InfoClass = Data->Iopb->Parameters.DirectoryControl.QueryDirectory.FileInformationClass;
    if (!LuafvDirClassSupported(InfoClass))
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    Status = FltGetStreamHandleContext(FltObjects->Instance, FltObjects->FileObject,
                                       (PFLT_CONTEXT *)&Ctx);
    if (!NT_SUCCESS(Status))
    {
        Status = FltAllocateContext(gLuafvFilter, FLT_STREAMHANDLE_CONTEXT,
                                    sizeof(LUAFV_DIRENUM_CONTEXT), PagedPool,
                                    (PFLT_CONTEXT *)&NewCtx);
        if (!NT_SUCCESS(Status))
            return FLT_PREOP_SUCCESS_NO_CALLBACK;
        RtlZeroMemory(NewCtx, sizeof(LUAFV_DIRENUM_CONTEXT));
        FltInitializePushLock(&NewCtx->Lock);
        Status = FltSetStreamHandleContext(FltObjects->Instance, FltObjects->FileObject,
                                           FLT_SET_CONTEXT_KEEP_IF_EXISTS, NewCtx,
                                           (PFLT_CONTEXT *)&Ctx);
        if (NT_SUCCESS(Status))
            Ctx = NewCtx;
        else if (Status == STATUS_FLT_CONTEXT_ALREADY_DEFINED)
            FltReleaseContext(NewCtx);
        else
        {
            FltReleaseContext(NewCtx);
            return FLT_PREOP_SUCCESS_NO_CALLBACK;
        }
    }

    FltAcquirePushLockExclusive(&Ctx->Lock);

    /* Eligibility is sticky per handle (stamped by the create post-op); a
     * handle it could not stamp is captured once here, never re-tested. */
    if (!Ctx->EligDecided)
    {
        Ctx->EligDecided = TRUE;
        Ctx->Eligible = LuafvRequestorIsVirtualizationEnabled(Data);
    }

    if (!Ctx->Decided)
    {
        Ctx->Decided = TRUE;
        Ctx->NoMerge = TRUE;
        if (Ctx->Eligible)
            LuafvDirEnumDecide(Data, FltObjects, Ctx);
    }

    /* A restart re-runs the real scan, so restart the store side, drop any held
     * entry, and re-capture a new search pattern (a NULL keeps the old one). */
    if (Data->Iopb->OperationFlags & SL_RESTART_SCAN)
    {
        Ctx->StorePhase = FALSE;
        Ctx->RestartStore = TRUE;
        if (Ctx->Pending != NULL)
        {
            ExFreePoolWithTag(Ctx->Pending, LUAFV_POOL_TAG);
            Ctx->Pending = NULL;
            Ctx->PendingLen = 0;
        }
        if (Data->Iopb->Parameters.DirectoryControl.QueryDirectory.FileName != NULL)
            LuafvCapturePattern(Ctx, Data->Iopb->Parameters.DirectoryControl.QueryDirectory.FileName);
    }

    Merge = !Ctx->NoMerge;
    FltReleasePushLock(&Ctx->Lock);
    FltReleaseContext(Ctx);

    if (!Merge)
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    /* Lock the caller buffer into an MDL now, so the post-op can write merged
     * entries even when the file system completes the query on a worker thread
     * (where the plain user buffer is not addressable). */
    if (!NT_SUCCESS(FltLockUserBuffer(Data)))
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    return FLT_PREOP_SUCCESS_WITH_CALLBACK;
}

static CONST FLT_OPERATION_REGISTRATION LuafvOperations[] =
{
    { IRP_MJ_CREATE, 0, LuafvPreCreate, LuafvPostCreate },
    { IRP_MJ_READ, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreRead, NULL },
    { IRP_MJ_WRITE, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreWrite, NULL },
    { IRP_MJ_SET_INFORMATION, 0, LuafvPreSetInformation, NULL },
    { IRP_MJ_DIRECTORY_CONTROL, 0, LuafvPreDirectoryControl, LuafvPostDirectoryControl },
    { IRP_MJ_OPERATION_END }
};

static CONST FLT_CONTEXT_REGISTRATION LuafvContexts[] =
{
    { FLT_STREAM_CONTEXT, 0, LuafvStreamContextCleanup, sizeof(LUAFV_STREAM_CONTEXT), LUAFV_POOL_TAG },
    { FLT_STREAMHANDLE_CONTEXT, 0, LuafvDirEnumContextCleanup, sizeof(LUAFV_DIRENUM_CONTEXT), LUAFV_POOL_TAG },
    { FLT_CONTEXT_END }
};

static NTSTATUS FLTAPI LuafvUnload(_In_ FLT_FILTER_UNLOAD_FLAGS Flags);

static CONST FLT_REGISTRATION LuafvRegistration =
{
    sizeof(FLT_REGISTRATION),
    FLT_REGISTRATION_VERSION,
    0,
    LuafvContexts,
    LuafvOperations,
    LuafvUnload,
    LuafvInstanceSetup,
    LuafvInstanceQueryTeardown,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
#if FLT_MGR_LONGHORN
    NULL,
    NULL,
#endif
};

static
NTSTATUS
FLTAPI
LuafvUnload(
    _In_ FLT_FILTER_UNLOAD_FLAGS Flags)
{
    UNREFERENCED_PARAMETER(Flags);

    if (gLuafvFilter != NULL)
    {
        FltUnregisterFilter(gLuafvFilter);
        gLuafvFilter = NULL;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RegistryPath);

    Status = FltRegisterFilter(DriverObject, &LuafvRegistration, &gLuafvFilter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = FltStartFiltering(gLuafvFilter);
    if (!NT_SUCCESS(Status))
    {
        FltUnregisterFilter(gLuafvFilter);
        gLuafvFilter = NULL;
    }
    return Status;
}
