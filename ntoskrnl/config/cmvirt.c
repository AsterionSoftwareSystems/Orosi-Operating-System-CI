/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     UAC registry virtualization: eligibility, per-key flags and the per-user store
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ntoskrnl.h"
#define NDEBUG
#include "debug.h"

static const UNICODE_STRING CmpVirtualScope = RTL_CONSTANT_STRING(L"\\REGISTRY\\MACHINE\\SOFTWARE");
static const UNICODE_STRING CmpUserRoot = RTL_CONSTANT_STRING(L"\\REGISTRY\\USER\\");
/* HKCU\Software\Classes\VirtualStore: a plain key of the user's hive here, and on a system that
   loads a separate classes hive a link (outside the store, so followed) to <sid>_Classes */
static const UNICODE_STRING CmpStoreRoot = RTL_CONSTANT_STRING(L"\\Software\\Classes\\VirtualStore\\MACHINE\\SOFTWARE");

/* The token's own switch, read the way every kernel consumer (luafv included) reads it */
static
BOOLEAN
CmpTokenVirtualizationEnabled(
    _In_ PTOKEN Token)
{
    PULONG Enabled = NULL;
    BOOLEAN Result;

    if (!NT_SUCCESS(SeQueryInformationToken(Token, TokenVirtualizationEnabled, (PVOID*)&Enabled)) || !Enabled)
        return FALSE;
    Result = (*Enabled != 0);
    ExFreePool(Enabled);
    return Result;
}

/* The caller's effective token decides; the logon authority grants eligibility only while
 * EnableLUA and EnableVirtualization are on, so a policy-off boot has no virtualized token. */
static
PTOKEN
CmpVirtualizedToken(
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PTOKEN Token;

    if (PreviousMode != UserMode)
        return NULL;

    if (SubjectContext->ClientToken)
    {
        if (SubjectContext->ImpersonationLevel < SecurityImpersonation)
            return NULL;
        Token = SubjectContext->ClientToken;
    }
    else
    {
        Token = SubjectContext->PrimaryToken;
    }

    if (!Token || !CmpTokenVirtualizationEnabled(Token))
        return NULL;

    /* Whatever its flag says, an elevated or High (or above) token is never virtualized */
    if (SeTokenIsAdmin(Token) || SepGetTokenIntegrityRid(Token) >= SECURITY_MANDATORY_HIGH_RID)
        return NULL;
    return Token;
}

BOOLEAN
NTAPI
CmpIsVirtualizedCaller(
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    return CmpVirtualizedToken(SubjectContext, PreviousMode) != NULL;
}

/*
 * A key inside a VirtualStore (HKCU\Software\Classes\VirtualStore or below, in either spelling). The store
 * lives in a hive its user controls entirely, so a symbolic link planted there is never followed.
 */
BOOLEAN
NTAPI
CmpIsInVirtualStore(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb)
{
    static const UNICODE_STRING UserStore = RTL_CONSTANT_STRING(L"\\SOFTWARE\\CLASSES\\VIRTUALSTORE");
    static const UNICODE_STRING ClassesHive = RTL_CONSTANT_STRING(L"_CLASSES");
    static const UNICODE_STRING ClassesStore = RTL_CONSTANT_STRING(L"\\VIRTUALSTORE");
    UNICODE_STRING Prefix, Rest, Probe;
    PUNICODE_STRING Name;
    USHORT i, Chars, Root = CmpUserRoot.Length / sizeof(WCHAR);
    BOOLEAN Inside = FALSE;

    Name = CmpConstructName(Kcb);
    if (!Name)
        return TRUE;
    Chars = Name->Length / sizeof(WCHAR);

    /* \REGISTRY\USER\<hive>\Software\Classes\VirtualStore[\...] or \REGISTRY\USER\<hive>_Classes\VirtualStore[\...] */
    Prefix.Buffer = Name->Buffer;
    Prefix.Length = Prefix.MaximumLength = min(Name->Length, CmpUserRoot.Length);
    if (RtlEqualUnicodeString(&Prefix, &CmpUserRoot, TRUE))
    {
        for (i = Root; i < Chars && Name->Buffer[i] != OBJ_NAME_PATH_SEPARATOR; i++);
        Rest.Buffer = Name->Buffer + i;
        Rest.Length = Rest.MaximumLength = (Chars - i) * sizeof(WCHAR);

        if (RtlPrefixUnicodeString(&UserStore, &Rest, TRUE) &&
            (Rest.Length == UserStore.Length || Rest.Buffer[UserStore.Length / sizeof(WCHAR)] == OBJ_NAME_PATH_SEPARATOR))
        {
            Inside = TRUE;
        }
        else if (i - Root >= ClassesHive.Length / sizeof(WCHAR) &&
                 RtlPrefixUnicodeString(&ClassesStore, &Rest, TRUE) &&
                 (Rest.Length == ClassesStore.Length ||
                  Rest.Buffer[ClassesStore.Length / sizeof(WCHAR)] == OBJ_NAME_PATH_SEPARATOR))
        {
            Probe.Buffer = Name->Buffer + i - ClassesHive.Length / sizeof(WCHAR);
            Probe.Length = Probe.MaximumLength = ClassesHive.Length;
            Inside = RtlEqualUnicodeString(&Probe, &ClassesHive, TRUE);
        }
    }
    ExFreePoolWithTag(Name, TAG_CM);
    return Inside;
}

