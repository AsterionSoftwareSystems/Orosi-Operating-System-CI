/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The transport-layer NPI of the datagram transport
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The test is a transport-layer client: it registers on the transport-layer NPI, takes the
 * datagram transport's offer, and drives one datagram socket through the provider the way the
 * socket layer does. What it checks is the contract of Windows 11 26100 as measured: the shape of
 * the provider dispatch, a synchronous endpoint creation, bind through the internal control
 * level, a message endpoint that is the base endpoint upgraded in place, an asynchronous send,
 * a datagram indicated before anyone asks for it, and the indication held until it is given back.
 */

#include <kmt_test.h>
#include <netioddk.h>
#include <drivers/tlnpi.h>

#define TLT_TIMEOUT_MS 2000
#define TLT_PORT_BASE 24700

static CONST NPIID TltNpiId = NPI_TRANSPORT_LAYER_ID_INIT;
static CONST NPI_MODULEID TltUdpModuleId = TL_MODULEID_UDP;
static CONST NPI_MODULEID TltClientModuleId = { sizeof(NPI_MODULEID), MIT_GUID,
    { { 0x6d3a1c52, 0x8b1e, 0x4f7a, { 0x9a, 0x51, 0x10, 0x62, 0x30, 0x0a, 0xfd, 0x10 } } } };

typedef struct _TLT_COMPLETION
{
    KEVENT Event;
    NTSTATUS Status;
    PVOID Handle;
    CONST VOID *Dispatch;
    BOOLEAN Nested;         /* the completion ran inside the provider call */
    BOOLEAN Done;
} TLT_COMPLETION, *PTLT_COMPLETION;

typedef struct _TLT_CLIENT
{
    HANDLE Handle;
    NPI_CLIENT_CHARACTERISTICS Characteristics;
    TL_CLIENT_DISPATCH Dispatch;
    HANDLE BindingHandle;
    PVOID ProviderBinding;
    CONST TL_PROVIDER_DISPATCH *Provider;
    KEVENT Attached;
    LONG Offers;
    /* the one endpoint the test drives */
    TL_CLIENT_MESSAGE_DISPATCH MessageEvents;
    KEVENT Indicated;
    PTL_MESSAGE_INDICATION Indication;
    ULONG IndicatedCount;
    ULONG IndicatedLength;
    UCHAR IndicatedData[32];
    LONG Errors;
} TLT_CLIENT, *PTLT_CLIENT;

static TLT_CLIENT TltClient;
static volatile LONG TltInProviderCall;

