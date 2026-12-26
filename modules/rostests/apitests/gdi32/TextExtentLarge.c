/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for GetTextExtentExPointW with large fonts: same result before and after drawing, and no rendering cost
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

static const WCHAR s_Text[] = L"The quick brown fox jumps over 12 dogs";

static void Extent(HDC Dc, INT *Dx, SIZE *Size, INT *Fit, INT MaxExtent)
{
    BOOL Ret = GetTextExtentExPointW(Dc, s_Text, _countof(s_Text) - 1, MaxExtent, Fit, Dx, Size);
    ok(Ret, "GetTextExtentExPointW failed, error %lu\n", GetLastError());
}

static void Test_BeforeAndAfterDrawing(HDC Dc, PCWSTR Face, INT Height, LONG Weight)
{
    INT Dx1[_countof(s_Text)], Dx2[_countof(s_Text)], Fit1 = -1, Fit2 = -1, i;
    SIZE Size1, Size2;
    HFONT Font, Old;

    Font = CreateFontW(Height, 0, 0, 0, Weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, Face);
    ok(Font != NULL, "CreateFontW failed\n");
    Old = SelectObject(Dc, Font);

    /* The first call measures glyphs nobody has drawn at this size yet */
    Extent(Dc, Dx1, &Size1, &Fit1, -Height * 4);
    ExtTextOutW(Dc, 0, 0, 0, NULL, s_Text, _countof(s_Text) - 1, NULL);
    Extent(Dc, Dx2, &Size2, &Fit2, -Height * 4);

    ok(Size1.cx == Size2.cx && Size1.cy == Size2.cy, "%S %d %ld: size %ld x %ld before drawing, %ld x %ld after\n",
       Face, Height, Weight, Size1.cx, Size1.cy, Size2.cx, Size2.cy);
    ok(Fit1 == Fit2, "%S %d %ld: fit %d before drawing, %d after\n", Face, Height, Weight, Fit1, Fit2);
    /* Windows fills Dx only for the characters that fit */
    for (i = 0; i < Fit1 && i < Fit2; i++)
    {
        if (Dx1[i] != Dx2[i])
        {
            ok(0, "%S %d %ld: Dx[%d] %d before drawing, %d after\n", Face, Height, Weight, i, Dx1[i], Dx2[i]);
            break;
        }
    }
    ok(Fit1 > 0 && Dx1[Fit1 - 1] <= -Height * 4, "%S %d %ld: Dx[%d] %d, extent %d\n",
       Face, Height, Weight, Fit1 - 1, Fit1 > 0 ? Dx1[Fit1 - 1] : 0, -Height * 4);
    ok(Fit1 > 0 && Fit1 < _countof(s_Text) - 1, "%S %d %ld: fit %d\n", Face, Height, Weight, Fit1);

    SelectObject(Dc, Old);
    DeleteObject(Font);
}

static void Test_LargeFontCost(HDC Dc)
{
    INT Dx[_countof(s_Text)], Fit, i;
    SIZE Size, Small;
    HFONT Font, Old;
    DWORD Start, Time;

    Font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
    Old = SelectObject(Dc, Font);
    Extent(Dc, Dx, &Small, &Fit, 0);
    SelectObject(Dc, Old);
    DeleteObject(Font);

    /* GDI+ measures at the design size, about 2048 pixels */
    Font = CreateFontW(-2048, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
    Old = SelectObject(Dc, Font);
    Start = GetTickCount();
    for (i = 0; i < 20; i++)
        Extent(Dc, Dx, &Size, &Fit, 0);
    Time = GetTickCount() - Start;
    SelectObject(Dc, Old);
    DeleteObject(Font);

    /* Windows 11 needs about 100 ms for all 20 calls */
    ok(Time < 1000, "20 measurements at 2048 pixels took %lu ms\n", Time);
    ok(Size.cx > Small.cx * 100 && Size.cx < Small.cx * 156, "width %ld at 2048 pixels, %ld at 16\n", Size.cx, Small.cx);
    trace("20 measurements at 2048 pixels: %lu ms, width %ld\n", Time, Size.cx);
}

START_TEST(TextExtentLarge)
{
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), 64, -64, 1, 32 } };
    PVOID Bits;
    HBITMAP Bitmap;
    HDC Dc;

    Dc = CreateCompatibleDC(NULL);
    Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    ok(Dc && Bitmap, "No drawing objects\n");
    SelectObject(Dc, Bitmap);

    Test_BeforeAndAfterDrawing(Dc, L"Tahoma", -217, FW_NORMAL);
    Test_BeforeAndAfterDrawing(Dc, L"Tahoma", -211, FW_BOLD);
    Test_BeforeAndAfterDrawing(Dc, L"Arial", -203, FW_NORMAL);
    Test_BeforeAndAfterDrawing(Dc, L"Courier New", -199, FW_HEAVY);
    Test_LargeFontCost(Dc);

    DeleteDC(Dc);
    DeleteObject(Bitmap);
}
