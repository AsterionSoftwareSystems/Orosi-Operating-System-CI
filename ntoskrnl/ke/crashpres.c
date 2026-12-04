/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck presentation engine: G1 true-colour renderer (Phase I, S4).
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 *
 * Design authority: hive BUGCHECK-PRESENTATION-SPEC.md (SS5 composition, SS6 tiers)
 * and mockups/render.py render_normal() for the exact layout, measured against the
 * approved mockups. The report, profile and surface are Ryan mvx2's FROZEN S1
 * contract in <internal/crashscr.h>; constants, palettes and fixed point are in
 * crashpres.h; the boot-built faces and the string map are in crashres.h; the
 * baked EN/ES strings are in crashstr.h.
 *
 * Crash-path rules (SS7, Ryan red-pen): HIGH_LEVEL, other CPUs frozen, no heap, no
 * float (fixed point only), every pixel write bounds-checked, no recursion, call
 * depth <= 4, locals <= 1 KB per frame (-Wframe-larger-than=1024 on this file).
 * Each KiCrashRenderFrame validates its surface and returns FALSE before the first
 * pixel if the tier cannot be drawn (red-pen M1); a renderer fault is a nested stop
 * owned by the kernel, never caught here. Values come from the report only; no
 * Context/globals reads (red-pen M4). G1 writes straight into Surface->Base and
 * calls Surface->Flush per changed rectangle when it is non-NULL (red-pen 10).
 */

#include <ntoskrnl.h>
#include "crashpres.h"
#include "crashstr.h"

#define CR_MIX_UNIT   256   /* CrMix blend fraction denominator (t in 0..256) */

/* ------------------------------------------------------------------------- *
 *  Colour. True-colour tokens are 0x00RRGGBB. CrMix blends two in integer
 *  arithmetic (t/256 of b over a), per channel, matching render.py mix().
 * ------------------------------------------------------------------------- */

static
ULONG
CrMix(
    _In_ ULONG A,
    _In_ ULONG B,
    _In_ ULONG T)   /* 0..CR_MIX_UNIT */
{
    ULONG ia = CR_MIX_UNIT - T;
    ULONG r = (((A >> 16) & 0xFF) * ia + ((B >> 16) & 0xFF) * T) / CR_MIX_UNIT;
    ULONG g = (((A >> 8) & 0xFF) * ia + ((B >> 8) & 0xFF) * T) / CR_MIX_UNIT;
    ULONG b = (((A) & 0xFF) * ia + ((B) & 0xFF) * T) / CR_MIX_UNIT;
    return (r << 16) | (g << 8) | b;
}

/* ------------------------------------------------------------------------- *
 *  Glyph cache readers. bootvid built the faces with FreeType while healthy; the
 *  crash path only reads the prebuilt cache, so these mirror the bootfont cache
 *  accessors over the public BOOT_FONT_RENDERER layout without linking FreeType
 *  or allocating. Every offset is bounds-checked against BitmapSize.
 * ------------------------------------------------------------------------- */

static
const BOOT_FONT_GLYPH *
CrGlyph(
    _In_ const BOOT_FONT_RENDERER *Face,
    _In_ UCHAR Ch)
{
    const BOOT_FONT_GLYPH *g;

    if (!Face->Enabled || Face->BitmapBuffer == NULL)
        return NULL;
    g = &Face->Glyphs[Ch];
    return g->Valid ? g : NULL;
}

static
const unsigned char *
CrGlyphBits(
    _In_ const BOOT_FONT_RENDERER *Face,
    _In_ const BOOT_FONT_GLYPH *G)
{
    ULONG size;

    if (!Face->Enabled || Face->BitmapBuffer == NULL || !G->Valid)
        return NULL;
    if (G->BitmapOffset > Face->BitmapSize)
        return NULL;
    size = (ULONG)G->Pitch * G->Height;
    if (size > Face->BitmapSize - G->BitmapOffset)
        return NULL;
    return Face->BitmapBuffer + G->BitmapOffset;
}

