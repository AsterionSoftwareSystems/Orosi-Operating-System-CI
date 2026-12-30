/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS TCP/IP protocol driver
 * FILE:        transport/tcp/event.c
 * PURPOSE:     Transmission Control Protocol
 * PROGRAMMERS: Cameron Gutman (cameron.gutman@reactos.org)
 */

#include "precomp.h"

#include "lwip/err.h"
#include "lwip/sys.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/api.h"

#include <lwip_glue/lwip_glue.h>

extern NPAGED_LOOKASIDE_LIST TdiBucketLookasideList;

static
VOID
BucketCompletionWorker(PVOID Context)
{
    PTDI_BUCKET Bucket = (PTDI_BUCKET)Context;
    PTCP_COMPLETION_ROUTINE Complete;

    Complete = (PTCP_COMPLETION_ROUTINE)Bucket->Request.RequestNotifyObject;

    Complete(Bucket->Request.RequestContext, Bucket->Status, Bucket->Information);

    DereferenceObject(Bucket->AssociatedEndpoint);

    ExFreeToNPagedLookasideList(&TdiBucketLookasideList, Bucket);
}

VOID
CompleteBucket(PCONNECTION_ENDPOINT Connection, PTDI_BUCKET Bucket, const BOOLEAN Synchronous)
{
    ReferenceObject(Connection);
    Bucket->AssociatedEndpoint = Connection;
    if (Synchronous)
    {
        BucketCompletionWorker(Bucket);
    }
    else
    {
        ChewCreateHighPriority(BucketCompletionWorker, Bucket);
    }
}

VOID
FlushReceiveQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status)
{
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    ASSERT_TCPIP_OBJECT_LOCKED(Connection);

    while (!IsListEmpty(&Connection->ReceiveRequest))
    {
        Entry = RemoveHeadList(&Connection->ReceiveRequest);

        Bucket = CONTAINING_RECORD(Entry, TDI_BUCKET, Entry);

        Bucket->Information = 0;
        Bucket->Status = Status;

        CompleteBucket(Connection, Bucket, FALSE);
    }
}

VOID
FlushSendQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status)
{
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    ASSERT_TCPIP_OBJECT_LOCKED(Connection);

    while (!IsListEmpty(&Connection->SendRequest))
    {
        Entry = RemoveHeadList(&Connection->SendRequest);

        Bucket = CONTAINING_RECORD(Entry, TDI_BUCKET, Entry);

        Bucket->Information = 0;
        Bucket->Status = Status;

        CompleteBucket(Connection, Bucket, FALSE);
    }
}

VOID
FlushShutdownQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status)
{
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    ASSERT_TCPIP_OBJECT_LOCKED(Connection);

    while (!IsListEmpty(&Connection->ShutdownRequest))
    {
        Entry = RemoveHeadList(&Connection->ShutdownRequest);

        Bucket = CONTAINING_RECORD(Entry, TDI_BUCKET, Entry);

        Bucket->Information = 0;
        Bucket->Status = Status;

        CompleteBucket(Connection, Bucket, FALSE);
    }
}

VOID
FlushConnectQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status)
{
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    ASSERT_TCPIP_OBJECT_LOCKED(Connection);

    while (!IsListEmpty(&Connection->ConnectRequest))
    {
        Entry = RemoveHeadList(&Connection->ConnectRequest);
        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Bucket->Status = Status;
        Bucket->Information = 0;

        CompleteBucket(Connection, Bucket, FALSE);
    }
}

VOID
FlushListenQueue(PCONNECTION_ENDPOINT Connection, const NTSTATUS Status)
{
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    ASSERT_TCPIP_OBJECT_LOCKED(Connection);

    while (!IsListEmpty(&Connection->ListenRequest))
    {
        Entry = RemoveHeadList(&Connection->ListenRequest);
        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Bucket->Status = Status;
        Bucket->Information = 0;

        DereferenceObject(Bucket->AssociatedEndpoint);
        CompleteBucket(Connection, Bucket, FALSE);
    }
}

VOID
FlushAllQueues(PCONNECTION_ENDPOINT Connection, NTSTATUS Status)
{
    // flush receive queue
    FlushReceiveQueue(Connection, Status);

    /* We completed the reads successfully but we need to return failure now */
    if (Status == STATUS_SUCCESS)
    {
        Status = STATUS_FILE_CLOSED;
    }

    // flush listen queue
    FlushListenQueue(Connection, Status);

    // flush send queue
    FlushSendQueue(Connection, Status);

    // flush connect queue
    FlushConnectQueue(Connection, Status);

    // flush shutdown queue
    FlushShutdownQueue(Connection, Status);
}

