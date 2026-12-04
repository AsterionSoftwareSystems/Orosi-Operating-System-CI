/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck presentation: cache of the bootvid-built crash resources.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include <ntoskrnl.h>
#include "crashpres.h"

static const CR_RESOURCES * volatile KiCrashResources;

VOID
NTAPI
KiCacheCrashResources(
    _In_opt_ const CR_RESOURCES *Resources)
{
    if (Resources == NULL)
        return;
    InterlockedExchangePointer((PVOID volatile *)&KiCrashResources, (PVOID)Resources);
}

const CR_RESOURCES *
CrResources(VOID)
{
    return (const CR_RESOURCES *)KiCrashResources;
}

/* EOF */
