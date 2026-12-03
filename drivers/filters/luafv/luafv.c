/*
 * PROJECT:     LiberNT user-account-control file virtualization filter
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     File virtualization minifilter: for a virtualization-enabled
 *              token, a write denied under a protected root is redirected to
 *              the per-user virtual store and reads merge the store over the
 *              original. This source registers the filter, gates on the caller
 *              token's virtualization-enabled flag, and classifies the path
 *              against the protected roots and the executable-extension
 *              exclusion; the per-user store resolver, write redirection and
 *              read merge land in later commits.
 */

#include "luafv.h"

#define NDEBUG
#include <debug.h>

PFLT_FILTER gLuafvFilter = NULL;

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

/* Eligibility gate. The thread EFFECTIVE token is the only switch: it is
 * virtualization-enabled (and not high-integrity) for the eligible case. The
 * policy is captured into the token at logon/process creation, so the driver
 * reads no policy value. Using the effective token means an impersonated write
 * is never redirected; an identification/anonymous client token cannot be used
 * for access, so it is not eligible either. The flag is read live every time, so
 * a per-process opt-out takes effect immediately. */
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
NTSTATUS
FLTAPI
LuafvInstanceSetup(
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _In_ FLT_INSTANCE_SETUP_FLAGS Flags,
    _In_ DEVICE_TYPE VolumeDeviceType,
    _In_ FLT_FILESYSTEM_TYPE VolumeFilesystemType)
{
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(VolumeFilesystemType);

    /* Only local disk filesystems host a virtual store. */
    if (VolumeDeviceType != FILE_DEVICE_DISK_FILE_SYSTEM)
        return STATUS_FLT_DO_NOT_ATTACH;

    return STATUS_SUCCESS;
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
 * \??\<profile>\AppData\Local\VirtualStore<relative>, where <profile> is the
 * caller's ProfileImagePath from ProfileList with a leading %SystemDrive%
 * expanded to the system-root drive. On success the caller frees
 * StorePath->Buffer with ExFreePoolWithTag(.., LUAFV_POOL_TAG). */
static
NTSTATUS
LuafvBuildStorePath(
    _In_ PSID Sid,
    _In_ PCUNICODE_STRING Relative,
    _Out_ PUNICODE_STRING StorePath)
{
    static CONST UNICODE_STRING ListPrefix =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList\\");
    static CONST UNICODE_STRING DevicePrefix = RTL_CONSTANT_STRING(L"\\??\\");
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
    UNICODE_STRING Profile, ProfileHead, ProfileTail, Drive;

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

    /* Expand a leading %SystemDrive% to the system-root drive letter. Shipped
     * ProfileList values use no other variable; any that remains is left literal
     * and the resulting path simply will not resolve (no redirect). */
    if (Profile.Length >= SystemDriveVar.Length &&
        RtlPrefixUnicodeString((PCUNICODE_STRING)&SystemDriveVar, &Profile, TRUE))
    {
        Drive.Buffer = SharedUserData->NtSystemRoot;
        Drive.Length = 2 * sizeof(WCHAR);
        Drive.MaximumLength = Drive.Length;
        ProfileHead = Drive;
        ProfileTail.Buffer = (PWCH)((PUCHAR)Profile.Buffer + SystemDriveVar.Length);
        ProfileTail.Length = Profile.Length - SystemDriveVar.Length;
        ProfileTail.MaximumLength = ProfileTail.Length;
    }
    else
    {
        ProfileHead.Buffer = NULL;
        ProfileHead.Length = ProfileHead.MaximumLength = 0;
        ProfileTail = Profile;
    }

    /* \??\ + drive + profile tail + \AppData\Local\VirtualStore + relative.
     * Sum in ULONG and bound to a UNICODE_STRING so a long profile or relative
     * path cannot wrap the length and silently truncate the redirect target. */
    Total = (ULONG)DevicePrefix.Length + ProfileHead.Length + ProfileTail.Length +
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
    RtlAppendUnicodeStringToString(StorePath, (PCUNICODE_STRING)&DevicePrefix);
    if (ProfileHead.Length != 0)
        RtlAppendUnicodeStringToString(StorePath, &ProfileHead);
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
    HANDLE Handle = NULL;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjAttr, (PUNICODE_STRING)StorePath,
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                               NULL, NULL);
    Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, NULL,
                             FILE_READ_ATTRIBUTES, &ObjAttr, &Iosb, NULL,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             FILE_OPEN,
                             FILE_NON_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
    if (NT_SUCCESS(Status))
    {
        FltClose(Handle);
        return TRUE;
    }
    return FALSE;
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

/* Whether the caller cannot create a NEW file at the real path: the file does
 * not exist and the parent directory denies add access. An existing file whose
 * write is denied is deliberately NOT reported here - redirecting it to an empty
 * store copy before copy-on-write would hide the real contents (data loss), so
 * that case keeps the real result until copy-on-write lands. */
static
BOOLEAN
LuafvNewFileWriteDenied(
    _In_ PFLT_INSTANCE Instance,
    _In_ PFLT_FILE_NAME_INFORMATION NameInfo)
{
    NTSTATUS Status;
    UNICODE_STRING Parent;
    USHORT Total;
    BOOLEAN Denied;

    Status = LuafvProbeOpen(Instance, &NameInfo->Name, FILE_WRITE_DATA,
                            FILE_NON_DIRECTORY_FILE);
    if (Status != STATUS_OBJECT_NAME_NOT_FOUND &&
        Status != STATUS_OBJECT_PATH_NOT_FOUND)
        return FALSE;  /* file exists (allowed or denied) or some other error */

    /* The file does not exist: a new create. ParentDir is volume-relative, so the
     * parent must be probed as the full Volume + ParentDir path. */
    if (NameInfo->Volume.Length == 0 || NameInfo->ParentDir.Length == 0)
        return FALSE;
    Total = NameInfo->Volume.Length + NameInfo->ParentDir.Length;
    Parent.Buffer = ExAllocatePoolWithTag(PagedPool, Total, LUAFV_POOL_TAG);
    if (Parent.Buffer == NULL)
        return FALSE;
    Parent.Length = 0;
    Parent.MaximumLength = Total;
    RtlAppendUnicodeStringToString(&Parent, &NameInfo->Volume);
    RtlAppendUnicodeStringToString(&Parent, &NameInfo->ParentDir);
    if (Parent.Length >= sizeof(WCHAR) &&
        Parent.Buffer[Parent.Length / sizeof(WCHAR) - 1] == L'\\')
        Parent.Length -= sizeof(WCHAR);

    Status = LuafvProbeOpen(Instance, &Parent, FILE_ADD_FILE, FILE_DIRECTORY_FILE);
    Denied = (Status == STATUS_ACCESS_DENIED);
    ExFreePoolWithTag(Parent.Buffer, LUAFV_POOL_TAG);
    return Denied;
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
 * context, so the redirected create lands in the per-user store. Existing levels
 * (the profile) simply open. */
static
VOID
LuafvCreateStoreTree(
    _In_ PFLT_INSTANCE Instance,
    _In_ PCUNICODE_STRING StorePath)
{
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    UNICODE_STRING Dir;
    NTSTATUS Status;
    USHORT Chars = StorePath->Length / sizeof(WCHAR);
    USHORT LastSep = 0;
    USHORT i;

    for (i = 0; i < Chars; i++)
    {
        if (StorePath->Buffer[i] == L'\\')
            LastSep = i;
    }
    if (LastSep == 0)
        return;

    Dir.Buffer = StorePath->Buffer;
    for (i = 1; i <= LastSep; i++)
    {
        if (i != LastSep && StorePath->Buffer[i] != L'\\')
            continue;

        Dir.Length = Dir.MaximumLength = (USHORT)(i * sizeof(WCHAR));
        /* Enforce the caller's own rights (the store dirs are the user's own, so
         * nothing legitimate is lost) and never traverse a reparse point, so a
         * planted junction cannot steer directory creation elsewhere. */
        InitializeObjectAttributes(&ObjAttr, &Dir,
                                   OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE | OBJ_FORCE_ACCESS_CHECK,
                                   NULL, NULL);
        Handle = NULL;
        Status = FltCreateFileEx(gLuafvFilter, Instance, &Handle, NULL,
                                 FILE_LIST_DIRECTORY, &ObjAttr, &Iosb, NULL,
                                 FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 FILE_OPEN_IF,
                                 FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT, NULL, 0, 0);
        if (!NT_SUCCESS(Status))
            return;  /* a level could not be created in the caller's own store */
        FltClose(Handle);
    }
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

    /* Only virtualize creates issued from user mode. A kernel- or system-issued
     * create runs in an arbitrary thread, so its subject context is not the
     * requester's; restricting to user mode makes the current thread the subject
     * that the eligibility check and the access probe evaluate. */
    if (Data->RequestorMode != UserMode)
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    /* Eligibility is a token property; test it before the costlier normalized
     * name query so an ineligible caller pays nothing. */
    if (!LuafvRequestorIsVirtualizationEnabled(Data))
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    if (Data->Iopb->TargetFileObject == NULL ||
        (Data->Iopb->Parameters.Create.Options & FILE_OPEN_BY_FILE_ID))
    {
        return FLT_PREOP_SUCCESS_NO_CALLBACK;
    }

    Status = FltGetFileNameInformation(Data,
                                       FLT_FILE_NAME_NORMALIZED |
                                       FLT_FILE_NAME_QUERY_DEFAULT,
                                       &NameInfo);
    if (!NT_SUCCESS(Status))
        return FLT_PREOP_SUCCESS_NO_CALLBACK;

    FltParseFileNameInformation(NameInfo);

    if (NameInfo->Name.Length > NameInfo->Volume.Length)
    {
        Relative.Buffer = (PWCH)((PUCHAR)NameInfo->Name.Buffer + NameInfo->Volume.Length);
        Relative.Length = NameInfo->Name.Length - NameInfo->Volume.Length;
        Relative.MaximumLength = Relative.Length;

        if (LuafvPathInScope(&Relative) &&
            !LuafvIsExecutableExtension(&NameInfo->FinalComponent) &&
            LuafvCreateHasWriteIntent(Data))
        {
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
                Status = LuafvBuildStorePath(UserInfo->User.Sid, &Relative, &StorePath);
                ExFreePool(UserInfo);
                if (NT_SUCCESS(Status) && StorePath.Buffer != NULL)
                {
                    FLT_PREOP_CALLBACK_STATUS Callback = FLT_PREOP_SUCCESS_NO_CALLBACK;

                    /* A virtualized copy already exists: redirect to it. Else, if
                     * the caller's real write would be denied and the create
                     * would populate a new file, create the store tree and
                     * redirect so the write lands in the per-user store. A denied
                     * open/overwrite of an existing real file needs a
                     * copy-on-write first and is handled in a later commit.
                     * Note: the exists-check and the reparse are not atomic; if
                     * the store copy is removed in between, the redirected open
                     * fails not-found (rare; a post-op retry is a follow-up). */
                    if (LuafvStoreExists(FltObjects->Instance, &StorePath))
                    {
                        Callback = LuafvReparseToStore(Data, &StorePath);
                    }
                    else if (LuafvDispositionCreates(Data) &&
                             LuafvNewFileWriteDenied(FltObjects->Instance, NameInfo))
                    {
                        LuafvCreateStoreTree(FltObjects->Instance, &StorePath);
                        Callback = LuafvReparseToStore(Data, &StorePath);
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
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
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

static
FLT_PREOP_CALLBACK_STATUS
FLTAPI
LuafvPreDirectoryControl(
    _Inout_ PFLT_CALLBACK_DATA Data,
    _In_ PCFLT_RELATED_OBJECTS FltObjects,
    _Outptr_result_maybenull_ PVOID *CompletionContext)
{
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(FltObjects);
    UNREFERENCED_PARAMETER(CompletionContext);
    return FLT_PREOP_SUCCESS_NO_CALLBACK;
}

static CONST FLT_OPERATION_REGISTRATION LuafvOperations[] =
{
    { IRP_MJ_CREATE, 0, LuafvPreCreate, NULL },
    { IRP_MJ_READ, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreRead, NULL },
    { IRP_MJ_WRITE, FLTFL_OPERATION_REGISTRATION_SKIP_PAGING_IO, LuafvPreWrite, NULL },
    { IRP_MJ_SET_INFORMATION, 0, LuafvPreSetInformation, NULL },
    { IRP_MJ_DIRECTORY_CONTROL, 0, LuafvPreDirectoryControl, NULL },
    { IRP_MJ_OPERATION_END }
};

static CONST FLT_CONTEXT_REGISTRATION LuafvContexts[] =
{
    { FLT_STREAM_CONTEXT, 0, LuafvStreamContextCleanup, sizeof(LUAFV_STREAM_CONTEXT), LUAFV_POOL_TAG },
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
