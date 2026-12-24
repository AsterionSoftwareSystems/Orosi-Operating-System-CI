/*
 * PROJECT:     Orosi KernelBase
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     IsProcessCritical
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windows.h>
#include <winternl.h>

BOOL
WINAPI
IsProcessCritical(
    _In_ HANDLE Process,
    _Out_ PBOOL Critical)
{
    ULONG BreakOnTermination;
    NTSTATUS Status;

    Status = NtQueryInformationProcess(Process, ProcessBreakOnTermination,
                                       &BreakOnTermination, sizeof(BreakOnTermination), NULL);
    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }
    *Critical = BreakOnTermination != 0;
    return TRUE;
}