/* A disconnect indication on its way to the client, carried out of the lwIP
   thread. The handler belongs to another driver and is free to call back into
   this one, so it must not be called with a transport lock held: a client such
   as AFD takes its own per-socket lock in the handler, while its ordinary
   paths take that same lock and then call down into the transport, so calling
   it inline inverts the order. Measured: doing so bugchecks 0x133 during boot.

   The address file is referenced for the life of the indication and the
   registration is read again when the worker runs, rather than trusted from
   when it was queued, so a client that closed in between is not called. */
typedef struct _TCP_DISCONNECT_INDICATION
{
    PIO_WORKITEM WorkItem;
    PADDRESS_FILE AddressFile;
    PVOID ClientContext;
    ULONG Flags;
} TCP_DISCONNECT_INDICATION, *PTCP_DISCONNECT_INDICATION;

static
VOID
NTAPI
TCPDisconnectIndicationWorker(
    PDEVICE_OBJECT DeviceObject,
    PVOID Context)
{
    PTCP_DISCONNECT_INDICATION Indication = (PTCP_DISCONNECT_INDICATION)Context;
    PTDI_IND_DISCONNECT Handler = NULL;
    PVOID HandlerContext = NULL;

    UNREFERENCED_PARAMETER(DeviceObject);

    LockObject(Indication->AddressFile);
    if (Indication->AddressFile->RegisteredDisconnectHandler)
    {
        Handler = Indication->AddressFile->DisconnectHandler;
        HandlerContext = Indication->AddressFile->DisconnectHandlerContext;
    }
    UnlockObject(Indication->AddressFile);

    if (Handler != NULL)
    {
        Handler(HandlerContext,
                Indication->ClientContext,
                0, NULL,
                0, NULL,
                Indication->Flags);
    }

    DereferenceObject(Indication->AddressFile);
    IoFreeWorkItem(Indication->WorkItem);
    ExFreePoolWithTag(Indication, DISCONNECT_IND_TAG);
}

/* Hands the client a disconnect indication once this thread is out of the
   transport. Returns nothing because there is nothing the caller can do if it
   does not happen: the connection still goes down, the client just learns of
   it the old way, when a receive fails. That is a degradation under memory
   pressure, not a failure of the disconnect itself.

   Takes over the caller's reference on the address file in every case,
   including the ones where it gives up. */
static
VOID
TCPQueueDisconnectIndication(
    PADDRESS_FILE AddressFile,
    PVOID ClientContext,
    ULONG Flags)
{
    PTCP_DISCONNECT_INDICATION Indication;

    Indication = ExAllocatePoolWithTag(NonPagedPool,
                                       sizeof(*Indication),
                                       DISCONNECT_IND_TAG);
    if (Indication == NULL)
    {
        DereferenceObject(AddressFile);
        return;
    }

    Indication->WorkItem = IoAllocateWorkItem(TCPDeviceObject);
    if (Indication->WorkItem == NULL)
    {
        ExFreePoolWithTag(Indication, DISCONNECT_IND_TAG);
        DereferenceObject(AddressFile);
        return;
    }

    Indication->AddressFile = AddressFile;
    Indication->ClientContext = ClientContext;
    Indication->Flags = Flags;

    IoQueueWorkItem(Indication->WorkItem,
                    TCPDisconnectIndicationWorker,
                    DelayedWorkQueue,
                    Indication);
}

