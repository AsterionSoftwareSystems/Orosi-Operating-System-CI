/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Network Module Registrar of netio.sys: attach, detach, cleanup and deregistration
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Only the documented NMR contract is checked: a client and a provider of the same NPI are
 * offered to each other, the client decides through NmrClientAttachProvider, either side's
 * deregistration detaches every binding, a pended detach holds the deregistration until it is
 * completed, the cleanup callbacks run once both sides have detached, and a provider that
 * comes back is offered again. A second attach of an offer that is still being attached fails, and
 * a deregistration ended by a detach completed on another processor leaves nothing behind. Whether the attach callback runs inside the register call is
 * not part of the contract, so the test waits for it instead of assuming it.
 */

#include <kmt_test.h>
#include <netioddk.h>

#define NMRT_TIMEOUT_MS 2000

static const NPIID NmrtNpiA = { 0x6d3a1c52, 0x8b1e, 0x4f7a, { 0x9a, 0x51, 0x10, 0x62, 0x30, 0x0a, 0xfd, 0x01 } };
static const NPIID NmrtNpiB = { 0x6d3a1c52, 0x8b1e, 0x4f7a, { 0x9a, 0x51, 0x10, 0x62, 0x30, 0x0a, 0xfd, 0x02 } };

typedef struct _NMRT_MODULE NMRT_MODULE, *PNMRT_MODULE;

typedef struct _NMRT_BINDING
{
    PNMRT_MODULE Module;
    HANDLE BindingHandle;
    PVOID PeerBindingContext;
    CONST VOID *PeerDispatch;
    NPI_MODULEID PeerModuleId;
    BOOLEAN Used;
} NMRT_BINDING, *PNMRT_BINDING;

struct _NMRT_MODULE
{
    BOOLEAN IsProvider;
    NPI_CLIENT_CHARACTERISTICS Client;
    NPI_PROVIDER_CHARACTERISTICS Provider;
    NPI_MODULEID ModuleId;
    HANDLE Handle;
    ULONG Dispatch[4];
    BOOLEAN Decline;          /* client: return STATUS_NOINTERFACE without attaching */
    NTSTATUS RefuseStatus;    /* provider: status ProviderAttachClient returns, success when 0 */
    BOOLEAN PendDetach;       /* the detach callback returns STATUS_PENDING */
    BOOLEAN Reenter;          /* provider: call NmrClientAttachProvider again from inside its attach */
    BOOLEAN AttachLate;       /* client: attach from another thread and return before that attach ends */
    BOOLEAN BlockAttach;      /* provider: hold ProviderAttachClient until Release is set */
    KEVENT Entered, Release, LateDone;
    PKEVENT ReturnAfter;      /* client: with AttachLate, return from ClientAttachProvider once this is set */
    NTSTATUS LateStatus;
    NTSTATUS ReenterStatus;
    NTSTATUS LastAttachStatus;
    LONG Offered, Attached, Detached, Cleaned;
    KEVENT AttachEvent, DetachEvent;
    NMRT_BINDING Bindings[4];
};

static PNMRT_BINDING NmrtNewBinding(PNMRT_MODULE Module, HANDLE BindingHandle)
{
    ULONG i;
    for (i = 0; i < RTL_NUMBER_OF(Module->Bindings); i++)
    {
        if (!Module->Bindings[i].Used)
        {
            RtlZeroMemory(&Module->Bindings[i], sizeof(Module->Bindings[i]));
            Module->Bindings[i].Used = TRUE;
            Module->Bindings[i].Module = Module;
            Module->Bindings[i].BindingHandle = BindingHandle;
            return &Module->Bindings[i];
        }
    }
    return NULL;
}

static BOOLEAN NmrtWait(PKEVENT Event, ULONG Ms);

