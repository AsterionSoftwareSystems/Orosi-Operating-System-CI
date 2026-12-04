/*
 * PROJECT:     Orosi Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck presentation engine: boot-built constants, palettes and
 *              fixed-point helpers (Phase I, steps S3/S4).
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * Design authority: hive BUGCHECK-PRESENTATION-SPEC.md (SS4-SS6), DESIGN.md SS3-SS6,
 * palette data generated from mockups/out/palettes16.json. Crash-path rules
 * (DESIGN.md SS7, charter SS3/SS5): no heap, no pageable data, NO float - fixed
 * point only, bounds-checked blits, never a nested bugcheck. This header holds
 * read-only constant data prepared while the system is healthy; nothing here
 * allocates or reads the registry/locale at crash time.
 *
 * Naming: all symbols are CR_/Cr-prefixed and local to the presentation engine
 * (crashpres.c). The report struct (KI_CRASH_REPORT) and the output surface are
 * Ryan mvx2's S1 contract and are included from <ke/crashscr.h> once frozen;
 * this header deliberately defines none of them.
 */

#pragma once

/* ------------------------------------------------------------------------- *
 *  Fixed point (16.16). The reference grid is 1280x800 design units; the
 *  global scale s = min(W/1280, H/800) and every position/size derived from it
 *  is accumulated in 16.16. inbvgop.c uses float constants at boot; those must
 *  NOT be copied into the crash path (TECH-PLAN step 4).
 * ------------------------------------------------------------------------- */

typedef LONG CR_FIX;                         /* Q16.16 signed fixed point      */

#define CR_FRAC_BITS   16
#define CR_ONE         (1L << CR_FRAC_BITS)   /* 1.0 in Q16.16                 */
#define CR_HALF        (CR_ONE >> 1)

#define CR_FROM_INT(i) ((CR_FIX)((LONG)(i) << CR_FRAC_BITS))
#define CR_TO_INT(f)   ((LONG)((f) >> CR_FRAC_BITS))                 /* floor  */
#define CR_ROUND(f)    ((LONG)(((f) + CR_HALF) >> CR_FRAC_BITS))     /* nearest*/

/* Product/quotient via a 64-bit intermediate so a 16.16 * 16.16 does not
 * overflow. All operands stay well inside LONG range for our geometry. */
#define CR_MUL(a, b)   ((CR_FIX)(((LONGLONG)(a) * (LONGLONG)(b)) >> CR_FRAC_BITS))
#define CR_DIV(a, b)   ((CR_FIX)((((LONGLONG)(a)) << CR_FRAC_BITS) / (LONGLONG)(b)))

/* Scale a design-unit integer by the fixed-point scale s (also Q16.16). */
#define CR_SCALE(units, s)  CR_TO_INT(CR_MUL(CR_FROM_INT(units), (s)))

/* s = min(W/1280, H/800) in Q16.16, computed without float. */
#define CR_REF_W  1280
#define CR_REF_H  800

/* ------------------------------------------------------------------------- *
 *  Styles, modes, language, tier. Mode/style/lang mirror the boot-cached
 *  KiCrashScreenMode/Style/Lang (MODES.md SS3). Tier is the probe result
 *  (DESIGN.md SS6). If S1 defines equivalents, these reconcile to them.
 * ------------------------------------------------------------------------- */

typedef enum _CR_STYLE
{
    CrStyleOrosi = 0,       /* default (every edition except Server)          */
    CrStyleObsidian = 1,
    CrStyleServer = 2,      /* default on Server SKUs                         */
    CrStyleDev = 3,         /* developer-mode slate (not user-selectable)     */
    CrStyleCount = 4
} CR_STYLE;

typedef enum _CR_MODE
{
    CrModeNormal = 0,
    CrModeDeveloper = 1
} CR_MODE;

typedef enum _CR_LANG
{
    CrLangEnUs = 0,
    CrLangEsEs = 1,
    CrLangCount = 2
} CR_LANG;

typedef enum _CR_TIER
{
    CrTierG0 = 0,   /* linear FB, 32bpp, direct writes, pre-rasterised atlas  */
    CrTierG1 = 1,   /* same FB via 16-entry palette, AA by palette blend      */
    CrTierG2 = 2,   /* VGA 640x480 planar, 16 colours, 8x13 bitmap font       */
    CrTierG3 = 3,   /* text emergency 80x25 + serial transcript               */
    CrTierSerialOnly = 4
} CR_TIER;

/* ------------------------------------------------------------------------- *
 *  Colour. G0 true-colour tokens are 0x00RRGGBB (native row blit). The 16
 *  palette entries (G1/G2) are the DESIGN.md SS5 table, generated from
 *  mockups/out/palettes16.json; entries 6-12 are the blend ramp that stands
 *  in for anti-aliasing on the indexed path.
 * ------------------------------------------------------------------------- */

