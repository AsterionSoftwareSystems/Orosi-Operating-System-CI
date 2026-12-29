/*
 * PROJECT:     LiberNT TCP/IP protocol driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Transport-layer NPI provider: the registration, the memory and the transport calls
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The socket layer reaches a transport through this interface, not through TDI. What the interface
 * is, is undocumented, so the contract itself lives in the Rust crate next to this file (tl-rs),
 * written from a measurement of Windows 11 26100; this file holds only what the crate must not: the
 * module registration, the dispatch tables it hands out, the pool memory of an endpoint, and the
 * calls into this driver's own transport code. One provider module per transport, as on Windows.
 */

/* Built outside the driver's precompiled header, as the network store producer is: the socket
 * types this interface is described in clash with the driver's own IP definitions. The calls into
 * the transport itself are in tlxport.c, which has the driver's headers and takes plain scalars. */

#include <ntifs.h>
#include <ndis.h>
#define NDEBUG
#include <reactos/debug.h>
#include <netiodef.h>
#include <ws2def.h>
#include <netioddk.h>
#include <drivers/tlnpi.h>

#define TLP_ENDPOINT_TAG 'EplT'

/* Implemented by the crate. Every one of them is reached through TlpEnter below. */
typedef NTSTATUS (NTAPI *PTLP_SLOT)(PVOID Handle, PVOID Request);

NTSTATUS NTAPI TlpSlotNotSupported(PVOID Handle, PVOID Request);
NTSTATUS NTAPI TlpSlotQueryDispatch(PVOID Handle, PVOID Request);
NTSTATUS NTAPI TlpSlotEndpoint(PVOID Binding, PVOID Request);
NTSTATUS NTAPI TlpSlotMessage(PVOID Binding, PVOID Request);
NTSTATUS NTAPI TlpSlotReleaseIndications(PVOID Binding, PVOID Request);
NTSTATUS NTAPI TlpSlotCloseEndpoint(PVOID Endpoint, PVOID Request);
NTSTATUS NTAPI TlpSlotControlEndpoint(PVOID Endpoint, PVOID Request);
NTSTATUS NTAPI TlpSlotSendMessages(PVOID Endpoint, PVOID Request);
ULONG NTAPI TlpEndpointSize(VOID);
VOID NTAPI TlpEndpointInit(PVOID Endpoint, USHORT TransportKind, USHORT Protocol);
NTSTATUS NTAPI TlpIndicate(PVOID Endpoint, PVOID Data, ULONG DataLength, ULONG RemoteAddress, USHORT RemotePort);

/* Every provider entry point runs its body on an expanded kernel stack, as the measured provider
 * does, because the client's completion routines run nested inside the call and the stack a socket
 * call arrives on is not theirs to spend. The documented expand-and-callout service only runs at
 * passive level, so a caller that is higher gets the body on the stack it came with. */
typedef struct _TLP_CALLOUT
{
    PTLP_SLOT Slot;
    PVOID Handle;
    PVOID Request;
    NTSTATUS Status;
} TLP_CALLOUT, *PTLP_CALLOUT;

static VOID NTAPI TlpCallout(PVOID Context)
{
    PTLP_CALLOUT Callout = Context;

    Callout->Status = Callout->Slot(Callout->Handle, Callout->Request);
}

static NTSTATUS TlpEnter(PTLP_SLOT Slot, PVOID Handle, PVOID Request)
{
    TLP_CALLOUT Callout;

    if (KeGetCurrentIrql() > APC_LEVEL)
        return Slot(Handle, Request);

    Callout.Slot = Slot;
    Callout.Handle = Handle;
    Callout.Request = Request;
    Callout.Status = STATUS_UNSUCCESSFUL;
    if (!NT_SUCCESS(KeExpandKernelStackAndCallout(TlpCallout, &Callout, TL_PROVIDER_STACK_SIZE)))
    {
        /* no larger stack to be had: the body runs on the one the call arrived on */
        return Slot(Handle, Request);
    }
    return Callout.Status;
}

#define TLP_ENTRY(Name, Body)                                        \
    static NTSTATUS NTAPI Name(PVOID Handle, PVOID Request)          \
    {                                                                \
        return TlpEnter(Body, Handle, Request);                      \
    }

TLP_ENTRY(TlpEnterNotSupported, TlpSlotNotSupported)
TLP_ENTRY(TlpEnterQueryDispatch, TlpSlotQueryDispatch)
TLP_ENTRY(TlpEnterEndpoint, TlpSlotEndpoint)
TLP_ENTRY(TlpEnterMessage, TlpSlotMessage)
TLP_ENTRY(TlpEnterReleaseIndications, TlpSlotReleaseIndications)
TLP_ENTRY(TlpEnterCloseEndpoint, TlpSlotCloseEndpoint)
TLP_ENTRY(TlpEnterControlEndpoint, TlpSlotControlEndpoint)
TLP_ENTRY(TlpEnterSendMessages, TlpSlotSendMessages)