static VOID NTAPI NmrtLateAttachThread(PVOID Context)
{
    PNMRT_BINDING Binding = Context;
    PNMRT_MODULE Module = Binding->Module;
    PVOID ProviderBindingContext = NULL;
    CONST VOID *ProviderDispatch = NULL;

    Module->LateStatus = NmrClientAttachProvider(Binding->BindingHandle, Binding, Module->Dispatch,
                                                 &ProviderBindingContext, &ProviderDispatch);
    if (NT_SUCCESS(Module->LateStatus))
    {
        Binding->PeerBindingContext = ProviderBindingContext;
        Binding->PeerDispatch = ProviderDispatch;
        InterlockedIncrement(&Module->Attached);
    }
    KeSetEvent(&Module->LateDone, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static NTSTATUS NTAPI NmrtClientAttach(HANDLE BindingHandle, PVOID ClientContext, PNPI_REGISTRATION_INSTANCE ProviderInstance)
{
    PNMRT_MODULE Module = ClientContext;
    PNMRT_BINDING Binding;
    PVOID ProviderBindingContext = NULL;
    CONST VOID *ProviderDispatch = NULL;
    NTSTATUS Status;

    InterlockedIncrement(&Module->Offered);
    ok(ProviderInstance != NULL && ProviderInstance->NpiId != NULL, "no provider instance\n");
    if (Module->Decline)
    {
        KeSetEvent(&Module->AttachEvent, IO_NO_INCREMENT, FALSE);
        return STATUS_NOINTERFACE;
    }
    Binding = NmrtNewBinding(Module, BindingHandle);
    if (!Binding)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (ProviderInstance && ProviderInstance->ModuleId)
        Binding->PeerModuleId = *ProviderInstance->ModuleId;
    if (Module->AttachLate)
    {
        HANDLE Thread;

        Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, NmrtLateAttachThread, Binding);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            return Status;
        ZwClose(Thread);
        /* return once the provider is inside the attach the other thread started */
        ok(NmrtWait(Module->ReturnAfter, NMRT_TIMEOUT_MS), "provider was not asked to attach\n");
        ok(NmrtWait(&Module->LateDone, 0) == FALSE, "late attach ended early\n");
        return STATUS_SUCCESS;
    }
    Status = NmrClientAttachProvider(BindingHandle, Binding, Module->Dispatch, &ProviderBindingContext, &ProviderDispatch);
    Module->LastAttachStatus = Status;
    if (NT_SUCCESS(Status))
    {
        Binding->PeerBindingContext = ProviderBindingContext;
        Binding->PeerDispatch = ProviderDispatch;
        InterlockedIncrement(&Module->Attached);
    }
    else
    {
        Binding->Used = FALSE;
    }
    KeSetEvent(&Module->AttachEvent, IO_NO_INCREMENT, FALSE);
    return Status;
}

static NTSTATUS NTAPI NmrtProviderAttach(HANDLE BindingHandle, PVOID ProviderContext, PNPI_REGISTRATION_INSTANCE ClientInstance,
                                        PVOID ClientBindingContext, CONST VOID *ClientDispatch,
                                        PVOID *ProviderBindingContext, CONST VOID **ProviderDispatch)
{
    PNMRT_MODULE Module = ProviderContext;
    PNMRT_BINDING Binding;

    if (InterlockedIncrement(&Module->Offered) == 1 && Module->Reenter)
    {
        PVOID Pbc = NULL;
        CONST VOID *Pd = NULL;
        /* the binding is still being attached: a second attach of the same offer must fail */
        Module->ReenterStatus = NmrClientAttachProvider(BindingHandle, NULL, NULL, &Pbc, &Pd);
    }
    if (Module->BlockAttach)
    {
        KeSetEvent(&Module->Entered, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Module->Release, Executive, KernelMode, FALSE, NULL);
    }
    if (Module->RefuseStatus != STATUS_SUCCESS)
        return Module->RefuseStatus;
    Binding = NmrtNewBinding(Module, BindingHandle);
    if (!Binding)
        return STATUS_INSUFFICIENT_RESOURCES;
    Binding->PeerBindingContext = ClientBindingContext;
    Binding->PeerDispatch = ClientDispatch;
    if (ClientInstance && ClientInstance->ModuleId)
        Binding->PeerModuleId = *ClientInstance->ModuleId;
    *ProviderBindingContext = Binding;
    *ProviderDispatch = Module->Dispatch;
    InterlockedIncrement(&Module->Attached);
    KeSetEvent(&Module->AttachEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

static NTSTATUS NmrtDetach(PVOID BindingContext)
{
    PNMRT_BINDING Binding = BindingContext;
    PNMRT_MODULE Module = Binding->Module;

    InterlockedIncrement(&Module->Detached);
    KeSetEvent(&Module->DetachEvent, IO_NO_INCREMENT, FALSE);
    return Module->PendDetach ? STATUS_PENDING : STATUS_SUCCESS;
}

static NTSTATUS NTAPI NmrtClientDetach(PVOID ClientBindingContext) { return NmrtDetach(ClientBindingContext); }
static NTSTATUS NTAPI NmrtProviderDetach(PVOID ProviderBindingContext) { return NmrtDetach(ProviderBindingContext); }

static VOID NmrtCleanup(PVOID BindingContext)
{
    PNMRT_BINDING Binding = BindingContext;
    InterlockedIncrement(&Binding->Module->Cleaned);
    Binding->Used = FALSE;
}

static VOID NTAPI NmrtClientCleanup(PVOID ClientBindingContext) { NmrtCleanup(ClientBindingContext); }
static VOID NTAPI NmrtProviderCleanup(PVOID ProviderBindingContext) { NmrtCleanup(ProviderBindingContext); }

static VOID NmrtInit(PNMRT_MODULE Module, BOOLEAN IsProvider, const NPIID *NpiId, UCHAR Tag)
{
    PNPI_REGISTRATION_INSTANCE Instance;

    RtlZeroMemory(Module, sizeof(*Module));
    Module->IsProvider = IsProvider;
    Module->ModuleId.Length = sizeof(NPI_MODULEID);
    Module->ModuleId.Type = MIT_GUID;
    Module->ModuleId.Guid = NmrtNpiA;
    Module->ModuleId.Guid.Data4[6] = 0xee;
    Module->ModuleId.Guid.Data4[7] = Tag;
    Module->Dispatch[0] = 0x4e4d5200 | Tag;
    KeInitializeEvent(&Module->AttachEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Module->DetachEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Module->Entered, NotificationEvent, FALSE);
    KeInitializeEvent(&Module->Release, NotificationEvent, FALSE);
    KeInitializeEvent(&Module->LateDone, NotificationEvent, FALSE);
    if (IsProvider)
    {
        Module->Provider.Length = sizeof(Module->Provider);
        Module->Provider.ProviderAttachClient = NmrtProviderAttach;
        Module->Provider.ProviderDetachClient = NmrtProviderDetach;
        Module->Provider.ProviderCleanupBindingContext = NmrtProviderCleanup;
        Instance = (PNPI_REGISTRATION_INSTANCE)&Module->Provider.ProviderRegistrationInstance;
    }
    else
    {
        Module->Client.Length = sizeof(Module->Client);
        Module->Client.ClientAttachProvider = NmrtClientAttach;
        Module->Client.ClientDetachProvider = NmrtClientDetach;
        Module->Client.ClientCleanupBindingContext = NmrtClientCleanup;
        Instance = (PNPI_REGISTRATION_INSTANCE)&Module->Client.ClientRegistrationInstance;
    }
    ((NPI_REGISTRATION_INSTANCE *)Instance)->Size = sizeof(NPI_REGISTRATION_INSTANCE);
    ((NPI_REGISTRATION_INSTANCE *)Instance)->NpiId = (PNPIID)NpiId;
    ((NPI_REGISTRATION_INSTANCE *)Instance)->ModuleId = &Module->ModuleId;
}

static NTSTATUS NmrtRegister(PNMRT_MODULE Module)
{
    if (Module->IsProvider)
        return NmrRegisterProvider(&Module->Provider, Module, &Module->Handle);
    return NmrRegisterClient(&Module->Client, Module, &Module->Handle);
}

static NTSTATUS NmrtDeregister(PNMRT_MODULE Module)
{
    NTSTATUS Status;

    if (Module->IsProvider)
    {
        Status = NmrDeregisterProvider(Module->Handle);
        ok(Status == STATUS_SUCCESS || Status == STATUS_PENDING, "NmrDeregisterProvider: 0x%lx\n", Status);
        return NmrWaitForProviderDeregisterComplete(Module->Handle);
    }
    Status = NmrDeregisterClient(Module->Handle);
    ok(Status == STATUS_SUCCESS || Status == STATUS_PENDING, "NmrDeregisterClient: 0x%lx\n", Status);
    return NmrWaitForClientDeregisterComplete(Module->Handle);
}

static BOOLEAN NmrtWait(PKEVENT Event, ULONG Ms)
{
    LARGE_INTEGER Timeout;
    Timeout.QuadPart = -10000LL * Ms;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

static VOID NmrtAttachPair(BOOLEAN ProviderFirst, BOOLEAN ProviderLeavesFirst)
{
    static NMRT_MODULE Client, Provider;
    PNMRT_BINDING Cb, Pb;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 1);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 2);
    if (ProviderFirst)
    {
        ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
        ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    }
    else
    {
        ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
        ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    }
    ok(NmrtWait(&Client.AttachEvent, NMRT_TIMEOUT_MS), "client was not offered the provider\n");
    ok_eq_long(Client.Offered, 1L);
    ok_eq_long(Provider.Offered, 1L);
    ok_eq_long(Client.Attached, 1L);
    ok_eq_long(Provider.Attached, 1L);
    ok_eq_hex(Client.LastAttachStatus, STATUS_SUCCESS);
    Cb = &Client.Bindings[0];
    Pb = &Provider.Bindings[0];
    ok(Cb->Used && Pb->Used, "binding contexts not kept\n");
    ok_eq_pointer(Cb->PeerBindingContext, Pb);
    ok_eq_pointer(Cb->PeerDispatch, Provider.Dispatch);
    ok_eq_pointer(Pb->PeerBindingContext, Cb);
    ok_eq_pointer(Pb->PeerDispatch, Client.Dispatch);
    ok(RtlEqualMemory(&Cb->PeerModuleId.Guid, &Provider.ModuleId.Guid, sizeof(GUID)), "client saw the wrong provider module id\n");
    ok(RtlEqualMemory(&Pb->PeerModuleId.Guid, &Client.ModuleId.Guid, sizeof(GUID)), "provider saw the wrong client module id\n");

    ok_eq_hex(NmrtDeregister(ProviderLeavesFirst ? &Provider : &Client), STATUS_SUCCESS);
    ok_eq_long(Client.Detached, 1L);
    ok_eq_long(Provider.Detached, 1L);
    ok_eq_long(Client.Cleaned, 1L);
    ok_eq_long(Provider.Cleaned, 1L);
    ok_eq_hex(NmrtDeregister(ProviderLeavesFirst ? &Client : &Provider), STATUS_SUCCESS);
    ok_eq_long(Client.Detached, 1L);
    ok_eq_long(Provider.Detached, 1L);
    ok_eq_long(Client.Attached, 1L);
}

static VOID NmrtNoMatch(VOID)
{
    static NMRT_MODULE Client, Provider;

    NmrtInit(&Client, FALSE, &NmrtNpiB, 3);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 4);
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(!NmrtWait(&Client.AttachEvent, 300), "client of another NPI was offered the provider\n");
    ok_eq_long(Client.Offered, 0L);
    ok_eq_long(Provider.Offered, 0L);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_hex(NmrtDeregister(&Provider), STATUS_SUCCESS);
    ok_eq_long(Client.Detached + Provider.Detached, 0L);
}

static VOID NmrtDeclined(BOOLEAN ClientDeclines)
{
    static NMRT_MODULE Client, Provider;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 5);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 6);
    Client.Decline = ClientDeclines;
    Provider.RefuseStatus = ClientDeclines ? STATUS_SUCCESS : STATUS_NOINTERFACE;
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(NmrtWait(&Client.AttachEvent, NMRT_TIMEOUT_MS), "client was not offered the provider\n");
    ok_eq_long(Client.Offered, 1L);
    ok_eq_long(Provider.Offered, ClientDeclines ? 0L : 1L);
    if (!ClientDeclines)
        ok_eq_hex(Client.LastAttachStatus, STATUS_NOINTERFACE);
    ok_eq_long(Client.Attached + Provider.Attached, 0L);
    ok_eq_hex(NmrtDeregister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_long(Client.Detached + Provider.Detached, 0L);
    ok_eq_long(Client.Cleaned + Provider.Cleaned, 0L);
}

