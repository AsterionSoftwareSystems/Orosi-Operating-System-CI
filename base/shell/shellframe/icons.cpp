/*
 * PROJECT:     LiberNT Shell Frame
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Orosi Forma icons rendered from their SVG data (fill and stroke)
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "shellframe.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

namespace ShellFrame
{

struct ICON_SOURCE
{
    LPCWSTR Name;
    const char *Svg;
};

extern const ICON_SOURCE IconSources[];
extern const unsigned IconSourceCount;

struct ICON_CACHE
{
    Gdiplus::GraphicsPath *Path;
    float ViewBox;
};

static ICON_CACHE *Cache;
static SRWLOCK CacheLock = SRWLOCK_INIT;
static LONG StartupCount;
static ULONG_PTR GdiplusToken;

static const char *
SkipSeparators(const char *p)
{
    while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

static BOOL
ReadNumber(const char **cursor, float *value)
{
    const char *p = SkipSeparators(*cursor);
    char buffer[32];
    int length = 0;
    BOOL dot = FALSE, exponent = FALSE;

    if (*p == '-' || *p == '+')
        buffer[length++] = *p++;
    while (length < (int)sizeof(buffer) - 1)
    {
        if (*p >= '0' && *p <= '9')
            buffer[length++] = *p++;
        else if (*p == '.' && !dot && !exponent)
        {
            dot = TRUE;
            buffer[length++] = *p++;
        }
        else if ((*p == 'e' || *p == 'E') && !exponent && length)
        {
            exponent = TRUE;
            buffer[length++] = *p++;
            if (*p == '-' || *p == '+')
                buffer[length++] = *p++;
        }
        else
            break;
    }
    if (!length || (length == 1 && (buffer[0] == '-' || buffer[0] == '+')))
        return FALSE;
    buffer[length] = 0;
    *value = (float)atof(buffer);
    *cursor = p;
    return TRUE;
}

static BOOL
ReadFlag(const char **cursor, BOOL *flag)
{
    const char *p = SkipSeparators(*cursor);

    if (*p != '0' && *p != '1')
        return FALSE;
    *flag = *p == '1';
    *cursor = p + 1;
    return TRUE;
}

static void
AddSvgArc(Gdiplus::GraphicsPath *path, float x0, float y0, float rx, float ry,
          BOOL large, BOOL sweep, float x1, float y1)
{
    const float pi = 3.14159265358979f;
    float dx, dy, lambda, num, den, co, cxp, cyp, th1, th2, delta;

    rx = fabsf(rx);
    ry = fabsf(ry);
    if (rx == 0.0f || ry == 0.0f || (x0 == x1 && y0 == y1))
    {
        path->AddLine(x0, y0, x1, y1);
        return;
    }
    dx = (x0 - x1) / 2.0f;
    dy = (y0 - y1) / 2.0f;
    lambda = dx * dx / (rx * rx) + dy * dy / (ry * ry);
    if (lambda > 1.0f)
    {
        lambda = sqrtf(lambda);
        rx *= lambda;
        ry *= lambda;
    }
    num = rx * rx * ry * ry - rx * rx * dy * dy - ry * ry * dx * dx;
    den = rx * rx * dy * dy + ry * ry * dx * dx;
    co = den > 0.0f && num > 0.0f ? sqrtf(num / den) : 0.0f;
    if (large == sweep)
        co = -co;
    cxp = co * rx * dy / ry;
    cyp = -co * ry * dx / rx;
    th1 = atan2f((dy - cyp) / ry, (dx - cxp) / rx);
    th2 = atan2f((-dy - cyp) / ry, (-dx - cxp) / rx);
    delta = th2 - th1;
    if (sweep && delta < 0.0f)
        delta += 2.0f * pi;
    else if (!sweep && delta > 0.0f)
        delta -= 2.0f * pi;
    path->AddArc((x0 + x1) / 2.0f + cxp - rx, (y0 + y1) / 2.0f + cyp - ry, 2.0f * rx, 2.0f * ry,
                 th1 * 180.0f / pi, delta * 180.0f / pi);
}

static void
ParsePathData(const char *p, Gdiplus::GraphicsPath *path)
{
    float x = 0.0f, y = 0.0f, startX = 0.0f, startY = 0.0f, ctrlX = 0.0f, ctrlY = 0.0f;
    char command = 0, previous = 0;

    for (;;)
    {
        float a[6];
        BOOL large, sweep;

        p = SkipSeparators(p);
        if (!*p || *p == '"')
            break;
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))
            command = *p++;
        switch (command)
        {
            case 'M':
            case 'm':
                if (!ReadNumber(&p, &a[0]) || !ReadNumber(&p, &a[1]))
                    return;
                if (command == 'm')
                {
                    a[0] += x;
                    a[1] += y;
                }
                path->StartFigure();
                x = startX = a[0];
                y = startY = a[1];
                command = command == 'm' ? 'l' : 'L';
                break;
            case 'L':
            case 'l':
                if (!ReadNumber(&p, &a[0]) || !ReadNumber(&p, &a[1]))
                    return;
                if (command == 'l')
                {
                    a[0] += x;
                    a[1] += y;
                }
                path->AddLine(x, y, a[0], a[1]);
                x = a[0];
                y = a[1];
                break;
            case 'H':
            case 'h':
                if (!ReadNumber(&p, &a[0]))
                    return;
                if (command == 'h')
                    a[0] += x;
                path->AddLine(x, y, a[0], y);
                x = a[0];
                break;
            case 'V':
            case 'v':
                if (!ReadNumber(&p, &a[0]))
                    return;
                if (command == 'v')
                    a[0] += y;
                path->AddLine(x, y, x, a[0]);
                y = a[0];
                break;
            case 'C':
            case 'c':
                for (int i = 0; i < 6; i++)
                {
                    if (!ReadNumber(&p, &a[i]))
                        return;
                    if (command == 'c')
                        a[i] += (i & 1) ? y : x;
                }
                path->AddBezier(x, y, a[0], a[1], a[2], a[3], a[4], a[5]);
                ctrlX = a[2];
                ctrlY = a[3];
                x = a[4];
                y = a[5];
                break;
            case 'S':
            case 's':
                for (int i = 0; i < 4; i++)
                {
                    if (!ReadNumber(&p, &a[i]))
                        return;
                    if (command == 's')
                        a[i] += (i & 1) ? y : x;
                }
                if (previous != 'C' && previous != 'c' && previous != 'S' && previous != 's')
                {
                    ctrlX = x;
                    ctrlY = y;
                }
                path->AddBezier(x, y, 2.0f * x - ctrlX, 2.0f * y - ctrlY, a[0], a[1], a[2], a[3]);
                ctrlX = a[0];
                ctrlY = a[1];
                x = a[2];
                y = a[3];
                break;
            case 'Q':
            case 'q':
                for (int i = 0; i < 4; i++)
                {
                    if (!ReadNumber(&p, &a[i]))
                        return;
                    if (command == 'q')
                        a[i] += (i & 1) ? y : x;
                }
                path->AddBezier(x, y, x + 2.0f * (a[0] - x) / 3.0f, y + 2.0f * (a[1] - y) / 3.0f,
                                a[2] + 2.0f * (a[0] - a[2]) / 3.0f, a[3] + 2.0f * (a[1] - a[3]) / 3.0f,
                                a[2], a[3]);
                x = a[2];
                y = a[3];
                break;
            case 'A':
            case 'a':
                if (!ReadNumber(&p, &a[0]) || !ReadNumber(&p, &a[1]) || !ReadNumber(&p, &a[2]) ||
                    !ReadFlag(&p, &large) || !ReadFlag(&p, &sweep) ||
                    !ReadNumber(&p, &a[3]) || !ReadNumber(&p, &a[4]))
                    return;
                if (command == 'a')
                {
                    a[3] += x;
                    a[4] += y;
                }
                AddSvgArc(path, x, y, a[0], a[1], large, sweep, a[3], a[4]);
                x = a[3];
                y = a[4];
                break;
            case 'Z':
            case 'z':
                path->CloseFigure();
                x = startX;
                y = startY;
                command = 0;
                break;
            default:
                return;
        }
        previous = command;
    }
}

static float
ParseViewBox(const char *svg)
{
    const char *p = strstr(svg, "viewBox=\"");
    float value[4];

    if (!p)
        return 0.0f;
    p += 9;
    for (int i = 0; i < 4; i++)
    {
        if (!ReadNumber(&p, &value[i]))
            return 0.0f;
    }
    return max(value[2], value[3]);
}

/* A group or shape state: affine transform (scale + translate), paint and stroke width */
struct SVG_STATE
{
    float sx, sy, tx, ty;
    BOOL fill, stroke;
    float width;
};

