/*
 * PROJECT:     LiberNT WFP kernel client
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     ALE endpoint enumeration entry points, which this engine cannot answer
 * COPYRIGHT:   Copyright 2027 Ahmed ARIF <arif.ing@outlook.com>
 */

/*
 * A filter enumerates ALE endpoints to find the connections that already exist - typically once,
 * as it loads, so that a policy applies to sockets opened before it arrived rather than only to
 * new ones. The engine has no endpoint table to enumerate: ALE endpoint state belongs to the data
 * path, which does not publish it here, so there is nothing to walk and nothing to report.
 *
 * The refusal is the point of this file, exactly as in the descriptor refusals beside it. Left as
 * generated stubs these exports RAISE, and a raise out of an export that callers do not wrap in
 * SEH is a bug check rather than an error the caller can handle. A filter that asks and is
 * told STATUS_NOT_SUPPORTED learns at run time that it cannot enumerate existing endpoints and
 * goes on to filter new connections, which is the whole of its job that does not depend on this.
 *
 * This is deliberately NOT an empty enumeration. Reporting zero endpoints would be a lie a caller
 * cannot detect: a filter would conclude the machine has no open connections and apply its policy
 * to nothing, believing it had covered everything. A refusal it can see beats a success it cannot
 * check.
 *
 * Every output is cleared before returning. A caller that ignores the status and frees what it was
 * handed would otherwise free a pointer nobody wrote.
 */

#include <ntifs.h>
#include <ndis.h>
#include <fwpsk.h>
#include <fwpmk.h>

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
FwpsAleEndpointCreateEnumHandle0(
    _In_ HANDLE engineHandle,
    _In_opt_ const FWPS_ALE_ENDPOINT_ENUM_TEMPLATE0 *enumTemplate,
    _Out_ HANDLE *enumHandle)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(enumTemplate);

    if (enumHandle != NULL)
    {
        *enumHandle = NULL;
    }
    return STATUS_NOT_SUPPORTED;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
FwpsAleEndpointEnum0(
    _In_ HANDLE engineHandle,
    _In_ HANDLE enumHandle,
    _In_ UINT32 numEntriesRequested,
    _Outptr_result_buffer_(*numEntriesReturned) FWPS_ALE_ENDPOINT_PROPERTIES0 ***entries,
    _Out_ UINT32 *numEntriesReturned)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(enumHandle);
    UNREFERENCED_PARAMETER(numEntriesRequested);

    if (entries != NULL)
    {
        *entries = NULL;
    }
    if (numEntriesReturned != NULL)
    {
        *numEntriesReturned = 0;
    }
    return STATUS_NOT_SUPPORTED;
}

/*
 * Reached only by a caller that ignored the refusal from the create above, since no enumeration
 * handle is ever handed out. It still refuses rather than pretending to destroy something.
 */
_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
FwpsAleEndpointDestroyEnumHandle0(
    _In_ HANDLE engineHandle,
    _Inout_ HANDLE enumHandle)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(enumHandle);

    return STATUS_NOT_SUPPORTED;
}

_IRQL_requires_max_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
FwpsAleEndpointGetById0(
    _In_ HANDLE engineHandle,
    _In_ UINT64 endpointId,
    _Out_ FWPS_ALE_ENDPOINT_PROPERTIES0 **properties)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(endpointId);

    if (properties != NULL)
    {
        *properties = NULL;
    }
    return STATUS_NOT_SUPPORTED;
}
