/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DefWindowProc sets the system cursors on the non-client area
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 */

#include "precomp.h"

/* DefWindowProc answers WM_SETCURSOR outside the client area with the system
 * cursors (OCR_NORMAL, OCR_SIZEWE, ...). When they were never loaded it set
 * no cursor at all and the pointer vanished over every caption, border and
 * menu. */
static void
TestHitTest(HWND hwnd, INT HitTest, LPCWSTR Name, const char *Label)
{
    HCURSOR Expected = LoadCursorW(NULL, Name);
    HCURSOR Got;
    ICONINFO Info;

    SetCursor(NULL);
    DefWindowProcW(hwnd, WM_SETCURSOR, (WPARAM)hwnd, MAKELPARAM(HitTest, WM_MOUSEMOVE));
    Got = GetCursor();
    ok(Got != NULL, "%s: DefWindowProc set no cursor\n", Label);
    if (Got == NULL)
        return;
    ok(GetIconInfo(Got, &Info), "%s: GetIconInfo failed, error %lu\n", Label, GetLastError());
    if (Expected != NULL)
    {
        ICONINFO ExpectedInfo;

        if (GetIconInfo(Expected, &ExpectedInfo))
        {
            ok(Info.xHotspot == ExpectedInfo.xHotspot && Info.yHotspot == ExpectedInfo.yHotspot,
               "%s: hot spot %lu,%lu, the %S cursor has %lu,%lu\n", Label,
               Info.xHotspot, Info.yHotspot, IS_INTRESOURCE(Name) ? L"named" : Name,
               ExpectedInfo.xHotspot, ExpectedInfo.yHotspot);
            DeleteObject(ExpectedInfo.hbmMask);
            DeleteObject(ExpectedInfo.hbmColor);
        }
    }
    DeleteObject(Info.hbmMask);
    DeleteObject(Info.hbmColor);
}

START_TEST(SystemCursors)
{
    HWND hwnd;

    hwnd = CreateWindowExW(0, L"STATIC", L"SystemCursors", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           10, 10, 300, 200, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowExW failed, error %lu\n", GetLastError());
    if (hwnd == NULL)
        return;

    TestHitTest(hwnd, HTCAPTION, (LPCWSTR)IDC_ARROW, "HTCAPTION");
    TestHitTest(hwnd, HTSYSMENU, (LPCWSTR)IDC_ARROW, "HTSYSMENU");
    TestHitTest(hwnd, HTLEFT, (LPCWSTR)IDC_SIZEWE, "HTLEFT");
    TestHitTest(hwnd, HTRIGHT, (LPCWSTR)IDC_SIZEWE, "HTRIGHT");
    TestHitTest(hwnd, HTTOP, (LPCWSTR)IDC_SIZENS, "HTTOP");
    TestHitTest(hwnd, HTBOTTOMRIGHT, (LPCWSTR)IDC_SIZENWSE, "HTBOTTOMRIGHT");
    TestHitTest(hwnd, HTTOPRIGHT, (LPCWSTR)IDC_SIZENESW, "HTTOPRIGHT");

    DestroyWindow(hwnd);
}