typedef struct _NMRT_WAITER
{
    PNMRT_MODULE Module;
    NTSTATUS Status;
    KEVENT Done;
} NMRT_WAITER;

static VOID NTAPI NmrtWaiterThread(PVOID Context)
{
    NMRT_WAITER *Waiter = Context;
    Waiter->Status = NmrtDeregister(Waiter->Module);
    KeSetEvent(&Waiter->Done, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID NmrtPendedDetach(VOID)
{
    static NMRT_MODULE Client, Provider;
    static NMRT_WAITER Waiter;
    HANDLE Thread;
    NTSTATUS Status;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 7);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 8);
    Client.PendDetach = TRUE;
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(NmrtWait(&Client.AttachEvent, NMRT_TIMEOUT_MS), "client was not offered the provider\n");
    ok_eq_long(Client.Attached, 1L);

    Waiter.Module = &Provider;
    Waiter.Status = STATUS_UNSUCCESSFUL;
    KeInitializeEvent(&Waiter.Done, NotificationEvent, FALSE);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, NmrtWaiterThread, &Waiter);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;
    ZwClose(Thread);
    ok(NmrtWait(&Client.DetachEvent, NMRT_TIMEOUT_MS), "client was not asked to detach\n");
    ok(!NmrtWait(&Waiter.Done, 300), "provider deregistration completed before the client finished its pended detach\n");
    ok_eq_long(Client.Cleaned, 0L);
    ok_eq_long(Provider.Cleaned, 0L);
    NmrClientDetachProviderComplete(Client.Bindings[0].BindingHandle);
    ok(NmrtWait(&Waiter.Done, NMRT_TIMEOUT_MS), "provider deregistration did not complete after the pended detach completed\n");
    ok_eq_hex(Waiter.Status, STATUS_SUCCESS);
    ok_eq_long(Client.Cleaned, 1L);
    ok_eq_long(Provider.Cleaned, 1L);

    /* the same client is offered a provider that registers again */
    Client.PendDetach = FALSE;
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 9);
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok(NmrtWait(&Client.AttachEvent, NMRT_TIMEOUT_MS), "client was not offered the provider that came back\n");
    ok_eq_long(Client.Attached, 2L);
    ok_eq_long(Provider.Attached, 1L);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_long(Provider.Detached, 1L);
    ok_eq_long(Provider.Cleaned, 1L);
    ok_eq_hex(NmrtDeregister(&Provider), STATUS_SUCCESS);
}

