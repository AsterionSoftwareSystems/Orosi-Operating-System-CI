/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck presentation: cache of the bootvid-built crash resources.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 *
 * bootvid builds and owns the CR_RESOURCES block (see
 * <drivers/bootvid/crashres.h>). The kernel never calls bootvid from the crash
 * path; it caches the published pointer once (Phase1InitializationDiscard calls
 * KiCacheCrashResources with VidQueryCrashResources()), and bootvid calls the
 * setter again after a re-publish. The crash renderer reads CrResources() and
 * trusts it only when Ready == CR_RESOURCES_READY. The cached pointer is only
 * ever swapped for another valid, never-freed block, so a crash-time read is
 * safe without a lock.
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
