/* Private contract between the shell32 namespace tree control and its custom draw clients (explorerframe) */
#ifndef _NSTCDRAW_H
#define _NSTCDRAW_H

/* Returned from INameSpaceTreeControlCustomDraw::ItemPrePaint when the client paints a glyph at the right edge of the
 * row: the label stops before it */
#define NSTC_CDRF_RESERVE_GLYPH 0x00010000

#endif