static VOID NmrtTwoProviders(VOID)
{
    static NMRT_MODULE Client, P1, P2;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 10);
    NmrtInit(&P1, TRUE, &NmrtNpiA, 11);
    NmrtInit(&P2, TRUE, &NmrtNpiA, 12);
    ok_eq_hex(NmrtRegister(&P1), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&P2), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(NmrtWait(&P1.AttachEvent, NMRT_TIMEOUT_MS) && NmrtWait(&P2.AttachEvent, NMRT_TIMEOUT_MS), "not offered both providers\n");
    ok_eq_long(Client.Attached, 2L);
    ok(Client.Bindings[0].BindingHandle != Client.Bindings[1].BindingHandle, "two bindings share one handle\n");
    ok_eq_hex(NmrtDeregister(&P1), STATUS_SUCCESS);
    ok_eq_long(Client.Detached, 1L);
    ok_eq_long(P2.Detached, 0L);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_long(Client.Detached, 2L);
    ok_eq_long(Client.Cleaned, 2L);
    ok_eq_long(P2.Detached, 1L);
    ok_eq_hex(NmrtDeregister(&P2), STATUS_SUCCESS);
}

static VOID NmrtReentrantAttach(VOID)
{
    static NMRT_MODULE Client, Provider;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 13);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 14);
    Provider.Reenter = TRUE;
    Provider.ReenterStatus = STATUS_UNSUCCESSFUL;
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(NmrtWait(&Client.AttachEvent, NMRT_TIMEOUT_MS), "client was not offered the provider\n");
    ok_eq_hex(Provider.ReenterStatus, STATUS_INVALID_DEVICE_STATE);
    ok_eq_long(Provider.Offered, 1L);
    ok_eq_long(Provider.Attached, 1L);
    ok_eq_long(Client.Attached, 1L);
    ok_eq_hex(Client.LastAttachStatus, STATUS_SUCCESS);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_long(Provider.Detached, 1L);
    ok_eq_long(Provider.Cleaned, 1L);
    ok_eq_hex(NmrtDeregister(&Provider), STATUS_SUCCESS);
}

