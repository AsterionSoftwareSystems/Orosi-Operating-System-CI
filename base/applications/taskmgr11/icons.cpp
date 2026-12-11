/*
 * PROJECT:     Orosi Task Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Icon drawing. The semantic icons (navigation rail, context
 *              menu actions) are the Orosi Forma icons packaged in
 *              taskmgr11.rc under the Windows resource contract IDs
 *              (30652..30769); the window chrome glyphs (chevrons, close,
 *              minimise, maximise, restore, check mark, menu lines, pause,
 *              ellipsis, search) are plain geometry drawn with GDI+.
 *              No third-party artwork is embedded or loaded. Glyphs that
 *              have no Orosi design yet draw nothing (see FormaIconId).
 * COPYRIGHT:   Copyright 2026 Ahmed Arif <arif193@gmail.com>
 *              Copyright 2026 Leeway Open Software
 */

#include "app.h"

using namespace Gdiplus;

/* Orosi Forma icon for a semantic glyph, 0 when the glyph is window chrome
   (drawn as geometry) or has no Orosi design yet (drawn as nothing).
   The outline set exists in two strokes: 30750..30759 dark strokes for the
   light theme, 30760..30769 light strokes for the dark theme. */
static UINT
FormaIconId(IconId icon, BOOL dark)
{
    const UINT o = dark ? 30760 : 30750;
    switch (icon)
    {
    case IC_PROCESSES:  return o + 0;   /* window                       */
    case IC_PERF:       return o + 1;   /* pulse                        */
    case IC_HISTORY:    return o + 2;   /* puzzle piece                 */
    case IC_SENSORS:    return o + 3;   /* processor                    */
    case IC_DETAILS:    return o + 4;   /* window with dots             */
    case IC_STARTUP:    return o + 5;   /* performance indicator        */
    case IC_RUNTASK:    return o + 7;   /* window with panel            */
    case IC_OPENFOLDER: return o + 9;   /* briefcase                    */
    case IC_USERS:      return 30656;   /* user                         */
    case IC_SERVICES:   return 30654;   /* service gear                 */
    case IC_SETTINGS:   return 30653;   /* gears                        */
    case IC_WINDOW:     return 30655;   /* simple window                */
    case IC_OPENAPP:    return 30652;   /* application window           */
    case IC_COPY:       return 30665;   /* overlapping windows          */
    /* No Orosi design yet: efficiency mode, disconnect, sign out,
       disable, refresh. Recorded as "requiere diseño Orosi" in the
       integration manifest; nothing is drawn in their place. */
    case IC_LEAF:
    case IC_DISCONNECT:
    case IC_SIGNOUT:
    case IC_DISABLE:
    case IC_REFRESH:
    default:
        return 0;
    }
}

/* Small lookup cache of loaded icons keyed by resource id and pixel size.
   The icons are loaded LR_SHARED, so a lookup miss once the cache is full
   costs a system cache hit, never a leaked handle; shared icons are not
   destroyed. */
struct IconSlot
{
    UINT  id;
    int   size;
    HICON icon;
};
static IconSlot s_icons[96];
static int      s_iconCount;

static HICON
LoadFormaIcon(UINT id, int size)
{
    for (int i = 0; i < s_iconCount; ++i)
        if (s_icons[i].id == id && s_icons[i].size == size)
            return s_icons[i].icon;

    HICON h = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(id),
                                IMAGE_ICON, size, size, LR_DEFAULTCOLOR | LR_SHARED);
    if (s_iconCount < (int)_countof(s_icons))
    {
        s_icons[s_iconCount].id = id;
        s_icons[s_iconCount].size = size;
        s_icons[s_iconCount].icon = h;
        ++s_iconCount;
    }
    return h;
}

