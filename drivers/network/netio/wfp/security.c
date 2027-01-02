/*
 * PROJECT:     LiberNT WFP engine
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The engine's own security descriptor and the entry points that read and write it
 * COPYRIGHT:   Copyright 2027 Ahmed ARIF <arif.ing@outlook.com>
 */

/*
 * The descriptor itself is laid out by the Rust side (wfp/pend-rs, sdbuild.rs) from the masks and
 * aces measured on Windows 11 26100. This file owns its memory and its lifetime, and asks the
 * kernel - never Rust, and never itself - whether a caller may read or write it.
 *
 * It is built once, in WfpInitialize, rather than at the first query. Built lazily, two callers
 * arriving together would either race to allocate it or need a second lock to stop them, and the
 * descriptor cannot change between boot and first use anyway.
 *
 * It is never freed, because netio has no unload path to free it from - the net buffer list pool
 * beside it is not freed either. That is the existing shape of the driver's one-time state rather
 * than an oversight here; when an unload path appears this allocation belongs in it.
 *
 * ON WHO IS ACTUALLY CHECKED. A kernel-mode caller of these exports is a driver, and
 * SeAccessCheck grants a KernelMode caller everything - which is right, and is what Windows does.
 * The access check here therefore bites on the user-mode path, which arrives through the WFP
 * device's ioctl with PreviousMode UserMode, and that is the path measured on Windows: a standard
 * user opening the engine SUCCEEDS (the engine grants Everyone the classify and open rights) and
 * then gets access denied from everything else. We report STATUS_ACCESS_DENIED, which is the
 * Win32 ERROR_ACCESS_DENIED that the measurement saw - NOT an FWP_E_ code, which is what a reader
 * of the FWP error list would reach for first.
 */

#include "wfp.h"
#include <reactos/debug.h>

#ifndef WFP_PEND_NO_RUST
/* sdbuild.rs */
NTSTATUS __cdecl WfpSdBuildEngineDescriptor(PUCHAR Out, ULONG OutCap, PULONG OutLen);
ULONG __cdecl WfpSdEngineDescriptorBytes(VOID);
#else
/*
 * Built without the Rust part, so there is no descriptor builder. Nothing here lays a descriptor
 * out in C instead: the layout and the measured masks are expressed in one place, and a second
 * implementation that drifted from it would be a guess carrying the authority of an answer. This
 * configuration therefore has no descriptors at all. Every query finds none and refuses - the same
 * answer a caller already gets for an object kind this engine does not keep - and nothing becomes
 * more permissive, because the access check is only ever reached with a descriptor to check
 * against.
 */
static
NTSTATUS
WfpSdBuildEngineDescriptor(PUCHAR Out, ULONG OutCap, PULONG OutLen)
{
    UNREFERENCED_PARAMETER(Out);
    UNREFERENCED_PARAMETER(OutCap);

    if (OutLen != NULL)
    {
        *OutLen = 0;
    }
    return STATUS_NOT_SUPPORTED;
}

static
ULONG
WfpSdEngineDescriptorBytes(VOID)
{
    return 0;
}
#endif

/*
 * The engine descriptor. Allocated once and never reallocated in place: a Set swaps a whole new
 * allocation in under WfpLock and frees the old one afterwards, so a reader that already has the
 * pointer is never looking at memory being rewritten under it.
 */
static PUCHAR WfpEngineSd;
static ULONG WfpEngineSdBytes;

/* The stored objects' descriptors. Declared here because WfpSecurityInitialize, above the store
   itself, initialises the list. */
static LIST_ENTRY WfpSdStore;

/*
 * WFP rights are specific, not generic: nothing in a descriptor built here carries a GENERIC_ bit.
 * A caller may still ask with one, so the mapping exists - and it maps generic-all to the full
 * measured administrator mask rather than to GENERIC_ALL, so that asking generically cannot
 * obtain more than the most privileged measured ace grants.
 */
#define WFP_ACTRL_ALL        0x000007FF
#define WFP_ACTRL_READ_ALL   0x000003F4
static const GENERIC_MAPPING WfpGenericMapping =
{
    STANDARD_RIGHTS_READ | WFP_ACTRL_READ_ALL,
    STANDARD_RIGHTS_WRITE | WFP_ACTRL_ALL,
    STANDARD_RIGHTS_EXECUTE,
    STANDARD_RIGHTS_ALL | WFP_ACTRL_ALL
};

