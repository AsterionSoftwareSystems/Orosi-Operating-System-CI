/*
 * PROJECT:     LiberNT TCP/IP protocol driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the transport-layer NPI provider asks of the transport itself
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The provider (tlprov.c) and the contract it keeps (tl-rs) are described in socket types that
 * clash with this driver's own IP definitions, so everything that touches an address file or sends
 * a datagram lives here instead, behind calls that take plain scalars.
 */

#include "precomp.h"

NTSTATUS NTAPI TlpIndicate(PVOID Endpoint, PVOID Data, ULONG DataLength, ULONG RemoteAddress, USHORT RemotePort);

/* The transport address of this driver's own interfaces, built from what the request carries. */
static VOID TlpBuildAddress(PTA_IP_ADDRESS Address, ULONG RemoteAddress, USHORT RemotePort)
{
    RtlZeroMemory(Address, sizeof(*Address));
    Address->TAAddressCount = 1;
    Address->Address[0].AddressLength = TDI_ADDRESS_LENGTH_IP;
    Address->Address[0].AddressType = TDI_ADDRESS_TYPE_IP;
    Address->Address[0].Address[0].sin_port = RemotePort;
    Address->Address[0].Address[0].in_addr = RemoteAddress;
}

NTSTATUS NTAPI TlpBindAddress(
    USHORT Protocol,
    BOOLEAN Raw,
    ULONG LocalAddress,
    USHORT LocalPort,
    PVOID *AddressFile)
{
    TA_IP_ADDRESS Address;
    TDI_REQUEST Request;
    NTSTATUS Status;

    TlpBuildAddress(&Address, LocalAddress, LocalPort);
    RtlZeroMemory(&Request, sizeof(Request));

    Status = FileOpenAddress(&Request, &Address, Protocol, Raw, FALSE, FALSE, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    *AddressFile = Request.Handle.AddressHandle;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI TlpQueryAddress(PVOID AddressFile, PULONG LocalAddress, PUSHORT LocalPort)
{
    PADDRESS_FILE AddrFile = AddressFile;

    if (AddrFile->Address.Type != IP_ADDRESS_V4)
        return STATUS_NOT_SUPPORTED;

    *LocalAddress = AddrFile->Address.Address.IPv4Address;
    *LocalPort = AddrFile->Port;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI TlpSendDatagram(
    PVOID AddressFile,
    ULONG RemoteAddress,
    USHORT RemotePort,
    PVOID Buffer,
    ULONG BufferLength,
    PULONG BytesSent)
{
    PADDRESS_FILE AddrFile = AddressFile;
    TA_IP_ADDRESS Address;
    TDI_CONNECTION_INFORMATION ConnInfo;

    TlpBuildAddress(&Address, RemoteAddress, RemotePort);
    RtlZeroMemory(&ConnInfo, sizeof(ConnInfo));
    ConnInfo.RemoteAddress = &Address;
    ConnInfo.RemoteAddressLength = sizeof(Address);

    *BytesSent = 0;
    if (AddrFile->Protocol != IPPROTO_UDP || AddrFile->Raw)
        return STATUS_NOT_SUPPORTED;

    return UDPSendDatagram(AddrFile, &ConnInfo, Buffer, BufferLength, BytesSent);
}

VOID NTAPI TlpCloseAddress(PVOID AddressFile)
{
    PADDRESS_FILE AddrFile = AddressFile;
    TDI_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Handle.AddressHandle = AddrFile;
    FileCloseAddress(&Request);
}

/* The endpoint an address file belongs to, so a datagram that arrives can be indicated. */
VOID NTAPI TlpAttachAddress(PVOID AddressFile, PVOID Endpoint)
{
    PADDRESS_FILE AddrFile = AddressFile;

    LockObject(AddrFile);
    AddrFile->TlEndpoint = Endpoint;
    UnlockObject(AddrFile);
}

VOID TlpDeliverDatagram(
    PADDRESS_FILE AddrFile,
    PIP_ADDRESS SrcAddress,
    USHORT SrcPort,
    PVOID Data,
    ULONG DataSize)
{
    PVOID Endpoint = AddrFile->TlEndpoint;
    ULONG RemoteAddress;

    if (Endpoint == NULL || SrcAddress->Type != IP_ADDRESS_V4)
        return;

    RemoteAddress = SrcAddress->Address.IPv4Address;
    ReferenceObject(AddrFile);
    UnlockObject(AddrFile);
    TlpIndicate(Endpoint, Data, DataSize, RemoteAddress, SrcPort);
    LockObject(AddrFile);
    DereferenceObject(AddrFile);
}


/* --------------------------------------------------------------------- the stream path ---- */

/* Implemented by the crate: what a finished transport call means for the state of an object. */
VOID NTAPI TlpStreamConnectDone(PVOID Endpoint, NTSTATUS Status);
VOID NTAPI TlpStreamAcceptDone(PVOID Listener, NTSTATUS Status, PVOID Connection);
VOID NTAPI TlpStreamSendDone(PVOID Request, NTSTATUS Status, ULONG Count);
VOID NTAPI TlpStreamDataDone(PVOID Endpoint, NTSTATUS Status, PVOID Data, ULONG DataLength);
VOID NTAPI TlpStreamDisconnectDone(PVOID Endpoint, NTSTATUS Status);

/* The backlog a listener of this provider asks for. The measured listen request carries none, so
 * Windows sets it elsewhere, through something this tree has not measured; until it has, a
 * listener asks for what the TDI path of this driver asks for. */
#define TLP_LISTEN_BACKLOG 1024

/* How much of a stream is taken from the transport in one go and indicated as one block. */
#define TLP_RECEIVE_SIZE 2048

#define TLP_ACCEPT_TAG 'AplT'
#define TLP_RECEIVE_TAG 'RplT'

/* A connection of this driver's own TCP, associated with an address file exactly the way the TDI
 * path associates one, so that the transport underneath sees no difference between the paths. */
NTSTATUS NTAPI TlpCreateConnection(PVOID AddressFile, PVOID Context, PVOID *ConnectionOut)
{
    PADDRESS_FILE AddrFile = AddressFile;
    PCONNECTION_ENDPOINT Connection, Last;
    NTSTATUS Status;

    Connection = TCPAllocateConnectionEndpoint(Context);
    if (Connection == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* In the caller's context, as the TDI path captures it; released when the connection is freed */
    Connection->WfpIdentity = WfpShimCaptureIdentity();

    Status = TCPSocket(Connection, AddrFile->Family, SOCK_STREAM, AddrFile->Protocol);
    if (!NT_SUCCESS(Status))
    {
        DereferenceObject(Connection);
        return Status;
    }

    LockObject(Connection);
    LockObject(AddrFile);

    ReferenceObject(AddrFile);
    Connection->AddressFile = AddrFile;

    ReferenceObject(Connection);
    if (AddrFile->Connection == NULL)
    {
        AddrFile->Connection = Connection;
    }
    else
    {
        Last = AddrFile->Connection;
        while (Last->Next != NULL)
            Last = Last->Next;
        Last->Next = Connection;
    }

    UnlockObject(AddrFile);
    UnlockObject(Connection);

    *ConnectionOut = Connection;
    return STATUS_SUCCESS;
}

VOID NTAPI TlpCloseConnection(PVOID Connection)
{
    TCPClose((PCONNECTION_ENDPOINT)Connection);
}

VOID NTAPI TlpSetConnectionContext(PVOID Connection, PVOID Context)
{
    PCONNECTION_ENDPOINT Endpoint = Connection;

    LockObject(Endpoint);
    Endpoint->ClientContext = Context;
    UnlockObject(Endpoint);
}

NTSTATUS NTAPI TlpQueryConnectionAddress(PVOID Connection, BOOLEAN Remote, PULONG Address, PUSHORT Port)
{
    TA_IP_ADDRESS TransportAddress;
    NTSTATUS Status;

    Status = TCPGetSockAddress(Connection, (PTRANSPORT_ADDRESS)&TransportAddress,
                               sizeof(TransportAddress), Remote);
    if (!NT_SUCCESS(Status))
        return Status;

    if (TransportAddress.Address[0].AddressType != TDI_ADDRESS_TYPE_IP)
        return STATUS_NOT_SUPPORTED;

    *Address = TransportAddress.Address[0].Address[0].in_addr;
    *Port = TransportAddress.Address[0].Address[0].sin_port;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI TlpListenConnection(PVOID Connection)
{
    return TCPListen((PCONNECTION_ENDPOINT)Connection, TLP_LISTEN_BACKLOG);
}

/* One posted accept: the connection the next peer will arrive on exists before it does, as the
 * transport of this driver wants it, and the crate is told once it is connected. */
typedef struct _TLP_ACCEPT
{
    PVOID Listener;
    PVOID Connection;
} TLP_ACCEPT, *PTLP_ACCEPT;

static VOID TlpAcceptComplete(PVOID Context, NTSTATUS Status, ULONG Count)
{
    PTLP_ACCEPT Accept = Context;
    PVOID Listener = Accept->Listener;
    PVOID Connection = Accept->Connection;

    UNREFERENCED_PARAMETER(Count);

    ExFreePoolWithTag(Accept, TLP_ACCEPT_TAG);
    TlpStreamAcceptDone(Listener, Status, Connection);
}

NTSTATUS NTAPI TlpAcceptConnection(PVOID Listener, PVOID ListenerEndpoint, PVOID AddressFile)
{
    PCONNECTION_ENDPOINT Drain = NULL;
    PTLP_ACCEPT Accept;
    PVOID Connection;
    NTSTATUS Status;

    Status = TlpCreateConnection(AddressFile, NULL, &Connection);
    if (!NT_SUCCESS(Status))
        return Status;

    Accept = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Accept), TLP_ACCEPT_TAG);
    if (Accept == NULL)
    {
        TCPClose(Connection);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Accept->Listener = ListenerEndpoint;
    Accept->Connection = Connection;

    Status = TCPAccept(NULL, Listener, Connection, TlpAcceptComplete, Accept, &Drain);
    if (Drain != NULL)
        TCPDrainPendingAccept(Drain);

    if (Status != STATUS_PENDING)
    {
        ExFreePoolWithTag(Accept, TLP_ACCEPT_TAG);
        TCPClose(Connection);
    }

    return Status;
}

static VOID TlpConnectComplete(PVOID Context, NTSTATUS Status, ULONG Count)
{
    UNREFERENCED_PARAMETER(Count);

    TlpStreamConnectDone(Context, Status);
}

NTSTATUS NTAPI TlpConnectConnection(
    PVOID Connection,
    ULONG RemoteAddress,
    USHORT RemotePort,
    PVOID Endpoint)
{
    TA_IP_ADDRESS Address;
    TDI_CONNECTION_INFORMATION ConnInfo;

    /* Read while this call runs and not after it: the transport keeps the address it needs */
    TlpBuildAddress(&Address, RemoteAddress, RemotePort);
    RtlZeroMemory(&ConnInfo, sizeof(ConnInfo));
    ConnInfo.RemoteAddress = &Address;
    ConnInfo.RemoteAddressLength = sizeof(Address);

    return TCPConnect(Connection, &ConnInfo, NULL, TlpConnectComplete, Endpoint);
}

static VOID TlpSendComplete(PVOID Context, NTSTATUS Status, ULONG Count)
{
    TlpStreamSendDone(Context, Status, Count);
}

NTSTATUS NTAPI TlpSendStream(
    PVOID Connection,
    PVOID Buffer,
    ULONG BufferLength,
    PVOID Request,
    PULONG BytesSent)
{
    return TCPSendData(Connection, Buffer, BufferLength, BytesSent, 0, TlpSendComplete, Request);
}

/* A posted receive owns the memory the transport writes into. It is the provider's own, because
 * the data is indicated to the client, which holds it until it gives the indication back. */
typedef struct _TLP_RECEIVE
{
    PVOID Endpoint;
    PMDL Mdl;
    UCHAR Data[TLP_RECEIVE_SIZE];
} TLP_RECEIVE, *PTLP_RECEIVE;

static VOID TlpReceiveComplete(PVOID Context, NTSTATUS Status, ULONG Count)
{
    PTLP_RECEIVE Receive = Context;
    PVOID Endpoint = Receive->Endpoint;

    IoFreeMdl(Receive->Mdl);
    TlpStreamDataDone(Endpoint, Status, Receive->Data, Count);
    ExFreePoolWithTag(Receive, TLP_RECEIVE_TAG);
}

NTSTATUS NTAPI TlpReceiveStream(PVOID Connection, PVOID Endpoint)
{
    PTLP_RECEIVE Receive;
    NTSTATUS Status;
    ULONG Received = 0;

    Receive = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Receive), TLP_RECEIVE_TAG);
    if (Receive == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Receive->Endpoint = Endpoint;
    Receive->Mdl = IoAllocateMdl(Receive->Data, TLP_RECEIVE_SIZE, FALSE, FALSE, NULL);
    if (Receive->Mdl == NULL)
    {
        ExFreePoolWithTag(Receive, TLP_RECEIVE_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Receive->Mdl);

    Status = TCPReceiveData(Connection, Receive->Mdl, TLP_RECEIVE_SIZE, &Received,
                            TDI_RECEIVE_NORMAL, TlpReceiveComplete, Receive);
    if (Status != STATUS_PENDING)
    {
        IoFreeMdl(Receive->Mdl);
        if (NT_SUCCESS(Status))
            TlpStreamDataDone(Endpoint, Status, Receive->Data, Received);
        ExFreePoolWithTag(Receive, TLP_RECEIVE_TAG);
    }

    return Status;
}

static VOID TlpDisconnectComplete(PVOID Context, NTSTATUS Status, ULONG Count)
{
    UNREFERENCED_PARAMETER(Count);

    TlpStreamDisconnectDone(Context, Status);
}

NTSTATUS NTAPI TlpDisconnectStream(PVOID Connection, PVOID Endpoint)
{
    /* The sending half alone, which is what the measured request asks for with its linger */
    return TCPDisconnect(Connection, TDI_DISCONNECT_RELEASE, NULL, NULL, NULL,
                         TlpDisconnectComplete, Endpoint);
}
