/*
 * PROJECT:     LiberNT
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Network Configuration Interface
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <guiddef.h>

#define NDEBUG
#include <debug.h>

#ifndef NCI_NO_RUST
/* nci-rs: the interface is undocumented, so its logic is Rust. The boundary
 * is these two arguments and a Win32 error return; the crate touches nothing
 * else of the caller's. */
DWORD nci_set_connection_name(const GUID *Guid, const WCHAR *Name);
#endif

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hInstance,
    _In_ DWORD dwReason,
    _In_opt_ PVOID pReserved)
{
    UNREFERENCED_PARAMETER(pReserved);

    if (dwReason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hInstance);

    return TRUE;
}

/*
 * @implemented
 */
DWORD
WINAPI
NciSetConnectionName(
    _In_ const GUID *pGuid,
    _In_ LPCWSTR pwszName)
{
    DPRINT("NciSetConnectionName(%p, %S)\n", pGuid, pwszName);

#ifdef NCI_NO_RUST
    return ERROR_NOT_SUPPORTED;
#else
    /* The argument checks live with the logic, because the codes Windows
     * answers with are part of the measured behaviour and not obvious. */
    return nci_set_connection_name(pGuid, pwszName);
#endif
}
