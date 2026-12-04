/*
 * PROJECT:     LiberNT logon image check library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Structural verification of a logon binary before winlogon
 *              launches it (no code-signing chain exists yet, so no signature
 *              claim is made).
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _WLIMG_STATUS
{
    WlImgOk = 0,
    WlImgBadPath,            /* not absolute, has "..", is a reparse point, or (with REQUIRE_SYSTEM32) not directly in System32 */
    WlImgOpenFailed,         /* CreateFile failed; GetLastError() has the reason */
    WlImgNotPe,              /* no MZ/PE headers, or headers truncated/implausible */
    WlImgWrongMachine,       /* PE machine or optional-header magic is not the native one */
    WlImgNotGuiExe,          /* not an executable image, is a DLL, or subsystem is not GUI */
    WlImgFileWritable,       /* the file DACL grants write-class access outside SYSTEM/Administrators/TrustedInstaller */
    WlImgDirectoryWritable,  /* same for the containing directory (with CHECK_DIRECTORY) */
    WlImgInternalError
} WLIMG_STATUS;

#define WLIMG_REQUIRE_SYSTEM32  0x00000001  /* path must be <SystemDirectory>\<name> */
#define WLIMG_CHECK_DIRECTORY   0x00000002  /* also verify the containing directory DACL */

/* Longest SID text this records; a SID cannot print longer than this. */
#define WLIMG_TRUSTEE_MAX 192

/*
 * Which branch of the writable test rejected the object. A WlImgFileWritable or
 * WlImgDirectoryWritable status alone says only "something can change this"; the
 * reason says what, so a rejection can be read without reproducing it.
 */
typedef enum _WLIMG_WRITABLE_REASON
{
    WlImgWritableNone = 0,     /* nothing was rejected on this ground */
    WlImgWritableNoSecurity,   /* the object has no owner or no DACL */
    WlImgWritableOwner,        /* the owner is outside SYSTEM/Administrators/TrustedInstaller */
    WlImgWritableAce,          /* an allow entry grants write-class access to another trustee */
    WlImgWritableAceType       /* an entry could not be read, or is of a type not evaluated */
} WLIMG_WRITABLE_REASON;

typedef struct _WLIMG_REJECT
{
    WLIMG_WRITABLE_REASON Reason;
    /* The owner, or the trustee of the offending entry, as text; empty when neither applies. */
    WCHAR Trustee[WLIMG_TRUSTEE_MAX];
} WLIMG_REJECT, *PWLIMG_REJECT;

/*
 * Opens ImagePath with FILE_SHARE_READ only (no write or delete sharing),
 * verifies it through that handle and returns the handle on success.
 * The caller keeps the handle open until CreateProcess has returned, then
 * CloseHandle()s it; that is what pins the verified bytes to the launch.
 * ImagePath must be the very string later passed as lpApplicationName: the
 * path the handle resolved to has to match it, so 8.3 aliases, ":stream"
 * names and paths through a junction or symlink are WlImgBadPath.
 * On any status other than WlImgOk, *ImageHandle is INVALID_HANDLE_VALUE.
 */
WLIMG_STATUS
NTAPI
WlImgOpenVerified(
    _In_ PCWSTR ImagePath,
    _In_ DWORD Flags,
    _Out_ PHANDLE ImageHandle);

/*
 * As WlImgOpenVerified, and on a writable-file or writable-directory rejection
 * also reports which branch rejected it. Reject may be NULL; it is filled on
 * every call, with WlImgWritableNone when no writable test rejected anything.
 */
WLIMG_STATUS
NTAPI
WlImgOpenVerifiedEx(
    _In_ PCWSTR ImagePath,
    _In_ DWORD Flags,
    _Out_ PHANDLE ImageHandle,
    _Out_opt_ PWLIMG_REJECT Reject);

/* Short, stable text for a reason, for logs and event entries. */
PCWSTR
NTAPI
WlImgWritableReasonName(
    _In_ WLIMG_WRITABLE_REASON Reason);

/* Short, stable text for logs and event entries. */
PCWSTR
NTAPI
WlImgStatusName(
    _In_ WLIMG_STATUS Status);

#ifdef __cplusplus
}
#endif
