/*
 * PROJECT:     LiberNT WFP kernel client
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Per-packet context entry points, which this engine does not carry
 * COPYRIGHT:   Copyright 2027 Ahmed ARIF <arif.ing@outlook.com>
 */

/*
 * A callout driver attaches its own context to a packet so that a later layer, or the completion of
 * an operation it pended, can find the state it built earlier. This engine does not carry such
 * contexts on its net buffer lists, so there is nowhere to put one and nothing to hand back.
 *
 * Left as generated stubs these RAISE, and every one of them is reachable at DISPATCH_LEVEL, where
 * a raise is a bug check rather than an error the caller can handle. Worse, two of them sit on
 * CLEANUP paths - retrieve-and-remove, and remove - which a driver runs while already unwinding
 * from something else. Taking the machine down there destroys the evidence of whatever the driver
 * was cleaning up after.
 *
 * All of them answer STATUS_NOT_SUPPORTED rather than a mix of statuses. Not-found would be
 * literally true for a retrieve, since nothing can ever have been attached, but a caller that sees
 * not-found concludes "no context on THIS packet yet" and keeps asking on every packet. One
 * consistent answer about one absent feature is easier to act on: the driver learns the surface is
 * missing and stops.
 *
 * THE PROPERTY THAT MATTERS MOST HERE: the associate entry points take a notify callback, which the
 * engine would call on context events. Refusing the association means the callback is never
 * registered, so it can never fire. A driver may therefore unload safely after a refusal. Had these
 * pretended to succeed, the driver would wait for a callback that never comes and, worse, could
 * unload leaving the engine holding a function pointer into freed code.
 *
 * Outputs are cleared before returning, so a caller that ignores the status reads a zero rather
 * than a stale stack value and treats it as a context.
 */

#include <ntifs.h>
#include <ndis.h>
#include <fwpsk.h>
#include <fwpmk.h>

/*
 * Returns the tag a driver would pass to the calls below. There is no failure channel - it returns
 * a value, not a status - so it answers zero: no tag is live, because every association refuses.
 * Zero is chosen so that a driver logging the tag sees plainly that it is not a real cookie.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
UINT64
NTAPI
FwpsNetBufferListGetTagForContext0(VOID)
{
    return 0;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
FwpsNetBufferListAssociateContext0(
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ UINT16 layerId,
    _In_ UINT64 context,
    _In_ UINT64 contextTag,
    _In_ GUID *providerGuid,
    _Inout_ void *deviceObject,
    _In_ FWPS_NET_BUFFER_LIST_NOTIFY_FN0 notifyFn,
    _In_ UINT32 flags)
{
    UNREFERENCED_PARAMETER(netBufferList);
    UNREFERENCED_PARAMETER(layerId);
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(contextTag);
    UNREFERENCED_PARAMETER(providerGuid);
    UNREFERENCED_PARAMETER(deviceObject);
    UNREFERENCED_PARAMETER(notifyFn);
    UNREFERENCED_PARAMETER(flags);

    /* notifyFn is deliberately not stored: see the note on unloading above. */
    return STATUS_NOT_SUPPORTED;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
FwpsNetBufferListAssociateContext1(
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ UINT16 layerId,
    _In_ UINT64 context,
    _In_ UINT64 contextTag,
    _In_ GUID *providerGuid,
    _Inout_ void *deviceObject,
    _In_ FWPS_NET_BUFFER_LIST_NOTIFY_FN1 notifyFn,
    _In_ UINT32 flags)
{
    UNREFERENCED_PARAMETER(netBufferList);
    UNREFERENCED_PARAMETER(layerId);
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(contextTag);
    UNREFERENCED_PARAMETER(providerGuid);
    UNREFERENCED_PARAMETER(deviceObject);
    UNREFERENCED_PARAMETER(notifyFn);
    UNREFERENCED_PARAMETER(flags);

    return STATUS_NOT_SUPPORTED;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
FwpsNetBufferListRetrieveContext0(
    _Inout_ NET_BUFFER_LIST *netBufferList,
    _In_ UINT64 contextTag,
    _In_ BOOLEAN removeContext,
    _In_ UINT32 flags,
    _Out_ UINT64 *context)
{
    UNREFERENCED_PARAMETER(netBufferList);
    UNREFERENCED_PARAMETER(contextTag);
    UNREFERENCED_PARAMETER(removeContext);
    UNREFERENCED_PARAMETER(flags);

    if (context != NULL)
    {
        *context = 0;
    }
    return STATUS_NOT_SUPPORTED;
}

_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
FwpsNetBufferListRemoveContext0(
    _Inout_opt_ NET_BUFFER_LIST *netBufferList,
    _In_ UINT64 contextTag,
    _In_ UINT32 flags)
{
    /* A cleanup path: nothing was ever attached, so nothing is leaked by refusing. */
    UNREFERENCED_PARAMETER(netBufferList);
    UNREFERENCED_PARAMETER(contextTag);
    UNREFERENCED_PARAMETER(flags);

    return STATUS_NOT_SUPPORTED;
}
