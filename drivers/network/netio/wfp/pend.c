/*
 * PROJECT:     LiberNT NetIO driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WFP pended classifications and pended operations
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * The state of every pended context lives in the wfp-pend Rust crate (pend-rs), which is called
 * with WfpPendLock held and never touches anything but the table. This file owns the table
 * memory, the lock, the waiter events and the Fwps* exports.
 *
 * Waiter protocol: the engine side that applies a verdict attaches a waiter (a
 * WFP_SHIM_PEND_WAITER: an event to signal, or a notification routine for the asynchronous
 * outbound connect; none for the inbound SYN path, which polls on retransmission). Completion and
 * cancellation get the waiter from the crate and signal or notify it while still holding
 * WfpPendLock; the waiter reads the outcome and detaches under the same lock, so it cannot go
 * away between the two.
 */

#include "wfp.h"

#define NDEBUG
#include <reactos/debug.h>

#define WFP_PEND_CAPACITY 1024

/* The wfp-pend crate (pend-rs/src/lib.rs) */
SIZE_T __cdecl wfp_pend_table_bytes(UINT32 Capacity);
VOID __cdecl wfp_pend_init(PUCHAR Table, UINT32 Capacity);
UINT64 __cdecl wfp_pend_acquire(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Lifetime);
INT32 __cdecl wfp_pend_classify(PUCHAR Table, UINT64 Handle, UINT64 Now, UINT64 Timeout);
UINT64 __cdecl wfp_pend_operation(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Timeout, UINT64 Lifetime);
INT32 __cdecl wfp_pend_operation_again(PUCHAR Table, UINT64 Handle);
INT32 __cdecl wfp_pend_attach_waiter(PUCHAR Table, UINT64 Handle, ULONG_PTR Waiter);
INT32 __cdecl wfp_pend_complete(PUCHAR Table, UINT64 Handle, UCHAR Kind, UINT32 Action, UINT32 Rights, UINT64 Now, ULONG_PTR *Waiter);
INT32 __cdecl wfp_pend_release(PUCHAR Table, UINT64 Handle);
INT32 __cdecl wfp_pend_result(PUCHAR Table, UINT64 Handle, UINT64 Now, UINT32 *Action, UINT32 *Rights, UCHAR *Reason);
INT32 __cdecl wfp_pend_origin(PUCHAR Table, UINT64 Handle, UINT64 *FilterId, UINT32 *CalloutId);
INT32 __cdecl wfp_pend_detach_waiter(PUCHAR Table, UINT64 Handle);
INT32 __cdecl wfp_pend_seal(PUCHAR Table, UINT64 Handle);
INT32 __cdecl wfp_pend_resume(PUCHAR Table, UINT64 Handle, UINT64 *Data, UINT32 Words, UCHAR Store);
UINT32 __cdecl wfp_pend_cancel(PUCHAR Table, UINT32 Selector, UINT64 Id, ULONG_PTR *Waiters, UINT32 Max);
UINT64 __cdecl wfp_pend_find(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Lifetime);
UINT32 __cdecl wfp_pend_layer(PUCHAR Table, UINT64 Handle);
UINT32 __cdecl wfp_pend_used(PUCHAR Table);
UINT32 __cdecl wfp_pend_compact(UINT64 Handle);
UINT64 __cdecl wfp_pend_expand(PUCHAR Table, UINT32 Compact);

#ifdef WFP_PEND_NO_RUST
/* Built without the Rust part (a diagnostic build, or an architecture the crate does not support):
   the table is never created, so every Fwps* pend call fails or is a no-op. These stand-ins only
   satisfy the linker and are never reached. */
