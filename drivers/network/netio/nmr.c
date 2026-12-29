/*
 * PROJECT:     NetIO driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Network Module Registrar (NMR)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clients and providers register the NPI they speak. When the second module of a matching pair
 * registers, the client is offered the provider (ClientAttachProvider) and attaches through
 * NmrClientAttachProvider, which asks the provider (ProviderAttachClient). Each pair is offered
 * exactly once: the module that registers second builds the bindings to every module that was
 * present when it was inserted, under the same lock.
 *
 * Deregistering either side detaches every binding of that module: both detach callbacks run,
 * either may return STATUS_PENDING and finish later through Nmr*DetachComplete. When both sides
 * are done the cleanup callbacks run and the binding is freed. A deregistration is complete when
 * its module has no binding left; NmrWaitFor*DeregisterComplete waits for that and frees the
 * module, so the handle is valid until the wait returns.
 *
 * The lock is a spin lock that only guards lists and state: no callback runs under it. A detach
 * completion may come at DISPATCH_LEVEL; the cleanup callbacks then run from a work item.
 */

#include <ntifs.h>
#include <ndis.h>
#include <netioddk.h>

#define NMR_TAG              'rmNR'
#define NMR_MODULE_MAGIC     0x4d524d4eu /* NMRM */
#define NMR_BINDING_MAGIC    0x42524d4eu /* NMRB */

typedef struct _NMR_MODULE
{
    ULONG Magic;
    LIST_ENTRY Link;
    BOOLEAN IsProvider;
    BOOLEAN Deregistering;
    PNPI_CLIENT_CHARACTERISTICS Client;
    PNPI_PROVIDER_CHARACTERISTICS Provider;
    PVOID Context;
    LIST_ENTRY Bindings;
    ULONG BindingCount;
    LONG References;            /* the owner until its wait returns, and a signaller inside KeSetEvent */
    KEVENT Deregistered;
} NMR_MODULE, *PNMR_MODULE;

typedef enum _NMR_BINDING_STATE
{
    NmrBindingOffered,  /* ClientAttachProvider is running */
    NmrBindingAttaching, /* NmrClientAttachProvider is asking the provider */
    NmrBindingAttached,
    NmrBindingDetaching,
} NMR_BINDING_STATE;

typedef struct _NMR_BINDING
{
    ULONG Magic;
    NMR_BINDING_STATE State;
    PNMR_MODULE ClientModule;
    PNMR_MODULE ProviderModule;
    LIST_ENTRY ClientLink;
    LIST_ENTRY ProviderLink;
    PVOID ClientBindingContext;
    PVOID ProviderBindingContext;
    BOOLEAN ClientDetached;
    BOOLEAN ProviderDetached;
    BOOLEAN DetachQueued;       /* someone has to start the detach once the offer ends */
    BOOLEAN OfferEnded;         /* ClientAttachProvider returned while an attach was still running */
    WORK_QUEUE_ITEM CleanupItem;
} NMR_BINDING, *PNMR_BINDING;

static KSPIN_LOCK NmrLock;
static LIST_ENTRY NmrClients;
static LIST_ENTRY NmrProviders;
static LONG NmrInitState;

static PVOID
NmrAllocate(SIZE_T Size)
{
    PVOID P = ExAllocatePoolWithTag(NonPagedPool, Size, NMR_TAG);
    if (P)
        RtlZeroMemory(P, Size);
    return P;
}

static VOID
NmrEnsureInitialized(VOID)
{
    if (InterlockedCompareExchange(&NmrInitState, 1, 0) == 0)
    {
        KeInitializeSpinLock(&NmrLock);
        InitializeListHead(&NmrClients);
        InitializeListHead(&NmrProviders);
        InterlockedExchange(&NmrInitState, 2);
        return;
    }
    while (NmrInitState != 2)
        YieldProcessor();
}

static PNPI_REGISTRATION_INSTANCE
NmrInstance(PNMR_MODULE Module)
{
    return Module->IsProvider ? &Module->Provider->ProviderRegistrationInstance
                              : &Module->Client->ClientRegistrationInstance;
}