/* The user of the virtualized caller, kept on a key body so its store follows that user only */
PSID
NTAPI
CmpCaptureVirtualOwner(
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE PreviousMode)
{
    PTOKEN Token = CmpVirtualizedToken(SubjectContext, PreviousMode);
    PSID Sid;
    ULONG Length;

    if (!Token)
        return NULL;
    Length = RtlLengthSid(Token->UserAndGroups[0].Sid);
    Sid = ExAllocatePoolWithTag(PagedPool, Length, TAG_CM);
    if (Sid)
        RtlCopySid(Length, Sid, Token->UserAndGroups[0].Sid);
    return Sid;
}

/* The nearest key that speaks decides: the key itself, else an ancestor with REG_KEY_RECURSE_FLAG */
static
ULONG
CmpEffectiveControlFlags(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb)
{
    PCM_KEY_CONTROL_BLOCK Ancestor;

    if (Kcb->KcbVirtControlFlags)
        return Kcb->KcbVirtControlFlags;
    for (Ancestor = Kcb->ParentKcb; Ancestor; Ancestor = Ancestor->ParentKcb)
    {
        if (Ancestor->KcbVirtControlFlags & REG_KEY_RECURSE_FLAG)
            return Ancestor->KcbVirtControlFlags;
    }
    return 0;
}

/* The part of a machine path below \REGISTRY\MACHINE\SOFTWARE, with its leading separator */
static
BOOLEAN
CmpVirtualRelativePath(
    _In_ PCUNICODE_STRING Name,
    _Out_ PUNICODE_STRING Relative)
{
    UNICODE_STRING Prefix;

    if (Name->Length < CmpVirtualScope.Length)
        return FALSE;
    Prefix.Buffer = Name->Buffer;
    Prefix.Length = Prefix.MaximumLength = CmpVirtualScope.Length;
    if (!RtlEqualUnicodeString(&Prefix, &CmpVirtualScope, TRUE))
        return FALSE;
    if (Name->Length > CmpVirtualScope.Length &&
        Name->Buffer[CmpVirtualScope.Length / sizeof(WCHAR)] != OBJ_NAME_PATH_SEPARATOR)
    {
        return FALSE;
    }

    Relative->Buffer = Name->Buffer + CmpVirtualScope.Length / sizeof(WCHAR);
    Relative->Length = Relative->MaximumLength = Name->Length - CmpVirtualScope.Length;
    return TRUE;
}

/*
 * Decides whether an access the real check denied may be virtualized. Kcb is the real key,
 * or for a create the deepest existing key of the path, and Remaining the components below
 * it that do not exist yet. On STATUS_SUCCESS StorePath (freed with ExFreePoolWithTag TAG_CM)
 * names the per-user store key. STATUS_ACCESS_DENIED means the real result stands; then
 * *ControlFlags still tells a virtualized caller whether the key forbids the silent fallback.
 */
