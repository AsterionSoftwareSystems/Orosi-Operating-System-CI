/*
 * PROJECT:     LiberNT Boot Video Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck crash-font resources: publish/query and the CP437 table.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#pragma once

#include <drivers/bootvid/crashres.h>

VOID
VidpPublishCrashResources(
    _In_ const CR_RESOURCES *Resources);

VOID
VidBuildCp437Table(
    _Out_writes_(BOOT_FONT_GLYPH_COUNT) WCHAR *Table);

/* EOF */
