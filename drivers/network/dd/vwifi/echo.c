/*
 * PROJECT:     LiberNT Virtual Native 802.11 (dot11) Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Echo peer: answers ARP and ICMP echo for one address with QoS FromDS frames
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "vwifi.h"
#include <debug.h>

#define VWIFI_80211_HDR     24
#define VWIFI_QOS_LEN       2
#define VWIFI_SNAP_LEN      8
#define VWIFI_ETHER_IP      0x0800
#define VWIFI_ETHER_ARP     0x0806

static const UCHAR VWifiPeerIp[4] = {192, 0, 2, 1};
static const UCHAR VWifiPeerMac[6] = {0x02, 0x52, 0x4F, 0x50, 0x45, 0x31};

static USHORT
VWifiChecksum(const UCHAR *Data, ULONG Length)
{
    ULONG Sum = 0;

    while (Length > 1)
    {
        Sum += (ULONG)((Data[0] << 8) | Data[1]);
        Data += 2;
        Length -= 2;
    }
    if (Length)
        Sum += (ULONG)(Data[0] << 8);
    while (Sum >> 16)
        Sum = (Sum & 0xFFFF) + (Sum >> 16);
    return (USHORT)~Sum;
}

static PNET_BUFFER_LIST
VWifiBuildReply(
    IN PVWIFI_ADAPTER Adapter,
    IN const UCHAR *StaMac,
    IN const UCHAR *Bssid,
    IN USHORT EtherType,
    IN const UCHAR *Payload,
    IN ULONG PayloadLength)
{
    ULONG Length = VWIFI_80211_HDR + VWIFI_QOS_LEN + VWIFI_SNAP_LEN + PayloadLength;
    PUCHAR Frame;
    PMDL Mdl;
    PNET_BUFFER_LIST Nbl;
    PUCHAR Snap;

    Frame = VWifiAllocate(Length);
    if (Frame == NULL)
        return NULL;
    RtlZeroMemory(Frame, Length);
    Frame[0] = 0x88;
    Frame[1] = 0x02;
    RtlCopyMemory(Frame + 4, StaMac, 6);
    RtlCopyMemory(Frame + 10, Bssid, 6);
    RtlCopyMemory(Frame + 16, VWifiPeerMac, 6);
    Snap = Frame + VWIFI_80211_HDR + VWIFI_QOS_LEN;
    Snap[0] = 0xAA; Snap[1] = 0xAA; Snap[2] = 0x03;
    Snap[6] = (UCHAR)(EtherType >> 8);
    Snap[7] = (UCHAR)EtherType;
    RtlCopyMemory(Snap + VWIFI_SNAP_LEN, Payload, PayloadLength);

    Mdl = NdisAllocateMdl(Adapter->MiniportAdapterHandle, Frame, Length);
    if (Mdl == NULL)
    {
        VWifiFree(Frame);
        return NULL;
    }
    Nbl = NdisAllocateNetBufferAndNetBufferList(Adapter->RxNblPool, 0, 0, Mdl, 0, Length);
    if (Nbl == NULL)
    {
        NdisFreeMdl(Mdl);
        VWifiFree(Frame);
        return NULL;
    }
    Nbl->SourceHandle = Adapter->MiniportAdapterHandle;
    Nbl->MiniportReserved[0] = Frame;
    Nbl->MiniportReserved[1] = Mdl;
    return Nbl;
}

PNET_BUFFER_LIST
VWifiEchoPeerReply(
    IN PVWIFI_ADAPTER Adapter,
    IN const UCHAR *Frame,
    IN ULONG Length)
{
    const UCHAR *Snap, *Payload;
    ULONG PayloadLength;
    USHORT EtherType;

    if (Adapter->RxNblPool == NULL || Length < VWIFI_80211_HDR + VWIFI_SNAP_LEN)
        return NULL;
    if ((Frame[0] & 0x0C) != 0x08 || (Frame[0] & 0x80) != 0 || (Frame[1] & 0x03) != 0x01)
        return NULL;

    Snap = Frame + VWIFI_80211_HDR;
    Payload = Snap + VWIFI_SNAP_LEN;
    PayloadLength = Length - VWIFI_80211_HDR - VWIFI_SNAP_LEN;
    EtherType = (USHORT)((Snap[6] << 8) | Snap[7]);

    if (EtherType == VWIFI_ETHER_ARP && PayloadLength >= 28)
    {
        UCHAR Reply[28];

        if (Payload[7] != 1 || RtlCompareMemory(Payload + 24, VWifiPeerIp, 4) != 4)
            return NULL;
        RtlCopyMemory(Reply, Payload, 8);
        Reply[7] = 2;
        RtlCopyMemory(Reply + 8, VWifiPeerMac, 6);
        RtlCopyMemory(Reply + 14, VWifiPeerIp, 4);
        RtlCopyMemory(Reply + 18, Payload + 8, 6);
        RtlCopyMemory(Reply + 24, Payload + 14, 4);
        return VWifiBuildReply(Adapter, Frame + 10, Frame + 4, VWIFI_ETHER_ARP, Reply, sizeof(Reply));
    }

    if (EtherType == VWIFI_ETHER_IP && PayloadLength >= 28)
    {
        ULONG Ihl = (Payload[0] & 0x0F) * 4;
        ULONG Total = (ULONG)((Payload[2] << 8) | Payload[3]);
        PUCHAR Reply;
        PNET_BUFFER_LIST Nbl;
        USHORT Sum;

        if (Payload[9] != 1 || Ihl < 20 || Total > PayloadLength || Total < Ihl + 8 ||
            (Payload[6] & 0x3F) != 0 || Payload[7] != 0 ||
            RtlCompareMemory(Payload + 16, VWifiPeerIp, 4) != 4 || Payload[Ihl] != 8)
            return NULL;
        Reply = VWifiAllocate(Total);
        if (Reply == NULL)
            return NULL;
        RtlCopyMemory(Reply, Payload, Total);
        RtlCopyMemory(Reply + 12, VWifiPeerIp, 4);
        RtlCopyMemory(Reply + 16, Payload + 12, 4);
        Reply[8] = 64;
        Reply[10] = Reply[11] = 0;
        Sum = VWifiChecksum(Reply, Ihl);
        Reply[10] = (UCHAR)(Sum >> 8); Reply[11] = (UCHAR)Sum;
        Reply[Ihl] = 0;
        Reply[Ihl + 2] = Reply[Ihl + 3] = 0;
        Sum = VWifiChecksum(Reply + Ihl, Total - Ihl);
        Reply[Ihl + 2] = (UCHAR)(Sum >> 8); Reply[Ihl + 3] = (UCHAR)Sum;
        Nbl = VWifiBuildReply(Adapter, Frame + 10, Frame + 4, VWIFI_ETHER_IP, Reply, Total);
        VWifiFree(Reply);
        return Nbl;
    }
    return NULL;
}
