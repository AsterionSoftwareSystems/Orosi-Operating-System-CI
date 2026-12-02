/*
 * PROJECT:     LiberNT service support library
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Window station and desktop grants for processes a service starts for an RPC client
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

typedef struct _DESKTOP_GRANT *PDESKTOP_GRANT;

/* LocalService and NetworkService: no interactive desktop of their own */
BOOL
IsServiceAccountToken(
    _In_ HANDLE hToken);

BOOL
CallerIsServiceAccount(
    _In_ handle_t hBinding);

DWORD
CheckClientDesktopPath(
    _In_ handle_t hBinding,
    _In_ PCWSTR DesktopPath,
    _In_ DWORD SessionId);

PDESKTOP_GRANT
GrantDesktopAccess(
    _In_ handle_t hBinding,
    _In_ HANDLE hToken,
    _In_ PCWSTR DesktopPath,
    _In_ DWORD SessionId,
    _Out_ PDWORD pdwError);

VOID
ReleaseDesktopGrant(
    _In_ PDESKTOP_GRANT Grant);

BOOL
WatchDesktopGrant(
    _In_ PDESKTOP_GRANT Grant,
    _In_ HANDLE hProcess);