/* The per-object dispatch tables. Every table starts with the same three slots, and the slots a
 * transport does not have share one handler, as they do on Windows. */
static CONST TL_ENDPOINT_DISPATCH TlpBaseDispatchTable =
{
    TlpEnterCloseEndpoint,
    TlpEnterControlEndpoint,
    TlpEnterQueryDispatch,
};

static CONST TL_MESSAGE_DISPATCH TlpMessageDispatchTable =
{
    { TlpEnterCloseEndpoint, TlpEnterControlEndpoint, TlpEnterQueryDispatch },
    TlpEnterSendMessages,
};

CONST VOID *NTAPI TlpBaseDispatch(VOID)
{
    return &TlpBaseDispatchTable;
}

CONST VOID *NTAPI TlpMessageDispatch(VOID)
{
    return &TlpMessageDispatchTable;
}

VOID NTAPI TlpFatalStop(ULONG Reason)
{
    KeBugCheckEx(0x4C524D00, 0x20, Reason, 0, 0);
}

PVOID NTAPI TlpAllocateEndpoint(VOID)
{
    PVOID Endpoint = ExAllocatePoolWithTag(NonPagedPool, TlpEndpointSize(), TLP_ENDPOINT_TAG);

    if (Endpoint != NULL)
        RtlZeroMemory(Endpoint, TlpEndpointSize());
    return Endpoint;
}

VOID NTAPI TlpFreeEndpoint(PVOID Endpoint)
{
    ExFreePoolWithTag(Endpoint, TLP_ENDPOINT_TAG);
}

/* An indicated datagram is one pool block: the indication, the address it came from and a copy of
 * the data. The client holds it until it gives the list back, so it cannot be the receive path's
 * own buffer, which is gone when that path returns. */
typedef struct _TLP_INDICATION
{
    TL_MESSAGE_INDICATION Indication;
    SOCKADDR_IN RemoteAddress;
    UCHAR Data[1];
} TLP_INDICATION, *PTLP_INDICATION;

#define TLP_INDICATION_TAG 'IplT'

PTL_MESSAGE_INDICATION NTAPI TlpBuildIndication(
    PVOID Data,
    ULONG DataLength,
    ULONG RemoteAddress,
    USHORT RemotePort,
    PVOID Endpoint)
{
    PTLP_INDICATION Block;
    SIZE_T Size = FIELD_OFFSET(TLP_INDICATION, Data) + DataLength;

    Block = ExAllocatePoolWithTag(NonPagedPool, Size, TLP_INDICATION_TAG);
    if (Block == NULL)
        return NULL;

    RtlZeroMemory(Block, FIELD_OFFSET(TLP_INDICATION, Data));
    RtlCopyMemory(Block->Data, Data, DataLength);

    Block->RemoteAddress.sin_family = AF_INET;
    Block->RemoteAddress.sin_port = RemotePort;
    Block->RemoteAddress.sin_addr.s_addr = RemoteAddress;

    Block->Indication.Data = Block->Data;
    Block->Indication.DataLength = DataLength;
    Block->Indication.RemoteAddress = &Block->RemoteAddress;
    Block->Indication.RemoteAddressLength = sizeof(Block->RemoteAddress);
    Block->Indication.ProviderContext = Endpoint;

    return &Block->Indication;
}

VOID NTAPI TlpFreeIndication(PTL_MESSAGE_INDICATION Indication)
{
    ExFreePoolWithTag(CONTAINING_RECORD(Indication, TLP_INDICATION, Indication), TLP_INDICATION_TAG);
}

/* Registration: one provider module per transport. */
typedef struct _TLP_MODULE
{
    NPI_PROVIDER_CHARACTERISTICS Characteristics;
    NPI_MODULEID ModuleId;
    TL_PROVIDER_CHARACTERISTICS Transport;
    TL_PROVIDER_DISPATCH Dispatch;
    HANDLE Handle;
} TLP_MODULE, *PTLP_MODULE;

static CONST NPIID TlpNpiId = NPI_TRANSPORT_LAYER_ID_INIT;
static CONST NPI_MODULEID TlpModuleIdTcp = TL_MODULEID_TCP;
static CONST NPI_MODULEID TlpModuleIdUdp = TL_MODULEID_UDP;
static CONST NPI_MODULEID TlpModuleIdRaw = TL_MODULEID_RAW;

static TLP_MODULE TlpModules[3];

