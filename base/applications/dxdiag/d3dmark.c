/*
 * PROJECT:     LiberNT DirectX Diagnostic Tool
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Rotating 3D Orosi badge drawn by the Direct3D tests
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <stdarg.h>
#include <math.h>
#include <windef.h>

#include "d3dmark.h"

/*
 * The badge is a bevelled coin carrying the two strokes of the Orosi mark
 * (media/graphics/branding/libernt-mark.svg) raised on both faces. The mesh is
 * generated here, with smooth vertex normals, and drawn back to front because
 * the tests run with the depth buffer off and without culling.
 */

#define MARK_POLYGONS 2
#define MARK_CORNERS 6
#define MARK_INNER_CORNER 2
#define MARK_SEGMENTS 20
#define MARK_TRIANGLES (D3DTEST_MARK_VERTEX_COUNT / 3)
#define MARK_CENTER_X 203.5f
#define MARK_CENTER_Y 178.0f
#define MARK_GLYPH_SCALE (1.5f / 407.0f)
#define MARK_RADIUS 1.3f
#define MARK_BEVEL 0.1f
#define MARK_HALF_THICKNESS 0.18f
#define MARK_RING_INNER 1.12f
#define MARK_GLYPH_HEIGHT 0.07f
#define MARK_CAMERA_DISTANCE 4.6f
#define MARK_AMBIENT 0.55f
#define MARK_DIFFUSE 0.45f
#define MARK_TWO_PI 6.28318530718f

typedef struct
{
    FLOAT x;
    FLOAT y;
} MARK_POINT;

typedef struct
{
    FLOAT x;
    FLOAT y;
    FLOAT z;
} MARK_VECTOR;

typedef struct
{
    FLOAT CosX;
    FLOAT SinX;
    FLOAT CosY;
    FLOAT SinY;
    FLOAT CenterX;
    FLOAT CenterY;
    FLOAT Focal;
} MARK_FRAME;

typedef struct
{
    MARK_VECTOR Position[3];
    MARK_VECTOR Normal[3];
    const BYTE *Color;
    UINT Layer;
    FLOAT Depth;
} MARK_TRIANGLE;

typedef struct
{
    const MARK_FRAME *Frame;
    MARK_TRIANGLE Triangles[MARK_TRIANGLES];
    UINT Count;
} MARK_SCENE;

/* The two strokes of the mark; the inner corner of each comes third */
static const MARK_POINT MarkOutline[MARK_POLYGONS][MARK_CORNERS] =
{
    {{0.0f, 60.0f}, {88.0f, 60.0f}, {88.0f, 268.0f}, {299.0f, 268.0f}, {299.0f, 356.0f}, {0.0f, 356.0f}},
    {{407.0f, 296.0f}, {319.0f, 296.0f}, {319.0f, 89.0f}, {108.0f, 89.0f}, {108.0f, 0.0f}, {407.0f, 0.0f}},
};

static const MARK_VECTOR MarkLight = {-0.2491f, 0.4983f, -0.8305f};
static const BYTE MarkColorFace[3] = {0x0a, 0x3a, 0x6e};
static const BYTE MarkColorRing[3] = {0x01, 0x61, 0xb6};
static const BYTE MarkColorGlyph[3] = {0xe8, 0xf1, 0xfa};

/* Profile of the rim: radius and height of the bevel start, the side start, and their smoothed normals */
static const FLOAT MarkProfile[4][4] =
{
    {MARK_RADIUS - MARK_BEVEL, MARK_HALF_THICKNESS, 0.383f, 0.924f},
    {MARK_RADIUS, MARK_HALF_THICKNESS - MARK_BEVEL, 0.924f, 0.383f},
    {MARK_RADIUS, -(MARK_HALF_THICKNESS - MARK_BEVEL), 0.924f, -0.383f},
    {MARK_RADIUS - MARK_BEVEL, -MARK_HALF_THICKNESS, 0.383f, -0.924f},
};

static MARK_VECTOR MarkVec(FLOAT x, FLOAT y, FLOAT z)
{
    MARK_VECTOR Vector;

    Vector.x = x;
    Vector.y = y;
    Vector.z = z;
    return Vector;
}

static MARK_VECTOR MarkRotate(const MARK_FRAME *Frame, FLOAT x, FLOAT y, FLOAT z)
{
    MARK_VECTOR Result;
    FLOAT Turned = -x * Frame->SinY + z * Frame->CosY;

    Result.x = x * Frame->CosY + z * Frame->SinY;
    Result.y = y * Frame->CosX - Turned * Frame->SinX;
    Result.z = y * Frame->SinX + Turned * Frame->CosX;
    return Result;
}