/*
 * Builds the engine descriptor. Called from WfpInitialize, once, before anything can query it.
 * A failure here is not fatal to the engine: every query then reports that there is no descriptor,
 * which is honest, rather than the engine refusing to start.
 */
VOID
WfpSecurityInitialize(VOID)
{
    ULONG Bytes = WfpSdEngineDescriptorBytes();
    ULONG Written = 0;
    PUCHAR Sd;
    NTSTATUS Status;

    InitializeListHead(&WfpSdStore);

    if (Bytes == 0)
    {
        /*
         * No builder in this configuration, so there is no descriptor to publish, and a zero-byte
         * allocation below would be a trap rather than an empty one. The store above is still
         * initialised: the delete and commit paths talk to it either way, it simply stays empty.
         */
        return;
    }

    Sd = ExAllocatePoolZero(NonPagedPoolNx, Bytes, WFP_TAG);
    if (Sd == NULL)
    {
        DbgPrint("WFP: no memory for the engine security descriptor\n");
        return;
    }

    Status = WfpSdBuildEngineDescriptor(Sd, Bytes, &Written);
    if (!NT_SUCCESS(Status) || Written == 0)
    {
        DbgPrint("WFP: the engine security descriptor could not be built: %lx\n", Status);
        ExFreePoolWithTag(Sd, WFP_TAG);
        return;
    }

    WfpEngineSd = Sd;
    WfpEngineSdBytes = Written;
}

/*
 * Asks the kernel whether the calling subject holds Desired against Sd.
 *
 * The decision is SeAccessCheck's alone. A KernelMode caller is granted everything by it, which is
 * deliberate: these are kernel exports and a driver calling them is already privileged.
 */
static
NTSTATUS
WfpSecurityCheck(
    _In_ PSECURITY_DESCRIPTOR Sd,
    _In_ ACCESS_MASK Desired)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    ACCESS_MASK Granted = 0;
    NTSTATUS Status = STATUS_ACCESS_DENIED;
    BOOLEAN Allowed;

    PAGED_CODE();

    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);

    Allowed = SeAccessCheck(Sd,
                            &Subject,
                            TRUE,
                            Desired,
                            0,
                            NULL,
                            (PGENERIC_MAPPING)&WfpGenericMapping,
                            ExGetPreviousMode(),
                            &Granted,
                            &Status);

    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);

    /* SeAccessCheck reports the reason in Status; do not invent a different one. */
    return Allowed ? STATUS_SUCCESS : Status;
}

/*
 * Hands back a copy of Sd, with the parts the caller asked for pointed into that copy.
 *
 * The caller frees the copy with FwpmFreeMemory0 and nothing else: the SID and ACL pointers are
 * interior to it, exactly as the documented contract says, so freeing any of them would be
 * freeing the middle of an allocation.
 */
static
NTSTATUS
WfpSecurityCopyOut(
    _In_reads_bytes_(Bytes) PUCHAR Sd,
    _In_ ULONG Bytes,
    _In_ SECURITY_INFORMATION Information,
    _Outptr_result_maybenull_ PSID *SidOwner,
    _Outptr_result_maybenull_ PSID *SidGroup,
    _Outptr_result_maybenull_ PACL *Dacl,
    _Outptr_result_maybenull_ PACL *Sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *SecurityDescriptor)
{
    PISECURITY_DESCRIPTOR_RELATIVE Copy;

    Copy = ExAllocatePoolWithTag(NonPagedPoolNx, Bytes, WFP_TAG);
    if (Copy == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Copy, Sd, Bytes);

    *SecurityDescriptor = Copy;

    /* Only what was asked for is pointed at; the rest stay NULL even though the copy holds them. */
    if (SidOwner != NULL && (Information & OWNER_SECURITY_INFORMATION) && Copy->Owner != 0)
    {
        *SidOwner = (PSID)((PUCHAR)Copy + Copy->Owner);
    }
    if (SidGroup != NULL && (Information & GROUP_SECURITY_INFORMATION) && Copy->Group != 0)
    {
        *SidGroup = (PSID)((PUCHAR)Copy + Copy->Group);
    }
    if (Dacl != NULL && (Information & DACL_SECURITY_INFORMATION) && Copy->Dacl != 0)
    {
        *Dacl = (PACL)((PUCHAR)Copy + Copy->Dacl);
    }
    if (Sacl != NULL && (Information & SACL_SECURITY_INFORMATION) && Copy->Sacl != 0)
    {
        *Sacl = (PACL)((PUCHAR)Copy + Copy->Sacl);
    }
    return STATUS_SUCCESS;
}