SIZE_T __cdecl wfp_pend_table_bytes(UINT32 Capacity) { UNREFERENCED_PARAMETER(Capacity); return 0; }
VOID __cdecl wfp_pend_init(PUCHAR Table, UINT32 Capacity) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Capacity); }
UINT64 __cdecl wfp_pend_acquire(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Lifetime) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Key); UNREFERENCED_PARAMETER(Now); UNREFERENCED_PARAMETER(Lifetime); return 0; }
INT32 __cdecl wfp_pend_classify(PUCHAR Table, UINT64 Handle, UINT64 Now, UINT64 Timeout) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(Now); UNREFERENCED_PARAMETER(Timeout); return STATUS_NOT_SUPPORTED; }
UINT64 __cdecl wfp_pend_operation(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Timeout, UINT64 Lifetime) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Key); UNREFERENCED_PARAMETER(Now); UNREFERENCED_PARAMETER(Timeout); UNREFERENCED_PARAMETER(Lifetime); return 0; }
INT32 __cdecl wfp_pend_operation_again(PUCHAR Table, UINT64 Handle) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_attach_waiter(PUCHAR Table, UINT64 Handle, ULONG_PTR Waiter) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(Waiter); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_complete(PUCHAR Table, UINT64 Handle, UCHAR Kind, UINT32 Action, UINT32 Rights, UINT64 Now, ULONG_PTR *Waiter) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(Kind); UNREFERENCED_PARAMETER(Action); UNREFERENCED_PARAMETER(Rights); UNREFERENCED_PARAMETER(Now); if (Waiter) *Waiter = 0; return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_release(PUCHAR Table, UINT64 Handle) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_result(PUCHAR Table, UINT64 Handle, UINT64 Now, UINT32 *Action, UINT32 *Rights, UCHAR *Reason) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(Now); UNREFERENCED_PARAMETER(Action); UNREFERENCED_PARAMETER(Rights); UNREFERENCED_PARAMETER(Reason); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_origin(PUCHAR Table, UINT64 Handle, UINT64 *FilterId, UINT32 *CalloutId) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(FilterId); UNREFERENCED_PARAMETER(CalloutId); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_detach_waiter(PUCHAR Table, UINT64 Handle) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_seal(PUCHAR Table, UINT64 Handle) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); return STATUS_NOT_SUPPORTED; }
INT32 __cdecl wfp_pend_resume(PUCHAR Table, UINT64 Handle, UINT64 *Data, UINT32 Words, UCHAR Store) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); UNREFERENCED_PARAMETER(Data); UNREFERENCED_PARAMETER(Words); UNREFERENCED_PARAMETER(Store); return STATUS_NOT_SUPPORTED; }
UINT32 __cdecl wfp_pend_cancel(PUCHAR Table, UINT32 Selector, UINT64 Id, ULONG_PTR *Waiters, UINT32 Max) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Selector); UNREFERENCED_PARAMETER(Id); UNREFERENCED_PARAMETER(Waiters); UNREFERENCED_PARAMETER(Max); return 0; }
UINT64 __cdecl wfp_pend_find(PUCHAR Table, const WFP_PEND_KEY *Key, UINT64 Now, UINT64 Lifetime) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Key); UNREFERENCED_PARAMETER(Now); UNREFERENCED_PARAMETER(Lifetime); return 0; }
UINT32 __cdecl wfp_pend_layer(PUCHAR Table, UINT64 Handle) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Handle); return 0xFFFF; }
UINT32 __cdecl wfp_pend_used(PUCHAR Table) { UNREFERENCED_PARAMETER(Table); return 0; }
UINT32 __cdecl wfp_pend_compact(UINT64 Handle) { UNREFERENCED_PARAMETER(Handle); return 0; }
UINT64 __cdecl wfp_pend_expand(PUCHAR Table, UINT32 Compact) { UNREFERENCED_PARAMETER(Table); UNREFERENCED_PARAMETER(Compact); return 0; }
#endif

#define WFP_PEND_CANCEL_BY_ENDPOINT 1
#define WFP_PEND_CANCEL_BY_CALLOUT  2

/* i386 completion contexts carry 11 bits of slot (wfp_pend_compact) */
C_ASSERT(WFP_PEND_CAPACITY <= 2046);

static PUCHAR WfpPendTable;
/* WFP_CONNECT_REDIRECT of the connect redirect classifies running now, under WfpPendLock */
static LIST_ENTRY WfpRedirectList = { &WfpRedirectList, &WfpRedirectList };
static KSPIN_LOCK WfpPendLock;

/* Deadline for a pended context, in 100 ns units; 0 = none. Windows behaviour is still to be
   measured; until then no context ends on time alone: an operation ends when its endpoint closes,
   a classify also when its callout is unregistered. */
static UINT64 WfpPendTimeout;

/* How long a completed inbound verdict waits for the peer's SYN retransmission, in 100 ns units.
   A retransmission later than this is classified again (and may pend again). A verdict completed
   just after one retransmission must last until the next. With Linux defaults the gaps double
   from 1 s, and the one between the fifth and sixth retransmission is 32 s; 40 s covers it. */
#define WFP_PEND_RESULT_LIFETIME (40ULL * 10000000ULL)

/* Called by the crate's panic handler; unreachable in a build that passed the FORBID_PANIC gate */
DECLSPEC_NORETURN
VOID
__cdecl
WfpPendFatalStop(
    _In_reads_bytes_opt_(FileLength) const UCHAR *File,
    _In_ SIZE_T FileLength,
    _In_ ULONG Line)
{
    KeBugCheckEx(0x4C524D00, 0x10, (ULONG_PTR)File, (ULONG_PTR)FileLength, Line);
}

static
UINT64
WfpPendNow(VOID)
{
    return KeQueryInterruptTime();
}

NTSTATUS
WfpPendInitialize(VOID)
{
    SIZE_T Bytes = wfp_pend_table_bytes(WFP_PEND_CAPACITY);
    PUCHAR Table;

    KeInitializeSpinLock(&WfpPendLock);
#ifdef WFP_PEND_NO_RUST
    UNREFERENCED_PARAMETER(Bytes);
    UNREFERENCED_PARAMETER(Table);
    return STATUS_NOT_SUPPORTED;
#endif
    Table = ExAllocatePoolWithTag(NonPagedPoolNx, Bytes, WFP_TAG);
    if (Table == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Table, Bytes);
    wfp_pend_init(Table, WFP_PEND_CAPACITY);
    WfpPendTable = Table;
    return STATUS_SUCCESS;
}

