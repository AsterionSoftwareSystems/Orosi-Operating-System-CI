/*
 * PROJECT:     LiberNT user-account-control file virtualization filter
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared declarations for the file virtualization minifilter.
 */

#ifndef _LUAFV_H_
#define _LUAFV_H_

#include <ntifs.h>
#include <fltkernel.h>

#define LUAFV_POOL_TAG 'VauL'

#define LUAFV_STREAM_CONTEXT_MAGIC 0x5641754C

/* Per-stream context. Fields for the redirect/overlay state are added by the
 * commits that implement write redirection and read merging. */
typedef struct _LUAFV_STREAM_CONTEXT
{
    ULONG Magic;
} LUAFV_STREAM_CONTEXT, *PLUAFV_STREAM_CONTEXT;

/* Protected root a volume-relative path falls under, or none. */
typedef enum _LUAFV_ROOT
{
    LuafvRootNone = 0,
    LuafvRootProgramFiles,
    LuafvRootProgramFilesX86,
    LuafvRootWindows,
    LuafvRootProgramData
} LUAFV_ROOT;

extern PFLT_FILTER gLuafvFilter;

#endif /* _LUAFV_H_ */
