/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests for DRAWTEXTPARAMS.uiLengthDrawn of DrawTextEx
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#define HEIGHT_COUNT 4

static const UINT s_Flags[] =
{
    0,
    DT_WORDBREAK,
    DT_WORDBREAK | DT_EDITCONTROL,
    DT_WORDBREAK | DT_NOPREFIX,
    DT_WORDBREAK | DT_NOCLIP,
    DT_WORDBREAK | DT_EXPANDTABS,
    DT_WORDBREAK | DT_CALCRECT,
    DT_WORDBREAK | DT_EDITCONTROL | DT_CALCRECT,
    DT_SINGLELINE,
    DT_SINGLELINE | DT_CALCRECT,
    DT_SINGLELINE | DT_END_ELLIPSIS,
    DT_WORDBREAK | DT_END_ELLIPSIS,
    DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX | DT_EDITCONTROL | DT_EXTERNALLEADING | DT_BOTTOM,
    DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX | DT_EDITCONTROL | DT_CALCRECT | DT_NOCLIP | DT_BOTTOM,
};

/* Windows 11 26100, Tahoma -13: lines (return value / line height) and uiLengthDrawn for a box of
 * 3/5 of the text width that is one pixel too low for a line, one line, a bit over two and ten lines
 * high. DT_CALCRECT has the first height only. */
