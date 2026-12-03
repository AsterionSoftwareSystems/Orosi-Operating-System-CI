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

/* Per-handle directory-enumeration state for the listing merge: once the real
 * directory is exhausted, the store directory is enumerated and its entries
 * (those not present in the real directory) are returned to the caller. */
typedef struct _LUAFV_DIRENUM_CONTEXT
{
    EX_PUSH_LOCK Lock;          /* serializes concurrent queries on this handle */
    HANDLE StoreDir;            /* open store directory, NULL until the store phase */
    PFILE_OBJECT StoreDirObj;   /* its file object, for FltQueryDirectoryFile */
    UNICODE_STRING StorePath;   /* store directory path (pool-allocated buffer) */
    UNICODE_STRING RealDir;     /* real directory path, for de-duplication probes */
    UNICODE_STRING Pattern;     /* caller search pattern, applied to the store side */
    PVOID Pending;              /* a store entry too big for the last buffer, held over */
    ULONG PendingLen;           /* its length */
    FILE_INFORMATION_CLASS PendingClass;  /* the class the held entry is formatted in */
    BOOLEAN Decided;            /* store directory resolution attempted for this handle */
    BOOLEAN EligDecided;        /* virtualization eligibility captured (create or first query) */
    BOOLEAN Eligible;           /* this handle is virtualization-eligible (sticky) */
    BOOLEAN NoMerge;            /* this handle never merges (ineligible/out of scope) */
    BOOLEAN StorePhase;         /* the real enumeration is exhausted */
    BOOLEAN RestartStore;       /* the next store query restarts the scan */
} LUAFV_DIRENUM_CONTEXT, *PLUAFV_DIRENUM_CONTEXT;

extern PFLT_FILTER gLuafvFilter;

#endif /* _LUAFV_H_ */