/* Window chrome glyphs in a 24 x 24 unit box, stroked with the text colour. */
static BOOL
DrawChromeGlyph(Graphics& g, Pen& pen, SolidBrush& brush, IconId icon)
{
    switch (icon)
    {
    case IC_HAMBURGER:
        g.DrawLine(&pen, 3.0f, 6.0f, 21.0f, 6.0f);
        g.DrawLine(&pen, 3.0f, 12.0f, 21.0f, 12.0f);
        g.DrawLine(&pen, 3.0f, 18.0f, 21.0f, 18.0f);
        return TRUE;
    case IC_CHEV_R:
    {
        PointF p[3] = { PointF(9.0f, 6.0f), PointF(15.0f, 12.0f), PointF(9.0f, 18.0f) };
        g.DrawLines(&pen, p, 3);
        return TRUE;
    }
    case IC_CHEV_D:
    {
        PointF p[3] = { PointF(6.0f, 9.0f), PointF(12.0f, 15.0f), PointF(18.0f, 9.0f) };
        g.DrawLines(&pen, p, 3);
        return TRUE;
    }
    case IC_CHEV_U:
    {
        PointF p[3] = { PointF(6.0f, 15.0f), PointF(12.0f, 9.0f), PointF(18.0f, 15.0f) };
        g.DrawLines(&pen, p, 3);
        return TRUE;
    }
    case IC_MORE:
    {
        const float r = pen.GetWidth();
        g.FillEllipse(&brush, 5.0f - r, 12.0f - r, 2 * r, 2 * r);
        g.FillEllipse(&brush, 12.0f - r, 12.0f - r, 2 * r, 2 * r);
        g.FillEllipse(&brush, 19.0f - r, 12.0f - r, 2 * r, 2 * r);
        return TRUE;
    }
    case IC_MIN:
        g.DrawLine(&pen, 5.0f, 12.0f, 19.0f, 12.0f);
        return TRUE;
    case IC_MAX:
        g.DrawRectangle(&pen, 5.0f, 5.0f, 14.0f, 14.0f);
        return TRUE;
    case IC_RESTORE:
    {
        g.DrawRectangle(&pen, 5.0f, 9.0f, 10.0f, 10.0f);
        PointF p[4] = { PointF(9.0f, 9.0f), PointF(9.0f, 5.0f), PointF(19.0f, 5.0f), PointF(19.0f, 15.0f) };
        g.DrawLines(&pen, p, 4);
        g.DrawLine(&pen, 19.0f, 15.0f, 15.0f, 15.0f);
        return TRUE;
    }
    case IC_CLOSE:
    case IC_ENDTASK:
        g.DrawLine(&pen, 6.0f, 6.0f, 18.0f, 18.0f);
        g.DrawLine(&pen, 18.0f, 6.0f, 6.0f, 18.0f);
        return TRUE;
    case IC_CHECK:
    case IC_ENABLE:
    {
        PointF p[3] = { PointF(4.0f, 12.0f), PointF(10.0f, 18.0f), PointF(20.0f, 6.0f) };
        g.DrawLines(&pen, p, 3);
        return TRUE;
    }
    case IC_PAUSE:
        g.FillRectangle(&brush, 6.0f, 4.0f, 4.0f, 16.0f);
        g.FillRectangle(&brush, 14.0f, 4.0f, 4.0f, 16.0f);
        return TRUE;
    case IC_SEARCH:
        g.DrawEllipse(&pen, 4.0f, 4.0f, 13.0f, 13.0f);
        g.DrawLine(&pen, 15.5f, 15.5f, 21.0f, 21.0f);
        return TRUE;
    default:
        return FALSE;
    }
}

void DrawGlyph(HDC dc, const RECT& r, IconId icon, COLORREF c)
{
    if (icon == IC_NONE || icon == IC_COUNT)
        return;

    int w = r.right - r.left, h = r.bottom - r.top;
    int s = w < h ? w : h;
    if (s <= 0)
        return;
    int x = r.left + (w - s) / 2;
    int y = r.top + (h - s) / 2;

    UINT id = FormaIconId(icon, g_t.dark);
    if (id)
    {
        HICON ico = LoadFormaIcon(id, s);
        if (ico)
            DrawIconEx(dc, x, y, ico, s, s, 0, NULL, DI_NORMAL);
        return;
    }

    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);

    /* stroke weight: 2/24 of the box, kept readable at tiny sizes */
    float lw = s / 12.0f;
    if (lw < 1.2f) lw = 1.2f;
    Pen pen(GP(c), lw);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush brush(GP(c));

    /* 24-unit box -> pixel box */
    Matrix m;
    m.Translate((float)x, (float)y);
    m.Scale(s / 24.0f, s / 24.0f);
    g.SetTransform(&m);

    DrawChromeGlyph(g, pen, brush, icon);
}
