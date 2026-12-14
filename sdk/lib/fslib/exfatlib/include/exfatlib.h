/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ULIB provider entry points of uexfat.dll (fmifs Format / Chkdsk contract)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

BOOLEAN
NTAPI
ExfatFormat(
    _In_ PUNICODE_STRING DriveRoot,
    _In_ PFMIFSCALLBACK Callback,
    _In_ BOOLEAN QuickFormat,
    _In_ BOOLEAN BackwardCompatible,
    _In_ MEDIA_TYPE MediaType,
    _In_ PUNICODE_STRING Label,
    _In_ ULONG ClusterSize);

BOOLEAN
NTAPI
ExfatChkdsk(
    _In_ PUNICODE_STRING DriveRoot,
    _In_ PFMIFSCALLBACK Callback,
    _In_ BOOLEAN FixErrors,
    _In_ BOOLEAN Verbose,
    _In_ BOOLEAN CheckOnlyIfDirty,
    _In_ BOOLEAN ScanDrive,
    _In_opt_ PVOID pUnknown1,
    _In_opt_ PVOID pUnknown2,
    _In_opt_ PVOID pUnknown3,
    _In_opt_ PVOID pUnknown4,
    _Out_ PULONG ExitStatus);

#ifdef __cplusplus
}
#endif