/* ------------------------------------------------------------------------- *
 *  Surface primitives. Every write is clipped to [0,Width) x [0,Height) and to
 *  the stride; a caller that passes a short stride or an out-of-range rectangle
 *  draws nothing rather than scribbling past the framebuffer.
 * ------------------------------------------------------------------------- */

FORCEINLINE
PULONG
CrPixel32(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ LONG X,
    _In_ LONG Y)
{
    if (X < 0 || Y < 0 || (ULONG)X >= S->Width || (ULONG)Y >= S->Height)
        return NULL;
    return (PULONG)(S->Base + (SIZE_T)Y * S->Stride + (SIZE_T)X * sizeof(ULONG));
}

static
VOID
CrFillRect(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG W,
    _In_ LONG H,
    _In_ ULONG Color)
{
    LONG px, py, x1, y1;

    if (W <= 0 || H <= 0)
        return;
    x1 = X + W;
    y1 = Y + H;
    if (X < 0) X = 0;
    if (Y < 0) Y = 0;
    if (x1 > (LONG)S->Width) x1 = (LONG)S->Width;
    if (y1 > (LONG)S->Height) y1 = (LONG)S->Height;
    for (py = Y; py < y1; py++)
    {
        PULONG row = (PULONG)(S->Base + (SIZE_T)py * S->Stride + (SIZE_T)X * sizeof(ULONG));
        for (px = X; px < x1; px++)
            *row++ = Color;
    }
}

/* Filled rectangle with rounded corners of radius R (true-colour tier only).
 * A corner pixel is dropped when it lies outside the quarter disc; the test is
 * the integer squared distance from the corner centre, no float. */
static
VOID
CrFillRectRounded(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG W,
    _In_ LONG H,
    _In_ ULONG Color,
    _In_ LONG R)
{
    LONG cxl, cxr, cyt, cyb, dx, dy, r2;
    LONG px, py, x1, y1;

    if (R <= 0 || W < 2 * R || H < 2 * R)
    {
        CrFillRect(S, X, Y, W, H, Color);
        return;
    }
    CrFillRect(S, X + R, Y, W - 2 * R, H, Color);
    CrFillRect(S, X, Y + R, R, H - 2 * R, Color);
    CrFillRect(S, X + W - R, Y + R, R, H - 2 * R, Color);

    cxl = X + R; cxr = X + W - R - 1;
    cyt = Y + R; cyb = Y + H - R - 1;
    r2 = R * R;
    x1 = X + W; y1 = Y + H;
    for (py = Y; py < y1; py++)
    {
        LONG ccy = (py < cyt) ? cyt : (py > cyb) ? cyb : py;
        if (ccy == py)
            continue;
        dy = py - ccy;
        for (px = X; px < x1; px++)
        {
            PULONG p;
            LONG ccx = (px < cxl) ? cxl : (px > cxr) ? cxr : px;
            if (ccx == px)
                continue;
            dx = px - ccx;
            if (dx * dx + dy * dy > r2)
                continue;
            p = CrPixel32(S, px, py);
            if (p)
                *p = Color;
        }
    }
}

/* Vertical gradient from Top at row 0 to Bottom at the last row of the band. */
static
VOID
CrGradientV(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ ULONG Top,
    _In_ ULONG Bottom)
{
    ULONG y, span = (S->Height > 1) ? S->Height - 1 : 1;

    for (y = 0; y < S->Height; y++)
        CrFillRect(S, 0, (LONG)y, (LONG)S->Width, 1, CrMix(Top, Bottom, y * CR_MIX_UNIT / span));
}

/* Blend one glyph's 8-bit coverage bitmap over the surface in Color, clipped.
 * PenX/BaselineY are the pen origin; the glyph is placed by its bearings. */