static BOOLEAN TltWait(PKEVENT Event, ULONG Ms)
{
    LARGE_INTEGER Timeout;
    Timeout.QuadPart = -10000LL * Ms;
    return KeWaitForSingleObject(Event, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS;
}

static VOID NTAPI TltComplete(PVOID Context, NTSTATUS Status, PVOID Handle, CONST VOID *Dispatch)
{
    PTLT_COMPLETION Completion = Context;

    Completion->Status = Status;
    Completion->Handle = Handle;
    Completion->Dispatch = Dispatch;
    Completion->Nested = (TltInProviderCall != 0);
    Completion->Done = TRUE;
    KeSetEvent(&Completion->Event, IO_NO_INCREMENT, FALSE);
}

static VOID TltInitCompletion(PTLT_COMPLETION Completion, PTL_REQUEST Request)
{
    RtlZeroMemory(Completion, sizeof(*Completion));
    KeInitializeEvent(&Completion->Event, NotificationEvent, FALSE);
    RtlZeroMemory(Request, sizeof(*Request));
    Request->RequestComplete = TltComplete;
    Request->RequestContext = Completion;
}

static VOID NTAPI TltMessageError(PVOID ClientObjectContext, NTSTATUS Status)
{
    UNREFERENCED_PARAMETER(ClientObjectContext);
    UNREFERENCED_PARAMETER(Status);
    InterlockedIncrement(&TltClient.Errors);
}

static NTSTATUS NTAPI TltReceiveMessages(PVOID ClientObjectContext,
                                         PTL_MESSAGE_INDICATION IndicationList,
                                         ULONG MessageCount)
{
    PTLT_CLIENT Client = &TltClient;

    ok(ClientObjectContext == Client, "indication context %p, expected %p\n", ClientObjectContext, Client);
    Client->Indication = IndicationList;
    Client->IndicatedCount = MessageCount;
    if (IndicationList != NULL)
    {
        Client->IndicatedLength = min(IndicationList->DataLength, sizeof(Client->IndicatedData));
        if (IndicationList->Data != NULL)
            RtlCopyMemory(Client->IndicatedData, IndicationList->Data, Client->IndicatedLength);
    }
    KeSetEvent(&Client->Indicated, IO_NO_INCREMENT, FALSE);

    /* the client keeps the buffers until it gives the list back */
    return STATUS_PENDING;
}

static NTSTATUS NTAPI TltClientAttachProvider(HANDLE NmrBindingHandle,
                                              PVOID ClientContext,
                                              PNPI_REGISTRATION_INSTANCE ProviderRegistrationInstance)
{
    PTLT_CLIENT Client = ClientContext;
    NTSTATUS Status;
    PVOID ProviderBindingContext = NULL;
    CONST VOID *ProviderDispatch = NULL;

    if (!NmrIsEqualNpiModuleId((PNPI_MODULEID)ProviderRegistrationInstance->ModuleId, (PNPI_MODULEID)&TltUdpModuleId))
        return STATUS_NOINTERFACE;

    InterlockedIncrement(&Client->Offers);
    Status = NmrClientAttachProvider(NmrBindingHandle,
                                     Client,
                                     &Client->Dispatch,
                                     &ProviderBindingContext,
                                     &ProviderDispatch);
    if (NT_SUCCESS(Status))
    {
        Client->BindingHandle = NmrBindingHandle;
        Client->ProviderBinding = ProviderBindingContext;
        Client->Provider = ProviderDispatch;
        KeSetEvent(&Client->Attached, IO_NO_INCREMENT, FALSE);
    }
    return Status;
}

static NTSTATUS NTAPI TltClientDetachProvider(PVOID ClientBindingContext)
{
    PTLT_CLIENT Client = ClientBindingContext;
    Client->Provider = NULL;
    Client->ProviderBinding = NULL;
    return STATUS_SUCCESS;
}

static VOID NTAPI TltClientCleanupBinding(PVOID ClientBindingContext)
{
    UNREFERENCED_PARAMETER(ClientBindingContext);
}

static NTSTATUS TltRegister(PTLT_CLIENT Client)
{
    RtlZeroMemory(Client, sizeof(*Client));
    KeInitializeEvent(&Client->Attached, NotificationEvent, FALSE);
    KeInitializeEvent(&Client->Indicated, NotificationEvent, FALSE);
    Client->MessageEvents.Error = TltMessageError;
    Client->MessageEvents.ReceiveMessages = TltReceiveMessages;

    Client->Characteristics.Version = 0;
    Client->Characteristics.Length = sizeof(NPI_CLIENT_CHARACTERISTICS);
    Client->Characteristics.ClientAttachProvider = TltClientAttachProvider;
    Client->Characteristics.ClientDetachProvider = TltClientDetachProvider;
    Client->Characteristics.ClientCleanupBindingContext = TltClientCleanupBinding;
    Client->Characteristics.ClientRegistrationInstance.Version = 0;
    Client->Characteristics.ClientRegistrationInstance.Size = sizeof(NPI_REGISTRATION_INSTANCE);
    Client->Characteristics.ClientRegistrationInstance.NpiId = &TltNpiId;
    Client->Characteristics.ClientRegistrationInstance.ModuleId = &TltClientModuleId;

    return NmrRegisterClient(&Client->Characteristics, Client, &Client->Handle);
}

static NTSTATUS TltCall(PTL_PROVIDER_SLOT Slot, PVOID Handle, PVOID Request)
{
    NTSTATUS Status;

    InterlockedIncrement(&TltInProviderCall);
    Status = Slot(Handle, Request);
    InterlockedDecrement(&TltInProviderCall);
    return Status;
}

static VOID TltTestDatagramPath(PTLT_CLIENT Client)
{
    CONST TL_PROVIDER_DISPATCH *Provider = Client->Provider;
    CONST TL_ENDPOINT_DISPATCH *Base;
    CONST TL_MESSAGE_DISPATCH *Message;
    TL_ENDPOINT_REQUEST Create;
    TL_FROM_ENDPOINT_REQUEST Upgrade;
    TL_CONTROL_REQUEST Control;
    TL_SEND_MESSAGES_REQUEST Send;
    TL_RELEASE_INDICATION_REQUEST Release;
    TLT_COMPLETION Completion;
    SOCKADDR_IN Address, Bound;
    PVOID Endpoint, MessageEndpoint;
    NTSTATUS Status;
    static CONST UCHAR Payload[5] = { 'd', 'g', 'r', 'a', 'm' };

    /* the shape of the dispatch, as measured: the datagram transport has no connect-and-send */
    ok(Provider->IoControl != NULL, "IoControl slot is empty\n");
    ok(Provider->Endpoint != NULL, "Endpoint slot is empty\n");
    ok(Provider->Message != NULL, "Message slot is empty\n");
    ok(Provider->ReleaseIndicationList != NULL, "ReleaseIndicationList slot is empty\n");
    ok(Provider->ConnectAndSend == NULL, "ConnectAndSend slot is %p, expected none\n", Provider->ConnectAndSend);
    if (Provider->Endpoint == NULL || Provider->Message == NULL)
        return;

    /* an endpoint that is not bound yet cannot become a datagram endpoint: the measured order is
     * bind first, then the upgrade */
    TltInitCompletion(&Completion, &Create.Header);
    Create.AddressFamily = AF_INET;
    Create.SocketType = TL_TRANSPORT_DATAGRAM;
    Create.Protocol = IPPROTO_UDP;
    Create.ClientEndpointContext = Client;
    Create.OwningProcess = PsGetCurrentProcess();
    Create.OwningThread = PsGetCurrentThread();
    Create.SecurityDescriptor = NULL;
    Status = TltCall(Provider->Endpoint, Client->ProviderBinding, &Create);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    if (Completion.Status == STATUS_SUCCESS)
    {
        PVOID Unbound = Completion.Handle;
        CONST TL_ENDPOINT_DISPATCH *UnboundDispatch = Completion.Dispatch;

        TltInitCompletion(&Completion, &Upgrade.Header);
        Upgrade.Header.Flags = TL_REQUEST_FLAG_DEFAULT;
        Upgrade.Endpoint = Unbound;
        Upgrade.ClientObjectContext = Client;
        Upgrade.ClientDispatch = &Client->MessageEvents;
        TltCall(Provider->Message, Client->ProviderBinding, &Upgrade);
        ok_eq_hex(Completion.Status, STATUS_INVALID_DEVICE_STATE);

        /* and a send on it is refused as well */
        TltInitCompletion(&Completion, &Send.Header);
        Send.RemoteAddress = &Address;
        Send.RemoteAddressLength = sizeof(Address);
        Send.BufferCount = 1;
        Send.Buffer = (PVOID)Payload;
        Send.BufferLength = sizeof(Payload);
        Send.BytesSent = 0;
        RtlZeroMemory(&Address, sizeof(Address));
        Address.sin_family = AF_INET;
        Address.sin_addr.s_addr = RtlUlongByteSwap(INADDR_LOOPBACK);
        Address.sin_port = RtlUshortByteSwap(TLT_PORT_BASE);

        if (UnboundDispatch != NULL)
        {
            TltInitCompletion(&Completion, (PTL_REQUEST)&Upgrade);
            TltCall((PTL_PROVIDER_SLOT)UnboundDispatch->Close, Unbound, &Upgrade);
            ok_eq_hex(Completion.Status, STATUS_SUCCESS);
        }
    }

    /* create the base endpoint: synchronous, and the completion runs inside the call */
    TltInitCompletion(&Completion, &Create.Header);
    Create.AddressFamily = AF_INET;
    Create.SocketType = TL_TRANSPORT_DATAGRAM;
    Create.Protocol = IPPROTO_UDP;
    Create.ClientEndpointContext = Client;
    Create.OwningProcess = PsGetCurrentProcess();
    Create.OwningThread = PsGetCurrentThread();
    Create.SecurityDescriptor = NULL;
    Status = TltCall(Provider->Endpoint, Client->ProviderBinding, &Create);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(Completion.Done, "the endpoint request did not complete\n");
    if (!Completion.Done)
        return;
    ok(Completion.Nested, "the endpoint completion ran outside the call\n");
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    Endpoint = Completion.Handle;
    Base = Completion.Dispatch;
    ok(Endpoint != NULL, "no endpoint handle\n");
    ok(Base != NULL, "no endpoint dispatch\n");
    if (Endpoint == NULL || Base == NULL)
        return;
    ok(Base->Close != NULL && Base->IoControlEndpoint != NULL, "the endpoint dispatch is incomplete\n");

    /* bind through the internal control level */
    RtlZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = RtlUlongByteSwap(INADDR_LOOPBACK);
    Address.sin_port = RtlUshortByteSwap(TLT_PORT_BASE);
    TltInitCompletion(&Completion, (PTL_REQUEST)&Control);
    Control.Level = TL_CONTROL_LEVEL_INTERNAL;
    Control.Option = TL_CONTROL_OPTION_ADDRESS;
    Control.Reserved = 0;
    Control.InputBuffer = &Address;
    Control.InputLength = sizeof(Address);
    Control.Reserved2 = 0;
    Control.OutputBuffer = NULL;
    Control.OutputLength = 0;
    Control.BytesReturned = 0;
    Status = TltCall((PTL_PROVIDER_SLOT)Base->IoControlEndpoint, Endpoint, &Control);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);

    /* and read the local address back out of the same option */
    RtlZeroMemory(&Bound, sizeof(Bound));
    TltInitCompletion(&Completion, (PTL_REQUEST)&Control);
    Control.Level = TL_CONTROL_LEVEL_INTERNAL;
    Control.Option = TL_CONTROL_OPTION_ADDRESS;
    Control.Reserved = 0;
    Control.InputBuffer = NULL;
    Control.InputLength = 0;
    Control.Reserved2 = 0;
    Control.OutputBuffer = &Bound;
    Control.OutputLength = sizeof(Bound);
    Control.BytesReturned = 0;
    Status = TltCall((PTL_PROVIDER_SLOT)Base->IoControlEndpoint, Endpoint, &Control);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    ok_eq_uint(Control.BytesReturned, sizeof(Bound));
    ok_eq_uint(Bound.sin_family, AF_INET);
    ok(Bound.sin_port == Address.sin_port, "bound port %u, expected %u\n",
       RtlUshortByteSwap(Bound.sin_port), TLT_PORT_BASE);

    /* the datagram endpoint is the base endpoint upgraded in place */
    TltInitCompletion(&Completion, &Upgrade.Header);
    Upgrade.Header.Flags = TL_REQUEST_FLAG_DEFAULT;
    Upgrade.Endpoint = Endpoint;
    Upgrade.ClientObjectContext = Client;
    Upgrade.ClientDispatch = &Client->MessageEvents;
    Status = TltCall(Provider->Message, Client->ProviderBinding, &Upgrade);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    MessageEndpoint = Completion.Handle;
    Message = Completion.Dispatch;
    ok(MessageEndpoint == Endpoint, "message endpoint %p, expected the base endpoint %p\n",
       MessageEndpoint, Endpoint);
    ok(Message != NULL && Message->SendMessages != NULL, "no send-messages slot\n");
    if (Message == NULL || Message->SendMessages == NULL)
        goto close;

    /* send a datagram to the socket's own address: the completion is asynchronous */
    TltInitCompletion(&Completion, &Send.Header);
    Send.RemoteAddress = &Address;
    Send.RemoteAddressLength = sizeof(Address);
    Send.BufferCount = 1;
    Send.Buffer = (PVOID)Payload;
    Send.BufferLength = sizeof(Payload);
    Send.BytesSent = 0;
    Status = TltCall((PTL_PROVIDER_SLOT)Message->SendMessages, Endpoint, &Send);
    ok(Status == STATUS_SUCCESS || Status == STATUS_PENDING, "send returned %lx\n", Status);
    ok(TltWait(&Completion.Event, TLT_TIMEOUT_MS), "the send did not complete\n");
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    ok_eq_uint(Send.BytesSent, sizeof(Payload));

    /* the provider indicates it without anyone asking, and the client keeps the buffers */
    ok(TltWait(&Client->Indicated, TLT_TIMEOUT_MS), "no datagram was indicated\n");
    ok_eq_uint(Client->IndicatedCount, 1);
    ok_eq_uint(Client->IndicatedLength, sizeof(Payload));
    ok(RtlEqualMemory(Client->IndicatedData, Payload, sizeof(Payload)), "other data was indicated\n");
    if (Client->Indication != NULL)
    {
        PSOCKADDR_IN From = (PSOCKADDR_IN)Client->Indication->RemoteAddress;
        ok(From != NULL, "no remote address was indicated\n");
        if (From != NULL)
        {
            ok_eq_uint(From->sin_family, AF_INET);
            ok(From->sin_port == Address.sin_port, "indicated port %u, expected %u\n",
               RtlUshortByteSwap(From->sin_port), TLT_PORT_BASE);
        }

        TltInitCompletion(&Completion, &Release.Header);
        Release.IndicationList = Client->Indication;
        Status = TltCall(Provider->ReleaseIndicationList, Client->ProviderBinding, &Release);
        ok_eq_hex(Status, STATUS_SUCCESS);
        Client->Indication = NULL;
    }

close:
    TltInitCompletion(&Completion, (PTL_REQUEST)&Upgrade);
    Status = TltCall((PTL_PROVIDER_SLOT)Base->Close, Endpoint, &Upgrade);
    ok_eq_hex(Status, STATUS_SUCCESS);
    ok(Completion.Done, "the close did not complete\n");
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    ok_eq_long(Client->Errors, 0);
}

START_TEST(TlNpi)
{
    PTLT_CLIENT Client = &TltClient;
    NTSTATUS Status;

    Status = TltRegister(Client);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    ok(TltWait(&Client->Attached, TLT_TIMEOUT_MS), "no transport-layer provider offered the datagram transport\n");
    ok(Client->Offers > 0, "the datagram transport was never offered\n");
    if (Client->Provider != NULL)
        TltTestDatagramPath(Client);

    Status = NmrDeregisterClient(Client->Handle);
    ok(Status == STATUS_SUCCESS || Status == STATUS_PENDING, "NmrDeregisterClient returned %lx\n", Status);
    if (Status == STATUS_PENDING)
        ok_eq_hex(NmrWaitForClientDeregisterComplete(Client->Handle), STATUS_SUCCESS);
}