/* Find name="value" inside the tag [tag, end) and return the start of the value, or NULL */
static const char *
FindAttr(const char *tag, const char *end, const char *name)
{
    size_t length = strlen(name);

    for (const char *p = tag; p + length + 2 < end; p++)
    {
        if ((p[-1] == ' ') && !strncmp(p, name, length) && p[length] == '=' && p[length + 1] == '"')
            return p + length + 2;
    }
    return NULL;
}

static float
AttrNumber(const char *tag, const char *end, const char *name, float fallback)
{
    const char *p = FindAttr(tag, end, name);
    float value;

    return p && ReadNumber(&p, &value) ? value : fallback;
}

static BOOL
AttrPaint(const char *tag, const char *end, const char *name, BOOL inherited)
{
    const char *p = FindAttr(tag, end, name);

    if (!p)
        return inherited;
    return strncmp(p, "none", 4) != 0;
}

static void
ApplyTransform(const char *tag, const char *end, SVG_STATE *state)
{
    const char *p = FindAttr(tag, end, "transform");

    if (!p)
        return;
    while (*p && *p != '"')
    {
        float a, b;

        if (!strncmp(p, "translate(", 10))
        {
            p += 10;
            if (!ReadNumber(&p, &a))
                return;
            if (!ReadNumber(&p, &b))
                b = 0.0f;
            state->tx += state->sx * a;
            state->ty += state->sy * b;
        }
        else if (!strncmp(p, "scale(", 6))
        {
            p += 6;
            if (!ReadNumber(&p, &a))
                return;
            if (!ReadNumber(&p, &b))
                b = a;
            state->sx *= a;
            state->sy *= b;
        }
        else
        {
            p++;
            continue;
        }
        while (*p && *p != ')' && *p != '"')
            p++;
        if (*p == ')')
            p++;
    }
}