static
VOID
CrBlitGlyph(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ const BOOT_FONT_RENDERER *Face,
    _In_ const BOOT_FONT_GLYPH *G,
    _In_ LONG PenX,
    _In_ LONG BaselineY,
    _In_ ULONG Color)
{
    const unsigned char *bits;
    LONG gx, gy, dstX0, dstY0;

    if (!G->Valid || G->Width == 0 || G->Height == 0)
        return;
    bits = CrGlyphBits(Face, G);
    if (bits == NULL)
        return;
    dstX0 = PenX + G->Left;
    dstY0 = BaselineY - G->Top;
    for (gy = 0; gy < (LONG)G->Height; gy++)
    {
        const unsigned char *srow = bits + (SIZE_T)gy * G->Pitch;
        LONG py = dstY0 + gy;
        for (gx = 0; gx < (LONG)G->Width; gx++)
        {
            ULONG cov = srow[gx];
            PULONG p;
            if (cov == 0)
                continue;
            p = CrPixel32(S, dstX0 + gx, py);
            if (p == NULL)
                continue;
            *p = (cov >= 0xFF) ? Color : CrMix(*p, Color, cov + (cov >> 7));
        }
    }
}

/* ------------------------------------------------------------------------- *
 *  Text. Strings are drawn code unit by code unit, each mapped to its CP437
 *  glyph (the strings are CP437-safe by construction, crashstr.h). Tracking is
 *  extra pen advance between glyphs (letter spacing for the brand line).
 * ------------------------------------------------------------------------- */

static
LONG
CrTextWidthN(
    _In_ const CR_RESOURCES *Res,
    _In_ CR_FACE_ID FaceId,
    _In_ const WCHAR *Str,
    _In_ ULONG Count,
    _In_ LONG Tracking)
{
    const BOOT_FONT_RENDERER *Face = &Res->Faces[FaceId];
    LONG w = 0;
    ULONG i;

    for (i = 0; i < Count && Str[i]; i++)
    {
        const BOOT_FONT_GLYPH *g = CrGlyph(Face, CrUnicodeToCp437(Res, Str[i]));
        if (g)
            w += g->Advance + Tracking;
    }
    return (w > 0 && Tracking) ? w - Tracking : w;
}

static
VOID
CrDrawTextN(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ const CR_RESOURCES *Res,
    _In_ CR_FACE_ID FaceId,
    _In_ LONG X,
    _In_ LONG Y,          /* top of the text cell */
    _In_ ULONG Color,
    _In_ const WCHAR *Str,
    _In_ ULONG Count,
    _In_ LONG Tracking)
{
    const BOOT_FONT_RENDERER *Face = &Res->Faces[FaceId];
    LONG penX = X, baseY = Y + (LONG)Face->Baseline;
    ULONG i;

    for (i = 0; i < Count && Str[i]; i++)
    {
        UCHAR cp = CrUnicodeToCp437(Res, Str[i]);
        const BOOT_FONT_GLYPH *g = CrGlyph(Face, cp);
        if (g == NULL)
            continue;
        CrBlitGlyph(S, Face, g, penX, baseY, Color);
        penX += g->Advance + Tracking;
    }
}

FORCEINLINE
VOID
CrDrawText(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ const CR_RESOURCES *Res,
    _In_ CR_FACE_ID FaceId,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Color,
    _In_ const WCHAR *Str)
{
    CrDrawTextN(S, Res, FaceId, X, Y, Color, Str, 0xFFFFFFFF, 0);
}

/* The report carries the symbolic name, module and paths as ASCII (crashscr.h);
 * ASCII 0x20..0x7E maps onto the same CP437 glyph index. */
static
VOID
CrDrawAnsi(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ const CR_RESOURCES *Res,
    _In_ CR_FACE_ID FaceId,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG Color,
    _In_ PCSTR Str)
{
    const BOOT_FONT_RENDERER *Face = &Res->Faces[FaceId];
    LONG penX = X, baseY = Y + (LONG)Face->Baseline;
    ULONG i;

    for (i = 0; Str[i]; i++)
    {
        const BOOT_FONT_GLYPH *g = CrGlyph(Face, (unsigned char)Str[i]);
        if (g == NULL)
            continue;
        CrBlitGlyph(S, Face, g, penX, baseY, Color);
        penX += g->Advance;
    }
}

