/*
 * PROJECT:     LiberNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The transport-layer NPI, between the socket layer and the transports
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * The identities, the dispatch shapes and the call behaviour are those of Windows 11 26100, from
 * a measurement of that build. Both ends of this interface are built from this tree, so nothing
 * here has to match Windows byte for byte; where the measurement does not reach, the field is
 * marked "not measured" and is this tree's own choice.
 */

#ifndef _TLNPI_H_
#define _TLNPI_H_

#include <netioddk.h>

/* The NPI every transport-layer provider and client attaches on. Each module keeps its own copy:
 * an NPIID is a GUID and there is no shared definition to export. */
#define NPI_TRANSPORT_LAYER_ID_INIT \
    { 0x2227e804, 0x8d8b, 0x11d4, { 0xab, 0xad, 0x00, 0x90, 0x27, 0x71, 0x9e, 0x09 } }

/* One provider module per transport, not per address family: the family travels in the
 * endpoint-creation request and both families are handled inside the provider. */
#define TL_MODULEID_TCP { sizeof(NPI_MODULEID), MIT_GUID, \
    { { 0xeb004a03, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } } } }
#define TL_MODULEID_UDP { sizeof(NPI_MODULEID), MIT_GUID, \
    { { 0xeb004a02, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } } } }
#define TL_MODULEID_RAW { sizeof(NPI_MODULEID), MIT_GUID, \
    { { 0xeb004a07, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } } } }

/* NpiSpecificCharacteristics of a provider, first 16 bytes measured. */
#define TL_TRANSPORT_STREAM   1
#define TL_TRANSPORT_DATAGRAM 2
#define TL_TRANSPORT_RAW      3

typedef struct _TL_PROVIDER_CHARACTERISTICS
{
    USHORT Version;
    USHORT TransportKind;
    ULONG Reserved;
    ULONG Protocol;
    ULONG Reserved2;
} TL_PROVIDER_CHARACTERISTICS, *PTL_PROVIDER_CHARACTERISTICS;

/* Every request completion takes the request's context, the status, and for the slots that make
 * an object the new provider handle and its per-object dispatch table. */
typedef VOID (NTAPI *PTL_REQUEST_COMPLETE)(
    _In_ PVOID RequestContext,
    _In_ NTSTATUS Status,
    _In_opt_ PVOID ResultHandle,
    _In_opt_ CONST VOID *ResultDispatch);

/* The header every request starts with. */
typedef struct _TL_REQUEST
{
    PTL_REQUEST_COMPLETE RequestComplete;
    PVOID RequestContext;
    ULONG Flags;
    ULONG Reserved;
} TL_REQUEST, *PTL_REQUEST;

#define TL_REQUEST_FLAG_DEFAULT 0x80000000

typedef struct _TL_ENDPOINT_REQUEST
{
    TL_REQUEST Header;
    USHORT AddressFamily;
    USHORT SocketType;
    ULONG Protocol;
    PVOID ClientEndpointContext;
    PEPROCESS OwningProcess;
    PETHREAD OwningThread;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
} TL_ENDPOINT_REQUEST, *PTL_ENDPOINT_REQUEST;

/* Slots 3, 4 and 5 take the endpoint they are built from. */
typedef struct _TL_FROM_ENDPOINT_REQUEST
{
    TL_REQUEST Header;
    PVOID Endpoint;
    PVOID ClientObjectContext;    /* not measured: the context of the object being made */
    CONST VOID *ClientDispatch;   /* not measured: its event dispatch table */
} TL_FROM_ENDPOINT_REQUEST, *PTL_FROM_ENDPOINT_REQUEST;

/* The internal control level, through which bind and the local address travel. */
#define TL_CONTROL_LEVEL_INTERNAL 0xFFFD
#define TL_CONTROL_OPTION_ADDRESS 8      /* bind with a sockaddr in, read it back out */
#define TL_CONTROL_OPTION_CONNECTION 0x3C /* on a connection, during shutdown and close */

typedef struct _TL_CONTROL_REQUEST
{
    PTL_REQUEST_COMPLETE RequestComplete;
    PVOID RequestContext;
    ULONG Flags;
    ULONG Level;
    ULONG Option;
    ULONG Reserved;
    PVOID InputBuffer;
    ULONG InputLength;
    ULONG Reserved2;
    PVOID OutputBuffer;           /* not measured */
    ULONG OutputLength;           /* not measured */
    ULONG BytesReturned;          /* not measured */
} TL_CONTROL_REQUEST, *PTL_CONTROL_REQUEST;

/* An indicated datagram. The provider owns the memory and the client owns the indication until it
 * gives the list back through ReleaseIndicationList. Layout not measured. */
typedef struct _TL_MESSAGE_INDICATION
{
    struct _TL_MESSAGE_INDICATION *Next;
    PVOID Data;
    ULONG DataLength;
    ULONG Flags;
    PVOID RemoteAddress;
    ULONG RemoteAddressLength;
    ULONG ControlLength;
    PVOID Control;
    PVOID ProviderContext;
} TL_MESSAGE_INDICATION, *PTL_MESSAGE_INDICATION;

