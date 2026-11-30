/*
 * PROJECT:     LiberNT trusted image list
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     The protected list of system images that may be trusted without a prompt
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* One subkey per component. Values: Path (REG_EXPAND_SZ), Sha256 (REG_BINARY, 32 bytes),
 * Roles (REG_DWORD), ArgumentRule (REG_DWORD), Arguments (REG_MULTI_SZ, for TIL_ARGS_LISTED),
 * Audit (REG_SZ, the component audit reference; required for TIL_ARGS_ANY). */
#define TIL_KEY L"SYSTEM\\CurrentControlSet\\Control\\TrustedImages"

#define TIL_ROLE_AUTO_ELEVATE       0x00000001
#define TIL_ROLE_UI_ACCESS          0x00000002
#define TIL_ROLE_COM_AUTO_APPROVE   0x00000004
#define TIL_ROLE_ALL                0x00000007

#define TIL_ARGS_NONE       0   /* nothing after the program name */
#define TIL_ARGS_ANY        1   /* the component audit (Audit value) shows no argument can steer it */
#define TIL_ARGS_LISTED     2   /* exactly one of the Arguments strings */

#define TIL_HASH_SIZE       32
#define TIL_MAX_NAME        64

DWORD
TilHashFile(
    _In_ HANDLE hFile,
    _Out_writes_bytes_(TIL_HASH_SIZE) PBYTE Hash);

DWORD
TilCheckImage(
    _In_ HANDLE hFile,
    _In_ PCWSTR FinalPath,
    _In_opt_ PCWSTR Arguments,
    _In_ DWORD Role,
    _Out_ PBOOL Listed);

DWORD
TilWriteEntry(
    _In_ PCWSTR Name,
    _In_ PCWSTR Path,
    _In_ DWORD Roles,
    _In_ DWORD ArgumentRule,
    _In_opt_ PCZZWSTR Arguments,
    _In_opt_ PCWSTR Audit,
    _In_opt_ const BYTE *ExpectedHash);

DWORD
TilRemoveEntry(
    _In_ PCWSTR Name);

#ifdef __cplusplus
}
#endif
