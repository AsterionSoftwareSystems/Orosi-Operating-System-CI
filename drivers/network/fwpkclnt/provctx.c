/*
 * PROJECT:     LiberNT WFP kernel client
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Security-descriptor entry points for provider contexts
 * COPYRIGHT:   Copyright 2027 LeewayOpenSoftware
 */

/*
 * Provider contexts are stored objects, but this stack keeps no security descriptor for
 * them yet. Until it does, a query about one refuses with STATUS_NOT_SUPPORTED, so a
 * filter driver learns at run time that there is nothing to read or write and carries
 * on. Without these the exports are generated stubs that raise, and a raise in kernel
 * mode - at DISPATCH_LEVEL above all - is a bug check rather than an error.
 *
 * The query side clears every output before it returns: a caller that ignores the
 * status and frees what it was handed would otherwise free a pointer nobody wrote.
 *
 * When provider contexts gain a descriptor these two move to netio beside the store and
 * become forwards in fwpkclnt.spec, like the other stored kinds.
 */

#define NDIS620
#include <ntifs.h>
#include <ndis.h>
#include <fwpsk.h>
#include <fwpmk.h>

NTSTATUS
NTAPI
FwpmProviderContextGetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _Outptr_result_maybenull_ PSID *sidOwner,
    _Outptr_result_maybenull_ PSID *sidGroup,
    _Outptr_result_maybenull_ PACL *dacl,
    _Outptr_result_maybenull_ PACL *sacl,
    _Outptr_ PSECURITY_DESCRIPTOR *securityDescriptor)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);

    if (sidOwner != NULL) *sidOwner = NULL;
    if (sidGroup != NULL) *sidGroup = NULL;
    if (dacl != NULL) *dacl = NULL;
    if (sacl != NULL) *sacl = NULL;
    if (securityDescriptor != NULL) *securityDescriptor = NULL;

    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
NTAPI
FwpmProviderContextSetSecurityInfoByKey0(
    _In_ HANDLE engineHandle,
    _In_opt_ const GUID *key,
    _In_ SECURITY_INFORMATION securityInfo,
    _In_opt_ const SID *sidOwner,
    _In_opt_ const SID *sidGroup,
    _In_opt_ const ACL *dacl,
    _In_opt_ const ACL *sacl)
{
    UNREFERENCED_PARAMETER(engineHandle);
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(securityInfo);
    UNREFERENCED_PARAMETER(sidOwner);
    UNREFERENCED_PARAMETER(sidGroup);
    UNREFERENCED_PARAMETER(dacl);
    UNREFERENCED_PARAMETER(sacl);

    return STATUS_NOT_SUPPORTED;
}