/*
 * Strokes are built here instead of with GraphicsPath::Widen: every flattened segment becomes a quad and
 * every vertex a round disc (round caps and joins), all with the same winding, so that one winding fill
 * of the result is the union. The GDI+ of the system does not depend on its widening code.
 */
static void
AddDisc(Gdiplus::GraphicsPath *out, float cx, float cy, float radius)
{
    Gdiplus::PointF points[16];

    for (int i = 0; i < 16; i++)
    {
        float angle = (float)i * 0.39269908f;   /* 2 pi / 16, same winding as the quads */

        points[i] = Gdiplus::PointF(cx + radius * cosf(angle), cy - radius * sinf(angle));
    }
    out->AddPolygon(points, 16);
}

static void
AddSegment(Gdiplus::GraphicsPath *out, const Gdiplus::PointF &a, const Gdiplus::PointF &b, float half)
{
    float dx = b.X - a.X, dy = b.Y - a.Y, length = sqrtf(dx * dx + dy * dy);
    Gdiplus::PointF quad[4];

    if (length > 0.0001f)
    {
        float nx = -dy / length * half, ny = dx / length * half;

        quad[0] = Gdiplus::PointF(a.X + nx, a.Y + ny);
        quad[1] = Gdiplus::PointF(b.X + nx, b.Y + ny);
        quad[2] = Gdiplus::PointF(b.X - nx, b.Y - ny);
        quad[3] = Gdiplus::PointF(a.X - nx, a.Y - ny);
        out->AddPolygon(quad, 4);
    }
    AddDisc(out, a.X, a.Y, half);
    AddDisc(out, b.X, b.Y, half);
}

static void
AddStroke(Gdiplus::GraphicsPath *out, Gdiplus::GraphicsPath &shape, float width)
{
    Gdiplus::GraphicsPath flat(Gdiplus::FillModeWinding);
    INT count;

    flat.AddPath(&shape, FALSE);
    flat.Flatten(NULL, 0.05f);
    count = flat.GetPointCount();
    if (count < 1 || width <= 0.0f)
        return;

    Gdiplus::PointF *points = new Gdiplus::PointF[count];
    BYTE *types = new BYTE[count];

    if (flat.GetPathPoints(points, count) == Gdiplus::Ok && flat.GetPathTypes(types, count) == Gdiplus::Ok)
    {
        float half = width / 2.0f;
        INT start = 0;

        for (INT i = 0; i < count; i++)
        {
            BOOL last;

            if ((types[i] & Gdiplus::PathPointTypePathTypeMask) == Gdiplus::PathPointTypeStart)
            {
                start = i;
                if (i == count - 1 || (types[i + 1] & Gdiplus::PathPointTypePathTypeMask) == Gdiplus::PathPointTypeStart)
                    AddDisc(out, points[i].X, points[i].Y, half);   /* a lone point is a dot */
                continue;
            }
            AddSegment(out, points[i - 1], points[i], half);
            last = (types[i] & Gdiplus::PathPointTypeCloseSubpath) != 0;
            if (last)
                AddSegment(out, points[i], points[start], half);
        }
    }
    delete[] points;
    delete[] types;
}