static const struct
{
    PCWSTR Text;
    struct { USHORT Lines, Drawn; } Expected[_countof(s_Flags)][HEIGHT_COUNT];
} s_Tests[] =
{
    {
        L"Only when there is great stuff worth sharing, we will share it with you. ",
        {
            { { 1, 73 }, { 1, 73 }, { 1, 73 }, { 1, 73 } },
            { { 1, 37 }, { 2, 73 }, { 2, 73 }, { 2, 73 } },
            { { 1, 37 }, { 1, 37 }, { 2, 73 }, { 2, 73 } },
            { { 1, 37 }, { 2, 73 }, { 2, 73 }, { 2, 73 } },
            { { 2, 73 }, { 2, 73 }, { 2, 73 }, { 2, 73 } },
            { { 1, 37 }, { 2, 73 }, { 2, 73 }, { 2, 73 } },
            { { 2, 73 } },
            { { 2, 73 } },
            { { 1, 73 }, { 1, 73 }, { 1, 73 }, { 1, 73 } },
            { { 1, 73 } },
            { { 1, 43 }, { 1, 43 }, { 1, 43 }, { 1, 43 } },
            { { 1, 43 }, { 2, 73 }, { 2, 73 }, { 2, 73 } },
            { { 1, 37 }, { 1, 37 }, { 2, 73 }, { 2, 73 } },
            { { 2, 73 } },
        }
    },
    {
        L"one two",
        {
            { { 1, 7 }, { 1, 7 }, { 1, 7 }, { 1, 7 } },
            { { 1, 4 }, { 2, 7 }, { 2, 7 }, { 2, 7 } },
            { { 1, 4 }, { 1, 4 }, { 2, 7 }, { 2, 7 } },
            { { 1, 4 }, { 2, 7 }, { 2, 7 }, { 2, 7 } },
            { { 2, 7 }, { 2, 7 }, { 2, 7 }, { 2, 7 } },
            { { 1, 4 }, { 2, 7 }, { 2, 7 }, { 2, 7 } },
            { { 2, 7 } },
            { { 2, 7 } },
            { { 1, 7 }, { 1, 7 }, { 1, 7 }, { 1, 7 } },
            { { 1, 7 } },
            { { 1, 5 }, { 1, 5 }, { 1, 5 }, { 1, 5 } },
            { { 1, 5 }, { 2, 7 }, { 2, 7 }, { 2, 7 } },
            { { 1, 4 }, { 1, 4 }, { 2, 7 }, { 2, 7 } },
            { { 2, 7 } },
        }
    },
    {
        L"first line\r\nsecond line\r\n\r\nfourth",
        {
            { { 1, 12 }, { 2, 25 }, { 3, 27 }, { 4, 33 } },
            { { 1, 6 }, { 2, 12 }, { 3, 19 }, { 6, 33 } },
            { { 1, 6 }, { 1, 6 }, { 2, 12 }, { 8, 33 } },
            { { 1, 6 }, { 2, 12 }, { 3, 19 }, { 6, 33 } },
            { { 6, 33 }, { 6, 33 }, { 6, 33 }, { 6, 33 } },
            { { 1, 6 }, { 2, 12 }, { 3, 19 }, { 6, 33 } },
            { { 6, 33 } },
            { { 8, 33 } },
            { { 1, 33 }, { 1, 33 }, { 1, 33 }, { 1, 33 } },
            { { 1, 33 } },
            { { 1, 6 }, { 1, 6 }, { 1, 6 }, { 1, 6 } },
            { { 1, 6 }, { 2, 12 }, { 3, 17 }, { 6, 33 } },
            { { 1, 6 }, { 1, 6 }, { 2, 12 }, { 8, 33 } },
            { { 8, 33 } },
        }
    },
    {
        L"&File and &Edit words",
        {
            { { 1, 21 }, { 1, 21 }, { 1, 21 }, { 1, 21 } },
            { { 1, 16 }, { 2, 21 }, { 2, 21 }, { 2, 21 } },
            { { 1, 16 }, { 1, 16 }, { 2, 21 }, { 2, 21 } },
            { { 1, 10 }, { 2, 21 }, { 2, 21 }, { 2, 21 } },
            { { 2, 21 }, { 2, 21 }, { 2, 21 }, { 2, 21 } },
            { { 1, 16 }, { 2, 21 }, { 2, 21 }, { 2, 21 } },
            { { 2, 21 } },
            { { 2, 21 } },
            { { 1, 21 }, { 1, 21 }, { 1, 21 }, { 1, 21 } },
            { { 1, 21 } },
            { { 1, 16 }, { 1, 16 }, { 1, 16 }, { 1, 16 } },
            { { 1, 16 }, { 2, 21 }, { 2, 21 }, { 2, 21 } },
            { { 1, 10 }, { 1, 10 }, { 2, 21 }, { 2, 21 } },
            { { 2, 21 } },
        }
    },
    {
        L"Averyveryverylongwordwithoutanybreakinside end",
        {
            { { 1, 46 }, { 1, 46 }, { 1, 46 }, { 1, 46 } },
            { { 1, 43 }, { 2, 46 }, { 2, 46 }, { 2, 46 } },
            { { 1, 27 }, { 1, 27 }, { 2, 46 }, { 2, 46 } },
            { { 1, 43 }, { 2, 46 }, { 2, 46 }, { 2, 46 } },
            { { 2, 46 }, { 2, 46 }, { 2, 46 }, { 2, 46 } },
            { { 1, 43 }, { 2, 46 }, { 2, 46 }, { 2, 46 } },
            { { 2, 46 } },
            { { 2, 46 } },
            { { 1, 46 }, { 1, 46 }, { 1, 46 }, { 1, 46 } },
            { { 1, 46 } },
            { { 1, 28 }, { 1, 28 }, { 1, 28 }, { 1, 28 } },
            { { 1, 28 }, { 2, 46 }, { 2, 46 }, { 2, 46 } },
            { { 1, 27 }, { 1, 27 }, { 2, 46 }, { 2, 46 } },
            { { 2, 46 } },
        }
    },
    {
        L"two  spaces   and more    here",
        {
            { { 1, 30 }, { 1, 30 }, { 1, 30 }, { 1, 30 } },
            { { 1, 18 }, { 2, 30 }, { 2, 30 }, { 2, 30 } },
            { { 1, 18 }, { 1, 18 }, { 2, 30 }, { 2, 30 } },
            { { 1, 18 }, { 2, 30 }, { 2, 30 }, { 2, 30 } },
            { { 2, 30 }, { 2, 30 }, { 2, 30 }, { 2, 30 } },
            { { 1, 18 }, { 2, 30 }, { 2, 30 }, { 2, 30 } },
            { { 2, 30 } },
            { { 2, 30 } },
            { { 1, 30 }, { 1, 30 }, { 1, 30 }, { 1, 30 } },
            { { 1, 30 } },
            { { 1, 19 }, { 1, 19 }, { 1, 19 }, { 1, 19 } },
            { { 1, 19 }, { 2, 30 }, { 2, 30 }, { 2, 30 } },
            { { 1, 18 }, { 1, 18 }, { 2, 30 }, { 2, 30 } },
            { { 2, 30 } },
        }
    },
};