static DWORD MarkShade(const MARK_FRAME *Frame, MARK_VECTOR Normal, const BYTE *Color)
{
    MARK_VECTOR Turned = MarkRotate(Frame, Normal.x, Normal.y, Normal.z);
    FLOAT Lit = Turned.x * MarkLight.x + Turned.y * MarkLight.y + Turned.z * MarkLight.z;
    FLOAT Intensity = (MARK_AMBIENT + MARK_DIFFUSE * Lit) / (MARK_AMBIENT - MARK_DIFFUSE * MarkLight.z);
    DWORD Result = 0xff000000;
    UINT i;

    if (Intensity < 0.25f)
        Intensity = 0.25f;
    for (i = 0; i < 3; ++i)
    {
        FLOAT Channel = Color[i] * Intensity + 0.5f;

        Result |= (DWORD)(Channel > 255.0f ? 255.0f : Channel) << (16 - 8 * i);
    }
    return Result;
}

static VOID MarkAdd(MARK_SCENE *Scene, UINT Layer, const BYTE *Color,
                    MARK_VECTOR P0, MARK_VECTOR N0, MARK_VECTOR P1, MARK_VECTOR N1, MARK_VECTOR P2, MARK_VECTOR N2)
{
    MARK_TRIANGLE *Triangle;

    if (Scene->Count >= MARK_TRIANGLES)
        return;
    Triangle = &Scene->Triangles[Scene->Count++];
    Triangle->Position[0] = P0;
    Triangle->Position[1] = P1;
    Triangle->Position[2] = P2;
    Triangle->Normal[0] = N0;
    Triangle->Normal[1] = N1;
    Triangle->Normal[2] = N2;
    Triangle->Color = Color;
    Triangle->Layer = Layer;
    Triangle->Depth = (MarkRotate(Scene->Frame, P0.x, P0.y, P0.z).z + MarkRotate(Scene->Frame, P1.x, P1.y, P1.z).z +
                       MarkRotate(Scene->Frame, P2.x, P2.y, P2.z).z) / 3.0f;
}

static MARK_VECTOR MarkRing(UINT Segment, FLOAT Radius, FLOAT z)
{
    FLOAT Angle = MARK_TWO_PI * (FLOAT)(Segment % MARK_SEGMENTS) / (FLOAT)MARK_SEGMENTS;

    return MarkVec(Radius * (FLOAT)cos(Angle), Radius * (FLOAT)sin(Angle), z);
}

static MARK_VECTOR MarkRadial(UINT Segment, FLOAT Radial, FLOAT Axial)
{
    MARK_VECTOR Direction = MarkRing(Segment, 1.0f, 0.0f);

    return MarkVec(Direction.x * Radial, Direction.y * Radial, Axial);
}

/* One face of the coin: the dark disc inside, the ring outside it */
static VOID MarkAddFace(MARK_SCENE *Scene, FLOAT Side, UINT Layer)
{
    FLOAT z = Side * MARK_HALF_THICKNESS;
    MARK_VECTOR Normal = MarkVec(0.0f, 0.0f, Side);
    UINT i;

    for (i = 0; i < MARK_SEGMENTS; ++i)
    {
        MARK_VECTOR A = MarkRing(i, MARK_RING_INNER, z), B = MarkRing(i + 1, MARK_RING_INNER, z);
        MARK_VECTOR C = MarkRing(i, MARK_RADIUS - MARK_BEVEL, z), D = MarkRing(i + 1, MARK_RADIUS - MARK_BEVEL, z);

        MarkAdd(Scene, Layer, MarkColorFace, MarkVec(0.0f, 0.0f, z), Normal, A, Normal, B, Normal);
        MarkAdd(Scene, Layer, MarkColorRing, A, Normal, C, Normal, B, Normal);
        MarkAdd(Scene, Layer, MarkColorRing, B, Normal, C, Normal, D, Normal);
    }
}