/* ------------------------------------------------------------------------- *
 *  Tiny integer formatters (no CRT, no heap). Each writes into a caller buffer.
 * ------------------------------------------------------------------------- */

static
VOID
CrFmtHex(
    _Out_writes_(Cch) PWSTR Buf,
    _In_ ULONG Cch,
    _In_ ULONG Value,
    _In_ ULONG Digits,       /* zero-padded width */
    _In_ BOOLEAN Prefix)
{
    static const WCHAR Hex[] = L"0123456789ABCDEF";
    ULONG i = 0, d;

    if (Cch == 0)
        return;
    if (Prefix && Cch > 2)
    {
        Buf[i++] = L'0';
        Buf[i++] = L'x';
    }
    for (d = Digits; d > 0 && i < Cch - 1; d--)
        Buf[i++] = Hex[(Value >> ((d - 1) * 4)) & 0xF];
    Buf[i] = UNICODE_NULL;
}

static
ULONG
CrFmtUInt(
    _Out_writes_(Cch) PWSTR Buf,
    _In_ ULONG Cch,
    _In_ ULONG Value)
{
    WCHAR tmp[12];
    ULONG n = 0, i = 0;

    do {
        tmp[n++] = (WCHAR)(L'0' + (Value % 10));
        Value /= 10;
    } while (Value && n < RTL_NUMBER_OF(tmp));
    while (n > 0 && i < Cch - 1)
        Buf[i++] = tmp[--n];
    Buf[i] = UNICODE_NULL;
    return i;
}

/* Incident short id "OR-<build>-<4hex>" from the report (renderer formats it;
 * derivation is the kernel's, red-pen 7). */
static
VOID
CrFmtIncident(
    _Out_writes_(Cch) PWSTR Buf,
    _In_ ULONG Cch,
    _In_ ULONG Build,
    _In_ ULONG64 Hash)
{
    ULONG i;

    if (Cch < 13)
    {
        if (Cch) Buf[0] = UNICODE_NULL;
        return;
    }
    Buf[0] = L'O'; Buf[1] = L'R'; Buf[2] = L'-';
    i = 3 + CrFmtUInt(&Buf[3], Cch - 3, Build);
    if (i < Cch - 6)
    {
        Buf[i++] = L'-';
        CrFmtHex(&Buf[i], Cch - i, (ULONG)(Hash & 0xFFFF), 4, FALSE);
    }
}

/* ------------------------------------------------------------------------- *
 *  Style attributes derived from the palette set (mockups/render.py STYLES).
 *  "Big" selects the two-line title and the three-column panel (Orosi only).
 * ------------------------------------------------------------------------- */

typedef struct _CR_STYLE
{
    BOOLEAN Big;
    BOOLEAN Panel3;
    BOOLEAN Gradient;
    const WCHAR *Name;
} CR_STYLE;

static const WCHAR CrNameOrosi[] = L"OROSI";
static const WCHAR CrNameServer[] = L"OROSI SERVER";
static const WCHAR CrNameDev[] = L"Orosi - Kernel Diagnostics";

static
VOID
CrGetStyle(
    _In_ CR_PALSET Pal,
    _Out_ CR_STYLE *Out)
{
    Out->Big = (Pal == CrPalSetOrosi);
    Out->Panel3 = (Pal == CrPalSetOrosi);
    Out->Gradient = (Pal == CrPalSetOrosi);
    Out->Name = (Pal == CrPalSetServer) ? CrNameServer :
                (Pal == CrPalSetDev) ? CrNameDev : CrNameOrosi;
}

/* Dump state -> (percent, up to two status string ids) and whether a bar shows.
 * Matches crashscr.h KI_CRASH_DUMP_STATE and SPEC SS5.7. Percent < 0 means no
 * bar (a plain amber-barred statement). */
typedef struct _CR_DUMPVIEW
{
    LONG Percent;             /* -1 = no bar */
    CR_STR_ID Line[2];
    ULONG Lines;
} CR_DUMPVIEW;

