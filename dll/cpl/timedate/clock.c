/*
 * PROJECT:     ReactOS Timedate Control Panel
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/cpl/timedate/clock.c
 * PURPOSE:     Draws the analog clock
 * COPYRIGHT:   Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 *              Copyright 2007 Eric Kohl
 *              Copyright 2026 Leeway Open Software
 */

/* Clock face in the style of the Windows 10 Date and Time dialog: a grey bezel, a white dial with
   sixty ticks, dark hour and minute hands and a thin second hand. Everything is drawn with GDI at
   three times the size and scaled down, which smooths the curves without any bitmap resource. */

#include "timedate.h"

#include <math.h>

typedef struct _CLOCKDATA
{
    INT cxClient;
    INT cyClient;
    SYSTEMTIME stCurrent;
    SYSTEMTIME stPrevious;
    BOOL bTimer;
} CLOCKDATA, *PCLOCKDATA;


#define SUPERSAMPLE 3
#define PI 3.14159265358979

static const WCHAR szClockWndClass[] = L"ClockWndClass";


static VOID
FillCircle(HDC hdc, INT cx, INT cy, INT r, COLORREF color)
{
    HBRUSH hBrush = CreateSolidBrush(color);
    HGDIOBJ hOldBrush = SelectObject(hdc, hBrush);
    HGDIOBJ hOldPen = SelectObject(hdc, GetStockObject(NULL_PEN));

    Ellipse(hdc, cx - r, cy - r, cx + r + 1, cy + r + 1);

    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBrush);
    DeleteObject(hBrush);
}


static VOID
DrawLineRound(HDC hdc, INT x1, INT y1, INT x2, INT y2, INT width, COLORREF color)
{
    LOGBRUSH lb;
    HPEN hPen;
    HGDIOBJ hOldPen;

    lb.lbStyle = BS_SOLID;
    lb.lbColor = color;
    lb.lbHatch = 0;

    hPen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, max(1, width), &lb, 0, NULL);
    if (hPen == NULL)
        return;

    hOldPen = SelectObject(hdc, hPen);
    MoveToEx(hdc, x1, y1, NULL);
    LineTo(hdc, x2, y2);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
}


/* Point on the dial at an angle in degrees from twelve o'clock, at a distance from the centre */
static VOID
DialPoint(INT cx, INT cy, double angle, double distance, POINT *pt)
{
    double a = angle * PI / 180.0;

    pt->x = cx + (INT)floor(sin(a) * distance + 0.5);
    pt->y = cy - (INT)floor(cos(a) * distance + 0.5);
}


static VOID
DrawFace(HDC hdc, INT cx, INT cy, INT r)
{
    INT i;
    POINT a, b;

    /* Bezel: a darker rim, a lighter inner ring, then the dial */
    FillCircle(hdc, cx, cy, r, RGB(160, 160, 160));
    FillCircle(hdc, cx, cy, r - max(1, r / 36), RGB(214, 214, 214));
    FillCircle(hdc, cx, cy, r - max(2, r / 14), RGB(232, 232, 232));
    FillCircle(hdc, cx, cy, r - max(3, r / 11), RGB(252, 252, 252));

    /* Sixty ticks: long and dark on the hours, short and grey on the minutes */
    for (i = 0; i < 60; i++)
    {
        BOOL bHour = (i % 5 == 0);
        double outer = r - max(3, r / 11) - r / 24.0;
        double inner = outer - (bHour ? r / 8.0 : r / 18.0);

        DialPoint(cx, cy, i * 6.0, outer, &a);
        DialPoint(cx, cy, i * 6.0, inner, &b);
        DrawLineRound(hdc, a.x, a.y, b.x, b.y,
                      bHour ? max(2, r / 40) : max(1, r / 90),
                      bHour ? RGB(64, 64, 64) : RGB(150, 150, 150));
    }
}


static VOID
DrawHands(HDC hdc, INT cx, INT cy, INT r, const SYSTEMTIME *pst)
{
    double hour, minute, second;
    POINT tip, tail;

    hour = (pst->wHour % 12) * 30.0 + pst->wMinute * 0.5 + pst->wSecond / 120.0;
    minute = pst->wMinute * 6.0 + pst->wSecond * 0.1;
    second = pst->wSecond * 6.0;

    /* Hour hand */
    DialPoint(cx, cy, hour, r * 0.50, &tip);
    DialPoint(cx, cy, hour + 180.0, r * 0.10, &tail);
    DrawLineRound(hdc, tail.x, tail.y, tip.x, tip.y, max(3, r / 16), RGB(40, 40, 40));

    /* Minute hand */
    DialPoint(cx, cy, minute, r * 0.74, &tip);
    DialPoint(cx, cy, minute + 180.0, r * 0.12, &tail);
    DrawLineRound(hdc, tail.x, tail.y, tip.x, tip.y, max(2, r / 24), RGB(40, 40, 40));

    /* Second hand */
    DialPoint(cx, cy, second, r * 0.80, &tip);
    DialPoint(cx, cy, second + 180.0, r * 0.18, &tail);
    DrawLineRound(hdc, tail.x, tail.y, tip.x, tip.y, max(1, r / 70), RGB(96, 96, 96));

    /* Centre cap */
    FillCircle(hdc, cx, cy, max(3, r / 18), RGB(40, 40, 40));
    FillCircle(hdc, cx, cy, max(1, r / 50), RGB(232, 232, 232));
}


