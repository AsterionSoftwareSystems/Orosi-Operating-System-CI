/*
 * PROJECT:     LiberNT Boot Video Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck crash-font resources: the exported accessor, the publish
 *              helper and the CP437 code-page table. Common to every bootvid
 *              target; links no FreeType (only framebuf/bootvid.c builds faces).
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#include "precomp.h"

#include <drivers/bootvid/crashres.h>
#include "crashfont.h"

static const CR_RESOURCES * volatile VidpCrashResources;

const CR_RESOURCES *
NTAPI
VidQueryCrashResources(VOID)
{
    return (const CR_RESOURCES *)VidpCrashResources;
}

VOID
VidpPublishCrashResources(
    _In_ const CR_RESOURCES *Resources)
{
    if (Resources == NULL)
        return;
    InterlockedExchangePointer((PVOID volatile *)&VidpCrashResources, (PVOID)Resources);
}

/* Standard CP437 (IBM PC OEM) code points for bytes 0x80..0xFF. Public-standard
 * data; the crash strings only ever request the ASCII range plus the Latin
 * letters here (accented vowels, enye, inverted marks) and the middle dot 0xFA. */
static const WCHAR CrCp437High[128] =
{
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,  /* 80-87 */
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,  /* 88-8F */
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,  /* 90-97 */
    0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,  /* 98-9F */
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,  /* A0-A7 */
    0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,  /* A8-AF */
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,  /* B0-B7 */
    0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,  /* B8-BF */
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,  /* C0-C7 */
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,  /* C8-CF */
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,  /* D0-D7 */
    0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,  /* D8-DF */
    0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,  /* E0-E7 */
    0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,  /* E8-EF */
    0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,  /* F0-F7 */
    0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0   /* F8-FF */
};

VOID
VidBuildCp437Table(
    _Out_writes_(BOOT_FONT_GLYPH_COUNT) WCHAR *Table)
{
    ULONG i;

    for (i = 0; i < 0x80; i++)
        Table[i] = (WCHAR)i;
    for (i = 0x80; i < BOOT_FONT_GLYPH_COUNT; i++)
        Table[i] = CrCp437High[i - 0x80];
}

/* EOF */