static BOOLEAN
NmrSameNpi(PNMR_MODULE A, PNMR_MODULE B)
{
    PNPI_REGISTRATION_INSTANCE Ia = NmrInstance(A), Ib = NmrInstance(B);
    return Ia->NpiId && Ib->NpiId && RtlEqualMemory(Ia->NpiId, Ib->NpiId, sizeof(NPIID));
}

static VOID
NmrModuleRelease(PNMR_MODULE Module)
{
    if (InterlockedDecrement(&Module->References) == 0)
    {
        Module->Magic = 0;
        ExFreePoolWithTag(Module, NMR_TAG);
    }
}

/* The module's last binding is gone: wake its deregistration wait. The reference taken under the
 * lock keeps the module alive until KeSetEvent has returned, whatever the waiter does meanwhile. */
static VOID
NmrSignalDeregistered(PNMR_MODULE Module)
{
    KeSetEvent(&Module->Deregistered, IO_NO_INCREMENT, FALSE);
    NmrModuleRelease(Module);
}

/* Called with NmrLock held: the binding leaves both modules; returns the modules whose
 * deregistration this completes (NULL otherwise). */
static VOID
NmrUnlinkBindingLocked(PNMR_BINDING Binding, PNMR_MODULE *DoneClient, PNMR_MODULE *DoneProvider)
{
    PNMR_MODULE C = Binding->ClientModule, P = Binding->ProviderModule;

    RemoveEntryList(&Binding->ClientLink);
    RemoveEntryList(&Binding->ProviderLink);
    *DoneClient = (--C->BindingCount == 0 && C->Deregistering) ? C : NULL;
    *DoneProvider = (--P->BindingCount == 0 && P->Deregistering) ? P : NULL;
    if (*DoneClient)
        InterlockedIncrement(&C->References);
    if (*DoneProvider)
        InterlockedIncrement(&P->References);
}

static VOID
NmrFinishBinding(PNMR_BINDING Binding, BOOLEAN RunCleanup)
{
    PNMR_MODULE C = Binding->ClientModule, P = Binding->ProviderModule;
    PNMR_MODULE DoneClient, DoneProvider;
    KIRQL OldIrql;

    if (RunCleanup)
    {
        if (C->Client->ClientCleanupBindingContext)
            C->Client->ClientCleanupBindingContext(Binding->ClientBindingContext);
        if (P->Provider->ProviderCleanupBindingContext)
            P->Provider->ProviderCleanupBindingContext(Binding->ProviderBindingContext);
    }
    KeAcquireSpinLock(&NmrLock, &OldIrql);
    NmrUnlinkBindingLocked(Binding, &DoneClient, &DoneProvider);
    KeReleaseSpinLock(&NmrLock, OldIrql);
    Binding->Magic = 0;
    ExFreePoolWithTag(Binding, NMR_TAG);
    if (DoneClient)
        NmrSignalDeregistered(DoneClient);
    if (DoneProvider)
        NmrSignalDeregistered(DoneProvider);
}

static VOID NTAPI
NmrCleanupWorker(PVOID Context)
{
    NmrFinishBinding(Context, TRUE);
}

/* Both sides have detached: clean up now at PASSIVE_LEVEL, else from a work item. */
static VOID
NmrBindingDetached(PNMR_BINDING Binding)
{
    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        NmrFinishBinding(Binding, TRUE);
        return;
    }
    ExInitializeWorkItem(&Binding->CleanupItem, NmrCleanupWorker, Binding);
    ExQueueWorkItem(&Binding->CleanupItem, DelayedWorkQueue);
}

