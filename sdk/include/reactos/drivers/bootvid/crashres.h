/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck presentation: boot-built crash-font resource block shared
 *              by bootvid (builder/owner) and the ntoskrnl crash renderer (reader).
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 *
 * Ownership (agreed S1/S4, Ryan mvx2 + Meredith): bootvid builds and OWNS this
 * block. It links FreeType and rasterises the crash faces when it builds its own
 * boot faces (VidInitialize), allocating the block and the glyph caches from
 * NonPagedPool, and publishes it with Ready written LAST behind a barrier.
 * bootvid never frees a published block: a superseded block leaks (bounded, one
 * per re-init) so any pointer the kernel still holds stays valid. The kernel
 * never calls bootvid from the crash path: KeResolveCrashScreenConfig-time code
 * fetches VidQueryCrashResources() once and passes it to KiCacheCrashResources,
 * which caches it; the crash renderer reads CrResources() and trusts nothing
 * unless Ready == CR_RESOURCES_READY. The kernel caches the pointer once, so a
 * bootvid re-init after that leaves the kernel on the prior (still valid) block;
 * matching the new mode is the render-time tier step-down's job, not a re-cache,
 * which keeps KiCacheCrashResources internal to ntoskrnl (no export). This header
 * defines only the shared block and prototypes; it pulls no ntoskrnl/ke headers
 * so bootvid can include it, and FreeType is never needed to READ the cache.
 */

#pragma once

#include <reactos/libs/bootfont/bootfont.h>

/* Face roles the renderer asks for by name. Only the faces the selected mode
 * needs are rasterised at boot (glyph budget < 1 MB nonpaged at 4K); an unneeded
 * role stays !Valid and the renderer steps down a tier instead of using it.
 * CrFaceMono8x13 is the monochrome cell font that is always present for the
 * emergency text tiers (G2/G3) and never scaled. */
typedef enum _CR_FACE_ID
{
    CrFaceTitle = 0,
    CrFaceBody,
    CrFaceBrand,
    CrFaceLabel,
    CrFaceFooter,
    CrFaceDevHead,
    CrFaceDevHdr,
    CrFaceDevMono,
    CrFaceMono8x13,
    CrFaceCount
} CR_FACE_ID;

#define CR_RESOURCES_READY   0x53524301UL   /* 'CRS\1', published last */

typedef struct _CR_RESOURCES
{
    ULONG Ready;                                /* written LAST, after a barrier  */
    ULONG FontBuildWidth;                       /* dims the faces were built for, */
    ULONG FontBuildHeight;                      /* not the crash surface's        */
    BOOT_FONT_RENDERER Faces[CrFaceCount];
    UCHAR FaceValid[CrFaceCount];
    WCHAR Cp437Unicode[BOOT_FONT_GLYPH_COUNT];  /* index = CP437 byte             */
} CR_RESOURCES, *PCR_RESOURCES;

/* Per-role design-unit heights on the 1280x800 reference (title 48, body 21,
 * brand 21, label 15, footer 15, dev-head 28, dev-hdr 21, dev-mono 18, mono 13)
 * live with the builder (bootvid), its only consumer: the builder rasterises
 * face r at round(units * min(W/1280, H/800)), and the renderer's layout uses
 * the same units, so the two must not diverge. */

/* bootvid exports this: returns the published block, or NULL before it is
 * built. The kernel-internal cache setter (KiCacheCrashResources) is NOT here;
 * it lives in an ntoskrnl header, since bootvid never calls it. */
const CR_RESOURCES *
NTAPI
VidQueryCrashResources(VOID);

/* CP437 index for a crash-string code unit, or 0 (drawn as nothing) when the
 * unit is not in CP437. The strings are CP437-checked at generation (crashstr.h),
 * so this only ever falls back for a programming error. */
FORCEINLINE
UCHAR
CrUnicodeToCp437(
    _In_ const CR_RESOURCES *Res,
    _In_ WCHAR Unit)
{
    ULONG i;

    if (Unit >= 0x20 && Unit < 0x7F)
        return (UCHAR)Unit;
    for (i = 0; i < BOOT_FONT_GLYPH_COUNT; i++)
    {
        if (Res->Cp437Unicode[i] == Unit)
            return (UCHAR)i;
    }
    return 0;
}

/* EOF */