/* The same font: boxes too narrow for the text, with every kind of ellipsis. Width 0 is the full text width. */
static const struct { PCWSTR Text; UINT Flags; int Width, Height; UINT Drawn; } s_Narrow[] =
{
    /* One character stays in front of the dots, so the count can exceed the text */
    { L"W", DT_SINGLELINE | DT_END_ELLIPSIS, 1, 16, 4 },
    { L"W", DT_SINGLELINE | DT_WORD_ELLIPSIS, 1, 16, 4 },
    { L"ab", DT_SINGLELINE | DT_END_ELLIPSIS, 1, 16, 4 },
    { L"&a", DT_SINGLELINE | DT_END_ELLIPSIS, 1, 16, 4 },
    /* A path counts at most its own characters */
    { L"C:\\a", DT_SINGLELINE | DT_PATH_ELLIPSIS, 1, 16, 4 },
    { L"C:\\Program Files\\Some folder\\a file name.txt", DT_SINGLELINE | DT_PATH_ELLIPSIS, 1, 16, 19 },
    { L"C:\\Program Files\\Some folder\\a file name.txt", DT_SINGLELINE | DT_PATH_ELLIPSIS, 61, 16, 19 },
    { L"C:\\Program Files\\Some folder\\a file name.txt", DT_PATH_ELLIPSIS, 61, 16, 44 },
    { L"a/b/c\nd", DT_PATH_ELLIPSIS, 10, 16, 7 },
    { L"a/b/c\nd", DT_PATH_ELLIPSIS, 10, 15, 7 },
    /* A prefix character right behind the shown text counts */
    { L"x && y && a longer end\n", DT_SINGLELINE | DT_END_ELLIPSIS, 1, 16, 4 },
    { L"x && y && a longer end\n", DT_SINGLELINE | DT_END_ELLIPSIS, 25, 16, 6 },
    { L"x && y && a longer end\n", DT_SINGLELINE | DT_WORD_ELLIPSIS, 49, 16, 11 },
    /* No dots when only the line break is left */
    { L"x && y && a longer end\n", DT_END_ELLIPSIS, 0, 15, 23 },
    { L"x && y\n", DT_END_ELLIPSIS, 0, 15, 7 },
    /* The line fits, a clipped one follows: not more than the whole text */
    { L"a/b/c\nd", DT_END_ELLIPSIS, 100, 15, 7 },
    { L"", 0, 10, 16, 0 },
    { L"", DT_SINGLELINE | DT_END_ELLIPSIS, 10, 16, 0 },
};

