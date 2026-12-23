/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Setup Library
 * FILE:            base/setup/lib/install.c
 * PURPOSE:         Installation functions
 * PROGRAMMERS:     Hervé Poussineau (hpoussin@reactos.org)
 *                  Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#pragma once

#define UPGRADE_INVENTORY_PATH      L"servicing\\Orosi.files"
/* Name written by images before Orosi 5.0; still read so they can upgrade */
#define UPGRADE_INVENTORY_PATH_OLD  L"servicing\\LiberNT.files"

typedef enum _FILE_COPY_STATUS
{
    None = 0,
    // Success = 0,
} FILE_COPY_STATUS;

typedef VOID
(__cdecl *PFILE_COPY_STATUS_ROUTINE)(IN FILE_COPY_STATUS, ...);

BOOLEAN // ERROR_NUMBER
NTAPI
PrepareFileCopy(
    IN OUT PUSETUP_DATA pSetupData,
    IN PFILE_COPY_STATUS_ROUTINE StatusRoutine OPTIONAL);

BOOLEAN
NTAPI
PrepareUpgradeFileCopy(
    _Inout_ PUSETUP_DATA pSetupData,
    _In_opt_ PFILE_COPY_STATUS_ROUTINE StatusRoutine);

typedef VOID
(NTAPI *PUPGRADE_TARGET_ROUTINE)(
    _In_opt_ PVOID Context,
    _In_ PCWSTR Target,
    _In_ BOOLEAN Directory);

NTSTATUS
NTAPI
EnumerateUpgradeTargets(
    _In_ PUSETUP_DATA pSetupData,
    _In_ PUPGRADE_TARGET_ROUTINE Routine,
    _In_opt_ PVOID Context);

/* Start with zeros; one for each upgrade */
typedef struct _BOOT_SOURCE_SWEEP
{
    WCHAR Quarantine[32];
    ULONG Restored;         /* folders that were links, one bit each */
    ULONG Left;             /* entries that could not be moved away */
    WCHAR First[MAX_PATH];  /* the first of them, as the upgraded system names it */
    PWSTR Moves;
    SIZE_T MovesLength;
} BOOT_SOURCE_SWEEP, *PBOOT_SOURCE_SWEEP;

VOID
NTAPI
MoveBootSourceLinks(
    _In_ PUSETUP_DATA pSetupData,
    _Inout_ PBOOT_SOURCE_SWEEP Sweep);

VOID
NTAPI
EnumerateBootSourceFolders(
    _In_ PUSETUP_DATA pSetupData,
    _In_ const BOOT_SOURCE_SWEEP *Sweep,
    _In_ PUPGRADE_TARGET_ROUTINE Routine,
    _In_opt_ PVOID Context);

VOID
NTAPI
RestoreBootSourceFiles(
    _In_ PUSETUP_DATA pSetupData,
    _In_ const BOOT_SOURCE_SWEEP *Sweep);

VOID
NTAPI
SweepBootSourceFolders(
    _In_ PUSETUP_DATA pSetupData,
    _Inout_ PBOOT_SOURCE_SWEEP Sweep);

NTSTATUS
NTAPI
QueueBootSourceMoves(
    _In_ PUSETUP_DATA pSetupData,
    _Inout_ PBOOT_SOURCE_SWEEP Sweep);

BOOLEAN
NTAPI
DoFileCopy(
    IN OUT PUSETUP_DATA pSetupData,
    IN PSP_FILE_CALLBACK_W MsgHandler,
    IN PVOID Context OPTIONAL);

/* EOF */
