/*
 * PROJECT:     Orosi audio libraries
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Audio taper between a volume slider and the level of a KS volume node
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Level = Maximum + 35 * log10(c + (1 - c) * Slider), c so that Slider 0 is Minimum.
 * Measured on Windows 11 26100. Levels are in 1/65536 dB. Integers only, for kernel mode.
 */
#pragma once

#define VOLUME_CURVE_SLIDER_MAX 0xffff

/* 35 * log10(2) dB */
#define VOLUME_CURVE_OCTAVE 690491

/* Gain is a fraction of 2^32, 1 to 2^32. Returns the level below the maximum, 0 or less. */
static __inline LONGLONG
VolumeCurveLevelFromGain(ULONGLONG Gain)
{
    LONG Octaves = 0, Index;
    LONGLONG Log;

    while (Gain < 0x100000000ULL)
    {
        Gain <<= 1;
        Octaves--;
    }

    /* The mantissa has 31 bits, so that its square fits */
    Gain >>= 1;
    Log = Octaves;
    for (Index = 0; Index < 24; Index++)
    {
        Gain = (Gain * Gain) >> 31;
        Log *= 2;
        if (Gain >= 0x100000000ULL)
        {
            Gain >>= 1;
            Log++;
        }
    }
    return (Log * VOLUME_CURVE_OCTAVE) / (1 << 24);
}

static __inline ULONGLONG
VolumeCurveGainFromLevel(LONGLONG Level)
{
    ULONGLONG Low = 1, High = 0x100000000ULL, Middle;

    while (Low < High)
    {
        Middle = (Low + High) / 2;
        if (VolumeCurveLevelFromGain(Middle) < Level)
            Low = Middle + 1;
        else
            High = Middle;
    }
    return Low;
}

static __inline LONG
VolumeCurveLevelFromSlider(ULONG Slider, LONG Minimum, LONG Maximum)
{
    LONGLONG Span = (LONGLONG)Maximum - Minimum, Level;
    ULONGLONG Lowest;

    if (Slider == 0)
        return Minimum;
    if (Slider >= VOLUME_CURVE_SLIDER_MAX)
        return Maximum;

    Lowest = VolumeCurveGainFromLevel(-Span);
    Level = VolumeCurveLevelFromGain(Lowest + (0x100000000ULL - Lowest) * Slider / VOLUME_CURVE_SLIDER_MAX);
    return (Level < -Span) ? Minimum : (LONG)(Maximum + Level);
}

static __inline ULONG
VolumeCurveSliderFromLevel(LONG Level, LONG Minimum, LONG Maximum)
{
    ULONGLONG Lowest, Gain;

    if (Level <= Minimum)
        return 0;
    if (Level >= Maximum)
        return VOLUME_CURVE_SLIDER_MAX;

    Lowest = VolumeCurveGainFromLevel((LONGLONG)Minimum - Maximum);
    Gain = VolumeCurveGainFromLevel((LONGLONG)Level - Maximum);
    if (Gain <= Lowest)
        return 0;
    return (ULONG)(((Gain - Lowest) * VOLUME_CURVE_SLIDER_MAX + (0x100000000ULL - Lowest) / 2) /
                   (0x100000000ULL - Lowest));
}
