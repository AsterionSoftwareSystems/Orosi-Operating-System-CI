/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bugcheck crash-screen configuration resolved at boot
 * COPYRIGHT:   Copyright 2026 Leeway Open Software <281492504+LeewayOpenSoftware@users.noreply.github.com>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

ULONG KiCrashDisplayParameters = MAXULONG;
ULONG KiCrashScreenStyleReg = MAXULONG;
ULONG KiCrashScreenLangReg = MAXULONG;

ULONG KiCrashScreenMode = CRASH_SCREEN_MODE_NORMAL;
ULONG KiCrashScreenStyle = CRASH_SCREEN_STYLE_OROSI;
ULONG KiCrashScreenLang = CRASH_SCREEN_LANG_EN;

static BOOLEAN KiCrashScreenConfigResolved = FALSE;

/* FUNCTIONS *****************************************************************/

static
BOOLEAN
KiGetCrashScreenLoadOption(
    _Out_ PULONG Mode)
{
    static const CHAR Prefix[] = "CRASHSCREEN=";
    const SIZE_T PrefixLength = sizeof(Prefix) - sizeof(ANSI_NULL);
    PCSTR Current, Value;
    SIZE_T OptionLength, ValueLength;

    if (!KeLoaderBlock || !KeLoaderBlock->LoadOptions)
        return FALSE;

    Current = KeLoaderBlock->LoadOptions;
    while (*Current)
    {
        Current += strspn(Current, " \t/");
        OptionLength = strcspn(Current, " \t/");

        if (OptionLength > PrefixLength &&
            _strnicmp(Current, Prefix, PrefixLength) == 0)
        {
            Value = Current + PrefixLength;
            ValueLength = OptionLength - PrefixLength;

            if (ValueLength == 6 && _strnicmp(Value, "NORMAL", 6) == 0)
            {
                *Mode = CRASH_SCREEN_MODE_NORMAL;
                return TRUE;
            }
            if (ValueLength == 9 && _strnicmp(Value, "DEVELOPER", 9) == 0)
            {
                *Mode = CRASH_SCREEN_MODE_DEVELOPER;
                return TRUE;
            }
            if (ValueLength == 4 && _strnicmp(Value, "TEXT", 4) == 0)
            {
                *Mode = CRASH_SCREEN_MODE_TEXT;
                return TRUE;
            }

            return FALSE;
        }

        Current += OptionLength;
    }

    return FALSE;
}

VOID
NTAPI
KeResolveCrashScreenConfig(VOID)
{
    ULONG Mode, Style, Lang, OptionMode;
    NT_PRODUCT_TYPE ProductType;

    if (KiCrashScreenConfigResolved)
        return;

#if DBG
    Mode = CRASH_SCREEN_MODE_DEVELOPER;
#else
    Mode = CRASH_SCREEN_MODE_NORMAL;
#endif
    Style = CRASH_SCREEN_STYLE_AUTO;
    Lang = CRASH_SCREEN_LANG_EN;

    if (KiCrashDisplayParameters != MAXULONG && KiCrashDisplayParameters != 0)
        Mode = CRASH_SCREEN_MODE_DEVELOPER;

    if (KiCrashScreenStyleReg != MAXULONG)
        Style = KiCrashScreenStyleReg;

    if (KiCrashScreenLangReg != MAXULONG)
        Lang = KiCrashScreenLangReg;

    if (KiGetCrashScreenLoadOption(&OptionMode))
        Mode = OptionMode;

    if (Style == CRASH_SCREEN_STYLE_AUTO)
    {
        ProductType = SharedUserData->NtProductType;
        Style = (ProductType == NtProductLanManNt || ProductType == NtProductServer)
                ? CRASH_SCREEN_STYLE_SERVER
                : CRASH_SCREEN_STYLE_OROSI;
    }

    if (Mode > CRASH_SCREEN_MODE_TEXT)
        Mode = CRASH_SCREEN_MODE_NORMAL;
    if (Style < CRASH_SCREEN_STYLE_OROSI || Style > CRASH_SCREEN_STYLE_SERVER)
        Style = CRASH_SCREEN_STYLE_OROSI;
    if (Lang > CRASH_SCREEN_LANG_ES)
        Lang = CRASH_SCREEN_LANG_EN;

    KiCrashScreenMode = Mode;
    KiCrashScreenStyle = Style;
    KiCrashScreenLang = Lang;

    KiCrashScreenConfigResolved = TRUE;
}

ULONG
NTAPI
KeGetCrashScreenMode(VOID)
{
    /* Lazy net only: the eager boot call must run while LoadOptions is still valid. */
    if (!KiCrashScreenConfigResolved)
        KeResolveCrashScreenConfig();
    return KiCrashScreenMode;
}

ULONG
NTAPI
KeGetCrashScreenStyle(VOID)
{
    if (!KiCrashScreenConfigResolved)
        KeResolveCrashScreenConfig();
    return KiCrashScreenStyle;
}

ULONG
NTAPI
KeGetCrashScreenLang(VOID)
{
    if (!KiCrashScreenConfigResolved)
        KeResolveCrashScreenConfig();
    return KiCrashScreenLang;
}

/* EOF */
