/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck crash-font resource block shared by bootvid and ntoskrnl.
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

#pragma once

#include <reactos/libs/bootfont/bootfont.h>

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

#define CR_RESOURCES_READY   0x53524301UL

typedef struct _CR_RESOURCES
{
    ULONG Ready;
    ULONG FontBuildWidth;
    ULONG FontBuildHeight;
    BOOT_FONT_RENDERER Faces[CrFaceCount];
    UCHAR FaceValid[CrFaceCount];
    WCHAR Cp437Unicode[BOOT_FONT_GLYPH_COUNT];
} CR_RESOURCES, *PCR_RESOURCES;

const CR_RESOURCES *
NTAPI
VidQueryCrashResources(VOID);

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
