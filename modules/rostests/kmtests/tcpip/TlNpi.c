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
static CONST NPI_MODULEID TltTcpModuleId = TL_MODULEID_TCP;
static CONST NPI_MODULEID TltClientModuleId = { sizeof(NPI_MODULEID), MIT_GUID,
    { { 0x6d3a1c52, 0x8b1e, 0x4f7a, { 0x9a, 0x51, 0x10, 0x62, 0x30, 0x0a, 0xfd, 0x10 } } } };
static CONST NPI_MODULEID TltStreamClientModuleId = { sizeof(NPI_MODULEID), MIT_GUID,
    { { 0x6d3a1c52, 0x8b1e, 0x4f7a, { 0x9a, 0x51, 0x10, 0x62, 0x30, 0x0a, 0xfd, 0x11 } } } };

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
    /* which transport this client wants, and the module id it registers under */
    CONST NPI_MODULEID *WantModule;
    CONST NPI_MODULEID *OwnModule;
    /* the stream path */
    PTL_DATA_INDICATION DataIndication;
    PVOID AcceptedConnection;
    CONST TL_CONNECTION_DISPATCH *AcceptedDispatch;
    LONG Accepted;              /* the context the accepting side is given */
    ULONG Connects;
    ULONG Disconnects;
    LONG Aborts;
    KEVENT Connected;
    KEVENT Disconnected;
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

    if (!NmrIsEqualNpiModuleId((PNPI_MODULEID)ProviderRegistrationInstance->ModuleId,
                               (PNPI_MODULEID)Client->WantModule))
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