static VOID
PaintClock(HWND hwnd, HDC hdc, PCLOCKDATA pClockData)
{
    HDC hdcMem, hdcBig;
    HBITMAP hBmp, hBmpOld, hBig, hBigOld;
    BITMAPINFO bmi;
    PVOID pBits;
    INT cx = pClockData->cxClient, cy = pClockData->cyClient, r;
    RECT rcParent;
    HWND hParentWnd = GetParent(hwnd);
    POINT oldOrg;

    if (cx <= 0 || cy <= 0)
        return;

    hdcMem = CreateCompatibleDC(hdc);
    if (hdcMem == NULL)
        return;

    hBmp = CreateCompatibleBitmap(hdc, cx, cy);
    if (hBmp == NULL)
    {
        DeleteDC(hdcMem);
        return;
    }
    hBmpOld = SelectObject(hdcMem, hBmp);

    /* The dialog paints our background, so the clock sits on whatever the page shows */
    SetRect(&rcParent, 0, 0, cx, cy);
    MapWindowPoints(hwnd, hParentWnd, (POINT*)&rcParent, 2);
    OffsetViewportOrgEx(hdcMem, -rcParent.left, -rcParent.top, &oldOrg);
    SendMessageW(hParentWnd, WM_PRINT, (WPARAM)hdcMem, PRF_ERASEBKGND | PRF_CLIENT);
    SetViewportOrgEx(hdcMem, oldOrg.x, oldOrg.y, NULL);

    /* Draw at three times the size, then scale down with averaging */
    hdcBig = CreateCompatibleDC(hdc);
    if (hdcBig != NULL)
    {
        ZeroMemory(&bmi, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = cx * SUPERSAMPLE;
        bmi.bmiHeader.biHeight = -cy * SUPERSAMPLE;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        hBig = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
        if (hBig != NULL)
        {
            hBigOld = SelectObject(hdcBig, hBig);

            SetStretchBltMode(hdcBig, COLORONCOLOR);
            StretchBlt(hdcBig, 0, 0, cx * SUPERSAMPLE, cy * SUPERSAMPLE, hdcMem, 0, 0, cx, cy, SRCCOPY);

            r = (min(cx, cy) / 2 - 2) * SUPERSAMPLE;
            DrawFace(hdcBig, cx * SUPERSAMPLE / 2, cy * SUPERSAMPLE / 2, r);
            DrawHands(hdcBig, cx * SUPERSAMPLE / 2, cy * SUPERSAMPLE / 2, r, &pClockData->stPrevious);

            SetStretchBltMode(hdcMem, HALFTONE);
            SetBrushOrgEx(hdcMem, 0, 0, NULL);
            StretchBlt(hdcMem, 0, 0, cx, cy, hdcBig, 0, 0, cx * SUPERSAMPLE, cy * SUPERSAMPLE, SRCCOPY);

            SelectObject(hdcBig, hBigOld);
            DeleteObject(hBig);
        }
        DeleteDC(hdcBig);
    }

    BitBlt(hdc, 0, 0, cx, cy, hdcMem, 0, 0, SRCCOPY);

    SelectObject(hdcMem, hBmpOld);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
}


static LRESULT CALLBACK
ClockWndProc(HWND hwnd,
             UINT uMsg,
             WPARAM wParam,
             LPARAM lParam)
{
    PCLOCKDATA pClockData;
    HDC hdc;
    PAINTSTRUCT ps;

    pClockData = (PCLOCKDATA)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (uMsg)
    {
        case WM_CREATE:
            pClockData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(CLOCKDATA));
            if (pClockData == NULL)
                return -1;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pClockData);

            GetLocalTime(&pClockData->stCurrent);
            pClockData->stPrevious = pClockData->stCurrent;

            pClockData->bTimer = (SetTimer(hwnd, ID_TIMER, 1000 - pClockData->stCurrent.wMilliseconds, NULL) != 0);
            break;

        case WM_SIZE:
            pClockData->cxClient = LOWORD(lParam);
            pClockData->cyClient = HIWORD(lParam);
            break;

        case WM_TIMECHANGE:
        case WM_TIMER:
            GetLocalTime(&pClockData->stCurrent);
            InvalidateRect(hwnd, NULL, FALSE);
            pClockData->stPrevious = pClockData->stCurrent;

            // Reset timeout.
            if (pClockData->bTimer)
            {
                SetTimer(hwnd, ID_TIMER, 1000 - pClockData->stCurrent.wMilliseconds, NULL);
            }
            break;

        case WM_PAINT:
            hdc = BeginPaint(hwnd, &ps);
            PaintClock(hwnd, hdc, pClockData);
            EndPaint(hwnd, &ps);
            break;

        /* No need to erase background, handled during paint */
        case WM_ERASEBKGND:
            return 1;

        case WM_DESTROY:
            if (pClockData->bTimer)
                KillTimer(hwnd, ID_TIMER);

            HeapFree(GetProcessHeap(), 0, pClockData);
            break;

        case CLM_STOPCLOCK:
            if (pClockData->bTimer)
            {
                KillTimer(hwnd, ID_TIMER);
                pClockData->bTimer = FALSE;
            }
            break;

        case CLM_STARTCLOCK:
            if (!pClockData->bTimer)
            {
                SYSTEMTIME LocalTime;

                GetLocalTime(&LocalTime);
                pClockData->bTimer = (SetTimer(hwnd, ID_TIMER, 1000 - LocalTime.wMilliseconds, NULL) != 0);
            }
            break;

        default:
            return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    }

    return 0;
}


BOOL
RegisterClockControl(VOID)
{
    WNDCLASSEXW wc = {0};

    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = ClockWndProc;
    wc.hInstance = hApplet;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = szClockWndClass;

    return RegisterClassExW(&wc) != (ATOM)0;
}


VOID
UnregisterClockControl(VOID)
{
    UnregisterClassW(szClockWndClass,
                     hApplet);
}
