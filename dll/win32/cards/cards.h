/*
 * ReactOS Cards
 *
 * Copyright (C) 2003  Filip Navara <xnavara@volny.org>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

/*
 * 52 card faces +
 * 12 card backs +
 * X Sign +
 * O Sign +
 * FreeCard +
 * Joker
 */
#define MAX_CARD_BITMAPS    68

#define ectFACES            0
#define ectBACKS            1
#define ectINVERTED         2
#define ectEMPTY            3
#define ectERASE            4
#define ectEMPTYNOBG        5
#define ectREDX             6
#define ectGREENO           7
#define ectSAVEEDGESMASK    0x80000000

/* Card set geometry. The set (deck art x suits) is chosen at cdtInit; see cards.rc for the ID bases. */
#define CARDSET_FRENCH_WIDTH     72  /* The original Microsoft cards are 71px wide */
#define CARDSET_FRENCH_HEIGHT    112
#define CARDSET_BAVARIAN_WIDTH   110
#define CARDSET_BAVARIAN_HEIGHT  198
#define CARDSET_BAVARIAN_BASE    100 /* resource ID offset of the Bavarian suits */
#define CARDSET_CLASSIC_BASE     200 /* resource ID offset of the classic renewed deck */

extern INT g_CardWidth, g_CardHeight;
#define CARD_WIDTH  g_CardWidth
#define CARD_HEIGHT g_CardHeight

#define ISREDCARD(x)    (x >= 13 && x <= 39)

BOOL WINAPI cdtInit(int *width, int *height);
BOOL WINAPI cdtDraw(HDC hdc, int x, int y, int card, int type, DWORD color);
BOOL WINAPI cdtDrawExt(HDC hdc, int x, int y, int dx, int dy, int card, int suit, DWORD color);
BOOL WINAPI cdtAnimate(HDC hdc, int cardback, int x, int y, int frame);
void WINAPI cdtTerm(void);