/* Records that one side has detached; TRUE when that was the last side. */
static BOOLEAN
NmrMarkDetached(PNMR_BINDING Binding, BOOLEAN ClientSide)
{
    KIRQL OldIrql;
    BOOLEAN Done;

    KeAcquireSpinLock(&NmrLock, &OldIrql);
    if (ClientSide)
        Binding->ClientDetached = TRUE;
    else
        Binding->ProviderDetached = TRUE;
    Done = Binding->ClientDetached && Binding->ProviderDetached;
    KeReleaseSpinLock(&NmrLock, OldIrql);
    return Done;
}

/* The binding is in NmrBindingDetaching and this caller owns starting it. PASSIVE_LEVEL. */
static VOID
NmrStartDetach(PNMR_BINDING Binding)
{
    NTSTATUS Status;
    BOOLEAN Done = FALSE;

    Status = Binding->ClientModule->Client->ClientDetachProvider(Binding->ClientBindingContext);
    if (Status != STATUS_PENDING)
        Done = NmrMarkDetached(Binding, TRUE);
    Status = Binding->ProviderModule->Provider->ProviderDetachClient(Binding->ProviderBindingContext);
    if (Status != STATUS_PENDING)
        Done = NmrMarkDetached(Binding, FALSE);
    if (Done)
        NmrBindingDetached(Binding);
}

/* Offers one provider to one client. The binding was created and linked by the caller. */
typedef enum _NMR_OFFER_END
{
    NmrOfferKeep,
    NmrOfferDrop,
    NmrOfferDetach,
} NMR_OFFER_END;

/* Called with NmrLock held once the offer is over and no attach is running: an offer that did not
 * attach is dropped, and a deregistration that came meanwhile starts its detach. */
static NMR_OFFER_END
NmrOfferEndLocked(PNMR_BINDING Binding)
{
    if (Binding->State != NmrBindingAttached)
        return NmrOfferDrop;
    if (Binding->DetachQueued)
    {
        Binding->State = NmrBindingDetaching;
        return NmrOfferDetach;
    }
    return NmrOfferKeep;
}

static VOID
NmrOfferEnd(PNMR_BINDING Binding, NMR_OFFER_END End)
{
    if (End == NmrOfferDrop)
        NmrFinishBinding(Binding, FALSE);
    else if (End == NmrOfferDetach)
        NmrStartDetach(Binding);
}

static VOID
NmrOffer(PNMR_BINDING Binding)
{
    PNMR_MODULE C = Binding->ClientModule, P = Binding->ProviderModule;
    NMR_OFFER_END End;
    KIRQL OldIrql;

    C->Client->ClientAttachProvider((HANDLE)Binding, C->Context, &P->Provider->ProviderRegistrationInstance);

    KeAcquireSpinLock(&NmrLock, &OldIrql);
    if (Binding->State == NmrBindingAttaching)
    {
        /* another thread is still inside NmrClientAttachProvider: the offer ends when it returns */
        Binding->OfferEnded = TRUE;
        KeReleaseSpinLock(&NmrLock, OldIrql);
        return;
    }
    End = NmrOfferEndLocked(Binding);
    KeReleaseSpinLock(&NmrLock, OldIrql);
    NmrOfferEnd(Binding, End);
}