/* The client returns from ClientAttachProvider while another thread is still inside
 * NmrClientAttachProvider: the attach that then succeeds must stay a binding, detached and
 * cleaned up on both sides at deregistration. */
static VOID NmrtLateAttach(VOID)
{
    static NMRT_MODULE Client, Provider;
    LARGE_INTEGER Delay;

    NmrtInit(&Client, FALSE, &NmrtNpiA, 17);
    NmrtInit(&Provider, TRUE, &NmrtNpiA, 18);
    Client.AttachLate = TRUE;
    Client.LateStatus = STATUS_UNSUCCESSFUL;
    Provider.BlockAttach = TRUE;
    Client.ReturnAfter = &Provider.Entered;
    ok_eq_hex(NmrtRegister(&Provider), STATUS_SUCCESS);
    ok_eq_hex(NmrtRegister(&Client), STATUS_SUCCESS);
    ok(NmrtWait(&Provider.Entered, NMRT_TIMEOUT_MS), "provider was not asked to attach\n");
    /* let the offer end while the provider still holds the attach */
    Delay.QuadPart = -10000LL * 200;
    KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    KeSetEvent(&Provider.Release, IO_NO_INCREMENT, FALSE);
    ok(NmrtWait(&Client.LateDone, NMRT_TIMEOUT_MS), "late attach did not return\n");
    ok_eq_hex(Client.LateStatus, STATUS_SUCCESS);
    ok_eq_long(Client.Attached, 1L);
    ok_eq_long(Provider.Attached, 1L);
    ok_eq_hex(NmrtDeregister(&Client), STATUS_SUCCESS);
    ok_eq_long(Client.Detached, 1L);
    ok_eq_long(Provider.Detached, 1L);
    ok_eq_long(Client.Cleaned, 1L);
    ok_eq_long(Provider.Cleaned, 1L);
    ok_eq_hex(NmrtDeregister(&Provider), STATUS_SUCCESS);
}