NTSTATUS
NTAPI
CmpGetVirtualizationTarget(
    _In_ PCM_KEY_CONTROL_BLOCK Kcb,
    _In_opt_ PCUNICODE_STRING Remaining,
    _In_ PSECURITY_SUBJECT_CONTEXT SubjectContext,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PULONG ControlFlags,
    _Out_ PUNICODE_STRING StorePath)
{
    UNICODE_STRING Relative, Sid = { 0 };
    PUNICODE_STRING KeyName;
    PTOKEN Token;
    ULONG Length;
    NTSTATUS Status = STATUS_ACCESS_DENIED;

    *ControlFlags = 0;
    RtlZeroMemory(StorePath, sizeof(*StorePath));

    Token = CmpVirtualizedToken(SubjectContext, PreviousMode);
    if (!Token)
        return STATUS_ACCESS_DENIED;

    KeyName = CmpConstructName(Kcb);
    if (!KeyName)
        return STATUS_ACCESS_DENIED;
    if (!CmpVirtualRelativePath(KeyName, &Relative))
        goto Quickie;

    *ControlFlags = CmpEffectiveControlFlags(Kcb);
    if (*ControlFlags & REG_KEY_DONT_VIRTUALIZE)
        goto Quickie;

    if (!NT_SUCCESS(RtlConvertSidToUnicodeString(&Sid, Token->UserAndGroups[0].Sid, TRUE)))
        goto Quickie;

    Length = CmpUserRoot.Length + Sid.Length + CmpStoreRoot.Length + Relative.Length;
    if (Remaining && Remaining->Length)
        Length += sizeof(WCHAR) + Remaining->Length;
    if (Length > UNICODE_STRING_MAX_BYTES)
        goto Quickie;

    StorePath->Buffer = ExAllocatePoolWithTag(PagedPool, Length, TAG_CM);
    if (!StorePath->Buffer)
        goto Quickie;
    StorePath->MaximumLength = (USHORT)Length;
    RtlCopyUnicodeString(StorePath, &CmpUserRoot);
    RtlAppendUnicodeStringToString(StorePath, &Sid);
    RtlAppendUnicodeStringToString(StorePath, &CmpStoreRoot);
    RtlAppendUnicodeStringToString(StorePath, &Relative);
    if (Remaining && Remaining->Length)
    {
        RtlAppendUnicodeToString(StorePath, L"\\");
        RtlAppendUnicodeStringToString(StorePath, Remaining);
    }
    Status = STATUS_SUCCESS;

Quickie:
    if (Sid.Buffer)
        RtlFreeUnicodeString(&Sid);
    ExFreePoolWithTag(KeyName, TAG_CM);
    return Status;
}

/*
 * ObReferenceObjectByName with the name captured as kernel data: the store path is built in
 * kernel pool, and a user-mode capture would probe it as user memory and fault. The lookup itself
 * still runs in the caller's access mode, so the caller's token and the store's ACLs decide.
 */
static
NTSTATUS
CmpReferenceKeyByKernelName(
    _In_ PCUNICODE_STRING Path,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE AccessMode,
    _Inout_ PCM_PARSE_CONTEXT ParseContext,
    _Out_opt_ PACCESS_MASK GrantedAccess,
    _Out_ PVOID *Object)
{
    OBP_LOOKUP_CONTEXT LookupContext;
    AUX_ACCESS_DATA AuxData;
    ACCESS_STATE AccessState;
    UNICODE_STRING Name;
    PVOID Found = NULL;
    NTSTATUS Status;

    *Object = NULL;
    Status = ObpCaptureObjectName(&Name, (PUNICODE_STRING)Path, KernelMode, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Name.Length)
    {
        ObpFreeObjectNameBuffer(&Name);
        return STATUS_OBJECT_NAME_INVALID;
    }

    Status = SeCreateAccessState(&AccessState, &AuxData, DesiredAccess, &CmpKeyObjectType->TypeInfo.GenericMapping);
    if (NT_SUCCESS(Status))
    {
        Status = ObpLookupObjectName(NULL, &Name, OBJ_CASE_INSENSITIVE, CmpKeyObjectType, AccessMode, ParseContext,
                                     NULL, NULL, &AccessState, &LookupContext, &Found);
        ObpReleaseLookupContext(&LookupContext);
        if (NT_SUCCESS(Status))
        {
            if (ObpCheckObjectReference(Found, &AccessState, FALSE, AccessMode, &Status))
            {
                *Object = Found;
                if (GrantedAccess)
                    *GrantedAccess = AccessState.PreviouslyGrantedAccess;
            }
            else
            {
                ObDereferenceObject(Found);
            }
        }
        SeDeleteAccessState(&AccessState);
    }

    ObpFreeObjectNameBuffer(&Name);
    return Status;
}

/* Takes Prefix off the front of Rest, ignoring case; FALSE when Rest does not start with it */
static
BOOLEAN
CmpTakePrefix(
    _Inout_ PUNICODE_STRING Rest,
    _In_ PCUNICODE_STRING Prefix)
{
    if (!RtlPrefixUnicodeString(Prefix, Rest, TRUE))
        return FALSE;
    Rest->Buffer += Prefix->Length / sizeof(WCHAR);
    Rest->Length -= Prefix->Length;
    Rest->MaximumLength = Rest->Length;
    return TRUE;
}

