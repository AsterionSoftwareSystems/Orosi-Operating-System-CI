/*
 * PROJECT:     ReactOS Win32k / Desktop Window Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Preserve caption and frame layout with its retained front surface
 */
#pragma once

typedef struct _DWM_CAPTION_CACHE
{
    RECTL Buttons[DWM_CAPTION_BUTTONS];
    RECTL FrameInsets;
    ULONG CornerRadius;
    ULONG State;
    ULONG Generation;
    BOOL Valid;
} DWM_CAPTION_CACHE;

static VOID
IntCompositionCaptionCache(DWM_CAPTION_CACHE *Cache, BOOL Held, ULONG Generation, DWM_WIN *Window)
{
    if (Held && Cache->Valid && Cache->Generation == Generation)
    {
        ULONG State = Window->CaptionState;
        ULONG InteractionMask = (1u << (DWM_CAPTION_BUTTONS * 3)) - 1;

        RtlCopyMemory(Window->CaptionButtons, Cache->Buttons, sizeof(Cache->Buttons));
        /* A maximized front has neither; its hidden border is cropped with the live values. */
        if (Cache->FrameInsets.left | Cache->FrameInsets.top | Cache->FrameInsets.right | Cache->FrameInsets.bottom)
            Window->FrameInsets = Cache->FrameInsets;
        if (Cache->CornerRadius != 0)
            Window->CornerRadius = Cache->CornerRadius;
        Window->CaptionState = Cache->State;
        if ((State & DWM_CAPTION_STATE_VALID) && (Cache->State & DWM_CAPTION_STATE_VALID))
            Window->CaptionState = (Cache->State & ~InteractionMask) | (State & InteractionMask);
    }
    else if (!Held)
    {
        RtlCopyMemory(Cache->Buttons, Window->CaptionButtons, sizeof(Cache->Buttons));
        Cache->FrameInsets = Window->FrameInsets;
        Cache->CornerRadius = Window->CornerRadius;
        Cache->State = Window->CaptionState;
        Cache->Generation = Generation;
        Cache->Valid = TRUE;
    }
}
