/*
 * PROJECT:     Orosi Common Controls
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Orosi-private messages of the list view and header controls
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#pragma once

#include <commctrl.h>

/* Minimum row height, in pixels, of a list view in details (report) view. wParam is the
 * height; 0 removes the minimum. The row is never smaller than the font and icon height.
 * The shell folder view uses it to match the Windows 11 File Explorer rows. */
#define LVM_OROSI_SETMINITEMHEIGHT  (LVM_FIRST + 0xF0)

/* Space, in pixels, between the column header and the first row of a list view in details
 * view. wParam is the gap; 0 removes it. */
#define LVM_OROSI_SETREPORTTOPGAP   (LVM_FIRST + 0xF1)

/* Vertical inset, in pixels, of the themed full-row selection, hot band and focus frame of a
 * list view in details view, from the top and from the bottom of the row. 0 fills the row.
 * lParam is how many pixels the band runs past the row bottom, into the next row. */
#define LVM_OROSI_SETROWBANDINSET   (LVM_FIRST + 0xF2)

/* wParam TRUE: a themed list view frames the focused item with a 1 px rounded rectangle in the
 * text color while focus cues are shown, also when the item is selected. FALSE: the default. */
#define LVM_OROSI_SETFOCUSFRAME     (LVM_FIRST + 0xF3)

/* Space, in pixels, between the left edge of a list view in details view and its first column,
 * the header included. wParam is the gap; 0 removes it. */
#define LVM_OROSI_SETREPORTLEFTGAP  (LVM_FIRST + 0xF4)

/* Minimum height, in pixels, of a header control. wParam is the height; 0 removes it.
 * The header is never smaller than its font height plus its border. */
#define HDM_OROSI_SETMINHEIGHT      (HDM_FIRST + 0x40)
