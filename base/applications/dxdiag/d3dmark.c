/*
 * PROJECT:     Orosi DirectX Diagnostic Tool
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Rotating 3D Orosi logo drawn by the Direct3D tests
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <stdarg.h>
#include <math.h>
#include <windef.h>

#include "d3dmark.h"

#ifndef C_ASSERT
#define C_ASSERT(e) typedef char __C_ASSERT__[(e) ? 1 : -1]
#endif

/*
 * The badge is the Orosi logo of the Start button, extruded: the arch frame and
 * three stacked wave layers. The outlines and the gradient colours come from
 * media/graphics/start-button/default.png (d3dmark_orosi.inc holds the mesh
 * built from it: points with the colour of the logo at that place, triangles
 * of the faces, and the outlines the side walls follow). The tests run with the
 * depth buffer off and without culling, so the triangles are drawn back to front.
 */

#define MARK_TRIANGLES (D3DTEST_MARK_VERTEX_COUNT / 3)
#define MARK_SCALE (2.2f / 471.0f)
#define MARK_CAMERA_DISTANCE 4.6f
#define MARK_WALL_MIN_DEPTH 0.09f
#define MARK_AMBIENT 0.55f
#define MARK_DIFFUSE 0.45f

typedef struct
{
    SHORT x;
    SHORT y;
    BYTE r;
    BYTE g;
    BYTE b;
    signed char nx; /* outward normal of the outline at this point, in hundredths, zero inside the face */
    signed char ny;
} OROSI_POINT;

typedef struct
{
    const OROSI_POINT *Points;
    const UINT16 *Triangles; /* three point indices each */
    const UINT16 *Loops;     /* the outlines: a length, then that many point indices; a zero ends the list */
    UINT TriangleCount;
    FLOAT HalfDepth;
} OROSI_PART;

#include "d3dmark_orosi.inc"

/* Faces, both sides, plus a quad of two triangles for every outline edge, must fit the vertex budget */
C_ASSERT(OROSI_TRIANGLE_TOTAL <= MARK_TRIANGLES);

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
    FLOAT x;
    FLOAT y;
    FLOAT z;
} MARK_VECTOR;

static const MARK_VECTOR MarkLight = {-0.2491f, 0.4983f, -0.8305f};

static MARK_VECTOR MarkRotate(const MARK_FRAME *Frame, FLOAT x, FLOAT y, FLOAT z)
{
    MARK_VECTOR Result;
    FLOAT Turned = -x * Frame->SinY + z * Frame->CosY;

    Result.x = x * Frame->CosY + z * Frame->SinY;
    Result.y = y * Frame->CosX - Turned * Frame->SinX;
    Result.z = y * Frame->SinX + Turned * Frame->CosX;
    return Result;
}

static DWORD MarkShade(const MARK_FRAME *Frame, FLOAT nx, FLOAT ny, FLOAT nz, const OROSI_POINT *Point)
{
    MARK_VECTOR Normal = MarkRotate(Frame, nx, ny, nz);
    FLOAT Lit = Normal.x * MarkLight.x + Normal.y * MarkLight.y + Normal.z * MarkLight.z;
    FLOAT Intensity = (MARK_AMBIENT + MARK_DIFFUSE * Lit) / (MARK_AMBIENT - MARK_DIFFUSE * MarkLight.z);
    FLOAT Channel[3];
    DWORD Result = 0xff000000;
    UINT i;

    if (Intensity < 0.3f)
        Intensity = 0.3f;
    Channel[0] = Point->r * Intensity + 0.5f;
    Channel[1] = Point->g * Intensity + 0.5f;
    Channel[2] = Point->b * Intensity + 0.5f;
    for (i = 0; i < 3; ++i)
        Result |= (DWORD)(Channel[i] > 255.0f ? 255.0f : Channel[i]) << (16 - 8 * i);
    return Result;
}

typedef struct
{
    const MARK_FRAME *Frame;
    PD3DTEST_VERTEX Out;
    FLOAT *Depth;
    UINT Triangles;
    BOOL Sheet;
} MARK_STAGE;

static VOID MarkVertex(MARK_STAGE *Stage, UINT Slot, const OROSI_POINT *Point, FLOAT z, FLOAT nx, FLOAT ny, FLOAT nz,
                       FLOAT *DepthSum)
{
    const MARK_FRAME *Frame = Stage->Frame;
    PD3DTEST_VERTEX Vertex = &Stage->Out[Stage->Triangles * 3 + Slot];
    MARK_VECTOR View = MarkRotate(Frame, (FLOAT)Point->x * MARK_SCALE, -(FLOAT)Point->y * MARK_SCALE, z);
    FLOAT Depth = View.z + MARK_CAMERA_DISTANCE;

    Vertex->x = Frame->CenterX + View.x * Frame->Focal / Depth;
    Vertex->y = Frame->CenterY - View.y * Frame->Focal / Depth;
    Vertex->z = (Depth - 2.0f) * 0.25f;
    Vertex->rhw = 1.0f / Depth;
    Vertex->color = MarkShade(Frame, nx, ny, nz, Point);
    *DepthSum += Depth;
}

static VOID MarkTriangle(MARK_STAGE *Stage, const OROSI_POINT *P0, FLOAT Z0, FLOAT N0x, FLOAT N0y, FLOAT N0z,
                         const OROSI_POINT *P1, FLOAT Z1, FLOAT N1x, FLOAT N1y, FLOAT N1z,
                         const OROSI_POINT *P2, FLOAT Z2, FLOAT N2x, FLOAT N2y, FLOAT N2z)
{
    FLOAT Sum = 0.0f;

    if (Stage->Triangles >= MARK_TRIANGLES)
        return;
    MarkVertex(Stage, 0, P0, Z0, N0x, N0y, N0z, &Sum);
    MarkVertex(Stage, 1, P1, Z1, N1x, N1y, N1z, &Sum);
    MarkVertex(Stage, 2, P2, Z2, N2x, N2y, N2z, &Sum);
    Stage->Depth[Stage->Triangles++] = Sum;
}