/* A datagram send. Layout not measured. */
typedef struct _TL_SEND_MESSAGES_REQUEST
{
    TL_REQUEST Header;
    PVOID RemoteAddress;
    ULONG RemoteAddressLength;
    ULONG BufferCount;
    PVOID Buffer;
    ULONG BufferLength;
    ULONG BytesSent;
} TL_SEND_MESSAGES_REQUEST, *PTL_SEND_MESSAGES_REQUEST;

/* Both kinds of indication go back through the same provider slot, so the list is untyped here:
 * a datagram client passes a TL_MESSAGE_INDICATION list, a stream client a TL_DATA_INDICATION one. */
typedef struct _TL_RELEASE_INDICATION_REQUEST
{
    TL_REQUEST Header;
    PVOID IndicationList;
} TL_RELEASE_INDICATION_REQUEST, *PTL_RELEASE_INDICATION_REQUEST;

/* The provider dispatch handed to a client at attach: nine slots, no version header. Slot 8 is
 * NULL on the transports that have no connect-and-send, so a client checks it before calling. */
typedef NTSTATUS (NTAPI *PTL_PROVIDER_SLOT)(_In_ PVOID BindingHandle, _Inout_ PVOID Request);
typedef NTSTATUS (NTAPI *PTL_ENDPOINT_SLOT)(_In_ PVOID EndpointHandle, _Inout_ PVOID Request);

typedef struct _TL_PROVIDER_DISPATCH
{
    PTL_PROVIDER_SLOT IoControl;
    PTL_PROVIDER_SLOT QueryDispatch;
    PTL_PROVIDER_SLOT Endpoint;
    PTL_PROVIDER_SLOT Message;
    PTL_PROVIDER_SLOT Listen;
    PTL_PROVIDER_SLOT Connect;
    PTL_PROVIDER_SLOT ReleaseIndicationList;
    PTL_PROVIDER_SLOT Cancel;
    PTL_PROVIDER_SLOT ConnectAndSend;
} TL_PROVIDER_DISPATCH, *PTL_PROVIDER_DISPATCH;

typedef struct _TL_ENDPOINT_DISPATCH
{
    PTL_ENDPOINT_SLOT Close;
    PTL_ENDPOINT_SLOT IoControlEndpoint;
    PTL_ENDPOINT_SLOT QueryDispatchEndpoint;
} TL_ENDPOINT_DISPATCH, *PTL_ENDPOINT_DISPATCH;

typedef struct _TL_MESSAGE_DISPATCH
{
    TL_ENDPOINT_DISPATCH Endpoint;
    PTL_ENDPOINT_SLOT SendMessages;
} TL_MESSAGE_DISPATCH, *PTL_MESSAGE_DISPATCH;

typedef struct _TL_LISTENER_DISPATCH
{
    TL_ENDPOINT_DISPATCH Endpoint;
    PTL_ENDPOINT_SLOT ResumeConnection;
} TL_LISTENER_DISPATCH, *PTL_LISTENER_DISPATCH;

typedef struct _TL_CONNECTION_DISPATCH
{
    TL_ENDPOINT_DISPATCH Endpoint;
    PTL_ENDPOINT_SLOT Send;
    PTL_ENDPOINT_SLOT Receive;
    PTL_ENDPOINT_SLOT Disconnect;
} TL_CONNECTION_DISPATCH, *PTL_CONNECTION_DISPATCH;

/* What a client passes in. The provider-level table has one slot, which afd leaves empty. */
typedef VOID (NTAPI *PTL_CLIENT_EVENT_NOTIFY)(_In_opt_ PVOID ClientContext, _In_ ULONG EventType);
typedef VOID (NTAPI *PTL_CLIENT_ERROR)(_In_opt_ PVOID ClientObjectContext, _In_ NTSTATUS Status);
typedef NTSTATUS (NTAPI *PTL_CLIENT_RECEIVE_MESSAGES)(
    _In_opt_ PVOID ClientObjectContext,
    _In_ PTL_MESSAGE_INDICATION IndicationList,
    _In_ ULONG MessageCount);

typedef struct _TL_CLIENT_DISPATCH
{
    PTL_CLIENT_EVENT_NOTIFY EventNotify;
} TL_CLIENT_DISPATCH, *PTL_CLIENT_DISPATCH;

typedef struct _TL_CLIENT_MESSAGE_DISPATCH
{
    PTL_CLIENT_ERROR Error;
    PTL_CLIENT_RECEIVE_MESSAGES ReceiveMessages;
} TL_CLIENT_MESSAGE_DISPATCH, *PTL_CLIENT_MESSAGE_DISPATCH;

/* ------------------------------------------------------------------------- stream path ---- */

/* A listen request is the endpoint-derived request with this flag; a connect uses the default. */
#define TL_REQUEST_FLAG_LISTEN 0x80000001

/* The third argument of the Connect slot: the remote address and how long to wait for it. */
typedef struct _TL_CONNECT_ADDRESS
{
    CONST VOID *RemoteAddress;    /* a plain sockaddr, as the measured connect passes */
    ULONG RemoteAddressLength;
    ULONG Reserved;
    LONGLONG Timeout;             /* -1 for no timeout */
} TL_CONNECT_ADDRESS, *PTL_CONNECT_ADDRESS;