/* The levels of the store path a resolved key is checked at */
#define CM_STORE_LEVEL_STORE    0   /* VirtualStore or below */
#define CM_STORE_LEVEL_CLASSES  1   /* exactly <sid>\Software\Classes or <sid>_Classes */
#define CM_STORE_LEVEL_SOFTWARE 2   /* exactly <sid>\Software */

/*
 * The store key actually reached must be the caller's own: at or under
 * \REGISTRY\USER\<sid>\Software\Classes\VirtualStore or \REGISTRY\USER\<sid>_Classes\VirtualStore,
 * <sid> being the one the store path was built from (the caller token's user). The components
 * before VirtualStore lie in a hive the user controls, so a link planted there is followed and
 * only this check on the result keeps the store per-user and out of the virtualized scope.
 */
static
BOOLEAN
CmpIsBoundStoreKey(
    _In_ PCM_KEY_BODY Body,
    _In_ PCUNICODE_STRING StorePath,
    _In_ ULONG Level)
{
    static const UNICODE_STRING UserSoftware = RTL_CONSTANT_STRING(L"\\Software");
    static const UNICODE_STRING UserStore = RTL_CONSTANT_STRING(L"\\Software\\Classes\\VirtualStore");
    static const UNICODE_STRING ClassesStore = RTL_CONSTANT_STRING(L"_Classes\\VirtualStore");
    static const UNICODE_STRING UserClasses = RTL_CONSTANT_STRING(L"\\Software\\Classes");
    static const UNICODE_STRING ClassesHive = RTL_CONSTANT_STRING(L"_Classes");
    PCM_KEY_CONTROL_BLOCK Kcb = Body->KeyControlBlock;
    UNICODE_STRING Sid, Rest;
    PUNICODE_STRING Name = NULL;
    USHORT i, Root = CmpUserRoot.Length / sizeof(WCHAR);
    BOOLEAN Bound = FALSE;

    for (i = Root; i < StorePath->Length / sizeof(WCHAR) && StorePath->Buffer[i] != OBJ_NAME_PATH_SEPARATOR; i++);
    Sid.Buffer = StorePath->Buffer + Root;
    Sid.Length = Sid.MaximumLength = (i - Root) * sizeof(WCHAR);
    if (!Sid.Length)
        return FALSE;

    CmpLockRegistry();
    CmpAcquireKcbLockShared(Kcb);
    if (!Kcb->Delete)
        Name = CmpConstructName(Kcb);
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    if (!Name)
        return FALSE;

    Rest = *Name;
    if (CmpTakePrefix(&Rest, &CmpUserRoot) && CmpTakePrefix(&Rest, &Sid))
    {
        if (Level == CM_STORE_LEVEL_SOFTWARE)
            Bound = CmpTakePrefix(&Rest, &UserSoftware) && !Rest.Length;
        else if (Level == CM_STORE_LEVEL_CLASSES)
            Bound = (CmpTakePrefix(&Rest, &UserClasses) || CmpTakePrefix(&Rest, &ClassesHive)) && !Rest.Length;
        else
            Bound = (CmpTakePrefix(&Rest, &UserStore) || CmpTakePrefix(&Rest, &ClassesStore)) &&
                    (!Rest.Length || Rest.Buffer[0] == OBJ_NAME_PATH_SEPARATOR);
    }
    ExFreePoolWithTag(Name, TAG_CM);
    return Bound;
}

/*
 * References the store key in the caller's own access mode, never as kernel, so the
 * caller's token and the store's normal ACLs decide. With Create the missing keys of the
 * path are created one by one; FinalContext, when given, carries the caller's create options
 * for the last key and receives its disposition. The key reached must be bound to the caller
 * (CmpIsBoundStoreKey), else STATUS_ACCESS_DENIED. Must be called with no registry lock held.
 */