/* The bevel, the side and the second bevel, smooth between segments */
static VOID MarkAddRim(MARK_SCENE *Scene, UINT Layer)
{
    UINT Segment, Band;

    for (Segment = 0; Segment < MARK_SEGMENTS; ++Segment)
    {
        for (Band = 0; Band < 3; ++Band)
        {
            const FLOAT *Top = MarkProfile[Band], *Bottom = MarkProfile[Band + 1];
            MARK_VECTOR P00 = MarkRadial(Segment, Top[0], Top[1]), P01 = MarkRadial(Segment + 1, Top[0], Top[1]);
            MARK_VECTOR P10 = MarkRadial(Segment, Bottom[0], Bottom[1]), P11 = MarkRadial(Segment + 1, Bottom[0], Bottom[1]);
            MARK_VECTOR N00 = MarkRadial(Segment, Top[2], Top[3]), N01 = MarkRadial(Segment + 1, Top[2], Top[3]);
            MARK_VECTOR N10 = MarkRadial(Segment, Bottom[2], Bottom[3]), N11 = MarkRadial(Segment + 1, Bottom[2], Bottom[3]);

            MarkAdd(Scene, Layer, MarkColorRing, P00, N00, P01, N01, P10, N10);
            MarkAdd(Scene, Layer, MarkColorRing, P01, N01, P11, N11, P10, N10);
        }
    }
}

static MARK_VECTOR MarkGlyphPoint(UINT Polygon, UINT Corner, FLOAT Mirror, FLOAT z)
{
    const MARK_POINT *Point = &MarkOutline[Polygon][Corner % MARK_CORNERS];

    return MarkVec((Point->x - MARK_CENTER_X) * MARK_GLYPH_SCALE * Mirror, (MARK_CENTER_Y - Point->y) * MARK_GLYPH_SCALE, z);
}

/* The two strokes of the mark raised from one face; the side facing away from the viewer reads mirrored */
static VOID MarkAddGlyph(MARK_SCENE *Scene, FLOAT Side, UINT WallLayer, UINT CapLayer)
{
    FLOAT Mirror = Side < 0.0f ? 1.0f : -1.0f;
    FLOAT Base = Side * MARK_HALF_THICKNESS, Top = Side * (MARK_HALF_THICKNESS + MARK_GLYPH_HEIGHT);
    MARK_VECTOR Cap = MarkVec(0.0f, 0.0f, Side);
    UINT Polygon, Corner;

    for (Polygon = 0; Polygon < MARK_POLYGONS; ++Polygon)
    {
        FLOAT Area = 0.0f;

        for (Corner = 0; Corner < MARK_CORNERS; ++Corner)
        {
            MARK_VECTOR A = MarkGlyphPoint(Polygon, Corner, Mirror, 0.0f);
            MARK_VECTOR B = MarkGlyphPoint(Polygon, Corner + 1, Mirror, 0.0f);

            Area += A.x * B.y - B.x * A.y;
        }
        for (Corner = 0; Corner < MARK_CORNERS; ++Corner)
        {
            MARK_VECTOR A = MarkGlyphPoint(Polygon, Corner, Mirror, 0.0f);
            MARK_VECTOR B = MarkGlyphPoint(Polygon, Corner + 1, Mirror, 0.0f);
            FLOAT Length = (FLOAT)sqrt((B.x - A.x) * (B.x - A.x) + (B.y - A.y) * (B.y - A.y));
            FLOAT Outward = Area > 0.0f ? 1.0f / Length : -1.0f / Length;
            MARK_VECTOR Normal = MarkVec((B.y - A.y) * Outward, (A.x - B.x) * Outward, 0.0f);

            MarkAdd(Scene, WallLayer, MarkColorGlyph,
                    MarkVec(A.x, A.y, Base), Normal, MarkVec(B.x, B.y, Base), Normal, MarkVec(B.x, B.y, Top), Normal);
            MarkAdd(Scene, WallLayer, MarkColorGlyph,
                    MarkVec(A.x, A.y, Base), Normal, MarkVec(B.x, B.y, Top), Normal, MarkVec(A.x, A.y, Top), Normal);
        }
        for (Corner = MARK_INNER_CORNER + 1; Corner < MARK_INNER_CORNER + MARK_CORNERS - 1; ++Corner)
        {
            MARK_VECTOR A = MarkGlyphPoint(Polygon, MARK_INNER_CORNER, Mirror, Top);
            MARK_VECTOR B = MarkGlyphPoint(Polygon, Corner, Mirror, Top);
            MARK_VECTOR C = MarkGlyphPoint(Polygon, Corner + 1, Mirror, Top);

            MarkAdd(Scene, CapLayer, MarkColorGlyph, A, Cap, B, Cap, C, Cap);
        }
    }
}