START_TEST(DrawTextLength)
{
    DRAWTEXTPARAMS Params;
    TEXTMETRICW Metrics;
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), 900, -400, 1, 32 } };
    WCHAR Buffer[200], FaceName[LF_FACESIZE];
    HBITMAP Bitmap;
    PVOID Bits;
    HFONT Font;
    HDC Dc;
    SIZE Size;
    RECT Rect;
    int t, f, h, Height, Lines;

    Dc = CreateCompatibleDC(NULL);
    Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Bits, NULL, 0);
    Font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, L"Tahoma");
    ok(Dc && Bitmap && Font, "No drawing objects\n");
    SelectObject(Dc, Bitmap);
    SelectObject(Dc, Font);
    GetTextMetricsW(Dc, &Metrics);
    GetTextFaceW(Dc, _countof(FaceName), FaceName);
    ok(!_wcsicmp(FaceName, L"Tahoma"), "Font is %S\n", FaceName);
    ok_long(Metrics.tmHeight, 16);

    for (t = 0; t < _countof(s_Tests); t++)
    {
        /* The text with line breaks is measured by its first line */
        PCWSTR LineEnd = wcschr(s_Tests[t].Text, L'\r');
        int Length = LineEnd ? (int)(LineEnd - s_Tests[t].Text) : (int)wcslen(s_Tests[t].Text);

        GetTextExtentPoint32W(Dc, s_Tests[t].Text, Length, &Size);
        for (f = 0; f < _countof(s_Flags); f++)
        {
            for (h = 0; h < ((s_Flags[f] & DT_CALCRECT) ? 1 : HEIGHT_COUNT); h++)
            {
                Height = Metrics.tmHeight;
                Height = (h == 0) ? Height - 1 : (h == 1) ? Height : (h == 2) ? 2 * Height + 3 : 10 * Height;
                SetRect(&Rect, 0, 0, Size.cx * 3 / 5, Height);
                ZeroMemory(&Params, sizeof(Params));
                Params.cbSize = sizeof(Params);
                Params.uiLengthDrawn = 777;
                wcscpy(Buffer, s_Tests[t].Text);
                Lines = DrawTextExW(Dc, Buffer, -1, &Rect, s_Flags[f], &Params) / Metrics.tmHeight;
                ok(Lines == s_Tests[t].Expected[f][h].Lines && Params.uiLengthDrawn == s_Tests[t].Expected[f][h].Drawn,
                   "text %d flags %x height %d: %d lines, %u characters, expected %u and %u\n", t, s_Flags[f], Height,
                   Lines, Params.uiLengthDrawn, s_Tests[t].Expected[f][h].Lines, s_Tests[t].Expected[f][h].Drawn);
            }
        }
    }

    for (t = 0; t < _countof(s_Narrow); t++)
    {
        PCWSTR LineEnd = wcschr(s_Narrow[t].Text, L'\n');
        int Length = LineEnd ? (int)(LineEnd - s_Narrow[t].Text) : (int)wcslen(s_Narrow[t].Text);

        SetRect(&Rect, 0, 0, 0, s_Narrow[t].Height);
        GetTextExtentPoint32W(Dc, s_Narrow[t].Text, Length, &Size);
        Rect.right = s_Narrow[t].Width ? s_Narrow[t].Width : Size.cx;
        Params.uiLengthDrawn = 777;
        wcscpy(Buffer, s_Narrow[t].Text);
        DrawTextExW(Dc, Buffer, -1, &Rect, s_Narrow[t].Flags, &Params);
        ok(Params.uiLengthDrawn == s_Narrow[t].Drawn, "narrow %d: %u characters, expected %u\n",
           t, Params.uiLengthDrawn, s_Narrow[t].Drawn);
    }

    /* Return value: an empty text gives 1 unless it is one line; a final line break adds an empty line */
    {
        static const struct { PCWSTR Text; UINT Flags; int Ret, Bottom; } s_Ret[] =
        {
            { L"", 0, 1, -1 },
            { L"", DT_CALCRECT, 1, 0 },
            { L"", DT_SINGLELINE, 16, -1 },
            { L"abc\n", 0, 32, -1 },
            { L"abc\r\n", DT_WORDBREAK, 32, -1 },
            { L"abc\n", DT_CALCRECT, 32, 32 },
            { L"abc\n", DT_EDITCONTROL, 16, -1 },
            { L"abc\n", DT_SINGLELINE, 16, -1 },
            { L"abc\ndef", 0, 32, -1 },
        };
        int r, Ret;

        for (r = 0; r < _countof(s_Ret); r++)
        {
            SetRect(&Rect, 0, 0, 200, 100);
            wcscpy(Buffer, s_Ret[r].Text);
            Ret = DrawTextW(Dc, Buffer, -1, &Rect, s_Ret[r].Flags);
            ok(Ret == s_Ret[r].Ret, "return %d: %d, expected %d\n", r, Ret, s_Ret[r].Ret);
            if (s_Ret[r].Bottom >= 0)
                ok(Rect.bottom == s_Ret[r].Bottom, "return %d: bottom %ld, expected %d\n", r, Rect.bottom, s_Ret[r].Bottom);
        }
    }

    /* Ellipses in a box narrower than the ellipsis: a path ellipsis that would not shorten the text
     * leaves it as it is, an end or word ellipsis keeps one character (a prefix shows nothing) */
    {
        static const struct { PCWSTR Text; UINT Flags; PCWSTR Measured; PCWSTR Result; UINT Drawn; } s_Ellip[] =
        {
            { L"one two", DT_PATH_ELLIPSIS | DT_CALCRECT | DT_SINGLELINE, L"one two", NULL, 7 },
            { L"C:\\a", DT_PATH_ELLIPSIS | DT_CALCRECT, L"C:\\a", NULL, 4 },
            { L"abc\\def", DT_PATH_ELLIPSIS | DT_MODIFYSTRING, NULL, L"abc\\def", 7 },
            { L"abcdef\\", DT_PATH_ELLIPSIS | DT_MODIFYSTRING, NULL, L"abcdef\\", 7 },
            { L"\\abcdef", DT_PATH_ELLIPSIS | DT_MODIFYSTRING, NULL, L"\\abcdef", 7 },
            { L"C:\\Program Files\\Some folder\\a file name.txt", DT_PATH_ELLIPSIS | DT_MODIFYSTRING, NULL, L"...\\a file name.txt", 44 },
            { L"one two", DT_END_ELLIPSIS | DT_CALCRECT, L"o...", NULL, 7 },
            { L"one two", DT_WORD_ELLIPSIS | DT_CALCRECT, L"o...", NULL, 7 },
            { L"one two", DT_END_ELLIPSIS | DT_MODIFYSTRING, NULL, L"o...", 7 },
            { L"&File", DT_END_ELLIPSIS | DT_MODIFYSTRING | DT_SINGLELINE, NULL, L"&...", 4 },
            { L"&&File", DT_END_ELLIPSIS | DT_MODIFYSTRING | DT_SINGLELINE, NULL, L"&...", 4 },
            { L"first line\r\nsecond line", DT_END_ELLIPSIS | DT_MODIFYSTRING, NULL, L"first line\r\ns...", 16 },
            { L"first line\r\nsecond line", DT_WORD_ELLIPSIS | DT_MODIFYSTRING, NULL, L"f...", 23 },
            { L"&File", DT_END_ELLIPSIS | DT_CALCRECT, L"...", NULL, 5 },
            { L"W", DT_END_ELLIPSIS | DT_SINGLELINE, NULL, NULL, 4 },
            { L"a&b", DT_END_ELLIPSIS | DT_SINGLELINE, NULL, NULL, 4 },
        };
        int e;

        for (e = 0; e < _countof(s_Ellip); e++)
        {
            SetRect(&Rect, 0, 0, 1, Metrics.tmHeight);
            ZeroMemory(&Params, sizeof(Params));
            Params.cbSize = sizeof(Params);
            ZeroMemory(Buffer, sizeof(Buffer));
            wcscpy(Buffer, s_Ellip[e].Text);
            DrawTextExW(Dc, Buffer, -1, &Rect, s_Ellip[e].Flags, &Params);
            ok(Params.uiLengthDrawn == s_Ellip[e].Drawn, "ellipsis %d: %u characters, expected %u\n",
               e, Params.uiLengthDrawn, s_Ellip[e].Drawn);
            if (s_Ellip[e].Measured)
            {
                GetTextExtentPoint32W(Dc, s_Ellip[e].Measured, (int)wcslen(s_Ellip[e].Measured), &Size);
                ok(Rect.right == Size.cx, "ellipsis %d: width %ld, expected %ld (%S)\n", e, Rect.right, Size.cx, s_Ellip[e].Measured);
            }
            if (s_Ellip[e].Result)
                ok(!wcscmp(Buffer, s_Ellip[e].Result), "ellipsis %d: text %S, expected %S\n", e, Buffer, s_Ellip[e].Result);
        }
    }

    /* An empty text with a word break in a box of no width: uiLengthDrawn and the bottom stay as they are */
    {
        static const struct { UINT Flags; int Width; UINT Drawn; LONG Bottom; } s_Empty[] =
        {
            { DT_WORDBREAK, 0, 777, 35 },
            { DT_WORDBREAK | DT_CALCRECT, 0, 777, 35 },
            { DT_WORDBREAK | DT_CALCRECT | DT_END_ELLIPSIS, 0, 777, 35 },
            { DT_WORDBREAK, 1, 0, 35 },
            { DT_WORDBREAK | DT_CALCRECT, 1, 0, 0 },
            { 0, 0, 0, 35 },
            { DT_CALCRECT, 0, 0, 0 },
        };
        int e;

        for (e = 0; e < _countof(s_Empty); e++)
        {
            SetRect(&Rect, 0, 0, s_Empty[e].Width, 35);
            ZeroMemory(&Params, sizeof(Params));
            Params.cbSize = sizeof(Params);
            Params.uiLengthDrawn = 777;
            Buffer[0] = 0;
            ok(DrawTextExW(Dc, Buffer, -1, &Rect, s_Empty[e].Flags, &Params) == 1, "empty %d: wrong return\n", e);
            ok(Params.uiLengthDrawn == s_Empty[e].Drawn, "empty %d: %u characters, expected %u\n", e, Params.uiLengthDrawn, s_Empty[e].Drawn);
            ok(Rect.bottom == s_Empty[e].Bottom, "empty %d: bottom %ld, expected %ld\n", e, Rect.bottom, s_Empty[e].Bottom);
        }
    }

    /* DT_CALCRECT widens the box to a word wider than it, so the line break behind such a word joins its line */
    {
        static const struct { PCWSTR Text; UINT Flags; PCWSTR Widest; int Lines; } s_Wide[] =
        {
            { L"a/b/c\nd", DT_WORDBREAK | DT_CALCRECT, L"a/b/c", 2 },
            { L"first line\r\nsecond line", DT_WORDBREAK | DT_CALCRECT, L"second", 4 },
            { L"first line\r\nsecond line", DT_WORDBREAK | DT_CALCRECT | DT_END_ELLIPSIS, L"second", 4 },
            { L"C:\\Program Files\\Some folder\\a file name.txt", DT_WORDBREAK | DT_CALCRECT, L"C:\\Program", 4 },
            { L"a/b/c\nd", DT_WORDBREAK | DT_NOCLIP, NULL, 3 },
        };
        int e, Ret;

        for (e = 0; e < _countof(s_Wide); e++)
        {
            SetRect(&Rect, 0, 0, 1, Metrics.tmHeight);
            wcscpy(Buffer, s_Wide[e].Text);
            Ret = DrawTextW(Dc, Buffer, -1, &Rect, s_Wide[e].Flags);
            ok(Ret == s_Wide[e].Lines * Metrics.tmHeight, "wide %d: returned %d, expected %d lines\n", e, Ret, s_Wide[e].Lines);
            if (s_Wide[e].Widest)
            {
                GetTextExtentPoint32W(Dc, s_Wide[e].Widest, (int)wcslen(s_Wide[e].Widest), &Size);
                ok(Rect.right == Size.cx, "wide %d: width %ld, expected %ld\n", e, Rect.right, Size.cx);
                ok(Rect.bottom == Ret, "wide %d: bottom %ld, expected %d\n", e, Rect.bottom, Ret);
            }
        }
    }

    DeleteDC(Dc);
    DeleteObject(Bitmap);
    DeleteObject(Font);
}