static
VOID
CrDumpView(
    _In_ PCKI_CRASH_REPORT Report,
    _Out_ CR_DUMPVIEW *V)
{
    ULONG pct = min(Report->Dump.Percent, 100);

    switch (Report->Dump.State)
    {
        case KiCrashDumpPreparing:
            V->Percent = 0; V->Line[0] = CrStr_st_prep; V->Lines = 1; break;
        case KiCrashDumpWriting:
            V->Percent = (LONG)pct; V->Line[0] = CrStr_st_write; V->Lines = 1; break;
        case KiCrashDumpFinalizing:
            /* TODO: a dedicated finalizing string; the write label with ~95% is the fallback */
            V->Percent = (LONG)pct; V->Line[0] = CrStr_st_write; V->Lines = 1; break;
        case KiCrashDumpWrittenUnverified:
            V->Percent = 100; V->Line[0] = CrStr_st_unverified_0; V->Line[1] = CrStr_st_unverified_1; V->Lines = 2; break;
        case KiCrashDumpSaved:
            V->Percent = 100; V->Line[0] = CrStr_st_done; V->Lines = 1; break;
        case KiCrashDumpFailed:
            V->Percent = -1; V->Line[0] = CrStr_st_failed_0; V->Line[1] = CrStr_st_failed_1; V->Lines = 2; break;
        case KiCrashDumpNoTarget:
            V->Percent = -1; V->Line[0] = CrStr_st_nodump_0; V->Line[1] = CrStr_st_nodump_1; V->Lines = 2; break;
        case KiCrashDumpNoTargetNoRecord:
            V->Percent = -1; V->Line[0] = CrStr_st_norec_0; V->Line[1] = CrStr_st_norec_1; V->Lines = 2; break;
        case KiCrashDumpDisabled:
        case KiCrashDumpUnsupported:
        default:
            /* TODO: distinct Disabled/Unsupported statements; no-dump is the safe fallback */
            V->Percent = -1; V->Line[0] = CrStr_st_nodump_0; V->Line[1] = CrStr_st_nodump_1; V->Lines = 2; break;
    }
}

/* ------------------------------------------------------------------------- *
 *  Logo: a filled square (rounded on the true-colour tier) with a hollow
 *  centre and the heartbeat polyline, in the accent colour (render.py logo()).
 * ------------------------------------------------------------------------- */

static
VOID
CrDrawLogo(
    _In_ PCKI_CRASH_SURFACE S,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG Size,
    _In_ ULONG Accent,
    _In_ ULONG Bg,
    _In_ BOOLEAN Rounded)
{
    LONG t = Size * 7 / 100;
    LONG r = Rounded ? (Size * 24 / 100) : 0;

    if (t < 2) t = 2;
    CrFillRectRounded(S, X, Y, Size, Size, Accent, r);
    CrFillRectRounded(S, X + t, Y + t, Size - 2 * t, Size - 2 * t, Bg, r > t ? r - t : 0);
    /* TODO: the heartbeat polyline (render.py logo() line) once a bounded
     * anti-aliased thick-line primitive lands; the framed mark reads correctly
     * without it on the first G1 pass (pixel fidelity review: Pam). */
}

/* ------------------------------------------------------------------------- *
 *  G1 true-colour normal composition (mockups/render.py render_normal()).
 * ------------------------------------------------------------------------- */