static void
AddShape(Gdiplus::GraphicsPath *out, Gdiplus::GraphicsPath &shape, const SVG_STATE &state)
{
    Gdiplus::Matrix matrix(state.sx, 0.0f, 0.0f, state.sy, state.tx, state.ty);
    float scale = fabsf(state.sx);

    shape.Transform(&matrix);
    if (state.fill)
        out->AddPath(&shape, FALSE);
    if (state.stroke && state.width > 0.0f)
        AddStroke(out, shape, state.width * scale);
}

/*
 * Orosi Forma icons are stroke style: <g> groups with fill/stroke/transform, and path, circle and
 * rect shapes. Strokes are widened to outlines so that the result is a single filled path.
 */
static Gdiplus::GraphicsPath *
BuildPath(const char *svg)
{
    Gdiplus::GraphicsPath *out = new Gdiplus::GraphicsPath(Gdiplus::FillModeWinding);
    SVG_STATE stack[16], state = { 1.0f, 1.0f, 0.0f, 0.0f, TRUE, FALSE, 1.0f };
    int depth = 0;
    const char *p = svg;

    while ((p = strchr(p, '<')) != NULL)
    {
        const char *end = strchr(p, '>');
        BOOL selfClose;

        if (!end)
            break;
        selfClose = end[-1] == '/';
        if (!strncmp(p, "</g", 3))
        {
            if (depth > 0)
                state = stack[--depth];
        }
        else if (!strncmp(p, "<g ", 3) || !strncmp(p, "<g>", 3))
        {
            if (depth < 16)
                stack[depth++] = state;
            ApplyTransform(p, end, &state);
            state.fill = AttrPaint(p, end, "fill", state.fill);
            state.stroke = AttrPaint(p, end, "stroke", state.stroke);
            state.width = AttrNumber(p, end, "stroke-width", state.width);
            if (selfClose && depth > 0)
                state = stack[--depth];
        }
        else if (!strncmp(p, "<path ", 6) || !strncmp(p, "<circle ", 8) || !strncmp(p, "<rect ", 6))
        {
            SVG_STATE shape = state;
            Gdiplus::GraphicsPath path(Gdiplus::FillModeWinding);

            ApplyTransform(p, end, &shape);
            shape.fill = AttrPaint(p, end, "fill", shape.fill);
            shape.stroke = AttrPaint(p, end, "stroke", shape.stroke);
            shape.width = AttrNumber(p, end, "stroke-width", shape.width);
            if (p[1] == 'p')
            {
                const char *d = FindAttr(p, end, "d");
                if (d)
                    ParsePathData(d, &path);
            }
            else if (p[1] == 'c')
            {
                float cx = AttrNumber(p, end, "cx", 0.0f), cy = AttrNumber(p, end, "cy", 0.0f);
                float r = AttrNumber(p, end, "r", 0.0f);
                path.AddEllipse(cx - r, cy - r, 2.0f * r, 2.0f * r);
            }
            else
            {
                float x = AttrNumber(p, end, "x", 0.0f), y = AttrNumber(p, end, "y", 0.0f);
                float w = AttrNumber(p, end, "width", 0.0f), h = AttrNumber(p, end, "height", 0.0f);
                float rx = AttrNumber(p, end, "rx", 0.0f), ry = AttrNumber(p, end, "ry", rx);

                if (rx > w / 2.0f)
                    rx = w / 2.0f;
                if (ry > h / 2.0f)
                    ry = h / 2.0f;
                if (rx > 0.0f && ry > 0.0f)
                {
                    path.AddArc(x, y, 2.0f * rx, 2.0f * ry, 180.0f, 90.0f);
                    path.AddArc(x + w - 2.0f * rx, y, 2.0f * rx, 2.0f * ry, 270.0f, 90.0f);
                    path.AddArc(x + w - 2.0f * rx, y + h - 2.0f * ry, 2.0f * rx, 2.0f * ry, 0.0f, 90.0f);
                    path.AddArc(x, y + h - 2.0f * ry, 2.0f * rx, 2.0f * ry, 90.0f, 90.0f);
                    path.CloseFigure();
                }
                else
                    path.AddRectangle(Gdiplus::RectF(x, y, w, h));
            }
            AddShape(out, path, shape);
        }
        p = end + 1;
    }
    return out;
}