VOID
TCPFinEventHandler(void *arg, const err_t err)
{
   PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)arg, LastConnection;
   NTSTATUS Status = TCPTranslateError(err);
   PADDRESS_FILE IndicateOn = NULL;
   PVOID IndicateContext = NULL;
   ULONG IndicateFlags = 0;

   ASSERT(Connection->SocketContext == NULL);
   ASSERT(Connection->AddressFile);
   ASSERT(err != ERR_OK);

   LockObject(Connection);

   if (err == ERR_RST)
       Status = IsListEmpty(&Connection->ConnectRequest) ? STATUS_CONNECTION_RESET : STATUS_CONNECTION_REFUSED;

   /* Complete all outstanding requests now */
   FlushAllQueues(Connection, Status);

   LockObject(Connection->AddressFile);

   /* Tell the client the connection has gone, whether or not it had a request
      posted for the news to arrive on. A client that keeps a receive buffer
      stops reposting receives once that buffer is full, so without this an
      endpoint whose buffer is full is never told at all. The indication is
      queued here and delivered once this thread is out of the transport. */
   if (Connection->AddressFile->RegisteredDisconnectHandler)
   {
       /* Referenced here and not at the point of queueing, because this
          function drops its own reference on the address file further down,
          and that one can be the last. */
       ReferenceObject(Connection->AddressFile);
       IndicateOn = Connection->AddressFile;
       IndicateContext = Connection->ClientContext;
       IndicateFlags = (err == ERR_RST) ? TDI_DISCONNECT_ABORT
                                        : TDI_DISCONNECT_RELEASE;
   }

   /* Unlink this connection from the address file */
   if (Connection->AddressFile->Connection == Connection)
   {
       Connection->AddressFile->Connection = Connection->Next;
       DereferenceObject(Connection);
   }
   else if (Connection->AddressFile->Listener == Connection)
   {
       Connection->AddressFile->Listener = NULL;
       DereferenceObject(Connection);
   }
   else
   {
       LastConnection = Connection->AddressFile->Connection;
       while (LastConnection->Next != Connection && LastConnection->Next != NULL)
           LastConnection = LastConnection->Next;
       if (LastConnection->Next == Connection)
       {
           LastConnection->Next = Connection->Next;
           DereferenceObject(Connection);
       }
   }

   UnlockObject(Connection->AddressFile);

   /* Remove the address file from this connection */
   DereferenceObject(Connection->AddressFile);
   Connection->AddressFile = NULL;

   UnlockObject(Connection);

   if (IndicateOn != NULL)
       TCPQueueDisconnectIndication(IndicateOn, IndicateContext, IndicateFlags);
}

NTSTATUS
TCPAcceptEventHandler(void *arg, PTCP_PCB newpcb)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)arg;
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;
    PIRP Irp;
    NTSTATUS Status = STATUS_PENDING;

    LockObject(Connection);

    while (!IsListEmpty(&Connection->ListenRequest))
    {
        PIO_STACK_LOCATION IrpSp;
        PWFP_SHIM_IDENTITY OldIdentity;

        Entry = RemoveHeadList(&Connection->ListenRequest);

        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Irp = Bucket->Request.RequestContext;
        IrpSp = IoGetCurrentIrpStackLocation( Irp );

        TI_DbgPrint(DEBUG_TCP,("[IP, TCPAcceptEventHandler] Getting the socket\n"));

        Status = TCPCheckPeerForAccept(newpcb,
                                       (PTDI_REQUEST_KERNEL)&IrpSp->Parameters);

        TI_DbgPrint(DEBUG_TCP,("Socket: Status: %x\n", Status));

        Bucket->Status = Status;
        Bucket->Information = 0;

        if (Status == STATUS_SUCCESS)
        {
            LockObject(Bucket->AssociatedEndpoint);

            /* sanity assert...this should never be in anything else but a CLOSED state */
            ASSERT( ((PTCP_PCB)Bucket->AssociatedEndpoint->SocketContext)->state == CLOSED );

            /*  free socket context created in FileOpenConnection, as we're using a new one */
            LibTCPClose(Bucket->AssociatedEndpoint, TRUE, FALSE);

            /* free previously created socket context (we don't use it, we use newpcb) */
            Bucket->AssociatedEndpoint->SocketContext = newpcb;

            /* The accepted connection belongs to whoever listened. Its endpoint was opened
               ahead of time for this accept, possibly from a system worker, so the identity
               captured at that open says nothing about the application. */
            OldIdentity = Bucket->AssociatedEndpoint->WfpIdentity;
            Bucket->AssociatedEndpoint->WfpIdentity = Connection->WfpIdentity;
            if (Connection->WfpIdentity != NULL)
            {
                WfpShimReferenceIdentity(Connection->WfpIdentity);
            }

            UnlockObject(Bucket->AssociatedEndpoint);

            WfpShimDereferenceIdentity(OldIdentity);

            LibTCPAccept(newpcb, (PTCP_PCB)Connection->SocketContext, Bucket->AssociatedEndpoint);
            LibTCPWfpEstablish(Bucket->AssociatedEndpoint, newpcb, FALSE);
        }

        DereferenceObject(Bucket->AssociatedEndpoint);

        CompleteBucket(Connection, Bucket, FALSE);

        if (Status == STATUS_SUCCESS)
        {
            break;
        }
    }

    if (Status == STATUS_SUCCESS)
    {
        UnlockObject(Connection);
        return STATUS_SUCCESS;
    }

    Status = LibTCPDeferAcceptLocked(Connection, newpcb);
    UnlockObject(Connection);
    return Status;
}