NTSTATUS
NTAPI
CmpReferenceVirtualStoreKey(
    _In_ PCUNICODE_STRING StorePath,
    _In_ BOOLEAN Create,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Inout_opt_ PCM_PARSE_CONTEXT FinalContext,
    _Out_opt_ PACCESS_MASK GrantedAccess,
    _Out_ PCM_KEY_BODY *KeyBody)
{
    static const UNICODE_STRING StoreTail = RTL_CONSTANT_STRING(L"\\VirtualStore\\MACHINE\\SOFTWARE");
    CM_PARSE_CONTEXT ParseContext;
    UNICODE_STRING Part;
    PVOID Object;
    static const UNICODE_STRING ClassesTail = RTL_CONSTANT_STRING(L"\\Classes");
    USHORT i, Start, ClassesEnd = 0, SoftwareEnd;
    NTSTATUS Status;
    BOOLEAN Last;

    *KeyBody = NULL;
    ASSERT(PreviousMode == UserMode);

    if (Create)
    {
        /* The Classes level ends where \VirtualStore\MACHINE\SOFTWARE begins */
        for (i = CmpUserRoot.Length / sizeof(WCHAR); i + StoreTail.Length / sizeof(WCHAR) <= StorePath->Length / sizeof(WCHAR); i++)
        {
            Part.Buffer = StorePath->Buffer + i;
            Part.Length = Part.MaximumLength = StoreTail.Length;
            if (RtlEqualUnicodeString(&Part, &StoreTail, TRUE))
            {
                ClassesEnd = i;
                break;
            }
        }
        if (!ClassesEnd || ClassesEnd * sizeof(WCHAR) < CmpUserRoot.Length + ClassesTail.Length)
            return STATUS_OBJECT_NAME_INVALID;
        /* and the Software level where \Classes begins (the store path is built as <sid>\Software\Classes\...) */
        SoftwareEnd = ClassesEnd - ClassesTail.Length / sizeof(WCHAR);

        /* The user's hive \REGISTRY\USER\<sid> is loaded; create what follows it */
        Start = (CmpUserRoot.Length / sizeof(WCHAR));
        for (i = Start; i <= StorePath->Length / sizeof(WCHAR); i++)
        {
            if (i < StorePath->Length / sizeof(WCHAR) && StorePath->Buffer[i] != OBJ_NAME_PATH_SEPARATOR)
                continue;
            Part.Buffer = StorePath->Buffer;
            Part.Length = Part.MaximumLength = i * sizeof(WCHAR);

            Last = (i == StorePath->Length / sizeof(WCHAR));
            RtlZeroMemory(&ParseContext, sizeof(ParseContext));
            if (Last && FinalContext)
                ParseContext = *FinalContext;
            ParseContext.CreateOperation = TRUE;
            if (!(Last && FinalContext))
                ParseContext.CreateOptions = REG_OPTION_NON_VOLATILE;
            Status = CmpReferenceKeyByKernelName(&Part,
                                                 Last ? DesiredAccess : KEY_CREATE_SUB_KEY,
                                                 PreviousMode,
                                                 &ParseContext,
                                                 Last ? GrantedAccess : NULL,
                                                 &Object);
            if (!NT_SUCCESS(Status))
            {
                /* The first component is the user's loaded hive: never created here */
                return Status;
            }
            /* Software\Classes may be the user's link to <sid>_Classes and nowhere else: checked
               before anything is created below it */
            if ((i == ClassesEnd && !CmpIsBoundStoreKey(Object, StorePath, CM_STORE_LEVEL_CLASSES)) ||
                (i == SoftwareEnd && !CmpIsBoundStoreKey(Object, StorePath, CM_STORE_LEVEL_SOFTWARE)))
            {
                ObDereferenceObject(Object);
                return STATUS_ACCESS_DENIED;
            }
            if (Last)
            {
                if (!CmpIsBoundStoreKey(Object, StorePath, CM_STORE_LEVEL_STORE))
                {
                    ObDereferenceObject(Object);
                    return STATUS_ACCESS_DENIED;
                }
                if (FinalContext)
                    FinalContext->Disposition = ParseContext.Disposition;
                *KeyBody = Object;
                return STATUS_SUCCESS;
            }
            ObDereferenceObject(Object);
        }
        return STATUS_OBJECT_NAME_INVALID;
    }

    RtlZeroMemory(&ParseContext, sizeof(ParseContext));
    Status = CmpReferenceKeyByKernelName(StorePath, DesiredAccess, PreviousMode, &ParseContext, GrantedAccess, &Object);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!CmpIsBoundStoreKey(Object, StorePath, CM_STORE_LEVEL_STORE))
    {
        ObDereferenceObject(Object);
        return STATUS_ACCESS_DENIED;
    }
    *KeyBody = Object;
    return STATUS_SUCCESS;
}

