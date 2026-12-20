/*
 * PROJECT:     Orosi Mobility Center
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The volume tile, kept apart from the power code
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

VOID Volume_Open(VOID);
VOID Volume_Close(VOID);
BOOL Volume_GetLevel(float *pLevel);
BOOL Volume_GetMute(BOOL *pbMute);
VOID Volume_SetLevel(float Level);
VOID Volume_SetMute(BOOL bMute);