static
VOID
CrRenderNormalG1(
    _In_ PCKI_CRASH_REPORT Report,
    _In_ const KI_CRASH_PROFILE *Profile,
    _In_ PCKI_CRASH_SURFACE S,
    _In_ const CR_RESOURCES *Res)
{
    CR_PALSET palset = CrPaletteSelect(Profile);
    const ULONG *pal = CrPalette16[palset];
    ULONG lang = (Profile->Language == KiCrashLanguageSpanish) ? 1 : 0;
    const WCHAR * const *T = CrStrings[lang];
    CR_STYLE style;
    CR_DUMPVIEW dv;
    WCHAR buf[64];

    ULONG bg = pal[CrPalBg];
    ULONG text = pal[CrPalText];
    ULONG dim = pal[CrPalSecondary];
    ULONG accent = pal[CrPalAccent];
    ULONG track = pal[CrPalTrack];
    ULONG panel = pal[CrPalPanel];
    ULONG bgc, subcol, footcol;

    LONG W = (LONG)S->Width, H = (LONG)S->Height;
    CR_FIX sw = CR_DIV(CR_FROM_INT(W), CR_FROM_INT(CR_REF_W));
    CR_FIX sh = CR_DIV(CR_FROM_INT(H), CR_FROM_INT(CR_REF_H));
    CR_FIX s = (sw < sh) ? sw : sh;
    LONG logo = CR_SCALE(54, s), brandPx = CR_SCALE(21, s), titlePx = CR_SCALE(48, s);
    LONG subPx = CR_SCALE(21, s), pctPx = CR_SCALE(48, s), statPx = CR_SCALE(21, s);
    LONG labPx = CR_SCALE(15, s), valPx = CR_SCALE(21, s);
    LONG cw, mx, y, block, bh, pad, ph;

    CrGetStyle(palset, &style);
    CrDumpView(Report, &dv);

    /* background */
    if (style.Gradient)
    {
        CrGradientV(S, CR_OROSI_GRAD_TOP, CR_OROSI_GRAD_BOTTOM);
        bgc = CrMix(CR_OROSI_GRAD_TOP, CR_OROSI_GRAD_BOTTOM, 26);
    }
    else
    {
        CrFillRect(S, 0, 0, W, H, bg);
        bgc = bg;
    }
    subcol = CrMix(text, dim, 90);
    footcol = CrMix(dim, bg, 64);

    cw = W - 2 * CR_SCALE(56, s);
    if (cw > CR_SCALE(1120, s)) cw = CR_SCALE(1120, s);
    mx = (W - cw) / 2;
    block = style.Big ? CR_SCALE(640, s) : CR_SCALE(560, s);
    y = (H - block) * 85 / 200;
    if (y < CR_SCALE(36, s)) y = CR_SCALE(36, s);

    /* brand row */
    CrDrawLogo(S, mx, y, logo, accent, bgc, style.Gradient);
    CrDrawTextN(S, Res, CrFaceBrand, mx + logo + CR_SCALE(22, s),
                y + (logo - brandPx) / 2 - 2, text, style.Name, 0xFFFFFFFF, CR_SCALE(3, s));
    y += logo + CR_SCALE(58, s);

    /* title + subtitle */
    CrDrawText(S, Res, CrFaceTitle, mx, y, text, style.Big ? T[CrStr_title_a] : T[CrStr_title_b]);
    y += titlePx * 132 / 100;
    if (style.Big)
    {
        CrDrawText(S, Res, CrFaceBody, mx, y, subcol, T[CrStr_sub_a_0]);
        y += subPx * 155 / 100;
        if (dv.Percent >= 0)
        {
            CrDrawText(S, Res, CrFaceBody, mx, y, subcol, T[CrStr_sub_a_1]);
            y += subPx * 155 / 100;
        }
    }
    else
    {
        CrDrawText(S, Res, CrFaceBody, mx, y, dim,
                   (palset == CrPalSetServer) ? T[CrStr_sub_srv] : T[CrStr_sub_b]);
        y += subPx * 155 / 100;
    }
    y += CR_SCALE(26, s);

    /* percent + bar + status, or the amber-barred statement */
    bh = CR_SCALE(6, s);
    if (bh < 4) bh = 4;
    if (dv.Percent < 0)
    {
        ULONG li;
        CrFillRect(S, mx, y, CR_SCALE(4, s) < 1 ? 1 : CR_SCALE(4, s), statPx * 29 / 10, pal[CrPalWarning]);
        for (li = 0; li < dv.Lines; li++)
        {
            CrDrawText(S, Res, CrFaceBody, mx + CR_SCALE(18, s), y + 2,
                       (li == 0) ? text : dim, T[dv.Line[li]]);
            y += statPx * 145 / 100;
        }
        y += statPx * 3 / 10 + CR_SCALE(22, s);
    }
    else
    {
        {
            ULONG n = (ULONG)CrFmtUInt(buf, RTL_NUMBER_OF(buf), (ULONG)dv.Percent);
            if (n < RTL_NUMBER_OF(buf) - 1) { buf[n] = L'%'; buf[n + 1] = UNICODE_NULL; }
        }
        CrDrawText(S, Res, CrFaceTitle, mx, y, text, buf);
        y += pctPx * 122 / 100;
        CrFillRectRounded(S, mx, y, cw, bh, track, style.Gradient ? bh / 2 : 0);
        if (dv.Percent > 0)
            CrFillRectRounded(S, mx, y, cw * dv.Percent / 100, bh, accent, style.Gradient ? bh / 2 : 0);
        y += bh + statPx * 9 / 10;
        CrDrawText(S, Res, CrFaceBody, mx, y, dim, T[dv.Line[0]]);
        y += statPx * 14 / 10 + CR_SCALE(22, s);
    }

    /* technical panel */
    pad = CR_SCALE(22, s);
    ph = style.Panel3 ? (labPx * 11 / 10 + valPx * 29 / 10 + CR_SCALE(22, s))
                      : (labPx * 11 / 10 + valPx * 19 / 10 + CR_SCALE(20, s));
    CrFillRectRounded(S, mx, y, cw, ph, panel, style.Gradient ? CR_SCALE(10, s) : 0);
    if (style.Panel3)
    {
        LONG c0 = mx + pad, c1 = mx + cw * 385 / 1000, c2 = mx + cw * 72 / 100;
        LONG vy = y + pad * 7 / 10 + labPx * 15 / 10;
        CrDrawText(S, Res, CrFaceLabel, c0, y + pad * 7 / 10, dim, T[CrStr_l_stop]);
        CrDrawText(S, Res, CrFaceLabel, c1, y + pad * 7 / 10, dim, T[CrStr_l_inc]);
        CrDrawText(S, Res, CrFaceLabel, c2, y + pad * 7 / 10, dim, T[CrStr_l_build]);
        if (Report->SymbolicName && Report->SymbolicName[0])
            CrDrawAnsi(S, Res, CrFaceBody, c0, vy, text, Report->SymbolicName);
        CrFmtHex(buf, RTL_NUMBER_OF(buf), Report->BugCheckCode, 8, TRUE);
        CrDrawText(S, Res, CrFaceBody, c0, vy + valPx * 12 / 10, text, buf);
        CrFmtIncident(buf, RTL_NUMBER_OF(buf), Report->BuildNumber, Report->IncidentHash);
        CrDrawText(S, Res, CrFaceBody, c1, vy, text, buf);
        buf[0] = L'5'; buf[1] = L'.'; buf[2] = L'0'; buf[3] = L'.';
        CrFmtUInt(&buf[4], RTL_NUMBER_OF(buf) - 4,
                  Report->LbiRevision ? Report->LbiRevision : Report->BuildNumber);
        CrDrawText(S, Res, CrFaceBody, c2, vy, text, buf);
    }
    else
    {
        LONG vy = y + pad * 6 / 10 + labPx * 15 / 10;
        LONG bw;
        CrDrawText(S, Res, CrFaceLabel, mx + pad, y + pad * 6 / 10, dim, T[CrStr_l_stop]);
        CrFmtHex(buf, RTL_NUMBER_OF(buf), Report->BugCheckCode, 8, TRUE);
        CrDrawText(S, Res, CrFaceBody, mx + pad, vy, text, buf);
        buf[0] = L'5'; buf[1] = L'.'; buf[2] = L'0'; buf[3] = L'.';
        CrFmtUInt(&buf[4], RTL_NUMBER_OF(buf) - 4,
                  Report->LbiRevision ? Report->LbiRevision : Report->BuildNumber);
        bw = CrTextWidthN(Res, CrFaceBody, buf, 0xFFFFFFFF, 0);
        CrDrawText(S, Res, CrFaceBody, mx + cw - pad - bw, vy, text, buf);
    }
    y += ph;

    /* footer pinned to the bottom of the content block */
    {
        LONG fy = H - CR_SCALE(46, s);
        LONG fw;
        const WCHAR *fr = (Report->Dump.State == KiCrashDumpSaved) ? T[CrStr_foot_r_done] : T[CrStr_foot_r];
        if (fy < y + CR_SCALE(18, s)) fy = y + CR_SCALE(18, s);
        CrDrawText(S, Res, CrFaceFooter, mx, fy, footcol, T[CrStr_foot_l]);
        fw = CrTextWidthN(Res, CrFaceFooter, fr, 0xFFFFFFFF, 0);
        CrDrawText(S, Res, CrFaceFooter, mx + cw - fw, fy, footcol, fr);
    }

    if (S->Flush)
        S->Flush(S->FlushContext, 0, 0, S->Width, S->Height);
}