static VOID MarkEmit(MARK_SCENE *Scene, PD3DTEST_VERTEX Vertex, MARK_VECTOR Point, MARK_VECTOR Normal, const BYTE *Color)
{
    const MARK_FRAME *Frame = Scene->Frame;
    MARK_VECTOR View = MarkRotate(Frame, Point.x, Point.y, Point.z);
    FLOAT Depth = View.z + MARK_CAMERA_DISTANCE;

    Vertex->x = Frame->CenterX + View.x * Frame->Focal / Depth;
    Vertex->y = Frame->CenterY - View.y * Frame->Focal / Depth;
    Vertex->z = (Depth - 2.0f) * 0.25f;
    Vertex->rhw = 1.0f / Depth;
    Vertex->color = MarkShade(Frame, Normal, Color);
}

/* Back to front: by layer, then by the depth of the triangle inside the layer */
static BOOL MarkBehind(const MARK_TRIANGLE *First, const MARK_TRIANGLE *Second)
{
    if (First->Layer != Second->Layer)
        return First->Layer < Second->Layer;
    return First->Depth > Second->Depth;
}

static UINT MarkOutput(MARK_SCENE *Scene, PD3DTEST_VERTEX Vertices)
{
    UINT i, j, Count = 0;

    for (i = 1; i < Scene->Count; ++i)
    {
        MARK_TRIANGLE Current = Scene->Triangles[i];

        for (j = i; j > 0 && MarkBehind(&Current, &Scene->Triangles[j - 1]); --j)
            Scene->Triangles[j] = Scene->Triangles[j - 1];
        Scene->Triangles[j] = Current;
    }
    for (i = 0; i < Scene->Count; ++i)
    {
        const MARK_TRIANGLE *Triangle = &Scene->Triangles[i];

        for (j = 0; j < 3; ++j)
            MarkEmit(Scene, &Vertices[Count++], Triangle->Position[j], Triangle->Normal[j], Triangle->Color);
    }
    return Count;
}

UINT D3DTestBuildMark(PD3DTEST_VERTEX Vertices, DWORD Elapsed, UINT Width, UINT Height)
{
    MARK_SCENE Scene;
    MARK_FRAME Frame;
    FLOAT Angle, EyeDepth, Near, Far;

    Angle = (FLOAT)Elapsed * 0.0015f;
    Frame.CosX = (FLOAT)cos(Angle * 0.7f);
    Frame.SinX = (FLOAT)sin(Angle * 0.7f);
    Frame.CosY = (FLOAT)cos(Angle);
    Frame.SinY = (FLOAT)sin(Angle);
    Frame.CenterX = (FLOAT)Width * 0.5f;
    Frame.CenterY = (FLOAT)Height * 0.5f;
    Frame.Focal = (FLOAT)(Width < Height ? Width : Height) * 1.2f;

    EyeDepth = -MARK_CAMERA_DISTANCE * Frame.CosX * Frame.CosY;
    Near = EyeDepth < 0.0f ? -1.0f : 1.0f;
    Far = -Near;

    Scene.Frame = &Frame;
    Scene.Count = 0;
    MarkAddGlyph(&Scene, Far, 0, 0);
    MarkAddFace(&Scene, Far, 1);
    MarkAddRim(&Scene, 2);
    MarkAddFace(&Scene, Near, 3);
    MarkAddGlyph(&Scene, Near, 4, 5);
    return MarkOutput(&Scene, Vertices);
}

VOID D3DTestToClipSpace(PD3DTEST_CLIP_VERTEX Output, const D3DTEST_VERTEX *Input, UINT Count, UINT Width, UINT Height)
{
    UINT i;

    for (i = 0; i < Count; ++i)
    {
        Output[i].Position[0] = Input[i].x * 2.0f / (FLOAT)Width - 1.0f;
        Output[i].Position[1] = 1.0f - Input[i].y * 2.0f / (FLOAT)Height;
        Output[i].Position[2] = Input[i].z;
        Output[i].Position[3] = 1.0f;
        Output[i].Color[0] = (FLOAT)((Input[i].color >> 16) & 0xff) / 255.0f;
        Output[i].Color[1] = (FLOAT)((Input[i].color >> 8) & 0xff) / 255.0f;
        Output[i].Color[2] = (FLOAT)(Input[i].color & 0xff) / 255.0f;
        Output[i].Color[3] = (FLOAT)(Input[i].color >> 24) / 255.0f;
    }
}