static NTSTATUS
NmrRegister(BOOLEAN IsProvider, PVOID Characteristics, PVOID Context, PHANDLE Handle)
{
    PNMR_MODULE Module, Peer;
    PNMR_BINDING *Offers = NULL;
    ULONG Count = 0, Capacity = 0, i;
    PLIST_ENTRY Entry, Peers;
    KIRQL OldIrql;

    NmrEnsureInitialized();
    if (!Characteristics || !Handle)
        return STATUS_INVALID_PARAMETER;
    if (IsProvider ? !((PNPI_PROVIDER_CHARACTERISTICS)Characteristics)->ProviderAttachClient ||
                     !((PNPI_PROVIDER_CHARACTERISTICS)Characteristics)->ProviderDetachClient ||
                     !((PNPI_PROVIDER_CHARACTERISTICS)Characteristics)->ProviderRegistrationInstance.NpiId
                   : !((PNPI_CLIENT_CHARACTERISTICS)Characteristics)->ClientAttachProvider ||
                     !((PNPI_CLIENT_CHARACTERISTICS)Characteristics)->ClientDetachProvider ||
                     !((PNPI_CLIENT_CHARACTERISTICS)Characteristics)->ClientRegistrationInstance.NpiId)
        return STATUS_INVALID_PARAMETER;

    Module = NmrAllocate(sizeof(*Module));
    if (!Module)
        return STATUS_INSUFFICIENT_RESOURCES;
    Module->Magic = NMR_MODULE_MAGIC;
    Module->IsProvider = IsProvider;
    Module->Context = Context;
    if (IsProvider)
        Module->Provider = Characteristics;
    else
        Module->Client = Characteristics;
    Module->References = 1;
    InitializeListHead(&Module->Bindings);
    KeInitializeEvent(&Module->Deregistered, NotificationEvent, FALSE);

    /* Bindings are allocated outside the lock; retry with more room if peers arrived meanwhile. */
    for (;;)
    {
        ULONG Peers_ = 0;

        KeAcquireSpinLock(&NmrLock, &OldIrql);
        Peers = IsProvider ? &NmrClients : &NmrProviders;
        for (Entry = Peers->Flink; Entry != Peers; Entry = Entry->Flink)
        {
            Peer = CONTAINING_RECORD(Entry, NMR_MODULE, Link);
            if (!Peer->Deregistering && NmrSameNpi(Module, Peer))
                Peers_++;
        }
        if (Peers_ <= Capacity)
            break;
        KeReleaseSpinLock(&NmrLock, OldIrql);
        for (i = 0; i < Capacity; i++)
            ExFreePoolWithTag(Offers[i], NMR_TAG);
        if (Offers)
            ExFreePoolWithTag(Offers, NMR_TAG);
        Capacity = Peers_ + 4;
        Offers = NmrAllocate(Capacity * sizeof(PNMR_BINDING));
        for (i = 0; Offers && i < Capacity; i++)
        {
            Offers[i] = NmrAllocate(sizeof(NMR_BINDING));
            if (!Offers[i])
                break;
        }
        if (!Offers || i < Capacity)
        {
            while (Offers && i--)
                ExFreePoolWithTag(Offers[i], NMR_TAG);
            if (Offers)
                ExFreePoolWithTag(Offers, NMR_TAG);
            ExFreePoolWithTag(Module, NMR_TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    /* Still under the lock: insert the module and bind it to every peer present now. */
    InsertTailList(IsProvider ? &NmrProviders : &NmrClients, &Module->Link);
    for (Entry = Peers->Flink; Entry != Peers; Entry = Entry->Flink)
    {
        PNMR_BINDING Binding;

        Peer = CONTAINING_RECORD(Entry, NMR_MODULE, Link);
        if (Peer->Deregistering || !NmrSameNpi(Module, Peer))
            continue;
        Binding = Offers[Count++];
        Binding->Magic = NMR_BINDING_MAGIC;
        Binding->State = NmrBindingOffered;
        Binding->ClientModule = IsProvider ? Peer : Module;
        Binding->ProviderModule = IsProvider ? Module : Peer;
        InsertTailList(&Binding->ClientModule->Bindings, &Binding->ClientLink);
        InsertTailList(&Binding->ProviderModule->Bindings, &Binding->ProviderLink);
        Binding->ClientModule->BindingCount++;
        Binding->ProviderModule->BindingCount++;
    }
    KeReleaseSpinLock(&NmrLock, OldIrql);

    for (i = Count; i < Capacity; i++)
        ExFreePoolWithTag(Offers[i], NMR_TAG);
    *Handle = (HANDLE)Module;
    for (i = 0; i < Count; i++)
        NmrOffer(Offers[i]);
    if (Offers)
        ExFreePoolWithTag(Offers, NMR_TAG);
    return STATUS_SUCCESS;
}

static NTSTATUS
NmrDeregister(HANDLE Handle, BOOLEAN IsProvider)
{
    PNMR_MODULE Module = (PNMR_MODULE)Handle;
    PNMR_BINDING Binding;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;
    BOOLEAN Done;

    if (!Module || Module->Magic != NMR_MODULE_MAGIC || Module->IsProvider != IsProvider)
        return STATUS_INVALID_HANDLE;

    KeAcquireSpinLock(&NmrLock, &OldIrql);
    if (Module->Deregistering)
    {
        KeReleaseSpinLock(&NmrLock, OldIrql);
        return STATUS_INVALID_HANDLE;
    }
    Module->Deregistering = TRUE;
    RemoveEntryList(&Module->Link);
    for (;;)
    {
        /* one binding at a time: the list changes while the lock is dropped */
        Binding = NULL;
        for (Entry = Module->Bindings.Flink; Entry != &Module->Bindings; Entry = Entry->Flink)
        {
            PNMR_BINDING B = IsProvider ? CONTAINING_RECORD(Entry, NMR_BINDING, ProviderLink)
                                        : CONTAINING_RECORD(Entry, NMR_BINDING, ClientLink);
            if (B->State == NmrBindingAttached)
            {
                Binding = B;
                break;
            }
            if (B->State == NmrBindingOffered || B->State == NmrBindingAttaching)
                B->DetachQueued = TRUE;
        }
        if (!Binding)
            break;
        Binding->State = NmrBindingDetaching;
        KeReleaseSpinLock(&NmrLock, OldIrql);
        NmrStartDetach(Binding);
        KeAcquireSpinLock(&NmrLock, &OldIrql);
    }
    Done = (Module->BindingCount == 0);
    if (Done)
        InterlockedIncrement(&Module->References);
    KeReleaseSpinLock(&NmrLock, OldIrql);
    if (Done)
    {
        NmrSignalDeregistered(Module);
        return STATUS_SUCCESS;
    }
    return STATUS_PENDING;
}

static NTSTATUS
NmrWaitDeregister(HANDLE Handle, BOOLEAN IsProvider)
{
    PNMR_MODULE Module = (PNMR_MODULE)Handle;

    if (!Module || Module->Magic != NMR_MODULE_MAGIC || Module->IsProvider != IsProvider || !Module->Deregistering)
        return STATUS_INVALID_HANDLE;
    KeWaitForSingleObject(&Module->Deregistered, Executive, KernelMode, FALSE, NULL);
    NmrModuleRelease(Module);
    return STATUS_SUCCESS;
}

static VOID
NmrDetachComplete(HANDLE BindingHandle, BOOLEAN ClientSide)
{
    PNMR_BINDING Binding = (PNMR_BINDING)BindingHandle;

    /* A second completion of the same detach is caller misuse: the binding may already be freed, so
     * the checks below only catch the cases where it is not; they log and change nothing. */
    if (!Binding || Binding->Magic != NMR_BINDING_MAGIC || Binding->State != NmrBindingDetaching ||
        (ClientSide ? Binding->ClientDetached : Binding->ProviderDetached))
    {
        DbgPrint("NMR: detach completion for binding %p that is not detaching\n", BindingHandle);
        return;
    }
    if (NmrMarkDetached(Binding, ClientSide))
        NmrBindingDetached(Binding);
}

NTSTATUS
NTAPI
NmrRegisterClient(
    _In_ PNPI_CLIENT_CHARACTERISTICS ClientCharacteristics,
    _In_opt_ PVOID ClientContext,
    _Out_ PHANDLE NmrClientHandle)
{
    return NmrRegister(FALSE, (PVOID)ClientCharacteristics, ClientContext, NmrClientHandle);
}

NTSTATUS
NTAPI
NmrDeregisterClient(
    _In_ HANDLE NmrClientHandle)
{
    return NmrDeregister(NmrClientHandle, FALSE);
}

NTSTATUS
NTAPI
NmrWaitForClientDeregisterComplete(
    _In_ HANDLE NmrClientHandle)
{
    return NmrWaitDeregister(NmrClientHandle, FALSE);
}

NTSTATUS
NTAPI
NmrRegisterProvider(
    _In_ PNPI_PROVIDER_CHARACTERISTICS ProviderCharacteristics,
    _In_opt_ PVOID ProviderContext,
    _Out_ PHANDLE NmrProviderHandle)
{
    return NmrRegister(TRUE, (PVOID)ProviderCharacteristics, ProviderContext, NmrProviderHandle);
}

NTSTATUS
NTAPI
NmrDeregisterProvider(
    _In_ HANDLE NmrProviderHandle)
{
    return NmrDeregister(NmrProviderHandle, TRUE);
}

NTSTATUS
NTAPI
NmrWaitForProviderDeregisterComplete(
    _In_ HANDLE NmrProviderHandle)
{
    return NmrWaitDeregister(NmrProviderHandle, TRUE);
}

NTSTATUS
NTAPI
NmrClientAttachProvider(
    _In_ HANDLE NmrBindingHandle,
    _In_ PVOID ClientBindingContext,
    _In_ CONST VOID *ClientDispatch,
    _Out_ PVOID *ProviderBindingContext,
    _Out_ CONST VOID* *ProviderDispatch)
{
    PNMR_BINDING Binding = (PNMR_BINDING)NmrBindingHandle;
    PNMR_MODULE P;
    PVOID Pbc = NULL;
    CONST VOID *Pd = NULL;
    NTSTATUS Status;
    NMR_OFFER_END End = NmrOfferKeep;
    BOOLEAN LateEnd;
    KIRQL OldIrql;

    if (!ProviderBindingContext || !ProviderDispatch)
        return STATUS_INVALID_PARAMETER;
    *ProviderBindingContext = NULL;
    *ProviderDispatch = NULL;
    /* only from inside ClientAttachProvider, once per offer (a client may pass a NULL context, so
     * the state, moved under the lock, is what makes a second or concurrent call fail) */
    if (!Binding || Binding->Magic != NMR_BINDING_MAGIC)
        return STATUS_INVALID_DEVICE_STATE;
    KeAcquireSpinLock(&NmrLock, &OldIrql);
    if (Binding->State != NmrBindingOffered)
    {
        KeReleaseSpinLock(&NmrLock, OldIrql);
        return STATUS_INVALID_DEVICE_STATE;
    }
    Binding->State = NmrBindingAttaching;
    KeReleaseSpinLock(&NmrLock, OldIrql);
    P = Binding->ProviderModule;
    Status = P->Provider->ProviderAttachClient(NmrBindingHandle, P->Context,
                                               &Binding->ClientModule->Client->ClientRegistrationInstance,
                                               ClientBindingContext, ClientDispatch, &Pbc, &Pd);
    KeAcquireSpinLock(&NmrLock, &OldIrql);
    if (NT_SUCCESS(Status))
    {
        Binding->ClientBindingContext = ClientBindingContext;
        Binding->ProviderBindingContext = Pbc;
        Binding->State = NmrBindingAttached;
    }
    else
    {
        Binding->State = NmrBindingOffered;
    }
    /* ClientAttachProvider has already returned, so the offer ends here, after this attach */
    LateEnd = Binding->OfferEnded;
    if (LateEnd)
        End = NmrOfferEndLocked(Binding);
    KeReleaseSpinLock(&NmrLock, OldIrql);
    if (NT_SUCCESS(Status))
    {
        *ProviderBindingContext = Pbc;
        *ProviderDispatch = Pd;
        Status = STATUS_SUCCESS;
    }
    if (LateEnd)
        NmrOfferEnd(Binding, End);
    return Status;
}

VOID
NTAPI
NmrClientDetachProviderComplete(
    _In_ HANDLE NmrBindingHandle)
{
    NmrDetachComplete(NmrBindingHandle, TRUE);
}

VOID
NTAPI
NmrProviderDetachClientComplete(
    _In_ HANDLE NmrBindingHandle)
{
    NmrDetachComplete(NmrBindingHandle, FALSE);
}
