/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     TDI connection information that AFD and NETIO build for a transport
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The connection information is sized by the address type, but the address it is built from
 * holds only its own length: an AF_UNIX path can be shorter than the longest path, and is empty
 * for an unnamed bind. Only the address may be copied, and what follows it must be zero.
 */

#include <kmt_test.h>
#include <tdi.h>
#include <reactos/tdiunix.h>

NTSTATUS TdiBuildConnectionInfo(PTDI_CONNECTION_INFORMATION *ConnectionInfo, PTRANSPORT_ADDRESS Name);
NTSTATUS TdiBuildNullConnectionInfo(PTDI_CONNECTION_INFORMATION *ConnectionInfo, ULONG Type);
NTSTATUS TdiBuildConnectionInfoInPlace(PTDI_CONNECTION_INFORMATION ConnInfo, PTRANSPORT_ADDRESS Name);

#define TCI_FILL 0xcc

static ULONG TciNonZero(const UCHAR *Bytes, ULONG Length)
{
    ULONG i, Count = 0;
    for (i = 0; i < Length; i++)
        Count += (Bytes[i] != 0);
    return Count;
}

/* a 4 + 4 + PathLength byte AF_UNIX address followed by bytes that are not part of it */
static VOID TciUnix(USHORT PathLength, BOOLEAN InPlace)
{
    UCHAR Source[FIELD_OFFSET(TRANSPORT_ADDRESS, Address) + FIELD_OFFSET(TA_ADDRESS, Address) + TDI_ADDRESS_LENGTH_UNIX];
    PTRANSPORT_ADDRESS Address = (PTRANSPORT_ADDRESS)Source;
    PTDI_CONNECTION_INFORMATION Info = NULL;
    PTA_ADDRESS Ta;
    NTSTATUS Status;
    USHORT i;

    RtlFillMemory(Source, sizeof(Source), TCI_FILL);
    Address->TAAddressCount = 1;
    Address->Address[0].AddressLength = PathLength;
    Address->Address[0].AddressType = TDI_ADDRESS_TYPE_UNIX;
    for (i = 0; i < PathLength; i++)
        Address->Address[0].Address[i] = (UCHAR)('a' + i % 26);

    if (InPlace)
    {
        Status = TdiBuildNullConnectionInfo(&Info, TDI_ADDRESS_TYPE_UNIX);
        ok_eq_hex(Status, STATUS_SUCCESS);
        if (!NT_SUCCESS(Status))
            return;
        /* a reused info block may hold an older, longer address */
        RtlFillMemory(Info->RemoteAddress, Info->RemoteAddressLength, TCI_FILL);
        Status = TdiBuildConnectionInfoInPlace(Info, Address);
    }
    else
    {
        Status = TdiBuildConnectionInfo(&Info, Address);
    }
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!Info)
        return;
    ok_eq_ulong(Info->RemoteAddressLength,
                (ULONG)(FIELD_OFFSET(TRANSPORT_ADDRESS, Address) + FIELD_OFFSET(TA_ADDRESS, Address) + TDI_ADDRESS_LENGTH_UNIX));
    Ta = &((PTRANSPORT_ADDRESS)Info->RemoteAddress)->Address[0];
    ok_eq_long(((PTRANSPORT_ADDRESS)Info->RemoteAddress)->TAAddressCount, 1L);
    ok_eq_uint(Ta->AddressType, TDI_ADDRESS_TYPE_UNIX);
    ok_eq_uint(Ta->AddressLength, PathLength);
    ok(RtlEqualMemory(Ta->Address, Address->Address[0].Address, PathLength), "path %u%s not copied\n", PathLength, InPlace ? " (in place)" : "");
    ok(TciNonZero(Ta->Address + PathLength, TDI_ADDRESS_LENGTH_UNIX - PathLength) == 0,
       "path %u%s: %lu bytes after the path are not zero\n", PathLength, InPlace ? " (in place)" : "",
       TciNonZero(Ta->Address + PathLength, TDI_ADDRESS_LENGTH_UNIX - PathLength));
    ExFreePool(Info);
}

static VOID TciIp(VOID)
{
    TA_IP_ADDRESS Address;
    PTDI_CONNECTION_INFORMATION Info = NULL;
    NTSTATUS Status;

    RtlZeroMemory(&Address, sizeof(Address));
    Address.TAAddressCount = 1;
    Address.Address[0].AddressLength = TDI_ADDRESS_LENGTH_IP;
    Address.Address[0].AddressType = TDI_ADDRESS_TYPE_IP;
    Address.Address[0].Address[0].sin_port = 0x3412;
    Address.Address[0].Address[0].in_addr = 0x0100007f;
    Status = TdiBuildConnectionInfo(&Info, (PTRANSPORT_ADDRESS)&Address);
    ok_eq_hex(Status, STATUS_SUCCESS);
    if (!Info)
        return;
    ok_eq_ulong(Info->RemoteAddressLength, (ULONG)sizeof(TA_IP_ADDRESS));
    ok(RtlEqualMemory(Info->RemoteAddress, &Address, sizeof(Address)), "IPv4 address not copied\n");
    ExFreePool(Info);
}

START_TEST(TdiConnInfo)
{
    TciUnix(0, FALSE);
    TciUnix(1, FALSE);
    TciUnix(52, FALSE);
    TciUnix(TDI_ADDRESS_LENGTH_UNIX, FALSE);
    TciUnix(0, TRUE);
    TciUnix(52, TRUE);
    TciIp();
}
