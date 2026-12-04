/*
 * PROJECT:     LiberNT Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Bugcheck (crash screen) configuration resolved at boot
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Bugcheck Modernization Phase I, step S7 (configuration interface). The crash
 * screen's mode, style and language are resolved once at boot into three cached
 * integers. The bugcheck path reads only these three and performs no registry,
 * pool, lock, filesystem or locale work, as required by the Phase I charter.
 *
 * Inputs, in increasing precedence:
 *   - build type: DEVELOPER on DBG builds, NORMAL on production builds;
 *   - edition:    style AUTO resolves to SERVER on server product types, else OROSI;
 *   - registry:   HKLM\SYSTEM\CurrentControlSet\Control\CrashControl values
 *                 DisplayParameters / CrashScreenStyle / CrashScreenLanguage, read
 *                 once at boot through CmControlVector (never at crash time);
 *   - boot option /CRASHSCREEN=NORMAL|DEVELOPER|TEXT, delivered through
 *                 KeLoaderBlock->LoadOptions on both boot paths (BIOS freeldr
 *                 FREELDR.INI Options=, and UEFI bootmgr/winload from BCD), and
 *                 wins over all of the above for the mode.
 *
 * Virtualization never selects a mode (owner directive 1063). A connected kernel
 * debugger does not change the mode here; it only adds the split layout later.
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* GLOBALS *******************************************************************/

/*
 * Raw CrashControl values, filled at boot by CmControlVector (see cmdata.c).
 * MAXULONG means the value was absent from the registry, so a default stands.
 */
ULONG KiCrashDisplayParameters = MAXULONG;
ULONG KiCrashScreenStyleReg = MAXULONG;
ULONG KiCrashScreenLangReg = MAXULONG;

/* Resolved, boot-cached configuration. The crash path reads only these three. */
ULONG KiCrashScreenMode = CRASH_SCREEN_MODE_NORMAL;
ULONG KiCrashScreenStyle = CRASH_SCREEN_STYLE_OROSI;
ULONG KiCrashScreenLang = CRASH_SCREEN_LANG_EN;

static BOOLEAN KiCrashScreenConfigResolved = FALSE;

/* FUNCTIONS *****************************************************************/

/*
 * Scan KeLoaderBlock->LoadOptions for /CRASHSCREEN=NORMAL|DEVELOPER|TEXT, using
 * the same tokeniser as KiIsScreenDebuggingEnabled (bug.c). Returns TRUE and the
 * mode when a recognised value is present; an unknown value is ignored so the
 * registry/default mode stands.
 */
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

            /* Recognised switch, unknown value: let the default/registry stand. */
            return FALSE;
        }

        Current += OptionLength;
    }

    return FALSE;
}

/*
 * Resolve the crash-screen configuration once, from boot-cached inputs only (no
 * registry/pool/lock). Idempotent. Call at the end of Phase 1 initialisation,
 * after CmControlVector has run and after SharedUserData->NtProductType is set;
 * the accessors below also trigger it on first use as a safety net.
 */
VOID
NTAPI
KeResolveCrashScreenConfig(VOID)
{
    ULONG Mode, Style, Lang, OptionMode;
    NT_PRODUCT_TYPE ProductType;

    if (KiCrashScreenConfigResolved)
        return;

    /* Defaults by build type. */
#if DBG
    Mode = CRASH_SCREEN_MODE_DEVELOPER;
#else
    Mode = CRASH_SCREEN_MODE_NORMAL;
#endif
    Style = CRASH_SCREEN_STYLE_AUTO;
    Lang = CRASH_SCREEN_LANG_EN;

    /* Registry overrides (read once at boot through CmControlVector). */
    if (KiCrashDisplayParameters != MAXULONG && KiCrashDisplayParameters != 0)
        Mode = CRASH_SCREEN_MODE_DEVELOPER;

    if (KiCrashScreenStyleReg != MAXULONG)
        Style = KiCrashScreenStyleReg;

    if (KiCrashScreenLangReg != MAXULONG)
        Lang = KiCrashScreenLangReg;

    /* Boot option wins for the mode (both freeldr and BCD paths land here). */
    if (KiGetCrashScreenLoadOption(&OptionMode))
        Mode = OptionMode;

    /* Resolve AUTO style from the product type (cached shared data, not registry). */
    if (Style == CRASH_SCREEN_STYLE_AUTO)
    {
        ProductType = SharedUserData->NtProductType;
        Style = (ProductType == NtProductLanManNt || ProductType == NtProductServer)
                ? CRASH_SCREEN_STYLE_SERVER
                : CRASH_SCREEN_STYLE_OROSI;
    }

    /* Clamp to the known range so the renderer can index its tables safely. */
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