static Gdiplus::GraphicsPath *
LookupIcon(LPCWSTR name, float *viewBox)
{
    for (unsigned i = 0; i < IconSourceCount; i++)
    {
        if (lstrcmpW(IconSources[i].Name, name))
            continue;
        if (!Cache)
            Cache = (ICON_CACHE *)calloc(IconSourceCount, sizeof(*Cache));
        if (!Cache)
            return NULL;
        if (!Cache[i].Path)
        {
            Cache[i].ViewBox = ParseViewBox(IconSources[i].Svg);
            Cache[i].Path = BuildPath(IconSources[i].Svg);
        }
        *viewBox = Cache[i].ViewBox;
        return Cache[i].Path;
    }
    return NULL;
}

Gdiplus::GraphicsPath *
IconPath(LPCWSTR name, float *viewBox)
{
    Gdiplus::GraphicsPath *path;

    AcquireSRWLockExclusive(&CacheLock);
    path = LookupIcon(name, viewBox);
    ReleaseSRWLockExclusive(&CacheLock);
    return path;
}

void
FillIcon(Gdiplus::Graphics &graphics, LPCWSTR name, const Gdiplus::RectF &rc, COLORREF color)
{
    float viewBox = 0.0f;
    Gdiplus::GraphicsPath *path;
    Gdiplus::SolidBrush brush(Gdiplus::Color(255, GetRValue(color), GetGValue(color), GetBValue(color)));
    Gdiplus::GraphicsState state;
    float scale;

    AcquireSRWLockExclusive(&CacheLock);
    path = LookupIcon(name, &viewBox);
    if (path && viewBox > 0.0f)
    {
        scale = min(rc.Width, rc.Height) / viewBox;
        state = graphics.Save();
        graphics.TranslateTransform(rc.X + (rc.Width - viewBox * scale) / 2.0f,
                                    rc.Y + (rc.Height - viewBox * scale) / 2.0f);
        graphics.ScaleTransform(scale, scale);
        graphics.FillPath(&brush, path);
        graphics.Restore(state);
    }
    ReleaseSRWLockExclusive(&CacheLock);
}

HICON
CreateGlyphIcon(LPCWSTR name, int size, COLORREF color)
{
    Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);
    Gdiplus::BitmapData data;
    Gdiplus::Rect rect(0, 0, size, size);
    BITMAPINFO info = {};
    ICONINFO icon = {};
    PBYTE colors = NULL, mask;
    HICON result = NULL;

    {
        Gdiplus::Graphics graphics(&bitmap);
        graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        FillIcon(graphics, name, Gdiplus::RectF(0.0f, 0.0f, (float)size, (float)size), color);
    }

    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    mask = (PBYTE)calloc(size, ((size + 15) / 16) * 2);
    icon.fIcon = TRUE;
    icon.hbmColor = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, (void **)&colors, NULL, 0);
    icon.hbmMask = mask ? CreateBitmap(size, size, 1, 1, mask) : NULL;
    if (icon.hbmColor && icon.hbmMask &&
        bitmap.LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &data) == Gdiplus::Ok)
    {
        for (int y = 0; y < size; y++)
            CopyMemory(colors + y * size * 4, (PBYTE)data.Scan0 + y * data.Stride, size * 4);
        bitmap.UnlockBits(&data);
        result = CreateIconIndirect(&icon);
    }
    if (icon.hbmColor)
        DeleteObject(icon.hbmColor);
    if (icon.hbmMask)
        DeleteObject(icon.hbmMask);
    free(mask);
    return result;
}

BOOL
Startup()
{
    BOOL started = TRUE;

    AcquireSRWLockExclusive(&CacheLock);
    if (!StartupCount)
    {
        Gdiplus::GdiplusStartupInput input;
        started = Gdiplus::GdiplusStartup(&GdiplusToken, &input, NULL) == Gdiplus::Ok;
    }
    if (started)
        StartupCount++;
    ReleaseSRWLockExclusive(&CacheLock);
    return started;
}

void
Shutdown()
{
    AcquireSRWLockExclusive(&CacheLock);
    if (StartupCount && !--StartupCount)
    {
        if (Cache)
        {
            for (unsigned i = 0; i < IconSourceCount; i++)
                delete Cache[i].Path;
            free(Cache);
            Cache = NULL;
        }
        Gdiplus::GdiplusShutdown(GdiplusToken);
        GdiplusToken = 0;
    }
    ReleaseSRWLockExclusive(&CacheLock);
}

}