typedef enum _CR_PAL
{
    CrPalBg = 0,            /* background                                     */
    CrPalPanel = 1,
    CrPalTrack = 2,         /* progress-bar track                             */
    CrPalAccent = 3,        /* bar fill, logo                                 */
    CrPalText = 4,
    CrPalSecondary = 5,
    CrPalTextBg25 = 6,      /* text over bg, 25% coverage ramp                */
    CrPalTextBg50 = 7,
    CrPalTextBg75 = 8,
    CrPalSecBg50 = 9,       /* secondary over bg, 50%                         */
    CrPalTextPanel50 = 10,  /* text over panel, 50%                           */
    CrPalSecPanel50 = 11,   /* secondary over panel, 50%                      */
    CrPalAccentBg50 = 12,   /* accent over bg, 50%                            */
    CrPalWarning = 13,      /* amber (dump not saved)                         */
    CrPalBlack = 14,
    CrPalDarkBg = 15,       /* darkened bg (gradient low end / shadow)        */
    CrPalCount = 16
} CR_PAL;

/* 0x00RRGGBB, indexed [CR_STYLE][CR_PAL]. Read-only; one row per style. */
static const ULONG CrPalette16[CrStyleCount][CrPalCount] =
{
    /* CrStyleOrosi */
    { 0x00143A78, 0x000E2854, 0x0037507A, 0x00A8D9FF, 0x00FFFFFF, 0x00AAC4EA,
      0x00C4CEDD, 0x008A9CBC, 0x004F6B9A, 0x005F7FB1, 0x008694AA, 0x005C769F,
      0x005E8ABC, 0x00F2B84B, 0x00000000, 0x000A1D3C },
    /* CrStyleObsidian */
    { 0x00171E29, 0x00222D3C, 0x003A4657, 0x008AAFF1, 0x00F2F5FA, 0x00A3AFC0,
      0x00BBBFC6, 0x00848A92, 0x004E545D, 0x005D6674, 0x008A919B, 0x00626E7E,
      0x0050668D, 0x00F2B84B, 0x00000000, 0x000C0F14 },
    /* CrStyleServer */
    { 0x00123F4E, 0x000E303D, 0x00355B68, 0x0090D7D9, 0x00F0FAFA, 0x00A4CBD0,
      0x00B8CBCF, 0x00819CA4, 0x004A6E79, 0x005B858F, 0x007F959C, 0x00597E86,
      0x00518B94, 0x00F2B84B, 0x00000000, 0x00092027 },
    /* CrStyleDev */
    { 0x00111B2A, 0x0018263A, 0x002F3845, 0x0092B9ED, 0x00F1F4F9, 0x009AA9BD,
      0x00B9BEC5, 0x00818892, 0x0049515E, 0x00566274, 0x00848D9A, 0x0059687C,
      0x00526A8C, 0x00F2B84B, 0x00000000, 0x00080E15 }
};

/* G0 gradient endpoints for the Orosi style (DESIGN.md SS5): top->bottom.
 * Gradient and rounded corners are G0-only; losing them never loses a field. */
#define CR_OROSI_GRAD_TOP     0x00174A94
#define CR_OROSI_GRAD_BOTTOM  0x00102650

/* ------------------------------------------------------------------------- *
 *  Geometry (design units on the 1280x800 reference, scaled by s). From
 *  DESIGN.md SS3 and BUGCHECK-PRESENTATION-SPEC.md SS5.2.
 * ------------------------------------------------------------------------- */

#define CR_CONTENT_MAX_W   1120     /* centred content column, max width      */
#define CR_TEXT_MIN_UNITS  15       /* never draw text below this (SS5.1)      */
#define CR_BAR_HEIGHT      6        /* progress bar height                    */

/* Vertical rhythm between the composition groups (SS5.2): logo->title,
 * title->progress, within progress group, progress->panel. */
#define CR_GAP_BRAND_TITLE   58
#define CR_GAP_TITLE_PROG    26
#define CR_GAP_PROG_INNER    22
#define CR_GAP_PROG_PANEL    42

/* Face sizes in design units (DESIGN.md SS4). Only the selected mode's faces
 * are rasterised at boot (S3). */
#define CR_FACE_TITLE        48     /* Light: title, percentage digits        */
#define CR_FACE_BODY         21     /* Regular: explanation, status, values   */
#define CR_FACE_BRAND        21     /* Semibold letter-spaced: brand          */
#define CR_FACE_LABEL        15     /* Semibold: panel labels                 */
#define CR_FACE_FOOTER       15     /* Regular: footer                        */
#define CR_FACE_DEV_HEAD     28     /* Bold: dev heading, symbolic name       */
#define CR_FACE_DEV_HDR      21     /* Bold: dev header, percentage           */
#define CR_FACE_DEV_MONO     18     /* Mono (lucon): hex, paths               */

/* Developer split layout (MODES.md SS6 / SPEC SS5.3): left report pane width as
 * a percentage of total; below this many px per pane the console is dropped. */
#define CR_DEV_SPLIT_LEFT_PCT   46
#define CR_DEV_SPLIT_MIN_PANE   640

/* Dump progress states (SPEC SS5.7). Reconciled with S1's KiCrashScreenProgress
 * State enum (TECH-PLAN SS4); kept here so crashpres.c can repaint %/bar only. */
typedef enum _CR_PROGRESS_STATE
{
    CrProgPreparing = 0,    /* 0%, bar empty                                  */
    CrProgWriting = 1,      /* 1-99%, bar                                     */
    CrProgDone = 2,         /* 100% confirmed                                 */
    CrProgNoTarget = 3,     /* no dump target, record confirmed; no %/bar     */
    CrProgNoTargetNoRec = 4,/* no target and record not confirmed             */
    CrProgFailed = 5        /* writer started then errored/timed out          */
} CR_PROGRESS_STATE;

/* EOF */