/*
 * The faces of one wave layer lie in one plane and the layers are parallel, so the layers
 * are painted in the order of their planes; sorting every triangle by its own corners mixed
 * the layers into a saw tooth when the mark was turned.
 */
static VOID MarkSheetDepth(MARK_STAGE *Stage, FLOAT z)
{
    MARK_VECTOR Plane;

    if (Stage->Sheet && Stage->Triangles)
    {
        Plane = MarkRotate(Stage->Frame, 0.0f, 0.0f, z);
        Stage->Depth[Stage->Triangles - 1] = 3.0f * (Plane.z + MARK_CAMERA_DISTANCE);
    }
}

static VOID MarkAddPart(MARK_STAGE *Stage, const OROSI_PART *Part)
{
    const UINT16 *Loop;
    UINT i;

    Stage->Sheet = Part->HalfDepth < MARK_WALL_MIN_DEPTH;
    for (i = 0; i < Part->TriangleCount; ++i)
    {
        const OROSI_POINT *P0 = &Part->Points[Part->Triangles[i * 3]];
        const OROSI_POINT *P1 = &Part->Points[Part->Triangles[i * 3 + 1]];
        const OROSI_POINT *P2 = &Part->Points[Part->Triangles[i * 3 + 2]];

        MarkTriangle(Stage, P0, Part->HalfDepth, 0, 0, 1, P1, Part->HalfDepth, 0, 0, 1, P2, Part->HalfDepth, 0, 0, 1);
        MarkSheetDepth(Stage, Part->HalfDepth);
        MarkTriangle(Stage, P0, -Part->HalfDepth, 0, 0, -1, P1, -Part->HalfDepth, 0, 0, -1, P2, -Part->HalfDepth, 0, 0, -1);
        MarkSheetDepth(Stage, -Part->HalfDepth);
    }

    /*
     * The side walls follow the outlines of the face; the normals of the points smooth them.
     * Only the frame has walls: the wave layers are thin sheets, and the zig-zag walls of
     * their raster outlines poked dark spikes through the layers in front of them.
     */
    if (Part->HalfDepth < MARK_WALL_MIN_DEPTH)
        return;
    for (Loop = Part->Loops; *Loop; Loop += *Loop + 1)
    {
        UINT Count = *Loop, k;

        for (k = 0; k < Count; ++k)
        {
            const OROSI_POINT *A = &Part->Points[Loop[1 + k]];
            const OROSI_POINT *B = &Part->Points[Loop[1 + (k + 1) % Count]];
            FLOAT Ax = A->nx / 100.0f, Ay = -A->ny / 100.0f, Bx = B->nx / 100.0f, By = -B->ny / 100.0f;
            FLOAT h = Part->HalfDepth;

            MarkTriangle(Stage, A, -h, Ax, Ay, 0, B, -h, Bx, By, 0, B, h, Bx, By, 0);
            MarkTriangle(Stage, A, -h, Ax, Ay, 0, B, h, Bx, By, 0, A, h, Ax, Ay, 0);
        }
    }
}

/* Back to front: the farthest triangle first */
static VOID MarkSort(UINT16 *Order, const FLOAT *Depth, UINT Count)
{
    UINT Gap, i, j;

    for (Gap = Count / 2; Gap > 0; Gap /= 2)
    {
        for (i = Gap; i < Count; ++i)
        {
            UINT16 Current = Order[i];

            for (j = i; j >= Gap && Depth[Order[j - Gap]] < Depth[Current]; j -= Gap)
                Order[j] = Order[j - Gap];
            Order[j] = Current;
        }
    }
}

UINT D3DTestBuildMark(PD3DTEST_VERTEX Vertices, DWORD Elapsed, UINT Width, UINT Height)
{
    MARK_FRAME Frame;
    MARK_STAGE Stage;
    FLOAT Depth[MARK_TRIANGLES];
    UINT16 Order[MARK_TRIANGLES];
    FLOAT Angle;
    UINT i, j;

    Angle = (FLOAT)Elapsed * 0.0015f;
    Frame.CosX = (FLOAT)cos(Angle * 0.7f);
    Frame.SinX = (FLOAT)sin(Angle * 0.7f);
    Frame.CosY = (FLOAT)cos(Angle);
    Frame.SinY = (FLOAT)sin(Angle);
    Frame.CenterX = (FLOAT)Width * 0.5f;
    Frame.CenterY = (FLOAT)Height * 0.5f;
    Frame.Focal = (FLOAT)(Width < Height ? Width : Height) * 1.2f;

    /* The part of the buffer the statistics fill afterwards holds the triangles until they are sorted */
    Stage.Frame = &Frame;
    Stage.Out = Vertices + D3DTEST_MARK_VERTEX_COUNT;
    Stage.Depth = Depth;
    Stage.Triangles = 0;
    Stage.Sheet = FALSE;
    for (i = 0; i < sizeof(OrosiParts) / sizeof(OrosiParts[0]); ++i)
        MarkAddPart(&Stage, &OrosiParts[i]);

    for (i = 0; i < Stage.Triangles; ++i)
        Order[i] = (UINT16)i;
    MarkSort(Order, Depth, Stage.Triangles);
    for (i = 0; i < Stage.Triangles; ++i)
    {
        for (j = 0; j < 3; ++j)
            Vertices[i * 3 + j] = Stage.Out[Order[i] * 3 + j];
    }
    return Stage.Triangles * 3;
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