/* The Connect slot takes three arguments, unlike every other provider slot. The table itself is
 * nine pointers, so a provider that does not connect puts the shared default in that slot. */
typedef NTSTATUS (NTAPI *PTL_PROVIDER_CONNECT_SLOT)(_In_ PVOID BindingHandle,
                                                    _Inout_ PVOID Request,
                                                    _In_ PTL_CONNECT_ADDRESS Address);

/* A send on a connection. The measured request carries two completion routines, and the one that
 * ran was the batched one. The buffer is a chain in the measured request; this tree passes one
 * buffer until the chain is measured (P3.9 has it for datagrams only). */
typedef struct _TL_SEND_REQUEST
{
    TL_REQUEST Header;                   /* RequestComplete is the per-send completion */
    PTL_REQUEST_COMPLETE BatchComplete;  /* the batched completion, which the provider calls */
    PVOID BatchContext;
    PVOID Buffer;                        /* not measured: one buffer, not a chain */
    ULONG BufferLength;
    ULONG BytesSent;
} TL_SEND_REQUEST, *PTL_SEND_REQUEST;

/* Graceful shutdown of the sending half. Both fields are negative relative times in the
 * measurement; the second is the linger the client asked for. */
typedef struct _TL_DISCONNECT_REQUEST
{
    TL_REQUEST Header;
    LONGLONG Timeout;
    LONGLONG Linger;
} TL_DISCONNECT_REQUEST, *PTL_DISCONNECT_REQUEST;

/* What the provider indicates on a connection. Layout not measured: this tree's own choice, with
 * the same ownership rule as a datagram indication, which was measured. */
typedef struct _TL_DATA_INDICATION
{
    struct _TL_DATA_INDICATION *Next;
    PVOID Data;
    ULONG DataLength;
    ULONG Flags;
    PVOID ProviderContext;
} TL_DATA_INDICATION, *PTL_DATA_INDICATION;

/* What the provider indicates to a listener: the new connection, already made, with its own
 * dispatch, so the client does not call the provider to accept it. The remote address follows the
 * measurement (a plain sockaddr of 16 bytes for IPv4); the rest is this tree's own choice. */
typedef struct _TL_CONNECT_INDICATION
{
    PVOID Connection;
    CONST struct _TL_CONNECTION_DISPATCH *Dispatch;
    CONST VOID *RemoteAddress;
    ULONG RemoteAddressLength;
    ULONG Flags;
    PVOID ClientObjectContext;    /* the client fills this in for the new connection */
    CONST VOID *ClientDispatch;   /* and its event table, before it accepts */
} TL_CONNECT_INDICATION, *PTL_CONNECT_INDICATION;

typedef VOID (NTAPI *PTL_CLIENT_DISCONNECT)(_In_opt_ PVOID ClientObjectContext,
                                            _In_ ULONG Flags);
typedef NTSTATUS (NTAPI *PTL_CLIENT_RECEIVE)(_In_opt_ PVOID ClientObjectContext,
                                             _In_ PTL_DATA_INDICATION IndicationList,
                                             _In_ ULONG Flags);
typedef VOID (NTAPI *PTL_CLIENT_SEND_BACKLOG)(_In_opt_ PVOID ClientObjectContext,
                                              _In_ ULONG IdealSendBacklog);
typedef NTSTATUS (NTAPI *PTL_CLIENT_CONNECT)(_In_opt_ PVOID ClientObjectContext,
                                             _Inout_ PTL_CONNECT_INDICATION Indication);
typedef NTSTATUS (NTAPI *PTL_CLIENT_INSPECT)(_In_opt_ PVOID ClientObjectContext,
                                             _Inout_ PTL_CONNECT_INDICATION Indication);
typedef VOID (NTAPI *PTL_CLIENT_ABORT)(_In_opt_ PVOID ClientObjectContext,
                                       _In_ PVOID Connection);

typedef struct _TL_CLIENT_CONNECTION_DISPATCH
{
    PTL_CLIENT_ERROR Error;
    PTL_CLIENT_DISCONNECT Disconnect;
    PTL_CLIENT_RECEIVE Receive;
    PTL_CLIENT_SEND_BACKLOG SendBacklog;
} TL_CLIENT_CONNECTION_DISPATCH, *PTL_CLIENT_CONNECTION_DISPATCH;

typedef struct _TL_CLIENT_LISTEN_DISPATCH
{
    PTL_CLIENT_ERROR Error;
    PTL_CLIENT_CONNECT Connect;
    PTL_CLIENT_INSPECT Inspect;
    PTL_CLIENT_ABORT Abort;
} TL_CLIENT_LISTEN_DISPATCH, *PTL_CLIENT_LISTEN_DISPATCH;

/* Every provider entry point runs its body on an expanded kernel stack of this size, because the
 * client's completion routines run nested inside that call. */
#define TL_PROVIDER_STACK_SIZE 0x4800

#endif /* _TLNPI_H_ */