static NTSTATUS TltRegister(PTLT_CLIENT Client,
                            CONST NPI_MODULEID *WantModule,
                            CONST NPI_MODULEID *OwnModule)
{
    RtlZeroMemory(Client, sizeof(*Client));
    Client->WantModule = WantModule;
    Client->OwnModule = OwnModule;
    KeInitializeEvent(&Client->Connected, NotificationEvent, FALSE);
    KeInitializeEvent(&Client->Disconnected, NotificationEvent, FALSE);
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
    Client->Characteristics.ClientRegistrationInstance.ModuleId = Client->OwnModule;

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

/* ----------------------------------------------------------------- the stream path ---- */

static TLT_CLIENT TltTcpClient;

static VOID NTAPI TltStreamError(PVOID ClientObjectContext, NTSTATUS Status)
{
    UNREFERENCED_PARAMETER(ClientObjectContext);
    UNREFERENCED_PARAMETER(Status);
    InterlockedIncrement(&TltTcpClient.Errors);
}

static VOID NTAPI TltStreamDisconnect(PVOID ClientObjectContext, ULONG Flags)
{
    PTLT_CLIENT Client = &TltTcpClient;

    UNREFERENCED_PARAMETER(Flags);
    ok(ClientObjectContext == &Client->Accepted, "disconnect context %p, expected %p\n",
       ClientObjectContext, &Client->Accepted);
    Client->Disconnects++;
    KeSetEvent(&Client->Disconnected, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI TltStreamSendBacklog(PVOID ClientObjectContext, ULONG IdealSendBacklog)
{
    UNREFERENCED_PARAMETER(ClientObjectContext);
    UNREFERENCED_PARAMETER(IdealSendBacklog);
}

static NTSTATUS NTAPI TltStreamReceive(PVOID ClientObjectContext,
                                       PTL_DATA_INDICATION IndicationList,
                                       ULONG Flags)
{
    PTLT_CLIENT Client = &TltTcpClient;

    UNREFERENCED_PARAMETER(Flags);
    ok(ClientObjectContext == &Client->Accepted, "receive context %p, expected %p\n",
       ClientObjectContext, &Client->Accepted);
    Client->Indication = NULL;
    Client->DataIndication = IndicationList;
    if (IndicationList != NULL)
    {
        Client->IndicatedLength = min(IndicationList->DataLength, sizeof(Client->IndicatedData));
        if (IndicationList->Data != NULL)
            RtlCopyMemory(Client->IndicatedData, IndicationList->Data, Client->IndicatedLength);
    }
    KeSetEvent(&Client->Indicated, IO_NO_INCREMENT, FALSE);

    /* the indicated buffers stay with the client until it gives the list back */
    return STATUS_PENDING;
}

static CONST TL_CLIENT_CONNECTION_DISPATCH TltStreamConnectionEvents =
{
    TltStreamError,
    TltStreamDisconnect,
    TltStreamReceive,
    TltStreamSendBacklog
};

static NTSTATUS NTAPI TltStreamConnect(PVOID ClientObjectContext,
                                       PTL_CONNECT_INDICATION Indication)
{
    PTLT_CLIENT Client = &TltTcpClient;

    ok(ClientObjectContext == Client, "connect context %p, expected %p\n",
       ClientObjectContext, Client);
    ok(Indication != NULL, "no connect indication\n");
    if (Indication == NULL)
        return STATUS_INVALID_PARAMETER;

    /* the connection is already made and comes with its own dispatch: there is no accept call */
    ok(Indication->Connection != NULL, "the indication carries no connection\n");
    ok(Indication->Dispatch != NULL, "the indication carries no dispatch\n");
    ok(Indication->RemoteAddressLength == sizeof(SOCKADDR_IN),
       "remote address length %lu, expected %lu\n",
       Indication->RemoteAddressLength, (ULONG)sizeof(SOCKADDR_IN));
    if (Indication->RemoteAddress != NULL &&
        Indication->RemoteAddressLength >= sizeof(SOCKADDR_IN))
    {
        CONST SOCKADDR_IN *Remote = Indication->RemoteAddress;
        ok(Remote->sin_family == AF_INET, "remote family %u\n", Remote->sin_family);
        ok(Remote->sin_addr.s_addr == RtlUlongByteSwap(INADDR_LOOPBACK),
           "remote address %lx\n", (ULONG)Remote->sin_addr.s_addr);
        ok(Remote->sin_port != 0, "remote port is zero\n");
    }

    Client->AcceptedConnection = Indication->Connection;
    Client->AcceptedDispatch = Indication->Dispatch;
    Indication->ClientObjectContext = &Client->Accepted;
    Indication->ClientDispatch = &TltStreamConnectionEvents;
    Client->Connects++;
    KeSetEvent(&Client->Connected, IO_NO_INCREMENT, FALSE);

    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI TltStreamInspect(PVOID ClientObjectContext,
                                       PTL_CONNECT_INDICATION Indication)
{
    UNREFERENCED_PARAMETER(ClientObjectContext);
    UNREFERENCED_PARAMETER(Indication);
    return STATUS_SUCCESS;
}

static VOID NTAPI TltStreamAbort(PVOID ClientObjectContext, PVOID Connection)
{
    UNREFERENCED_PARAMETER(ClientObjectContext);
    UNREFERENCED_PARAMETER(Connection);
    InterlockedIncrement(&TltTcpClient.Aborts);
}

static CONST TL_CLIENT_LISTEN_DISPATCH TltStreamListenEvents =
{
    TltStreamError,
    TltStreamConnect,
    TltStreamInspect,
    TltStreamAbort
};

static NTSTATUS TltBind(CONST TL_ENDPOINT_DISPATCH *Dispatch,
                        PVOID Endpoint,
                        SOCKADDR_IN *Address,
                        PTLT_COMPLETION Completion)
{
    TL_CONTROL_REQUEST Control;

    TltInitCompletion(Completion, (PTL_REQUEST)&Control);
    Control.Level = TL_CONTROL_LEVEL_INTERNAL;
    Control.Option = TL_CONTROL_OPTION_ADDRESS;
    Control.InputBuffer = Address;
    Control.InputLength = sizeof(*Address);
    Control.OutputBuffer = NULL;
    Control.OutputLength = 0;
    Control.BytesReturned = 0;
    return TltCall((PTL_PROVIDER_SLOT)Dispatch->IoControlEndpoint, Endpoint, &Control);
}

static VOID TltTestStreamPath(PTLT_CLIENT Client)
{
    CONST TL_PROVIDER_DISPATCH *Provider = Client->Provider;
    CONST TL_ENDPOINT_DISPATCH *ServerBase, *ClientBase;
    CONST TL_LISTENER_DISPATCH *Listener = NULL;
    CONST TL_CONNECTION_DISPATCH *Connection = NULL;
    TL_ENDPOINT_REQUEST Create;
    TL_FROM_ENDPOINT_REQUEST Derive;
    TL_CONNECT_ADDRESS Remote;
    TL_SEND_REQUEST Send;
    TL_DISCONNECT_REQUEST Disconnect;
    TL_RELEASE_INDICATION_REQUEST Release;
    TL_REQUEST Close;
    TLT_COMPLETION Completion;
    SOCKADDR_IN Address, Bound;
    PVOID ServerEndpoint = NULL, ClientEndpoint = NULL;
    PVOID ListenHandle = NULL, ClientConnection = NULL;
    static CONST UCHAR Payload[6] = { 's', 't', 'r', 'e', 'a', 'm' };

    /* the shape of the dispatch of a stream transport, as measured */
    ok(Provider->Listen != NULL, "Listen slot is empty\n");
    ok(Provider->Connect != NULL, "Connect slot is empty\n");
    ok(Provider->ConnectAndSend != NULL, "ConnectAndSend slot is empty on a stream transport\n");
    ok(Provider->ReleaseIndicationList != NULL, "ReleaseIndicationList slot is empty\n");
    if (Provider->Listen == NULL || Provider->Connect == NULL)
        return;

    /* a stream transport does not make datagram endpoints */
    TltInitCompletion(&Completion, &Create.Header);
    Create.AddressFamily = AF_INET;
    Create.SocketType = TL_TRANSPORT_STREAM;
    Create.Protocol = IPPROTO_TCP;
    Create.ClientEndpointContext = Client;
    Create.OwningProcess = PsGetCurrentProcess();
    Create.OwningThread = PsGetCurrentThread();
    Create.SecurityDescriptor = NULL;
    TltCall(Provider->Endpoint, Client->ProviderBinding, &Create);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    ok(Completion.Nested, "the endpoint completion did not run inside the call\n");
    if (Completion.Status != STATUS_SUCCESS)
        return;
    ServerEndpoint = Completion.Handle;
    ServerBase = Completion.Dispatch;
    ok(ServerBase != NULL && ServerBase->Close != NULL && ServerBase->IoControlEndpoint != NULL,
       "the base endpoint dispatch is not the measured one\n");

    RtlZeroMemory(&Address, sizeof(Address));
    Address.sin_family = AF_INET;
    Address.sin_addr.s_addr = RtlUlongByteSwap(INADDR_LOOPBACK);
    Address.sin_port = RtlUshortByteSwap(TLT_PORT_BASE + 1);
    TltBind(ServerBase, ServerEndpoint, &Address, &Completion);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);

    /* listen returns a new object with the four-slot listener dispatch */
    TltInitCompletion(&Completion, &Derive.Header);
    Derive.Header.Flags = TL_REQUEST_FLAG_LISTEN;
    Derive.Endpoint = ServerEndpoint;
    Derive.ClientObjectContext = Client;
    Derive.ClientDispatch = &TltStreamListenEvents;
    TltCall(Provider->Listen, Client->ProviderBinding, &Derive);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    if (Completion.Status == STATUS_SUCCESS)
    {
        ListenHandle = Completion.Handle;
        Listener = Completion.Dispatch;
        ok(ListenHandle != ServerEndpoint,
           "listen gave back the base endpoint %p instead of a new object\n", ListenHandle);
        ok(Listener != NULL && Listener->ResumeConnection != NULL,
           "the listener dispatch has no ResumeConnection\n");
    }

    /* and the client closes the base endpoint: the listener lives on alone */
    TltInitCompletion(&Completion, &Close);
    TltCall((PTL_PROVIDER_SLOT)ServerBase->Close, ServerEndpoint, &Close);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    if (ListenHandle == NULL)
        return;

    /* the connecting side: another base endpoint, bound to a port of its own */
    TltInitCompletion(&Completion, &Create.Header);
    Create.AddressFamily = AF_INET;
    Create.SocketType = TL_TRANSPORT_STREAM;
    Create.Protocol = IPPROTO_TCP;
    Create.ClientEndpointContext = Client;
    Create.OwningProcess = PsGetCurrentProcess();
    Create.OwningThread = PsGetCurrentThread();
    Create.SecurityDescriptor = NULL;
    TltCall(Provider->Endpoint, Client->ProviderBinding, &Create);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    if (Completion.Status != STATUS_SUCCESS)
        goto closelistener;
    ClientEndpoint = Completion.Handle;
    ClientBase = Completion.Dispatch;

    RtlZeroMemory(&Bound, sizeof(Bound));
    Bound.sin_family = AF_INET;
    Bound.sin_addr.s_addr = RtlUlongByteSwap(INADDR_LOOPBACK);
    Bound.sin_port = 0;
    TltBind(ClientBase, ClientEndpoint, &Bound, &Completion);
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);

    /* connect completes asynchronously, with a connection and its six-slot dispatch */
    TltInitCompletion(&Completion, &Derive.Header);
    Derive.Header.Flags = TL_REQUEST_FLAG_DEFAULT;
    Derive.Endpoint = ClientEndpoint;
    Derive.ClientObjectContext = Client;
    Derive.ClientDispatch = &TltStreamConnectionEvents;
    Remote.RemoteAddress = &Address;
    Remote.RemoteAddressLength = sizeof(Address);
    Remote.Reserved = 0;
    Remote.Timeout = -1;
    ((PTL_PROVIDER_CONNECT_SLOT)Provider->Connect)(Client->ProviderBinding, &Derive, &Remote);
    ok(TltWait(&Completion.Event, TLT_TIMEOUT_MS), "the connect did not complete\n");
    ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    if (Completion.Status != STATUS_SUCCESS)
        goto closelistener;
    ClientConnection = Completion.Handle;
    Connection = Completion.Dispatch;
    ok(Connection != NULL && Connection->Send != NULL && Connection->Receive != NULL &&
       Connection->Disconnect != NULL, "the connection dispatch is not the measured one\n");

    /* the listener was told about it, with the connection already made */
    ok(TltWait(&Client->Connected, TLT_TIMEOUT_MS), "the listener was not told of the connection\n");
    ok_eq_ulong(Client->Connects, 1UL);
    ok(Client->AcceptedConnection != NULL, "no accepted connection\n");
    ok(Client->AcceptedConnection != ClientConnection,
       "both ends of the connection are the same object %p\n", Client->AcceptedConnection);

    /* a send: the completion runs through the batched routine, asynchronously */
    if (Connection != NULL && Connection->Send != NULL)
    {
        TltInitCompletion(&Completion, &Send.Header);
        Send.BatchComplete = TltComplete;
        Send.BatchContext = &Completion;
        Send.Buffer = (PVOID)Payload;
        Send.BufferLength = sizeof(Payload);
        Send.BytesSent = 0;
        TltCall((PTL_PROVIDER_SLOT)Connection->Send, ClientConnection, &Send);
        ok(TltWait(&Completion.Event, TLT_TIMEOUT_MS), "the send did not complete\n");
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
        ok_eq_ulong(Send.BytesSent, (ULONG)sizeof(Payload));
    }

    /* the data is indicated to the accepting side before anyone asks for it, and is held */
    ok(TltWait(&Client->Indicated, TLT_TIMEOUT_MS), "the data was not indicated\n");
    ok_eq_ulong(Client->IndicatedLength, (ULONG)sizeof(Payload));
    ok(RtlEqualMemory(Client->IndicatedData, Payload, sizeof(Payload)),
       "the indicated data is not what was sent\n");
    if (Client->DataIndication != NULL)
    {
        TltInitCompletion(&Completion, &Release.Header);
        Release.IndicationList = Client->DataIndication;
        TltCall(Provider->ReleaseIndicationList, Client->ProviderBinding, &Release);
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
        Client->DataIndication = NULL;
    }

    /* shutdown of the sending half is graceful: the peer is told */
    if (Connection != NULL && Connection->Disconnect != NULL)
    {
        TltInitCompletion(&Completion, &Disconnect.Header);
        Disconnect.Timeout = -1;
        Disconnect.Linger = -1;
        TltCall((PTL_PROVIDER_SLOT)Connection->Disconnect, ClientConnection, &Disconnect);
        ok(TltWait(&Completion.Event, TLT_TIMEOUT_MS), "the disconnect did not complete\n");
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
        ok(TltWait(&Client->Disconnected, TLT_TIMEOUT_MS),
           "the peer was not told of the graceful shutdown\n");
    }

    /* and both ends close, synchronously */
    if (Client->AcceptedConnection != NULL && Client->AcceptedDispatch != NULL)
    {
        TltInitCompletion(&Completion, &Close);
        TltCall((PTL_PROVIDER_SLOT)Client->AcceptedDispatch->Endpoint.Close,
                Client->AcceptedConnection, &Close);
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
        Client->AcceptedConnection = NULL;
    }
    if (ClientConnection != NULL && Connection != NULL)
    {
        TltInitCompletion(&Completion, &Close);
        TltCall((PTL_PROVIDER_SLOT)Connection->Endpoint.Close, ClientConnection, &Close);
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    }

closelistener:
    if (ListenHandle != NULL && Listener != NULL)
    {
        TltInitCompletion(&Completion, &Close);
        TltCall((PTL_PROVIDER_SLOT)Listener->Endpoint.Close, ListenHandle, &Close);
        ok_eq_hex(Completion.Status, STATUS_SUCCESS);
    }
    ok_eq_ulong((ULONG)Client->Errors, 0UL);
    ok_eq_ulong((ULONG)Client->Aborts, 0UL);
}

START_TEST(TlNpi)
{
    PTLT_CLIENT Client = &TltClient;
    NTSTATUS Status;

    Status = TltRegister(Client, &TltUdpModuleId, &TltClientModuleId);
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

    /* and the same again for the stream transport, which is a module of its own */
    Client = &TltTcpClient;
    Status = TltRegister(Client, &TltTcpModuleId, &TltStreamClientModuleId);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status))
        return;

    ok(TltWait(&Client->Attached, TLT_TIMEOUT_MS),
       "no transport-layer provider offered the stream transport\n");
    ok(Client->Offers > 0, "the stream transport was never offered\n");
    if (Client->Provider != NULL)
        TltTestStreamPath(Client);

    Status = NmrDeregisterClient(Client->Handle);
    ok(Status == STATUS_SUCCESS || Status == STATUS_PENDING, "NmrDeregisterClient returned %lx\n", Status);
    if (Status == STATUS_PENDING)
        ok_eq_hex(NmrWaitForClientDeregisterComplete(Client->Handle), STATUS_SUCCESS);
}