#define NMRT_RACE_ROUNDS 64

typedef struct _NMRT_RACE
{
    KDPC Dpc;
    HANDLE BindingHandle;
} NMRT_RACE;

static VOID NTAPI NmrtCompleteDpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    NMRT_RACE *Race = Context;
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);
    NmrClientDetachProviderComplete(Race->BindingHandle);
}

static BOOLEAN NmrtWaitCount(volatile LONG *Count, LONG Expected)
{
    LARGE_INTEGER Delay;
    ULONG i;

    Delay.QuadPart = -10000LL;
    for (i = 0; i < NMRT_TIMEOUT_MS && *Count != Expected; i++)
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    return *Count == Expected;
}

/* A pended detach completed at DISPATCH_LEVEL on another processor ends the provider's
 * deregistration while its waiter is blocked; the waiter returns and the registrar lets the
 * module go while the completing processor may still be signalling it. */
static VOID NmrtDetachCompleteRace(VOID)
{
    static NMRT_MODULE Clients[NMRT_RACE_ROUNDS], Providers[NMRT_RACE_ROUNDS];
    static NMRT_WAITER Waiter;
    static NMRT_RACE Race;
    ULONG Round, Failures = 0;
    HANDLE Thread;
    NTSTATUS Status;

    for (Round = 0; Round < NMRT_RACE_ROUNDS; Round++)
    {
        PNMRT_MODULE Client = &Clients[Round], Provider = &Providers[Round];
        BOOLEAN Good = TRUE;

        NmrtInit(Client, FALSE, &NmrtNpiA, 15);
        NmrtInit(Provider, TRUE, &NmrtNpiA, 16);
        Client->PendDetach = TRUE;
        if (NmrtRegister(Provider) != STATUS_SUCCESS || NmrtRegister(Client) != STATUS_SUCCESS ||
            !NmrtWait(&Client->AttachEvent, NMRT_TIMEOUT_MS) || Client->Attached != 1)
        {
            ok(0, "round %lu: the pair did not attach\n", Round);
            return;
        }
        Waiter.Module = Provider;
        Waiter.Status = STATUS_UNSUCCESSFUL;
        KeInitializeEvent(&Waiter.Done, NotificationEvent, FALSE);
        Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, NmrtWaiterThread, &Waiter);
        if (!NT_SUCCESS(Status))
        {
            ok_eq_hex(Status, STATUS_SUCCESS);
            return;
        }
        ZwClose(Thread);
        Good = NmrtWait(&Client->DetachEvent, NMRT_TIMEOUT_MS);
        Race.BindingHandle = Client->Bindings[0].BindingHandle;
        KeInitializeDpc(&Race.Dpc, NmrtCompleteDpc, &Race);
        if (KeNumberProcessors > 1)
            KeSetTargetProcessorDpc(&Race.Dpc, (CCHAR)((KeGetCurrentProcessorNumberEx(NULL) + 1 + Round) % KeNumberProcessors));
        KeInsertQueueDpc(&Race.Dpc, NULL, NULL);
        Good = Good && NmrtWait(&Waiter.Done, NMRT_TIMEOUT_MS) && Waiter.Status == STATUS_SUCCESS;
        Good = Good && NmrtWaitCount(&Client->Cleaned, 1) && NmrtWaitCount(&Provider->Cleaned, 1);
        KeFlushQueuedDpcs();
        Good = Good && NmrtDeregister(Client) == STATUS_SUCCESS;
        if (!Good)
            Failures++;
        if (!Good && Failures == 1)
            ok(0, "round %lu: the deregistration did not end cleanly (status 0x%lx)\n", Round, Waiter.Status);
    }
    ok_eq_ulong(Failures, 0UL);
}

START_TEST(NetioNmr)
{
    NmrtAttachPair(TRUE, FALSE);
    NmrtAttachPair(FALSE, TRUE);
    NmrtNoMatch();
    NmrtDeclined(TRUE);
    NmrtDeclined(FALSE);
    NmrtPendedDetach();
    NmrtTwoProviders();
    NmrtReentrantAttach();
    NmrtLateAttach();
    NmrtDetachCompleteRace();
}