/* The caller's store key twinned with a machine key body, opened (or made) in the caller's mode */
NTSTATUS
NTAPI
CmpReferenceStoreOfKeyBody(
    _In_ PCM_KEY_BODY Body,
    _In_ ACCESS_MASK Access,
    _In_ BOOLEAN Create,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PCM_KEY_BODY *StoreBody)
{
    SECURITY_SUBJECT_CONTEXT SubjectContext;
    UNICODE_STRING StorePath;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    PTOKEN Token;
    ULONG Flags;

    *StoreBody = NULL;
    SeCaptureSubjectContext(&SubjectContext);

    /* The store is the opener's: a duplicated or inherited handle used by anyone else, or by a
       caller that is not virtualized now, gets the real refusal */
    Token = CmpVirtualizedToken(&SubjectContext, PreviousMode);
    if (!Token || !Body->VirtualOwner || !RtlEqualSid(Token->UserAndGroups[0].Sid, Body->VirtualOwner))
    {
        SeReleaseSubjectContext(&SubjectContext);
        return STATUS_ACCESS_DENIED;
    }

    CmpLockRegistry();
    CmpAcquireKcbLockShared(Body->KeyControlBlock);
    if (!Body->KeyControlBlock->Delete)
    {
        Status = CmpGetVirtualizationTarget(Body->KeyControlBlock, NULL, &SubjectContext, PreviousMode,
                                            &Flags, &StorePath);
    }
    CmpReleaseKcbLock(Body->KeyControlBlock);
    CmpUnlockRegistry();
    SeReleaseSubjectContext(&SubjectContext);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = CmpReferenceVirtualStoreKey(&StorePath, Create, Access, PreviousMode, NULL, NULL, StoreBody);
    ExFreePoolWithTag(StorePath.Buffer, TAG_CM);
    return Status;
}

/*
 * References a key handle for a write. When the handle lacks the access but its open recorded
 * it for virtualization (VirtualAccess), the write goes to the caller's store key instead, which
 * is opened, or with Create made, in the caller's own mode. Otherwise the real refusal stands.
 */
NTSTATUS
NTAPI
CmpReferenceKeyForWrite(
    _In_ HANDLE KeyHandle,
    _In_ ACCESS_MASK Access,
    _In_ BOOLEAN Create,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PCM_KEY_BODY *KeyBody)
{
    PCM_KEY_BODY Body;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(KeyHandle, Access, CmpKeyObjectType, PreviousMode, (PVOID*)KeyBody, NULL);
    if (Status != STATUS_ACCESS_DENIED || PreviousMode != UserMode)
        return Status;

    if (!NT_SUCCESS(ObReferenceObjectByHandle(KeyHandle, 0, CmpKeyObjectType, PreviousMode, (PVOID*)&Body, NULL)))
        return STATUS_ACCESS_DENIED;
    if ((Body->VirtualAccess & (Access & CM_VIRTUAL_WRITE_ACCESS)) != (Access & CM_VIRTUAL_WRITE_ACCESS) ||
        !(Access & CM_VIRTUAL_WRITE_ACCESS))
    {
        ObDereferenceObject(Body);
        return STATUS_ACCESS_DENIED;
    }

    Status = CmpReferenceStoreOfKeyBody(Body, Access, Create, PreviousMode, KeyBody);
    ObDereferenceObject(Body);
    if (NT_SUCCESS(Status))
        return STATUS_SUCCESS;

    /* A store-only operation (value delete) finds nothing when the caller has no store key yet:
       not found, as Win11 answers for a value the store does not hold (measured, err 2) */
    if (!Create && Status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    return STATUS_ACCESS_DENIED;
}

/* Whether a store key already holds a subkey or value of that name, so the machine one is shadowed */
static
BOOLEAN
CmpStoreShadows(
    _In_ PCM_KEY_BODY Store,
    _In_ BOOLEAN Values,
    _In_ PCUNICODE_STRING Name)
{
    PCM_KEY_CONTROL_BLOCK Kcb = Store->KeyControlBlock;
    KEY_VALUE_BASIC_INFORMATION Probe;
    PCM_KEY_NODE Node;
    BOOLEAN Found = FALSE;
    ULONG Length;
    NTSTATUS Status;

    if (Values)
    {
        Status = CmQueryValueKey(Kcb, *Name, KeyValueBasicInformation, &Probe, sizeof(Probe), &Length);
        return Status != STATUS_OBJECT_NAME_NOT_FOUND && Status != STATUS_KEY_DELETED;
    }

    CmpLockRegistry();
    CmpAcquireKcbLockShared(Kcb);
    if (!Kcb->Delete)
    {
        Node = (PCM_KEY_NODE)HvGetCell(Kcb->KeyHive, Kcb->KeyCell);
        if (Node)
        {
            Found = CmpFindSubKeyByName(Kcb->KeyHive, Node, Name) != HCELL_NIL;
            HvReleaseCell(Kcb->KeyHive, Kcb->KeyCell);
        }
    }
    CmpReleaseKcbLock(Kcb);
    CmpUnlockRegistry();
    return Found;
}

static
NTSTATUS
CmpEnumerateOne(
    _In_ PCM_KEY_BODY Body,
    _In_ BOOLEAN Values,
    _In_ ULONG Index,
    _In_ ULONG Class,
    _Out_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ResultLength)
{
    if (Values)
        return CmpTransEnumerateValueKey(Body, Index, Class, Buffer, Length, ResultLength);
    return CmpTransEnumerateKey(Body, Index, Class, Buffer, Length, ResultLength);
}

#define CM_ENUM_NAME_BUFFER_SIZE (FIELD_OFFSET(KEY_VALUE_BASIC_INFORMATION, Name) + MAXUSHORT)

/* The name of the Index-th subkey or value of a key, enumerated into NameBuffer */
static
NTSTATUS
CmpEnumerateName(
    _In_ PCM_KEY_BODY Body,
    _In_ BOOLEAN Values,
    _In_ ULONG Index,
    _Out_writes_bytes_(CM_ENUM_NAME_BUFFER_SIZE) PVOID NameBuffer,
    _Out_ PUNICODE_STRING Name)
{
    NTSTATUS Status;
    ULONG Got;

    Status = CmpEnumerateOne(Body, Values, Index, Values ? KeyValueBasicInformation : KeyBasicInformation,
                             NameBuffer, CM_ENUM_NAME_BUFFER_SIZE, &Got);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Values)
    {
        Name->Buffer = ((PKEY_VALUE_BASIC_INFORMATION)NameBuffer)->Name;
        Name->Length = (USHORT)((PKEY_VALUE_BASIC_INFORMATION)NameBuffer)->NameLength;
    }
    else
    {
        Name->Buffer = ((PKEY_BASIC_INFORMATION)NameBuffer)->Name;
        Name->Length = (USHORT)((PKEY_BASIC_INFORMATION)NameBuffer)->NameLength;
    }
    Name->MaximumLength = Name->Length;
    return STATUS_SUCCESS;
}

