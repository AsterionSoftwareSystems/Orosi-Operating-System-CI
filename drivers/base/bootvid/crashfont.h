/*
 * PROJECT:     LiberNT Boot Video Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck crash-font resources: publish/query and the CP437 table.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 *
 * bootvid-internal glue between the framebuffer builder (framebuf/bootvid.c,
 * which links FreeType and rasterises the crash faces at VidInitialize) and the
 * common accessor in crashfont.c that every bootvid target exports. The common
 * file holds no FreeType, so the VGA/arm/pc98/xbox targets export the accessor
 * returning NULL; only the framebuffer build publishes a block.
 */

#pragma once

#include <drivers/bootvid/crashres.h>

/* Publish the built block to the single read-only pointer VidQueryCrashResources
 * returns. Interlocked; the block must already have Ready == CR_RESOURCES_READY
 * written behind a barrier. The framebuffer builder calls this; it never frees a
 * previously published block. */
VOID
VidpPublishCrashResources(
    _In_ const CR_RESOURCES *Resources);

/* Fill a 256-entry CP437 -> UTF-16 table (index = CP437 byte). ASCII 0x00..0x7F
 * map to themselves; 0x80..0xFF use the standard CP437 OEM code points. */
VOID
VidBuildCp437Table(
    _Out_writes_(BOOT_FONT_GLYPH_COUNT) WCHAR *Table);

/* EOF */