static NTSTATUS NTAPI TlpProviderAttachClient(
    HANDLE NmrBindingHandle,
    PVOID ProviderContext,
    PNPI_REGISTRATION_INSTANCE ClientRegistrationInstance,
    PVOID ClientBindingContext,
    CONST VOID *ClientDispatch,
    PVOID *ProviderBindingContext,
    CONST VOID **ProviderDispatch)
{
    PTLP_MODULE Module = ProviderContext;

    UNREFERENCED_PARAMETER(NmrBindingHandle);
    UNREFERENCED_PARAMETER(ClientRegistrationInstance);
    UNREFERENCED_PARAMETER(ClientBindingContext);
    UNREFERENCED_PARAMETER(ClientDispatch);

    /* The binding handle a client passes back to every provider-level slot is its transport. */
    *ProviderBindingContext = Module;
    *ProviderDispatch = &Module->Dispatch;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI TlpProviderDetachClient(PVOID ProviderBindingContext)
{
    UNREFERENCED_PARAMETER(ProviderBindingContext);
    return STATUS_SUCCESS;
}

static VOID NTAPI TlpProviderCleanupBinding(PVOID ProviderBindingContext)
{
    UNREFERENCED_PARAMETER(ProviderBindingContext);
}

static VOID TlpInitModule(
    PTLP_MODULE Module,
    CONST NPI_MODULEID *ModuleId,
    USHORT TransportKind,
    ULONG Protocol)
{
    RtlZeroMemory(Module, sizeof(*Module));
    Module->ModuleId = *ModuleId;
    Module->Transport.Version = 0;
    Module->Transport.TransportKind = TransportKind;
    Module->Transport.Protocol = Protocol;

    Module->Dispatch.IoControl = TlpEnterNotSupported;
    Module->Dispatch.QueryDispatch = TlpEnterQueryDispatch;
    Module->Dispatch.Endpoint = TlpEnterEndpoint;
    Module->Dispatch.Message = TlpEnterNotSupported;
    Module->Dispatch.Listen = TlpEnterNotSupported;
    Module->Dispatch.Connect = TlpEnterNotSupported;
    Module->Dispatch.ReleaseIndicationList = TlpEnterReleaseIndications;
    Module->Dispatch.Cancel = TlpEnterNotSupported;
    Module->Dispatch.ConnectAndSend = NULL;

    if (TransportKind == TL_TRANSPORT_DATAGRAM || TransportKind == TL_TRANSPORT_RAW)
        Module->Dispatch.Message = TlpEnterMessage;

    Module->Characteristics.Version = 0;
    Module->Characteristics.Length = sizeof(NPI_PROVIDER_CHARACTERISTICS);
    Module->Characteristics.ProviderAttachClient = TlpProviderAttachClient;
    Module->Characteristics.ProviderDetachClient = TlpProviderDetachClient;
    Module->Characteristics.ProviderCleanupBindingContext = TlpProviderCleanupBinding;
    Module->Characteristics.ProviderRegistrationInstance.Version = 0;
    Module->Characteristics.ProviderRegistrationInstance.Size = sizeof(NPI_REGISTRATION_INSTANCE);
    Module->Characteristics.ProviderRegistrationInstance.NpiId = &TlpNpiId;
    Module->Characteristics.ProviderRegistrationInstance.ModuleId = &Module->ModuleId;
    Module->Characteristics.ProviderRegistrationInstance.Number = 0;
    Module->Characteristics.ProviderRegistrationInstance.NpiSpecificCharacteristics = &Module->Transport;
}

NTSTATUS TlpStartup(VOID)
{
    NTSTATUS Status;
    ULONG i;

    TlpInitModule(&TlpModules[0], &TlpModuleIdTcp, TL_TRANSPORT_STREAM, IPPROTO_TCP);
    TlpInitModule(&TlpModules[1], &TlpModuleIdUdp, TL_TRANSPORT_DATAGRAM, IPPROTO_UDP);
    TlpInitModule(&TlpModules[2], &TlpModuleIdRaw, TL_TRANSPORT_RAW, IPPROTO_RAW);

    for (i = 0; i < RTL_NUMBER_OF(TlpModules); i++)
    {
        Status = NmrRegisterProvider(&TlpModules[i].Characteristics,
                                     &TlpModules[i],
                                     &TlpModules[i].Handle);
        if (!NT_SUCCESS(Status))
        {
                    DPRINT1("Transport-layer provider %u did not register: 0x%x.\n", i, Status);
            while (i-- > 0)
            {
                if (NmrDeregisterProvider(TlpModules[i].Handle) == STATUS_PENDING)
                    NmrWaitForProviderDeregisterComplete(TlpModules[i].Handle);
                TlpModules[i].Handle = NULL;
            }
            return Status;
        }
    }

    return STATUS_SUCCESS;
}

VOID TlpShutdown(VOID)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(TlpModules); i++)
    {
        if (TlpModules[i].Handle == NULL)
            continue;
        if (NmrDeregisterProvider(TlpModules[i].Handle) == STATUS_PENDING)
            NmrWaitForProviderDeregisterComplete(TlpModules[i].Handle);
        TlpModules[i].Handle = NULL;
    }
}
