/*
 * PROJECT:     LiberNT personalization
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Writer for the per-user accent colour registry model
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Model measured on Windows 11 26100 (one accent change, all values):
 *   HKCU\Software\Microsoft\Windows\DWM
 *     ColorizationColor, ColorizationAfterglow  ARGB, alpha from the theme
 *     ColorizationColorBalance 0x59, AfterglowBalance 0xa, BlurBalance 1
 *     AccentColor                               ABGR, alpha FF
 *   HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Accent
 *     AccentPalette    8 x RGBA, entry 3 is the shade Windows keeps
 *     StartColorMenu   ABGR of palette entry 4
 *     AccentColorMenu  same value as AccentColor
 */

#pragma once

#include <windows.h>

#define ACCENT_PALETTE_SIZE 32
#define ACCENT_PREVALENCE_KEEP 0xFFFFFFFFu

typedef struct _ACCENT_COLOR
{
    COLORREF Accent;                    /* RGB the theme asked for */
    BYTE Alpha;                         /* ColorizationColor alpha */
    BOOL HasPalette;                    /* theme gave the palette itself */
    BYTE Palette[ACCENT_PALETTE_SIZE];
    DWORD Prevalence;                   /* 0, 1 or ACCENT_PREVALENCE_KEEP */
} ACCENT_COLOR;

static __inline HRESULT
AccentColorWrite(const ACCENT_COLOR *Accent)
{
    UNREFERENCED_PARAMETER(Accent);
    return E_NOTIMPL;
}