/* The fixed part of KeyFullInformation: counts and maxima */
static
NTSTATUS
CmpQueryKeyCounts(
    _In_ PCM_KEY_BODY Body,
    _Out_ PKEY_FULL_INFORMATION Full)
{
    NTSTATUS Status;
    ULONG Got;

    Status = CmpTransQueryKey(Body, KeyFullInformation, Full, FIELD_OFFSET(KEY_FULL_INFORMATION, Class), &Got);
    return Status == STATUS_BUFFER_OVERFLOW ? STATUS_SUCCESS : Status;
}

/*
 * The merged list of a virtualized key is every entry of First followed by the entries of Second
 * that First does not hold. Win11 lists subkeys machine first and values store first (measured).
 */
static
VOID
CmpMergeOrder(
    _In_ PCM_KEY_BODY KeyBody,
    _In_ PCM_KEY_BODY Store,
    _In_ BOOLEAN Values,
    _Out_ PCM_KEY_BODY *First,
    _Out_ PCM_KEY_BODY *Second)
{
    *First = Values ? Store : KeyBody;
    *Second = Values ? KeyBody : Store;
}

/*
 * Enumeration through a virtualized handle, in the merged order. Returns FALSE (and touches
 * nothing) when the caller has no store key, so the plain machine enumeration runs.
 */
BOOLEAN
NTAPI
CmpEnumerateVirtualKey(
    _In_ PCM_KEY_BODY KeyBody,
    _In_ BOOLEAN Values,
    _In_ ULONG Index,
    _In_ ULONG Class,
    _Out_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG ResultLength,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PNTSTATUS Status)
{
    KEY_FULL_INFORMATION Full;
    PCM_KEY_BODY Store, First, Second;
    PVOID NameBuffer = NULL;
    UNICODE_STRING Name;
    ULONG FirstCount, Entry, Skip;

    if (!NT_SUCCESS(CmpReferenceStoreOfKeyBody(KeyBody, Values ? KEY_QUERY_VALUE : KEY_ENUMERATE_SUB_KEYS,
                                               FALSE, PreviousMode, &Store)))
    {
        return FALSE;
    }
    CmpMergeOrder(KeyBody, Store, Values, &First, &Second);

    *Status = CmpQueryKeyCounts(First, &Full);
    if (!NT_SUCCESS(*Status))
        goto Quickie;
    FirstCount = Values ? Full.Values : Full.SubKeys;
    if (Index < FirstCount)
    {
        *Status = CmpEnumerateOne(First, Values, Index, Class, Buffer, Length, ResultLength);
        goto Quickie;
    }

    NameBuffer = ExAllocatePoolWithTag(PagedPool, CM_ENUM_NAME_BUFFER_SIZE, TAG_CM);
    if (!NameBuffer)
    {
        *Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }

    Skip = Index - FirstCount;
    for (Entry = 0;; Entry++)
    {
        *Status = CmpEnumerateName(Second, Values, Entry, NameBuffer, &Name);
        if (!NT_SUCCESS(*Status))
            break;
        if (CmpStoreShadows(First, Values, &Name))
            continue;
        if (Skip-- == 0)
        {
            *Status = CmpEnumerateOne(Second, Values, Entry, Class, Buffer, Length, ResultLength);
            break;
        }
    }

Quickie:
    if (NameBuffer)
        ExFreePoolWithTag(NameBuffer, TAG_CM);
    ObDereferenceObject(Store);
    return TRUE;
}

