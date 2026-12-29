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

