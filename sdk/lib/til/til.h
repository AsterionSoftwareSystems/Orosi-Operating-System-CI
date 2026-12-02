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
 * Audit (REG_SZ, the component audit reference; required for TIL_ARGS_ANY and COM auto-approval),
 * Clsids (REG_MULTI_SZ, the classes a COM auto-approval covers; required for that role),
 * Package (REG_SZ, the servicing package that owns the entry; another package may not replace it). */
#define TIL_KEY L"SYSTEM\\CurrentControlSet\\Control\\TrustedImages"

#define TIL_ROLE_AUTO_ELEVATE       0x00000001
#define TIL_ROLE_UI_ACCESS          0x00000002
#define TIL_ROLE_COM_AUTO_APPROVE   0x00000004  /* eligible COM server; approves no class by itself */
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

typedef struct _TIL_ENTRY
{
    PCWSTR Path;                /* may start with %SystemRoot% */
    DWORD Roles;
    DWORD ArgumentRule;
    PCZZWSTR Arguments;         /* TIL_ARGS_LISTED */
    PCWSTR Audit;               /* component audit reference; TIL_ARGS_ANY and COM auto-approval */
    PCZZWSTR Clsids;            /* classes a COM auto-approval covers; required for that role */
    const BYTE *ExpectedHash;   /* the hash servicing verified, or NULL */
    /* The servicing package that owns the entry; NULL only for setup rows and the restore of an
     * ownerless snapshot. NULL never replaces an owned entry; a package takes over an ownerless
     * one only for the same file and without widening it. */
    PCWSTR Package;
} TIL_ENTRY, *PTIL_ENTRY;

BOOL
TilIsAdminOnlyLocation(
    _In_ PCWSTR FilePath);

/* ERROR_ACCESS_DENIED for an image or class on the built-in denylist (tildeny.h) */
DWORD
TilWriteEntry(
    _In_ PCWSTR Name,
    _In_ const TIL_ENTRY *Entry);

/* What an entry holds, so servicing can put it back exactly (TilEntryFromSnapshot) */
typedef struct _TIL_SNAPSHOT
{
    BOOL Present;
    WCHAR Path[MAX_PATH + 1];
    BYTE Sha256[TIL_HASH_SIZE];
    DWORD Roles;
    DWORD ArgumentRule;
    WCHAR Arguments[1024];
    WCHAR Audit[MAX_PATH + 1];
    WCHAR Clsids[1024];
    WCHAR Package[TIL_MAX_NAME + 1];
} TIL_SNAPSHOT, *PTIL_SNAPSHOT;

DWORD
TilReadEntry(
    _In_ PCWSTR Name,
    _Out_ PTIL_SNAPSHOT Snapshot);

VOID
TilEntryFromSnapshot(
    _In_ const TIL_SNAPSHOT *Snapshot,
    _Out_ PTIL_ENTRY Entry);

/* Writers check ownership, then write: callers serialize list writes (LiberNTUpdateSvc serves
 * one request at a time; setup runs alone). */
DWORD
TilRemoveEntry(
    _In_ PCWSTR Name,
    _In_opt_ PCWSTR Package);

/* COM auto-approval is per class, never per server image: an image entry's comAutoApprove role
 * only makes it eligible to serve the classes in its Clsids. One key per class, named "{CLSID}",
 * under the same SYSTEM-only rule. Values: Component (REG_SZ, the image entry of its server),
 * Audit (REG_SZ, the interface audit reference; required), Package (REG_SZ, the owner). */
#define TIL_COM_KEY L"SYSTEM\\CurrentControlSet\\Control\\ComAutoApproval"

typedef struct _TIL_COM_APPROVAL
{
    PCWSTR Component;           /* image entry of the server; it must host the class, same owner */
    PCWSTR Audit;               /* interface audit reference; required */
    PCWSTR Package;             /* owner; NULL for setup */
} TIL_COM_APPROVAL, *PTIL_COM_APPROVAL;

/* ERROR_ACCESS_DENIED for a denylisted class or a server entry that does not host it */
DWORD
TilWriteComApproval(
    _In_ PCWSTR Clsid,
    _In_ const TIL_COM_APPROVAL *Approval);

DWORD
TilRemoveComApproval(
    _In_ PCWSTR Clsid,
    _In_opt_ PCWSTR Package);

DWORD
TilCheckComApproval(
    _In_ PCWSTR Clsid,
    _In_ HANDLE hServerFile,
    _In_ PCWSTR ServerFinalPath,
    _In_opt_ PCWSTR Arguments,
    _Out_ PBOOL Approved);

#ifdef __cplusplus
}
#endif