/* How many of Count entries of Second are not held by First */
static
NTSTATUS
CmpCountUnshadowed(
    _In_ PCM_KEY_BODY First,
    _In_ PCM_KEY_BODY Second,
    _In_ BOOLEAN Values,
    _In_ ULONG Count,
    _Inout_ PVOID NameBuffer,
    _Out_ PULONG Unshadowed)
{
    UNICODE_STRING Name;
    NTSTATUS Status;
    ULONG Entry;

    *Unshadowed = 0;
    for (Entry = 0; Entry < Count; Entry++)
    {
        Status = CmpEnumerateName(Second, Values, Entry, NameBuffer, &Name);
        if (Status == STATUS_NO_MORE_ENTRIES)
            break;
        if (!NT_SUCCESS(Status))
            return Status;
        if (!CmpStoreShadows(First, Values, &Name))
            (*Unshadowed)++;
    }
    return STATUS_SUCCESS;
}

/*
 * The counts of a virtualized key as its merged enumeration shows it: each subkey and value once.
 * The maxima cover the machine key and the store key. FALSE when the caller has no store key.
 */
BOOLEAN
NTAPI
CmpQueryVirtualKeyCounts(
    _In_ PCM_KEY_BODY KeyBody,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PKEY_FULL_INFORMATION Merged,
    _Out_ PNTSTATUS Status)
{
    KEY_FULL_INFORMATION Real, Virtual;
    PCM_KEY_BODY Store, First, Second;
    PVOID NameBuffer;
    ULONG Extra;

    if (!NT_SUCCESS(CmpReferenceStoreOfKeyBody(KeyBody, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS, FALSE,
                                               PreviousMode, &Store)))
    {
        return FALSE;
    }

    NameBuffer = ExAllocatePoolWithTag(PagedPool, CM_ENUM_NAME_BUFFER_SIZE, TAG_CM);
    if (!NameBuffer)
    {
        *Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quickie;
    }
    *Status = CmpQueryKeyCounts(KeyBody, &Real);
    if (NT_SUCCESS(*Status))
        *Status = CmpQueryKeyCounts(Store, &Virtual);
    if (!NT_SUCCESS(*Status))
        goto Quickie;

    *Merged = Real;
    CmpMergeOrder(KeyBody, Store, FALSE, &First, &Second);
    *Status = CmpCountUnshadowed(First, Second, FALSE, Virtual.SubKeys, NameBuffer, &Extra);
    if (!NT_SUCCESS(*Status))
        goto Quickie;
    Merged->SubKeys = Real.SubKeys + Extra;
    CmpMergeOrder(KeyBody, Store, TRUE, &First, &Second);
    *Status = CmpCountUnshadowed(First, Second, TRUE, Real.Values, NameBuffer, &Extra);
    if (!NT_SUCCESS(*Status))
        goto Quickie;
    Merged->Values = Virtual.Values + Extra;
    Merged->MaxNameLen = max(Real.MaxNameLen, Virtual.MaxNameLen);
    Merged->MaxClassLen = max(Real.MaxClassLen, Virtual.MaxClassLen);
    Merged->MaxValueNameLen = max(Real.MaxValueNameLen, Virtual.MaxValueNameLen);
    Merged->MaxValueDataLen = max(Real.MaxValueDataLen, Virtual.MaxValueDataLen);

Quickie:
    if (NameBuffer)
        ExFreePoolWithTag(NameBuffer, TAG_CM);
    ObDereferenceObject(Store);
    return TRUE;
}