/* ------------------------------------------------------------------------- *
 *  Validation and entry points.
 * ------------------------------------------------------------------------- */

static
BOOLEAN
CrValidateLinear32(
    _In_ PCKI_CRASH_SURFACE S)
{
    if (S->Kind != KiCrashSurfaceLinear32 || S->BitsPerPixel != 32)
        return FALSE;
    if (S->Base == NULL || S->Width == 0 || S->Height == 0)
        return FALSE;
    if ((ULONGLONG)S->Stride < (ULONGLONG)S->Width * sizeof(ULONG))
        return FALSE;
    return TRUE;
}

BOOLEAN
NTAPI
KiCrashRenderFrame(
    _In_ PCKI_CRASH_REPORT Report,
    _In_ const KI_CRASH_PROFILE *Profile,
    _In_ PCKI_CRASH_SURFACE Surface)
{
    const CR_RESOURCES *Res = CrResources();

    if (Report == NULL || Profile == NULL || Surface == NULL)
        return FALSE;
    if (Res == NULL || Res->Ready != CR_RESOURCES_READY)
        return FALSE;

    switch (Surface->Tier)
    {
        case KiCrashTierG1:
            if (!CrValidateLinear32(Surface))
                return FALSE;
            if (!Res->FaceValid[CrFaceTitle] || !Res->FaceValid[CrFaceBody] ||
                !Res->FaceValid[CrFaceBrand])
                return FALSE;
            /* TODO: developer-mode split layout (render_dev/render_dev_split);
             * the normal layout with the dev palette is the first-pass fallback */
            CrRenderNormalG1(Report, Profile, Surface, Res);
            return TRUE;

        case KiCrashTierG1Reduced:
            /* TODO: flat 16-palette variant (no gradient, no rounded corners) */
            return FALSE;
        case KiCrashTierG2:
            /* TODO: VGA planar 16-colour bitmap tier */
            return FALSE;
        case KiCrashTierG3:
            /* TODO: 80x25 text tier (text_* strings) */
            return FALSE;
        default:
            return FALSE;
    }
}

VOID
NTAPI
KiCrashRenderProgress(
    _In_ PCKI_CRASH_REPORT Report,
    _In_ const KI_CRASH_PROFILE *Profile,
    _In_ PCKI_CRASH_SURFACE Surface)
{
    const CR_RESOURCES *Res = CrResources();

    if (Report == NULL || Profile == NULL || Surface == NULL)
        return;
    if (Res == NULL || Res->Ready != CR_RESOURCES_READY)
        return;
    if (Surface->Tier != KiCrashTierG1 || !CrValidateLinear32(Surface))
        return;
    /* TODO: repaint only the progress band once its rectangle is cached from the
     * frame layout; the full repaint is correct but does more work than needed */
    if (!Res->FaceValid[CrFaceTitle] || !Res->FaceValid[CrFaceBody] || !Res->FaceValid[CrFaceBrand])
        return;
    CrRenderNormalG1(Report, Profile, Surface, Res);
}

/* EOF */