/* The access a query needs, by what it asks to see. Reading a SACL is the audit policy and needs
   the privilege rather than a right, which we do not grant at all yet - so asking for one is
   refused outright instead of quietly returning a descriptor without it. */
static
NTSTATUS
WfpSecurityQueryAccess(
    _In_ SECURITY_INFORMATION Information,
    _Out_ PACCESS_MASK Desired)
{
    if (Information & SACL_SECURITY_INFORMATION)
    {
        return STATUS_PRIVILEGE_NOT_HELD;
    }
    if ((Information & (OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION |
                        DACL_SECURITY_INFORMATION)) == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *Desired = READ_CONTROL;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
FwpmEngineGetSecurityInfo0(
    _In_ HANDLE engineHandle,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    ACCESS_MASK Desired = 0;
    NTSTATUS Status;
    KIRQL OldIrql;
    PUCHAR Sd;
    ULONG Bytes;

    PAGED_CODE();

    if (securityDescriptor == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Cleared first: a caller that ignores the status must not be left holding stale pointers. */
    *securityDescriptor = NULL;
    if (sidOwner != NULL) *sidOwner = NULL;
    if (sidGroup != NULL) *sidGroup = NULL;
    if (dacl != NULL) *dacl = NULL;
    if (sacl != NULL) *sacl = NULL;

    Status = WfpSecurityQueryAccess(securityInfo, &Desired);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    WfpInitialize();

    /*
     * The handle check and taking the descriptor happen under the one lock, as every other entry
     * point here does it. The lock is then dropped before the access check, because SeAccessCheck
     * must run at PASSIVE_LEVEL and a spin lock raises to DISPATCH_LEVEL.
     *
     * Holding this pointer with the lock dropped is safe for ONE reason only: WfpEngineSd is
     * published once at initialisation and is never freed, so there is nothing to race with. It
     * is NOT safe merely because a writer would swap the pointer rather than rewrite the bytes -
     * a writer that swapped the pointer and freed the old descriptor would leave this reader on
     * freed memory, which is a use-after-free that this comment would otherwise appear to bless.
     * Anything that ever makes this descriptor replaceable needs a reference count or a rundown
     * protection around the read, or must deliberately leak the old descriptor.
     */
    KeAcquireSpinLock(&WfpLock, &OldIrql);
    if (!WfpSessionExistsLocked(engineHandle))
    {
        KeReleaseSpinLock(&WfpLock, OldIrql);
        return STATUS_INVALID_HANDLE;
    }
    Sd = WfpEngineSd;
    Bytes = WfpEngineSdBytes;
    KeReleaseSpinLock(&WfpLock, OldIrql);

    if (Sd == NULL)
    {
        return STATUS_NOT_FOUND;
    }

    Status = WfpSecurityCheck(Sd, Desired);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    return WfpSecurityCopyOut(Sd, Bytes, securityInfo, sidOwner, sidGroup, dacl, sacl,
                              securityDescriptor);
}

/*
 * Writing the engine descriptor is not implemented, and this refuses rather than reporting a
 * success it did not perform.
 *
 * It deliberately refuses BEFORE any access check. Checking first and refusing afterwards would
 * answer a different question than it appears to: a caller could tell WRITE_DAC from its absence
 * by whether it got access-denied or not-supported, which is an oracle for the engine's own
 * descriptor. Applying a new descriptor means composing it from the caller's parts, validating it,
 * swapping it under WfpLock and freeing the old one once no reader can hold it; that arrives with
 * the per-object store, and the check belongs with it.
 */
NTSTATUS
NTAPI
FwpmEngineSetSecurityInfo0(
    _In_ HANDLE engineHandle,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}

/* ======================= The descriptors of stored objects =======================
 *
 * An object's descriptor cannot live in the object's own allocation. Objects are allocated as a
 * header plus their management data, sized once at add time, while a descriptor has to be
 * replaceable by a larger one - and that allocation arithmetic is exactly what the provider-add
 * overflow fix hardened, so it is the last place to start adding variable-length data to.
 * Hanging a pointer off each object instead would touch every lifetime site, and the free paths
 * are scattered across engine.c including deferred free lists.
 *
 * So the descriptors live here, in one list keyed by object type and key, and only the add,
 * delete, commit and abort paths touch it.
 *
 * TRANSACTIONS. Objects are transactional: an add inside a transaction is marked uncommitted and
 * an abort removes it. A descriptor stored for an object that never existed would be inherited by
 * the next object created with the same key, which is someone else's policy applied to a
 * stranger's object, so entries are marked uncommitted on the same terms and an abort drops them.
 */

typedef struct _WFP_SD_ENTRY
{
    LIST_ENTRY Link;
    ULONG Type;
    GUID Key;
    BOOLEAN Uncommitted;
    BOOLEAN DeletePending;
    ULONG Bytes;
    UCHAR Sd[ANYSIZE_ARRAY];
} WFP_SD_ENTRY, *PWFP_SD_ENTRY;

#ifndef WFP_PEND_NO_RUST
/* sdbuild.rs */
NTSTATUS __cdecl WfpSdBuildObjectDescriptor(PUCHAR Out, ULONG OutCap, const UCHAR *Group,
                                            ULONG GroupLen, const UCHAR *ExplicitAces,
                                            ULONG ExplicitLen, USHORT ExplicitCount,
                                            PULONG OutLen);
ULONG __cdecl WfpSdObjectDescriptorBytes(ULONG GroupLen, ULONG ExplicitLen);
#else
/* See the note on the engine builder above: this build records no descriptor, rather than
   building one a second way. */
static
NTSTATUS
WfpSdBuildObjectDescriptor(PUCHAR Out, ULONG OutCap, const UCHAR *Group,
                           ULONG GroupLen, const UCHAR *ExplicitAces,
                           ULONG ExplicitLen, USHORT ExplicitCount,
                           PULONG OutLen)
{
    UNREFERENCED_PARAMETER(Out);
    UNREFERENCED_PARAMETER(OutCap);
    UNREFERENCED_PARAMETER(Group);
    UNREFERENCED_PARAMETER(GroupLen);
    UNREFERENCED_PARAMETER(ExplicitAces);
    UNREFERENCED_PARAMETER(ExplicitLen);
    UNREFERENCED_PARAMETER(ExplicitCount);

    if (OutLen != NULL)
    {
        *OutLen = 0;
    }
    return STATUS_NOT_SUPPORTED;
}

static
ULONG
WfpSdObjectDescriptorBytes(ULONG GroupLen, ULONG ExplicitLen)
{
    UNREFERENCED_PARAMETER(GroupLen);
    UNREFERENCED_PARAMETER(ExplicitLen);

    return 0;
}
#endif

/* Caller holds WfpLock. */
static
PWFP_SD_ENTRY
WfpSdFindLocked(
    _In_ ULONG Type,
    _In_ const GUID *Key)
{
    PLIST_ENTRY Entry;
    PWFP_SD_ENTRY Sd;

    for (Entry = WfpSdStore.Flink; Entry != &WfpSdStore; Entry = Entry->Flink)
    {
        Sd = CONTAINING_RECORD(Entry, WFP_SD_ENTRY, Link);
        if (Sd->Type == Type && RtlEqualMemory(&Sd->Key, Key, sizeof(GUID)))
        {
            return Sd;
        }
    }
    return NULL;
}

/*
 * The primary group of the thread adding the object.
 *
 * Measured: an object added with no descriptor carries the ADDING caller's primary group, not a
 * fixed one. Only this thread knows it, which is why it is captured at add time and stored rather
 * than worked out later when the descriptor is read.
 *
 * Runs at PASSIVE_LEVEL and allocates, so it must be called before the lock is taken.
 */
static
NTSTATUS
WfpSdCallerPrimaryGroup(
    _Out_writes_bytes_to_(Capacity, *Length) PUCHAR Buffer,
    _In_ ULONG Capacity,
    _Out_ PULONG Length)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    PTOKEN_PRIMARY_GROUP Group = NULL;
    NTSTATUS Status;
    ULONG SidBytes;

    PAGED_CODE();

    *Length = 0;

    SeCaptureSubjectContext(&Subject);
    SeLockSubjectContext(&Subject);
    Status = SeQueryInformationToken(SeQuerySubjectContextToken(&Subject),
                                     TokenPrimaryGroup,
                                     (PVOID *)&Group);
    SeUnlockSubjectContext(&Subject);
    SeReleaseSubjectContext(&Subject);

    if (!NT_SUCCESS(Status))
    {
        return Status;
    }
    if (Group->PrimaryGroup == NULL || !RtlValidSid(Group->PrimaryGroup))
    {
        ExFreePool(Group);
        return STATUS_INVALID_SID;
    }

    SidBytes = RtlLengthSid(Group->PrimaryGroup);
    if (SidBytes > Capacity)
    {
        ExFreePool(Group);
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlCopyMemory(Buffer, Group->PrimaryGroup, SidBytes);
    ExFreePool(Group);

    *Length = SidBytes;
    return STATUS_SUCCESS;
}

/*
 * Records the descriptor for an object being added, marked uncommitted.
 *
 * A caller-supplied descriptor is not accepted yet: the measured behaviour keeps the caller's
 * aces AND appends the engine's inheritable ones, which needs the caller's acl to be validated
 * and copied in kernel memory first. Until then the stored descriptor is the one Windows gives an
 * object added with no descriptor, which is what the user-mode side currently permits anyway,
 * since it refuses an explicit descriptor outright rather than ignoring it.
 *
 * A failure here does not fail the add. An object with no stored descriptor is read as having
 * none, which is a refusal to answer rather than a claim that it is unprotected.
 */
NTSTATUS
WfpSecurityStoreAdd(
    _In_ ULONG Type,
    _In_ const GUID *Key)
{
    UCHAR Group[SECURITY_MAX_SID_SIZE];
    ULONG GroupLen = 0, Bytes, Written = 0;
    PWFP_SD_ENTRY Entry, Stale;
    KIRQL OldIrql;
    NTSTATUS Status;

    PAGED_CODE();

    if (Type >= WFP_SD_OBJECT_MAX || Key == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = WfpSdCallerPrimaryGroup(Group, sizeof(Group), &GroupLen);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Bytes = WfpSdObjectDescriptorBytes(GroupLen, 0);
    Entry = ExAllocatePoolZero(NonPagedPoolNx, FIELD_OFFSET(WFP_SD_ENTRY, Sd) + Bytes, WFP_TAG);
    if (Entry == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = WfpSdBuildObjectDescriptor(Entry->Sd, Bytes, Group, GroupLen, NULL, 0, 0, &Written);
    if (!NT_SUCCESS(Status) || Written == 0)
    {
        ExFreePoolWithTag(Entry, WFP_TAG);
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    }
    Entry->Type = Type;
    Entry->Key = *Key;
    Entry->Bytes = Written;
    Entry->Uncommitted = TRUE;

    KeAcquireSpinLock(&WfpLock, &OldIrql);
    /* A key may be reused after its object was deleted. Any descriptor still sitting under it
       belongs to the object that is gone, and must not be inherited by this one. */
    Stale = WfpSdFindLocked(Type, Key);
    if (Stale != NULL)
    {
        RemoveEntryList(&Stale->Link);
    }
    InsertTailList(&WfpSdStore, &Entry->Link);
    KeReleaseSpinLock(&WfpLock, OldIrql);

    if (Stale != NULL)
    {
        ExFreePoolWithTag(Stale, WFP_TAG);
    }
    return STATUS_SUCCESS;
}

/*
 * Marks the descriptor of an object being deleted.
 *
 * It is not dropped here. A delete only marks the object - WFP_STATE_DELETE_PENDING - and the
 * object is not removed until the transaction commits. Dropping the descriptor now would lose it
 * for an object that survives an abort, leaving a live object with no recorded protection.
 */
VOID
WfpSecurityStoreMarkDeleteLocked(
    _In_ ULONG Type,
    _In_ const GUID *Key)
{
    PWFP_SD_ENTRY Entry;

    if (Type >= WFP_SD_OBJECT_MAX || Key == NULL)
    {
        return;
    }

    Entry = WfpSdFindLocked(Type, Key);
    if (Entry != NULL)
    {
        Entry->DeletePending = TRUE;
    }
}

/*
 * Applies a commit to the store: the objects added are now real, and the objects marked for
 * deletion are gone, so their descriptors go with them.
 *
 * Called at the end of the engine's own commit, which is the single point both an explicit
 * transaction and an implicit one pass through. Hooking the public transaction call instead would
 * miss every add made outside an explicit transaction, leaving those entries uncommitted for ever
 * and letting an unrelated abort delete them.
 */
VOID
WfpSecurityStoreCommit(VOID)
{
    LIST_ENTRY Dead;
    PLIST_ENTRY Entry, Next;
    PWFP_SD_ENTRY Sd;
    KIRQL OldIrql;

    InitializeListHead(&Dead);

    KeAcquireSpinLock(&WfpLock, &OldIrql);
    for (Entry = WfpSdStore.Flink; Entry != &WfpSdStore; Entry = Next)
    {
        Next = Entry->Flink;
        Sd = CONTAINING_RECORD(Entry, WFP_SD_ENTRY, Link);
        if (Sd->DeletePending)
        {
            RemoveEntryList(&Sd->Link);
            InsertTailList(&Dead, &Sd->Link);
        }
        else
        {
            Sd->Uncommitted = FALSE;
        }
    }
    KeReleaseSpinLock(&WfpLock, OldIrql);

    while (!IsListEmpty(&Dead))
    {
        Entry = RemoveHeadList(&Dead);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, WFP_SD_ENTRY, Link), WFP_TAG);
    }
}

/*
 * Drops the descriptors of objects the abort removed.
 *
 * Called beside WfpAbort rather than inside it: that function collects the objects it unlinks on
 * its own free list and frees them after dropping the lock, and these entries are not of that
 * type. Doing the same thing here separately keeps both loops freeing only what they allocated.
 */
VOID
WfpSecurityStoreAbort(VOID)
{
    LIST_ENTRY Dead;
    PLIST_ENTRY Entry, Next;
    PWFP_SD_ENTRY Sd;
    KIRQL OldIrql;

    InitializeListHead(&Dead);

    KeAcquireSpinLock(&WfpLock, &OldIrql);
    for (Entry = WfpSdStore.Flink; Entry != &WfpSdStore; Entry = Next)
    {
        Next = Entry->Flink;
        Sd = CONTAINING_RECORD(Entry, WFP_SD_ENTRY, Link);
        if (Sd->Uncommitted)
        {
            RemoveEntryList(&Sd->Link);
            InsertTailList(&Dead, &Sd->Link);
        }
        else
        {
            /* The object survives the abort, so its descriptor must survive with it. */
            Sd->DeletePending = FALSE;
        }
    }
    KeReleaseSpinLock(&WfpLock, OldIrql);

    while (!IsListEmpty(&Dead))
    {
        Entry = RemoveHeadList(&Dead);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, WFP_SD_ENTRY, Link), WFP_TAG);
    }
}

/*
 * Reads a stored object's descriptor.
 *
 * The descriptor is COPIED OUT while the lock is held, rather than the pointer being carried past
 * it. Unlike the engine's descriptor, which is published once and never freed, a stored entry is
 * freed when its object is deleted, so a reader holding the pointer after the lock was dropped
 * would be reading freed memory as soon as another thread deleted the object.
 *
 * The size is read first, the lock is dropped to allocate - allocating under a spin lock raises
 * the bar on every other engine operation - and then the entry is looked up again and the size
 * re-checked, because the object may have been deleted or replaced meanwhile. A mismatch is
 * retried rather than assumed benign.
 */
static
NTSTATUS
WfpSecurityStoreCopy(
    _In_ ULONG Type,
    _In_ const GUID *Key,
    _Outptr_result_maybenull_ PUCHAR *Copy,
    _Out_ PULONG Bytes)
{
    PWFP_SD_ENTRY Entry;
    PUCHAR Buffer = NULL;
    ULONG Size = 0;
    KIRQL OldIrql;
    ULONG Attempt;

    PAGED_CODE();

    *Copy = NULL;
    *Bytes = 0;

    for (Attempt = 0; Attempt < 4; Attempt++)
    {
        KeAcquireSpinLock(&WfpLock, &OldIrql);
        Entry = WfpSdFindLocked(Type, Key);
        if (Entry == NULL)
        {
            KeReleaseSpinLock(&WfpLock, OldIrql);
            if (Buffer != NULL)
            {
                ExFreePoolWithTag(Buffer, WFP_TAG);
            }
            return STATUS_NOT_FOUND;
        }
        if (Buffer != NULL && Entry->Bytes == Size)
        {
            RtlCopyMemory(Buffer, Entry->Sd, Size);
            KeReleaseSpinLock(&WfpLock, OldIrql);
            *Copy = Buffer;
            *Bytes = Size;
            return STATUS_SUCCESS;
        }
        Size = Entry->Bytes;
        KeReleaseSpinLock(&WfpLock, OldIrql);

        if (Buffer != NULL)
        {
            ExFreePoolWithTag(Buffer, WFP_TAG);
        }
        Buffer = ExAllocatePoolWithTag(NonPagedPoolNx, Size, WFP_TAG);
        if (Buffer == NULL)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    /* Four rounds of the size changing under us is not contention, it is something wrong. */
    ExFreePoolWithTag(Buffer, WFP_TAG);
    return STATUS_UNSUCCESSFUL;
}

/* The shared body of the per-type Get entry points. */
static
NTSTATUS
WfpSecurityGetByKey(
    _In_ HANDLE EngineHandle,
    _In_ ULONG Type,
    _In_opt_ const GUID *Key,
    _In_ SECURITY_INFORMATION Information,
    _Outptr_result_maybenull_ PSID *SidOwner,
    _Outptr_result_maybenull_ PSID *SidGroup,
    _Outptr_result_maybenull_ PACL *Dacl,
    _Outptr_result_maybenull_ PACL *Sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *SecurityDescriptor)
{
    ACCESS_MASK Desired = 0;
    PUCHAR Copy = NULL;
    ULONG Bytes = 0;
    NTSTATUS Status;
    KIRQL OldIrql;

    PAGED_CODE();

    if (SecurityDescriptor == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *SecurityDescriptor = NULL;
    if (SidOwner != NULL) *SidOwner = NULL;
    if (SidGroup != NULL) *SidGroup = NULL;
    if (Dacl != NULL) *Dacl = NULL;
    if (Sacl != NULL) *Sacl = NULL;

    /* A null key asks for the type's own container descriptor rather than one object's. Nothing
       here has measured what that carries, so it is refused instead of being answered with an
       object descriptor that would look authoritative. */
    if (Key == NULL)
    {
        return STATUS_NOT_SUPPORTED;
    }

    Status = WfpSecurityQueryAccess(Information, &Desired);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    WfpInitialize();

    KeAcquireSpinLock(&WfpLock, &OldIrql);
    if (!WfpSessionExistsLocked(EngineHandle))
    {
        KeReleaseSpinLock(&WfpLock, OldIrql);
        return STATUS_INVALID_HANDLE;
    }
    KeReleaseSpinLock(&WfpLock, OldIrql);

    Status = WfpSecurityStoreCopy(Type, Key, &Copy, &Bytes);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    /* The check runs against the copy, which is this thread's alone, so nothing can replace the
       descriptor between the check and the answer. */
    Status = WfpSecurityCheck(Copy, Desired);
    if (NT_SUCCESS(Status))
    {
        Status = WfpSecurityCopyOut(Copy, Bytes, Information, SidOwner, SidGroup, Dacl, Sacl,
                                    SecurityDescriptor);
    }
    ExFreePoolWithTag(Copy, WFP_TAG);
    return Status;
}

NTSTATUS
NTAPI
FwpmProviderGetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    return WfpSecurityGetByKey(engineHandle, WFP_SD_PROVIDER, key, securityInfo, sidOwner, sidGroup,
                               dacl, sacl, securityDescriptor);
}

/*
 * Writing a stored object's descriptor is not implemented, and refuses before any access check,
 * for the same reason the engine's setter does: checking first and refusing afterwards would let
 * a caller tell WRITE_DAC from its absence by the status it gets back, which is an oracle for the
 * object's protection.
 */
NTSTATUS
NTAPI
FwpmProviderSetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
FwpmSubLayerGetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    return WfpSecurityGetByKey(engineHandle, WFP_SD_SUBLAYER, key, securityInfo, sidOwner, sidGroup,
                               dacl, sacl, securityDescriptor);
}

NTSTATUS
NTAPI
FwpmSubLayerSetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
FwpmCalloutGetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    return WfpSecurityGetByKey(engineHandle, WFP_SD_CALLOUT, key, securityInfo, sidOwner, sidGroup,
                               dacl, sacl, securityDescriptor);
}

NTSTATUS
NTAPI
FwpmCalloutSetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
FwpmFilterGetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    return WfpSecurityGetByKey(engineHandle, WFP_SD_FILTER, key, securityInfo, sidOwner, sidGroup,
                               dacl, sacl, securityDescriptor);
}

NTSTATUS
NTAPI
FwpmFilterSetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}