static
BOOLEAN
WfpPendLayerCanPend(
    _In_ UINT32 LayerId)
{
    /* The layers whose caller in tcpip can wait for (outbound connect) or absorb and
       reauthorize on retransmission (inbound SYN) a pended verdict */
    return LayerId == FWPS_LAYER_ALE_AUTH_CONNECT_V4 ||
           LayerId == FWPS_LAYER_ALE_AUTH_RECV_ACCEPT_V4 ||
           LayerId == FWPS_LAYER_ALE_CONNECT_REDIRECT_V4 ||
           LayerId == FWPS_LAYER_ALE_BIND_REDIRECT_V4;
}

static
PWFP_CLASSIFY_CONTEXT
WfpPendContext(
    _In_opt_ PVOID ClassifyContext)
{
    PWFP_CLASSIFY_CONTEXT Context = ClassifyContext;

    if (Context == NULL || Context->Magic != WFP_CLASSIFY_CONTEXT_MAGIC)
    {
        return NULL;
    }
    return Context;
}

static
VOID
WfpPendKeyFromContext(
    _In_ const WFP_CLASSIFY_CONTEXT *Context,
    _Out_ PWFP_PEND_KEY Key)
{
    *Key = Context->Key;
    Key->Flags = Context->CanPend ? WFP_PEND_KEY_CAN_PEND : 0;
    Key->Reserved = 0;
}

static
VOID
WfpPendSignal(
    _In_ ULONG_PTR Waiter)
{
    PWFP_SHIM_PEND_WAITER Entry = (PWFP_SHIM_PEND_WAITER)Waiter;

    /* WfpPendLock is held: the waiter cannot have detached */
    if (Entry == NULL)
    {
        return;
    }
    if (Entry->Notify != NULL)
    {
        Entry->Notify(Entry->Context);
    }
    else
    {
        KeSetEvent(&Entry->Event, IO_NO_INCREMENT, FALSE);
    }
}