VOID
TCPSendEventHandler(void *arg, const u16_t space)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)arg;
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;
    PIRP Irp;
    NTSTATUS Status;
    PMDL Mdl;
    ULONG BytesSent;

    ReferenceObject(Connection);
    LockObject(Connection);

    while (!IsListEmpty(&Connection->SendRequest))
    {
        UINT SendLen = 0;
        PVOID SendBuffer = 0;

        Entry = RemoveHeadList(&Connection->SendRequest);

        UnlockObject(Connection);

        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Irp = Bucket->Request.RequestContext;
        Mdl = Irp->MdlAddress;

        TI_DbgPrint(DEBUG_TCP,
                    ("Getting the user buffer from %x\n", Mdl));

        NdisQueryBuffer( Mdl, &SendBuffer, &SendLen );

        TI_DbgPrint(DEBUG_TCP,
                    ("Writing %d bytes to %x\n", SendLen, SendBuffer));

        TI_DbgPrint(DEBUG_TCP, ("Connection: %x\n", Connection));
        TI_DbgPrint
        (DEBUG_TCP,
         ("Connection->SocketContext: %x\n",
          Connection->SocketContext));

        Status = TCPTranslateError(LibTCPSend(Connection,
                                              SendBuffer,
                                              SendLen, &BytesSent,
                                              ((PTDI_REQUEST_KERNEL_SEND)&IoGetCurrentIrpStackLocation(Irp)->Parameters)->SendFlags,
                                              TRUE));

        TI_DbgPrint(DEBUG_TCP,("TCP Bytes: %d\n", BytesSent));

        if( Status == STATUS_PENDING )
        {
            LockObject(Connection);
            InsertHeadList(&Connection->SendRequest, &Bucket->Entry);
            break;
        }
        else
        {
            TI_DbgPrint(DEBUG_TCP,
                        ("Completing Send request: %x %x\n",
                         Bucket->Request, Status));

            Bucket->Status = Status;
            Bucket->Information = (Bucket->Status == STATUS_SUCCESS) ? BytesSent : 0;

            CompleteBucket(Connection, Bucket, FALSE);
        }

        LockObject(Connection);
    }

    //  If we completed all outstanding send requests then finish all pending shutdown requests,
    //  cancel the timer and dereference the connection
    if (IsListEmpty(&Connection->SendRequest))
    {
        FlushShutdownQueue(Connection, STATUS_SUCCESS);

        if (KeCancelTimer(&Connection->DisconnectTimer))
        {
            DereferenceObject(Connection);
        }
    }

    UnlockObject(Connection);

    DereferenceObject(Connection);
}

VOID
TCPRecvEventHandler(void *arg)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)arg;
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;
    PIRP Irp;
    PMDL Mdl;
    UINT Received;
    NTSTATUS Status;

    LockObject(Connection);

    while(!IsListEmpty(&Connection->ReceiveRequest))
    {
        Entry = RemoveHeadList(&Connection->ReceiveRequest);
        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Irp = Bucket->Request.RequestContext;
        Mdl = Irp->MdlAddress;

        Status = LibTCPGetDataFromConnectionQueue(Connection, Mdl, &Received, TRUE);
        if (Status == STATUS_PENDING)
        {
            InsertHeadList(&Connection->ReceiveRequest, &Bucket->Entry);
            break;
        }

        Bucket->Status = Status;
        Bucket->Information = Received;

        CompleteBucket(Connection, Bucket, FALSE);
    }
    UnlockObject(Connection);
}

VOID
TCPConnectEventHandler(void *arg, const err_t err)
{
    PCONNECTION_ENDPOINT Connection = (PCONNECTION_ENDPOINT)arg;
    PTDI_BUCKET Bucket;
    PLIST_ENTRY Entry;

    LockObject(Connection);

    while (!IsListEmpty(&Connection->ConnectRequest))
    {
        Entry = RemoveHeadList(&Connection->ConnectRequest);

        Bucket = CONTAINING_RECORD( Entry, TDI_BUCKET, Entry );

        Bucket->Status = TCPTranslateError(err);
        Bucket->Information = 0;

        CompleteBucket(Connection, Bucket, FALSE);
    }

    UnlockObject(Connection);
}