NTSTATUS
NTAPI
FwpsAcquireClassifyHandle0(
    _In_ void *classifyContext,
    _In_ UINT32 flags,
    _Out_ UINT64 *classifyHandle)
{
    PWFP_CLASSIFY_CONTEXT Context = WfpPendContext(classifyContext);
    WFP_PEND_KEY Key;
    KIRQL OldIrql;
    UINT64 Handle;

    if (classifyHandle == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *classifyHandle = 0;
    if (classifyContext == NULL)
    {
        return STATUS_FWP_NULL_POINTER;
    }
    if (Context == NULL || flags != 0 || WfpPendTable == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Context->Handle != 0)
    {
        /* One pended context per classify */
        return STATUS_FWP_CANNOT_PEND;
    }

    WfpPendKeyFromContext(Context, &Key);
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Handle = wfp_pend_acquire(WfpPendTable, &Key, WfpPendNow(), WFP_PEND_RESULT_LIFETIME);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    if (Handle == 0)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Context->Handle = Handle;
    Context->PendKind = WFP_PEND_KIND_CLASSIFY;
    *classifyHandle = Handle;
    return STATUS_SUCCESS;
}

VOID
NTAPI
FwpsReleaseClassifyHandle0(
    _In_ UINT64 classifyHandle)
{
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    wfp_pend_release(WfpPendTable, classifyHandle);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

NTSTATUS
NTAPI
FwpsPendClassify0(
    _In_ UINT64 classifyHandle,
    _In_ UINT64 filterId,
    _In_ UINT32 flags,
    _Inout_ FWPS_CLASSIFY_OUT0 *classifyOut)
{
    NTSTATUS Status;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(filterId);

    if (classifyOut == NULL || flags != 0 || WfpPendTable == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    if (!WfpPendLayerCanPend(wfp_pend_layer(WfpPendTable, classifyHandle)))
    {
        Status = wfp_pend_layer(WfpPendTable, classifyHandle) == 0xFFFF ? STATUS_INVALID_HANDLE : STATUS_FWP_CANNOT_PEND;
    }
    else
    {
        /* STATUS_FWP_CANNOT_PEND as well when the caller of this classification cannot wait for
           or absorb the verdict (recorded with the handle) */
        Status = wfp_pend_classify(WfpPendTable, classifyHandle, WfpPendNow(), WfpPendTimeout);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);

    if (NT_SUCCESS(Status))
    {
        classifyOut->actionType = FWP_ACTION_BLOCK;
        classifyOut->flags |= FWPS_CLASSIFY_OUT_FLAG_ABSORB;
    }
    return Status;
}

VOID
NTAPI
FwpsCompleteClassify0(
    _In_ UINT64 classifyHandle,
    _In_ UINT32 flags,
    _In_opt_ const FWPS_CLASSIFY_OUT0 *classifyOut)
{
    ULONG_PTR Waiter;
    UINT32 Action, Rights;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(flags);

    if (WfpPendTable == NULL)
    {
        return;
    }

    /* Without a verdict the engine reauthorizes, and the callout decides then. A verdict stands in
       for this callout's filter when the engine classifies again (CONTINUE: no decision). */
    if (classifyOut != NULL)
    {
        Action = classifyOut->actionType;
        Rights = classifyOut->rights;
    }
    else
    {
        Action = WFP_PEND_ACTION_REAUTHORIZE;
        Rights = 0;
    }

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    if (wfp_pend_complete(WfpPendTable, classifyHandle, WFP_PEND_KIND_CLASSIFY, Action, Rights,
                          WfpPendNow(), &Waiter) == STATUS_SUCCESS)
    {
        WfpPendSignal(Waiter);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

NTSTATUS
NTAPI
FwpsPendOperation0(
    _In_ HANDLE completionHandle,
    _Out_ HANDLE *completionContext)
{
    PWFP_CLASSIFY_CONTEXT Context = WfpPendContext(completionHandle);
    WFP_PEND_KEY Key;
    KIRQL OldIrql;
    UINT64 Handle;
    INT32 Status;

    if (completionContext == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *completionContext = NULL;
    if (Context == NULL || WfpPendTable == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (!Context->CanPend || !WfpPendLayerCanPend(Context->Key.LayerId))
    {
        return STATUS_FWP_CANNOT_PEND;
    }

    if (Context->Handle != 0)
    {
        /* A callout above pended the operation in this classification: it now waits for this
           completion as well, with the same completion context. As on Windows 11 26100 it waits
           for both, even when this callout is unregistered without completing */
        if (Context->PendKind != WFP_PEND_KIND_OPERATION)
        {
            return STATUS_FWP_CANNOT_PEND;
        }
        KeAcquireSpinLock(&WfpPendLock, &OldIrql);
        Status = wfp_pend_operation_again(WfpPendTable, Context->Handle);
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        if (Status != STATUS_SUCCESS)
        {
            return STATUS_FWP_CANNOT_PEND;
        }
        Handle = Context->Handle;
    }
    else
    {
        WfpPendKeyFromContext(Context, &Key);
        KeAcquireSpinLock(&WfpPendLock, &OldIrql);
        Handle = wfp_pend_operation(WfpPendTable, &Key, WfpPendNow(), WfpPendTimeout, WFP_PEND_RESULT_LIFETIME);
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        if (Handle == 0)
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        Context->Handle = Handle;
        Context->PendKind = WFP_PEND_KIND_OPERATION;
    }
#ifdef _WIN64
    *completionContext = (HANDLE)(ULONG_PTR)Handle;
#else
    /* A 32-bit HANDLE holds the compact form (21 bits of generation), expanded on completion */
    *completionContext = (HANDLE)(ULONG_PTR)wfp_pend_compact(Handle);
#endif
    return STATUS_SUCCESS;
}

VOID
NTAPI
FwpsCompleteOperation0(
    _In_ HANDLE completionContext,
    _In_opt_ PNET_BUFFER_LIST netBufferList)
{
    ULONG_PTR Waiter;
    UINT64 Handle;
    KIRQL OldIrql;

    /* The absorbed packet is not reinjected: the operation is reauthorized when it is attempted
       again (the outbound connect waits for this; an inbound SYN is retransmitted by the peer).
       The net buffer list stays the caller's. */
    UNREFERENCED_PARAMETER(netBufferList);

    if (WfpPendTable == NULL)
    {
        return;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
#ifdef _WIN64
    Handle = (UINT64)(ULONG_PTR)completionContext;
#else
    Handle = wfp_pend_expand(WfpPendTable, (UINT32)(ULONG_PTR)completionContext);
#endif
    if (wfp_pend_complete(WfpPendTable, Handle, WFP_PEND_KIND_OPERATION,
                          WFP_PEND_ACTION_REAUTHORIZE, 0, WfpPendNow(), &Waiter) == STATUS_SUCCESS)
    {
        WfpPendSignal(Waiter);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

BOOLEAN
WfpPendIsPended(
    _In_ const WFP_CLASSIFY_CONTEXT *Context)
{
    INT32 Result;
    KIRQL OldIrql;

    if (Context->Handle == 0 || WfpPendTable == NULL)
    {
        return FALSE;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Result = wfp_pend_result(WfpPendTable, Context->Handle, WfpPendNow(), NULL, NULL, NULL);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    /* Acquired but never pended reads as STATUS_INVALID_DEVICE_STATE; a dead handle as invalid */
    return Result == STATUS_PENDING || Result == STATUS_SUCCESS || Result == STATUS_CANCELLED;
}

WFP_PEND_OUTCOME
WfpPendWait(
    _In_ UINT64 Handle,
    _In_ BOOLEAN CanWait,
    _Out_ PWFP_PEND_VERDICT Verdict,
    _Out_ PWFP_PEND_RESUME Resume)
{
    UINT64 Words[WFP_PEND_RESUME_WORDS];
    WFP_SHIM_PEND_WAITER Waiter;
    WFP_PEND_OUTCOME Outcome;
    UCHAR Reason = 0;
    INT32 Result;
    KIRQL OldIrql;

    RtlZeroMemory(Verdict, sizeof(*Verdict));
    RtlZeroMemory(Resume, sizeof(*Resume));
    Verdict->Action = FWP_ACTION_BLOCK;
    if (WfpPendTable == NULL)
    {
        return WfpPendCancelled;
    }

    if (CanWait)
    {
        ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
        KeInitializeEvent(&Waiter.Event, NotificationEvent, FALSE);
        Waiter.Notify = NULL;
        Waiter.Context = NULL;
    }

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    /* Inbound polling: the waiter may already be attached from the first SYN */
    Result = wfp_pend_attach_waiter(WfpPendTable, Handle, CanWait ? (ULONG_PTR)&Waiter : 0);
    if (CanWait && Result != STATUS_SUCCESS)
    {
        /* Nobody would signal this event (stale handle, or another waiter holds the context):
           fail closed now instead of waiting forever. The waiter hold is not ours to detach. */
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        return WfpPendCancelled;
    }
    for (;;)
    {
        Result = wfp_pend_result(WfpPendTable, Handle, WfpPendNow(), &Verdict->Action, &Verdict->Rights, &Reason);
        if (Result != STATUS_PENDING || !CanWait)
        {
            break;
        }
        KeClearEvent(&Waiter.Event);
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        if (WfpPendTimeout != 0)
        {
            LARGE_INTEGER Timeout;

            /* Re-check periodically: the crate cancels a context once its deadline passes */
            Timeout.QuadPart = -(LONGLONG)min(WfpPendTimeout, 10000000ULL);
            KeWaitForSingleObject(&Waiter.Event, Executive, KernelMode, FALSE, &Timeout);
        }
        else
        {
            KeWaitForSingleObject(&Waiter.Event, Executive, KernelMode, FALSE, NULL);
        }
        KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    }

    switch (Result)
    {
        case STATUS_SUCCESS:
            Outcome = (Verdict->Action == WFP_PEND_ACTION_REAUTHORIZE) ? WfpPendReauthorize : WfpPendCompleted;
            wfp_pend_origin(WfpPendTable, Handle, &Verdict->FilterId, &Verdict->CalloutId);
            /* Read while the engine still holds the entry: the detach below may free it */
            if (wfp_pend_resume(WfpPendTable, Handle, Words, WFP_PEND_RESUME_WORDS, 0) == STATUS_SUCCESS)
            {
                RtlCopyMemory(Resume, Words, sizeof(*Resume));
            }
            else
            {
                /* Without the record the completed verdicts are unknown: fail closed */
                Outcome = WfpPendCancelled;
            }
            break;
        case STATUS_PENDING:
            Outcome = WfpPendStillPending;
            break;
        default:
            /* Cancelled (endpoint closed, deadline, a classify's callout unregistered) or gone:
               fail closed */
            Outcome = WfpPendCancelled;
            break;
    }
    if (Outcome != WfpPendStillPending)
    {
        wfp_pend_detach_waiter(WfpPendTable, Handle);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);

    if (Outcome == WfpPendCancelled)
    {
        DPRINT("WFP: pended context %I64x cancelled (reason %u): blocked\n", Handle, Reason);
    }
    return Outcome;
}

/* Attaches an asynchronous waiter: TRUE means it is signalled or notified exactly once, now if the
   context has already left the pended state */
BOOLEAN
WfpPendAttach(
    _In_ UINT64 Handle,
    _In_ PWFP_SHIM_PEND_WAITER Waiter)
{
    UINT32 Action, Rights;
    UCHAR Reason = 0;
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return FALSE;
    }

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    if (wfp_pend_attach_waiter(WfpPendTable, Handle, (ULONG_PTR)Waiter) != STATUS_SUCCESS)
    {
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        return FALSE;
    }
    if (wfp_pend_result(WfpPendTable, Handle, WfpPendNow(), &Action, &Rights, &Reason) != STATUS_PENDING)
    {
        /* Completed or cancelled before the waiter came: no later signal would reach it */
        WfpPendSignal((ULONG_PTR)Waiter);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return TRUE;
}

/* Handle pended again: the verdicts so far travel with it to the classification that resumes it */
VOID
WfpPendStoreResume(
    _In_ UINT64 Handle,
    _In_ const WFP_PEND_RESUME *Resume)
{
    UINT64 Words[WFP_PEND_RESUME_WORDS];
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return;
    }
    RtlZeroMemory(Words, sizeof(Words));
    RtlCopyMemory(Words, Resume, sizeof(*Resume));
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    wfp_pend_resume(WfpPendTable, Handle, Words, WFP_PEND_RESUME_WORDS, 1);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

/* The classifyFn that acquired Handle has returned. TRUE: it pended the classification. FALSE:
   it did not, and nobody would read a verdict pended later, so FwpsPendClassify0 refuses it from
   now on. Both are decided under one hold of the lock, so a worker that pends in between is seen
   as pended, never sealed out after the fact. */
BOOLEAN
WfpPendSealUnlessPended(
    _In_ UINT64 Handle)
{
    INT32 Result;
    BOOLEAN Pended;
    KIRQL OldIrql;

    if (Handle == 0 || WfpPendTable == NULL)
    {
        return FALSE;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Result = wfp_pend_result(WfpPendTable, Handle, WfpPendNow(), NULL, NULL, NULL);
    /* Acquired but never pended reads as STATUS_INVALID_DEVICE_STATE; a dead handle as invalid */
    Pended = Result == STATUS_PENDING || Result == STATUS_SUCCESS || Result == STATUS_CANCELLED;
    if (!Pended)
    {
        wfp_pend_seal(WfpPendTable, Handle);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return Pended;
}

/* The engine gives up on this one context (and only on it): its hold goes, and the context is
   freed once the callout is done with it */
VOID
WfpPendDrop(
    _In_ UINT64 Handle)
{
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    wfp_pend_detach_waiter(WfpPendTable, Handle);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

UINT64
WfpPendFindInbound(
    _In_ const WFP_PEND_KEY *Key)
{
    UINT64 Handle;
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return 0;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Handle = wfp_pend_find(WfpPendTable, Key, WfpPendNow(), WFP_PEND_RESULT_LIFETIME);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return Handle;
}

static
VOID
WfpPendCancel(
    _In_ UINT32 Selector,
    _In_ UINT64 Id)
{
    ULONG_PTR Waiters[16];
    UINT32 Count, Index;
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    do
    {
        Count = wfp_pend_cancel(WfpPendTable, Selector, Id, Waiters, RTL_NUMBER_OF(Waiters));
        for (Index = 0; Index < Count; Index++)
        {
            WfpPendSignal(Waiters[Index]);
        }
    } while (Count == RTL_NUMBER_OF(Waiters));
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

VOID
WfpPendCancelEndpoint(
    _In_ UINT64 EndpointId)
{
    WfpPendCancel(WFP_PEND_CANCEL_BY_ENDPOINT, EndpointId);
}

VOID
WfpPendCancelCallout(
    _In_ UINT32 CalloutId)
{
    WfpPendCancel(WFP_PEND_CANCEL_BY_CALLOUT, CalloutId);
}

ULONG
WfpPendUsed(VOID)
{
    ULONG Used;
    KIRQL OldIrql;

    if (WfpPendTable == NULL)
    {
        return 0;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Used = wfp_pend_used(WfpPendTable);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return Used;
}

#define WFP_REDIRECT_TAG 'rdWN'

VOID
WfpRedirectBegin(
    _Inout_ PWFP_CONNECT_REDIRECT Redirect,
    _Inout_ PWFP_CLASSIFY_CONTEXT Context)
{
    KIRQL OldIrql;

    Redirect->Context = Context;
    Redirect->Writable = NULL;
    Redirect->Applied = FALSE;
    Redirect->TargetPid = 0;
    Redirect->Handle = 0;
    Redirect->EndpointId = 0;
    Context->Redirect = Redirect;
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    InsertTailList(&WfpRedirectList, &Redirect->Link);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

/* The classify has returned: the writable request is no longer valid, and the redirect context
   of an applied request belongs to WFP, which has no use for it yet */
VOID
WfpRedirectEnd(
    _Inout_ PWFP_CONNECT_REDIRECT Redirect)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    RemoveEntryList(&Redirect->Link);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    Redirect->Context->Redirect = NULL;
    if (Redirect->Writable != NULL)
    {
        if (Redirect->Applied && Redirect->Writable->localRedirectContext != NULL)
        {
            ExFreePool(Redirect->Writable->localRedirectContext);
        }
        ExFreePoolWithTag(Redirect->Writable, WFP_REDIRECT_TAG);
        Redirect->Writable = NULL;
    }
}

/* WfpPendLock is held */
static
PWFP_CONNECT_REDIRECT
WfpRedirectFind(
    _In_ UINT64 ClassifyHandle)
{
    PLIST_ENTRY Entry;

    for (Entry = WfpRedirectList.Flink; Entry != &WfpRedirectList; Entry = Entry->Flink)
    {
        PWFP_CONNECT_REDIRECT Redirect = CONTAINING_RECORD(Entry, WFP_CONNECT_REDIRECT, Link);

        UINT64 Handle = Redirect->Context != NULL ? Redirect->Context->Handle : Redirect->Handle;

        if (ClassifyHandle != 0 && Handle == ClassifyHandle)
        {
            return Redirect;
        }
    }
    return NULL;
}

/* A writable copy of the connect request, during the connect redirect classify that the handle
   was acquired in, or from a worker after the classify was pended, until the connect goes on (as
   on Windows 11 26100). The write right in classifyOut is not checked: as on Windows 11 26100, a
   callout without it may still redirect. */
NTSTATUS
NTAPI
FwpsAcquireWritableLayerDataPointer0(
    _In_ UINT64 classifyHandle,
    _In_ UINT64 filterId,
    _In_ UINT32 flags,
    _Out_ PVOID *writableLayerData,
    _Inout_opt_ FWPS_CLASSIFY_OUT0 *classifyOut)
{
    FWPS_CONNECT_REQUEST0 *Request;
    PWFP_CONNECT_REDIRECT Redirect;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(classifyOut);

    if (writableLayerData == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *writableLayerData = NULL;
    if (flags != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }
    Request = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Request), WFP_REDIRECT_TAG);
    if (Request == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Redirect = WfpRedirectFind(classifyHandle);
    if (Redirect == NULL)
    {
        Status = STATUS_NOT_IMPLEMENTED;
    }
    else if (Redirect->Writable != NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        *Request = Redirect->Original;
        Request->modifierFilterId = filterId;
        Redirect->Writable = Request;
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Request, WFP_REDIRECT_TAG);
        return Status;
    }
    *writableLayerData = Request;
    return STATUS_SUCCESS;
}

VOID
NTAPI
FwpsApplyModifiedLayerData0(
    _In_ UINT64 classifyHandle,
    _In_ PVOID modifiedLayerData,
    _In_ UINT32 flags)
{
    PWFP_CONNECT_REDIRECT Redirect;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(flags);

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Redirect = WfpRedirectFind(classifyHandle);
    if (Redirect != NULL && modifiedLayerData != NULL && Redirect->Writable == modifiedLayerData &&
        !Redirect->Applied)
    {
        Redirect->Applied = TRUE;
        Redirect->TargetPid = Redirect->Writable->localRedirectTargetPID;
        Redirect->Remote = Redirect->Writable->remoteAddressAndPort;
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
}

#define WFP_RECORDS_TAG 'rrWN'

static LIST_ENTRY WfpRecordsList = { &WfpRecordsList, &WfpRecordsList };

VOID
WfpRedirectRecordsRelease(
    _In_opt_ PWFP_REDIRECT_RECORDS Records)
{
    if (Records == NULL || InterlockedDecrement(&Records->RefCount) != 0)
    {
        return;
    }
    if (Records->RedirectContext != NULL)
    {
        ExFreePool(Records->RedirectContext);
    }
    /* A callout that queries the records after its classify then reads them as not redirected */
    Records->Magic = 0;
    ExFreePoolWithTag(Records, WFP_RECORDS_TAG);
}

/* WfpPendLock is held */
static
PWFP_REDIRECT_RECORDS
WfpRedirectRecordsLookup(
    _In_ UINT64 EndpointId)
{
    PLIST_ENTRY Entry;

    for (Entry = WfpRecordsList.Flink; Entry != &WfpRecordsList; Entry = Entry->Flink)
    {
        PWFP_REDIRECT_RECORDS Records = CONTAINING_RECORD(Entry, WFP_REDIRECT_RECORDS, Link);

        if (Records->EndpointId == EndpointId)
        {
            return Records;
        }
    }
    return NULL;
}

/* A request applied with a target process, before WfpRedirectEnd: the connection now carries
   redirect records, which take over the redirect context of the request. Without memory for
   them the connection reads as not redirected, and the context is freed with the request. */
VOID
WfpRedirectRecordsCreate(
    _Inout_ PWFP_CONNECT_REDIRECT Redirect,
    _In_ UINT64 EndpointId)
{
    PWFP_REDIRECT_RECORDS Records, Old;
    KIRQL OldIrql;

    WfpRedirectRecordsClose(EndpointId);
    if (Redirect->Writable == NULL)
    {
        return;
    }
    Records = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Records), WFP_RECORDS_TAG);
    if (Records == NULL)
    {
        return;
    }
    RtlZeroMemory(Records, sizeof(*Records));
    Records->Magic = WFP_REDIRECT_RECORDS_MAGIC;
    Records->RefCount = 1;
    Records->EndpointId = EndpointId;
    Records->RedirectHandle = Redirect->Writable->localRedirectHandle;
    Records->RedirectContext = Redirect->Writable->localRedirectContext;
    Redirect->Writable->localRedirectContext = NULL;

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Old = WfpRedirectRecordsLookup(EndpointId);
    if (Old != NULL)
    {
        RemoveEntryList(&Old->Link);
    }
    InsertTailList(&WfpRecordsList, &Records->Link);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    WfpRedirectRecordsRelease(Old);
}

/* The endpoint's redirect records with a reference, NULL = none */
PWFP_REDIRECT_RECORDS
WfpRedirectRecordsFind(
    _In_ UINT64 EndpointId)
{
    PWFP_REDIRECT_RECORDS Records;
    KIRQL OldIrql;

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Records = WfpRedirectRecordsLookup(EndpointId);
    if (Records != NULL)
    {
        InterlockedIncrement(&Records->RefCount);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return Records;
}

VOID
WfpRedirectRecordsClose(
    _In_ UINT64 EndpointId)
{
    PWFP_REDIRECT_RECORDS Records;
    KIRQL OldIrql;

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    Records = WfpRedirectRecordsLookup(EndpointId);
    if (Records != NULL)
    {
        RemoveEntryList(&Records->Link);
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    WfpRedirectRecordsRelease(Records);
}

/* As on Windows 11 26100: the handle that redirected the connection reads REDIRECTED_BY_SELF and
   gets its redirect context back; any other handle reads REDIRECTED_BY_OTHER */
FWPS_CONNECTION_REDIRECT_STATE
NTAPI
FwpsQueryConnectionRedirectState0(
    _In_ HANDLE redirectRecords,
    _In_ HANDLE redirectHandle,
    _Outptr_opt_result_maybenull_ void **redirectContext)
{
    PWFP_REDIRECT_RECORDS Records = (PWFP_REDIRECT_RECORDS)redirectRecords;

    if (redirectContext != NULL)
    {
        *redirectContext = NULL;
    }
    if (Records == NULL || Records->Magic != WFP_REDIRECT_RECORDS_MAGIC)
    {
        return FWPS_CONNECTION_NOT_REDIRECTED;
    }
    if (redirectHandle != NULL && redirectHandle == Records->RedirectHandle)
    {
        if (redirectContext != NULL)
        {
            *redirectContext = Records->RedirectContext;
        }
        return FWPS_CONNECTION_REDIRECTED_BY_SELF;
    }
    return FWPS_CONNECTION_REDIRECTED_BY_OTHER;
}

/* The connect redirect classify pended: its request stays acquirable and applicable from a worker
   until the connect goes on (as on Windows 11 26100). Without memory the classify ends here, and
   a later acquire fails. As on Windows, the request a worker acquired is valid only until it
   completes the classify: it is freed when the connect goes on. */
VOID
WfpRedirectKeep(
    _Inout_ PWFP_CONNECT_REDIRECT Redirect,
    _In_ UINT64 Handle,
    _In_ UINT64 EndpointId)
{
    PWFP_CONNECT_REDIRECT Kept;
    KIRQL OldIrql;

    Kept = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Kept), WFP_REDIRECT_TAG);
    if (Kept == NULL)
    {
        WfpRedirectEnd(Redirect);
        return;
    }
    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    RemoveEntryList(&Redirect->Link);
    *Kept = *Redirect;
    Kept->Context = NULL;
    Kept->Handle = Handle;
    Kept->EndpointId = EndpointId;
    InsertTailList(&WfpRedirectList, &Kept->Link);
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    Redirect->Context->Redirect = NULL;
    /* The acquired request is the kept one's now */
    Redirect->Writable = NULL;
}

/* The kept request of a pended connect redirect classify, off the list; the caller frees it */
PWFP_CONNECT_REDIRECT
WfpRedirectTake(
    _In_ UINT64 Handle)
{
    PWFP_CONNECT_REDIRECT Found = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&WfpPendLock, &OldIrql);
    for (Entry = WfpRedirectList.Flink; Entry != &WfpRedirectList; Entry = Entry->Flink)
    {
        PWFP_CONNECT_REDIRECT Redirect = CONTAINING_RECORD(Entry, WFP_CONNECT_REDIRECT, Link);

        if (Redirect->Context == NULL && Handle != 0 && Redirect->Handle == Handle)
        {
            RemoveEntryList(&Redirect->Link);
            Found = Redirect;
            break;
        }
    }
    KeReleaseSpinLock(&WfpPendLock, OldIrql);
    return Found;
}

VOID
WfpRedirectFree(
    _In_ PWFP_CONNECT_REDIRECT Redirect)
{
    if (Redirect->Writable != NULL)
    {
        if (Redirect->Applied && Redirect->Writable->localRedirectContext != NULL)
        {
            ExFreePool(Redirect->Writable->localRedirectContext);
        }
        ExFreePoolWithTag(Redirect->Writable, WFP_REDIRECT_TAG);
    }
    ExFreePoolWithTag(Redirect, WFP_REDIRECT_TAG);
}

/* The endpoint closed while a kept request waited for its connect to go on */
VOID
WfpRedirectDropEndpoint(
    _In_ UINT64 EndpointId)
{
    PWFP_CONNECT_REDIRECT Found;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    do
    {
        Found = NULL;
        KeAcquireSpinLock(&WfpPendLock, &OldIrql);
        for (Entry = WfpRedirectList.Flink; Entry != &WfpRedirectList; Entry = Entry->Flink)
        {
            PWFP_CONNECT_REDIRECT Redirect = CONTAINING_RECORD(Entry, WFP_CONNECT_REDIRECT, Link);

            if (Redirect->Context == NULL && Redirect->EndpointId == EndpointId)
            {
                RemoveEntryList(&Redirect->Link);
                Found = Redirect;
                break;
            }
        }
        KeReleaseSpinLock(&WfpPendLock, OldIrql);
        if (Found != NULL)
        {
            WfpRedirectFree(Found);
        }
    } while (Found != NULL);
}
