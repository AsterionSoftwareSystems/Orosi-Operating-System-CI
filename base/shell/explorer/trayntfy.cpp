/*
 * ReactOS Explorer
 *
 * Copyright 2006 - 2007 Thomas Weidenmueller <w3seek@reactos.org>
 * Copyright 2018 Ged Murphy <gedmurphy@reactos.org>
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

#include "precomp.h"
#include <commoncontrols.h>
#include <shellframe.h>

static const WCHAR szTrayNotifyWndClass[] = L"TrayNotifyWnd";

#define TRAY_NOTIFY_WND_SPACING_X   ShellScaleForDpi(1)
#define TRAY_NOTIFY_WND_SPACING_Y   ShellScaleForDpi(1)
#define TRAY_CHEVRON_WIDTH          ShellScaleForDpi(32)

static const WCHAR szTrayChevronClass[] = L"TrayChevronButton";
static const WCHAR szTrayQuickSettingsClass[] = L"TrayQuickSettingsButton";

static VOID
TrayPaintBuffered(HWND hWnd, HDC hdc, VOID (*pfnPaint)(HWND, HDC, const RECT *, PVOID), PVOID pContext)
{
    RECT rc;
    HDC hdcMem;
    HBITMAP hbm;
    HGDIOBJ hbmOld;

    ::GetClientRect(hWnd, &rc);
    hdcMem = CreateCompatibleDC(hdc);
    hbm = hdcMem ? CreateCompatibleBitmap(hdc, rc.right, rc.bottom) : NULL;
    if (!hbm)
    {
        if (hdcMem)
            DeleteDC(hdcMem);
        DrawThemeParentBackground(hWnd, hdc, &rc);
        pfnPaint(hWnd, hdc, &rc, pContext);
        return;
    }
    hbmOld = SelectObject(hdcMem, hbm);
    DrawThemeParentBackground(hWnd, hdcMem, &rc);
    pfnPaint(hWnd, hdcMem, &rc, pContext);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
}

class CTrayChevronButton :
    public CWindowImpl<CTrayChevronButton, CWindow, CControlWinTraits>
{
    HWND m_hwndPager;
    BOOL m_bHot;
    BOOL m_bPressed;
    BOOL m_bTracking;
    CTooltips m_Tooltip;
    WCHAR m_szTip[64];

    static VOID Paint(HWND hWnd, HDC hdc, const RECT *prc, PVOID pContext)
    {
        CTrayChevronButton *pThis = (CTrayChevronButton *)pContext;
        BOOL bOpen = TrayOverflow_IsOpen();
        INT iState = 0;
        RECT rcPill;

        if (pThis->m_bPressed)
            iState = TRAY_PILL_PRESSED;
        else if (bOpen)
            iState = TRAY_PILL_CHECKED;
        else if (pThis->m_bHot)
            iState = TRAY_PILL_HOT;
        ShellGetTrayPillRect(prc, &rcPill);
        ShellDrawTrayPill(hdc, &rcPill, iState);
        ShellDrawTrayGlyph(hdc, &rcPill, bOpen ? IDI_FLU_TRAYCHEVDOWN : IDI_FLU_TRAYCHEVUP);
    }

public:
    CTrayChevronButton() : m_hwndPager(NULL), m_bHot(FALSE), m_bPressed(FALSE), m_bTracking(FALSE)
    {
        m_szTip[0] = UNICODE_NULL;
    }

    DECLARE_WND_CLASS_EX(szTrayChevronClass, CS_HREDRAW | CS_VREDRAW, COLOR_3DFACE)

    HWND DoCreate(HWND hwndParent, HWND hwndPager)
    {
        m_hwndPager = hwndPager;
        Create(hwndParent, NULL, NULL, WS_CHILD | WS_CLIPSIBLINGS);
        if (!m_hWnd)
            return NULL;

        if (!LoadStringW(hExplorerInstance, IDS_TRAYCHEVRON_TOOLTIP, m_szTip, _countof(m_szTip)))
            StringCchCopyW(m_szTip, _countof(m_szTip), L"Show hidden icons");
        m_Tooltip.Create(m_hWnd, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP);
        TTTOOLINFOW ti = { 0 };
        ti.cbSize = TTTOOLINFOW_V1_SIZE;
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = m_hWnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hWnd);
        ti.lpszText = m_szTip;
        m_Tooltip.AddTool(&ti);
        return m_hWnd;
    }

    LRESULT OnEraseBackground(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return TRUE;
    }

    LRESULT OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        PAINTSTRUCT ps;
        HDC hdc = (uMsg == WM_PRINTCLIENT) ? (HDC)wParam : BeginPaint(&ps);

        if (hdc)
            TrayPaintBuffered(m_hWnd, hdc, Paint, this);
        if (uMsg != WM_PRINTCLIENT)
            EndPaint(&ps);
        return 0;
    }

    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (!m_bTracking)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
            TrackMouseEvent(&tme);
            m_bTracking = TRUE;
        }
        if (!m_bHot)
        {
            m_bHot = TRUE;
            Invalidate(FALSE);
        }
        return 0;
    }

    LRESULT OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bTracking = FALSE;
        m_bHot = FALSE;
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnLButtonDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bPressed = TRUE;
        SetCapture();
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT rc;

        if (!m_bPressed)
            return 0;
        m_bPressed = FALSE;
        ReleaseCapture();
        GetClientRect(&rc);
        if (PtInRect(&rc, pt))
        {
            m_Tooltip.Pop();
            GetWindowRect(&rc);
            TrayOverflow_Toggle(m_hWnd, &rc, m_hwndPager);
        }
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnCaptureChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (m_bPressed && (HWND)lParam != m_hWnd)
        {
            m_bPressed = FALSE;
            Invalidate(FALSE);
        }
        return 0;
    }

    BEGIN_MSG_MAP(CTrayChevronButton)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBackground)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_PRINTCLIENT, OnPaint)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_CAPTURECHANGED, OnCaptureChanged)
    END_MSG_MAP()
};

class CTrayQuickSettingsButton :
    public CWindowImpl<CTrayQuickSettingsButton, CWindow, CControlWinTraits>
{
    BOOL m_bHot;
    BOOL m_bPressed;
    BOOL m_bClosePress;
    BOOL m_bTracking;
    BOOL m_bFrameStarted;
    BOOL m_bFocus;
    HWND m_hwndPager;
    HWND m_hwndRestore;
    INT m_iTip;
    TRAYICONLIST m_Group;
    CTooltips m_Tooltip;
    WCHAR m_szGeneric[64];
    WCHAR m_szTip[128];

    static INT Gap() { return ShellScaleForDpi(6); }
    static INT Pad() { return ShellScaleForDpi(8); }

    INT IconSize() const
    {
        INT cx = 0, cy = 0;

        if (m_Group.himl && ImageList_GetIconSize(m_Group.himl, &cx, &cy))
            return cx;
        return GetSystemMetrics(SM_CXSMICON);
    }

    /* Index of the group icon under x (client coordinates), or -1 */
    INT IconFromX(INT x) const
    {
        RECT rc;
        INT cx = IconSize(), cxAll, left;

        if (!m_Group.cItems)
            return -1;
        ::GetClientRect(m_hWnd, &rc);
        cxAll = (INT)m_Group.cItems * cx + ((INT)m_Group.cItems - 1) * Gap();
        left = rc.left + (rc.right - rc.left - cxAll) / 2;
        for (UINT i = 0; i < m_Group.cItems; i++)
        {
            INT l = left + (INT)i * (cx + Gap());

            if (x >= l - Gap() / 2 && x < l + cx + Gap() / 2)
                return (INT)i;
        }
        return x < left ? 0 : (INT)m_Group.cItems - 1;
    }

    static VOID Paint(HWND hWnd, HDC hdc, const RECT *prc, PVOID pContext)
    {
        CTrayQuickSettingsButton *pThis = (CTrayQuickSettingsButton *)pContext;
        INT iState = 0, cx = pThis->IconSize();
        RECT rcPill;

        if (pThis->m_bPressed)
            iState = TRAY_PILL_PRESSED;
        else if (TrayQuickSettings_IsOpen())
            iState = TRAY_PILL_CHECKED;
        else if (pThis->m_bHot || pThis->m_bFocus)
            iState = TRAY_PILL_HOT;
        ShellGetTrayPillRect(prc, &rcPill);
        ShellDrawTrayPill(hdc, &rcPill, iState);
        if (pThis->m_bFocus)
        {
            HPEN hPen = CreatePen(PS_SOLID, ShellScaleForDpi(2), ShellTaskbarIsLight() ? RGB(0, 0, 0) : RGB(255, 255, 255));
            HGDIOBJ hOldPen = SelectObject(hdc, hPen);
            HGDIOBJ hOldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

            RoundRect(hdc, rcPill.left, rcPill.top, rcPill.right, rcPill.bottom, ShellScaleForDpi(8), ShellScaleForDpi(8));
            SelectObject(hdc, hOldBrush);
            SelectObject(hdc, hOldPen);
            DeleteObject(hPen);
        }

        if (pThis->m_Group.cItems)
        {
            INT cxAll = (INT)pThis->m_Group.cItems * cx + ((INT)pThis->m_Group.cItems - 1) * Gap();
            INT x = rcPill.left + (rcPill.right - rcPill.left - cxAll) / 2;
            INT y = rcPill.top + (rcPill.bottom - rcPill.top - cx) / 2;

            for (UINT i = 0; i < pThis->m_Group.cItems; i++, x += cx + Gap())
            {
                if (pThis->m_Group.Items[i].iImage >= 0)
                    ImageList_Draw(pThis->m_Group.himl, pThis->m_Group.Items[i].iImage, hdc, x, y, ILD_TRANSPARENT);
            }
            return;
        }

        /* No network, sound or battery icon: the button still opens quick settings */
        if (!pThis->m_bFrameStarted)
            return;
        cx = GetSystemMetrics(SM_CXSMICON);
        HICON hIcon = ShellFrame::CreateGlyphIcon(L"toggle_multiple_20_regular", cx,
                                                  ShellTaskbarIsLight() ? RGB(25, 25, 25) : RGB(255, 255, 255));
        if (!hIcon)
            return;
        DrawIconEx(hdc, rcPill.left + (rcPill.right - rcPill.left - cx) / 2,
                   rcPill.top + (rcPill.bottom - rcPill.top - cx) / 2, hIcon, cx, cx, 0, NULL, DI_NORMAL);
        DestroyIcon(hIcon);
    }

    VOID SetTip(INT iItem)
    {
        if (iItem == m_iTip)
            return;
        m_iTip = iItem;
        StringCchCopyW(m_szTip, _countof(m_szTip),
                       (iItem >= 0 && m_Group.Items[iItem].szTip[0]) ? m_Group.Items[iItem].szTip : m_szGeneric);
        m_Tooltip.UpdateTipText(m_hWnd, (UINT)reinterpret_cast<UINT_PTR>(m_hWnd), m_szTip);
    }

    VOID SendIconEvent(INT iItem, UINT uMsg)
    {
        TRAYICONEVENT Event;

        if (iItem < 0 || (UINT)iItem >= m_Group.cItems)
            return;
        Event.hWnd = m_Group.Items[iItem].hWnd;
        Event.uID = m_Group.Items[iItem].uID;
        Event.uMsg = uMsg;
        ::SendMessageW(m_hwndPager, TNWM_TRAYICONEVENT, 0, (LPARAM)&Event);
    }

    VOID Open()
    {
        RECT rc;

        m_Tooltip.Pop();
        GetWindowRect(&rc);
        TrayQuickSettings_Toggle(m_hWnd, &rc);
        Invalidate(FALSE);
    }

public:
    CTrayQuickSettingsButton() :
        m_bHot(FALSE), m_bPressed(FALSE), m_bClosePress(FALSE), m_bTracking(FALSE), m_bFrameStarted(FALSE), m_bFocus(FALSE),
        m_hwndPager(NULL), m_hwndRestore(NULL), m_iTip(-2)
    {
        ZeroMemory(&m_Group, sizeof(m_Group));
        m_szGeneric[0] = m_szTip[0] = UNICODE_NULL;
    }

    DECLARE_WND_CLASS_EX(szTrayQuickSettingsClass, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, COLOR_3DFACE)

    HWND DoCreate(HWND hwndParent, HWND hwndPager)
    {
        m_hwndPager = hwndPager;
        Create(hwndParent, NULL, NULL, WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP);
        if (!m_hWnd)
            return NULL;

        m_bFrameStarted = ShellFrame::Startup();
        if (!LoadStringW(hExplorerInstance, IDS_TRAYQUICKSETTINGS_TOOLTIP, m_szGeneric, _countof(m_szGeneric)))
            StringCchCopyW(m_szGeneric, _countof(m_szGeneric), L"Quick settings");
        StringCchCopyW(m_szTip, _countof(m_szTip), m_szGeneric);
        m_Tooltip.Create(m_hWnd, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP);
        TTTOOLINFOW ti = { 0 };
        ti.cbSize = TTTOOLINFOW_V1_SIZE;
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = m_hWnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hWnd);
        ti.lpszText = m_szTip;
        m_Tooltip.AddTool(&ti);
        Refresh();
        return m_hWnd;
    }

    /* Reread the grouped icons; TRUE when the button width changes */
    BOOL Refresh()
    {
        INT cxOld = Width();

        ZeroMemory(&m_Group, sizeof(m_Group));
        if (m_hwndPager)
            ::SendMessageW(m_hwndPager, TNWM_GETTRAYICONS, TNWM_TRAYICONS_QSGROUP, (LPARAM)&m_Group);
        /* Windows 11 order: network, volume, battery (the kind values follow it) */
        for (UINT i = 1; i < m_Group.cItems; i++)
        {
            for (UINT j = i; j > 0 && m_Group.Items[j - 1].Kind > m_Group.Items[j].Kind; j--)
            {
                TRAYICONITEM Tmp = m_Group.Items[j];
                m_Group.Items[j] = m_Group.Items[j - 1];
                m_Group.Items[j - 1] = Tmp;
            }
        }
        m_iTip = -2;
        if (m_hWnd)
            Invalidate(FALSE);
        return Width() != cxOld;
    }

    INT Width() const
    {
        INT n = max((INT)m_Group.cItems, 1);

        return max(ShellScaleForDpi(32), 2 * Pad() + n * IconSize() + (n - 1) * Gap());
    }

    /* Win+B (TQSB_TAKEFOCUS, wParam = window to give the focus back to on Esc) */
    LRESULT OnTakeFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_hwndRestore = (HWND)wParam;
        SetFocus();
        return TRUE;
    }

    LRESULT OnEraseBackground(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return TRUE;
    }

    LRESULT OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        PAINTSTRUCT ps;
        HDC hdc = (uMsg == WM_PRINTCLIENT) ? (HDC)wParam : BeginPaint(&ps);

        if (hdc)
            TrayPaintBuffered(m_hWnd, hdc, Paint, this);
        if (uMsg != WM_PRINTCLIENT)
            EndPaint(&ps);
        return 0;
    }

    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (!m_bTracking)
        {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
            TrackMouseEvent(&tme);
            m_bTracking = TRUE;
        }
        SetTip(IconFromX(GET_X_LPARAM(lParam)));
        if (!m_bHot)
        {
            m_bHot = TRUE;
            Invalidate(FALSE);
        }
        return 0;
    }

    LRESULT OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bTracking = FALSE;
        m_bHot = FALSE;
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnLButtonDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bPressed = TRUE;
        m_bClosePress = TrayQuickSettings_PressCloses();
        SetCapture();
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        RECT rc;

        if (!m_bPressed)
            return 0;
        m_bPressed = FALSE;
        ReleaseCapture();
        GetClientRect(&rc);
        if (PtInRect(&rc, pt))
        {
            if (m_bClosePress)
                TrayQuickSettings_Close();
            else
                Open();
        }
        m_bClosePress = FALSE;
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnRButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        INT iItem = IconFromX(GET_X_LPARAM(lParam));

        /* Each icon keeps its own menu, as in Windows 11 */
        m_Tooltip.Pop();
        SendIconEvent(iItem, WM_RBUTTONDOWN);
        SendIconEvent(iItem, WM_RBUTTONUP);
        SendIconEvent(iItem, WM_CONTEXTMENU);
        return 0;
    }

    LRESULT OnCaptureChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (m_bPressed && (HWND)lParam != m_hWnd)
        {
            m_bPressed = FALSE;
            m_bClosePress = FALSE;
            Invalidate(FALSE);
        }
        return 0;
    }

    LRESULT OnFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        m_bFocus = (uMsg == WM_SETFOCUS);
        Invalidate(FALSE);
        return 0;
    }

    LRESULT OnGetDlgCode(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return DLGC_WANTARROWS | DLGC_WANTALLKEYS;
    }

    LRESULT OnKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        switch (wParam)
        {
            case VK_RETURN:
            case VK_SPACE:
                Open();
                break;
            case VK_ESCAPE:
                if (m_hwndRestore && ::IsWindow(m_hwndRestore))
                    ::SetForegroundWindow(m_hwndRestore);
                m_hwndRestore = NULL;
                break;
            case VK_LEFT:
            case VK_UP:
                /* One stop for the group: the next stop is the other tray icons */
                if (m_hwndPager)
                {
                    HWND hwndToolbar = ::FindWindowExW(m_hwndPager, NULL, TOOLBARCLASSNAMEW, NULL);
                    if (hwndToolbar && ::IsWindowVisible(hwndToolbar) &&
                        ::SendMessageW(hwndToolbar, TB_BUTTONCOUNT, 0, 0) > 0)
                    {
                        ::SetFocus(hwndToolbar);
                    }
                }
                break;
            case VK_APPS:
            case VK_F10:
                if (wParam == VK_APPS || GetKeyState(VK_SHIFT) < 0)
                    SendIconEvent(0, WM_CONTEXTMENU);
                break;
        }
        return 0;
    }

    BEGIN_MSG_MAP(CTrayQuickSettingsButton)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBackground)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_PRINTCLIENT, OnPaint)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_RBUTTONUP, OnRButtonUp)
        MESSAGE_HANDLER(WM_CAPTURECHANGED, OnCaptureChanged)
        MESSAGE_HANDLER(WM_SETFOCUS, OnFocus)
        MESSAGE_HANDLER(WM_KILLFOCUS, OnFocus)
        MESSAGE_HANDLER(WM_GETDLGCODE, OnGetDlgCode)
        MESSAGE_HANDLER(WM_KEYDOWN, OnKeyDown)
        MESSAGE_HANDLER(TQSB_TAKEFOCUS, OnTakeFocus)
    END_MSG_MAP()
};

/*
 * TrayNotifyWnd
 */

class CTrayNotifyWnd :
    public CComCoClass<CTrayNotifyWnd>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public CWindowImpl < CTrayNotifyWnd, CWindow, CControlWinTraits >,
    public IOleWindow
{
    CComPtr<IUnknown> m_clock;
    CTrayShowDesktopButton m_ShowDesktopButton;
    CComPtr<IUnknown> m_pager;
    CTrayChevronButton m_Chevron;
    CTrayQuickSettingsButton m_QuickSettings;

    HWND m_hwndClock;
    HWND m_hwndShowDesktop;
    HWND m_hwndPager;

    HTHEME TrayTheme;
    SIZE trayClockMinSize;
    SIZE trayShowDesktopSize;
    SIZE trayNotifySize;
    MARGINS ContentMargin;
    BOOL IsHorizontal;
    BOOL m_bModern;
    BOOL m_bChevron;

public:
    CTrayNotifyWnd() :
        m_hwndClock(NULL),
        m_hwndPager(NULL),
        TrayTheme(NULL),
        IsHorizontal(FALSE),
        m_bModern(FALSE),
        m_bChevron(FALSE)
    {
        ZeroMemory(&trayClockMinSize, sizeof(trayClockMinSize));
        ZeroMemory(&trayShowDesktopSize, sizeof(trayShowDesktopSize));
        ZeroMemory(&trayNotifySize, sizeof(trayNotifySize));
        ZeroMemory(&ContentMargin, sizeof(ContentMargin));
    }
    ~CTrayNotifyWnd() { }

    LRESULT OnThemeChanged()
    {
        if (TrayTheme)
            CloseThemeData(TrayTheme);

        if (IsThemeActive())
            TrayTheme = OpenThemeData(m_hWnd, L"TrayNotify");
        else
            TrayTheme = NULL;

        if (TrayTheme)
        {
            SetWindowExStyle(m_hWnd, WS_EX_STATICEDGE, 0);

            GetThemeMargins(TrayTheme,
                NULL,
                TNP_BACKGROUND,
                0,
                TMT_CONTENTMARGINS,
                NULL,
                &ContentMargin);
        }
        else
        {
            SetWindowExStyle(m_hWnd, WS_EX_STATICEDGE, WS_EX_STATICEDGE);

            ContentMargin.cxLeftWidth = ShellScaleForDpi(2);
            ContentMargin.cxRightWidth = ShellScaleForDpi(2);
            ContentMargin.cyTopHeight = ShellScaleForDpi(2);
            ContentMargin.cyBottomHeight = ShellScaleForDpi(2);
        }

        if (m_hwndClock)
            ::SendMessageW(m_hwndClock, WM_THEMECHANGED, 0, 0);
        if (m_Chevron.m_hWnd)
            m_Chevron.Invalidate(FALSE);

        /* The modern or classic layout is only chosen when the taskbar lays us out:
           ask for that again if the new theme no longer matches the current one */
        if (ShellIsModernTray(IsHorizontal) != m_bModern)
            ::PostMessageW(GetParent(), WM_SIZE, SIZE_RESTORED, 0);

        return TRUE;
    }

    LRESULT OnThemeChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return OnThemeChanged();
    }

    LRESULT OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        HRESULT hr;

        hr = CTrayClockWnd_CreateInstance(m_hWnd, IID_PPV_ARG(IUnknown, &m_clock));
        if (FAILED_UNEXPECTEDLY(hr))
            return FALSE;

        hr = IUnknown_GetWindow(m_clock, &m_hwndClock);
        if (FAILED_UNEXPECTEDLY(hr))
            return FALSE;

        hr = CSysPagerWnd_CreateInstance(m_hWnd, IID_PPV_ARG(IUnknown, &m_pager));
        if (FAILED_UNEXPECTEDLY(hr))
            return FALSE;

        hr = IUnknown_GetWindow(m_pager, &m_hwndPager);
        if (FAILED_UNEXPECTEDLY(hr))
            return FALSE;

        /* Create the 'Show Desktop' button */
        m_ShowDesktopButton.DoCreate(m_hWnd);
        m_hwndShowDesktop = m_ShowDesktopButton.m_hWnd;

        m_Chevron.DoCreate(m_hWnd, m_hwndPager);
        m_QuickSettings.DoCreate(m_hWnd, m_hwndPager);

        return TRUE;
    }

    UINT GetOverflowCount()
    {
        TRAYICONLIST List;

        ZeroMemory(&List, sizeof(List));
        ::SendMessage(m_hwndPager, TNWM_GETTRAYICONS, 0, (LPARAM)&List);
        return List.cItems;
    }

    BOOL GetModernMinimumSize(IN OUT PSIZE pSize)
    {
        SIZE clockSize = { 0, pSize->cy };
        SIZE traySize = { 0, pSize->cy };

        ZeroMemory(&trayClockMinSize, sizeof(trayClockMinSize));
        if (!GetHideClock() && pSize->cy > 0)
        {
            ::SendMessage(m_hwndClock, TNWM_GETMINIMUMSIZE, TNWM_MINSIZE_MODERN, (LPARAM)&clockSize);
            trayClockMinSize = clockSize;
        }

        ::SendMessage(m_hwndPager, TNWM_GETMINIMUMSIZE, TNWM_MINSIZE_MODERN, (LPARAM)&traySize);
        trayNotifySize = traySize;

        m_bChevron = (GetOverflowCount() != 0);
        m_QuickSettings.Refresh();

        m_ShowDesktopButton.m_bModern = TRUE;
        trayShowDesktopSize.cx = g_TaskbarSettings.bShowDesktopButton ? m_ShowDesktopButton.WidthOrHeight() : 0;
        trayShowDesktopSize.cy = pSize->cy;

        pSize->cx = (m_bChevron ? TRAY_CHEVRON_WIDTH : 0) + trayNotifySize.cx +
                    m_QuickSettings.Width() + trayClockMinSize.cx + trayShowDesktopSize.cx;
        return TRUE;
    }

    VOID AlignModernControls(IN CONST RECT *prcClient)
    {
        CONST UINT swpFlags = SWP_NOCOPYBITS | SWP_NOZORDER | SWP_NOACTIVATE;
        INT cy = prcClient->bottom - prcClient->top;
        INT x = prcClient->right;

        if (g_TaskbarSettings.bShowDesktopButton)
        {
            x -= trayShowDesktopSize.cx;
            ::SetWindowPos(m_hwndShowDesktop, NULL, x, prcClient->top, trayShowDesktopSize.cx, cy, swpFlags);
        }

        if (!GetHideClock())
        {
            x -= trayClockMinSize.cx;
            ::SetWindowPos(m_hwndClock, NULL, x, prcClient->top, trayClockMinSize.cx, cy, swpFlags);
        }

        x -= m_QuickSettings.Width();
        ::SetWindowPos(m_QuickSettings, NULL, x, prcClient->top, m_QuickSettings.Width(), cy, swpFlags | SWP_SHOWWINDOW);

        x -= trayNotifySize.cx;
        ::SetWindowPos(m_hwndPager, NULL, x, prcClient->top, trayNotifySize.cx, cy, swpFlags);

        x -= TRAY_CHEVRON_WIDTH;
        ::SetWindowPos(m_Chevron, NULL, x, prcClient->top, TRAY_CHEVRON_WIDTH, cy,
                       swpFlags | (m_bChevron ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    }

    BOOL GetMinimumSize(IN OUT PSIZE pSize)
    {
        SIZE clockSize = { 0, 0 };
        SIZE traySize = { 0, 0 };
        SIZE showDesktopSize = { 0, 0 };
        BOOL bHideClock = GetHideClock();

        m_bModern = ShellIsModernTray(IsHorizontal);
        if (m_bModern)
            return GetModernMinimumSize(pSize);

        m_bChevron = FALSE;
        m_ShowDesktopButton.m_bModern = FALSE;
        if (m_Chevron.m_hWnd)
            m_Chevron.ShowWindow(SW_HIDE);
        if (m_QuickSettings.m_hWnd)
            m_QuickSettings.ShowWindow(SW_HIDE);

        if (!bHideClock)
        {
            if (IsHorizontal)
            {
                clockSize.cy = pSize->cy;
                if (clockSize.cy <= 0)
                    goto NoClock;
            }
            else
            {
                clockSize.cx = pSize->cx;
                if (clockSize.cx <= 0)
                    goto NoClock;
            }

            ::SendMessage(m_hwndClock, TNWM_GETMINIMUMSIZE, (WPARAM) IsHorizontal, (LPARAM) &clockSize);

            trayClockMinSize = clockSize;
        }
        else
        NoClock:
        trayClockMinSize = clockSize;

        if (IsHorizontal)
        {
            traySize.cy = pSize->cy - 2 * TRAY_NOTIFY_WND_SPACING_Y;
        }
        else
        {
            traySize.cx = pSize->cx - 2 * TRAY_NOTIFY_WND_SPACING_X;
        }

        ::SendMessage(m_hwndPager, TNWM_GETMINIMUMSIZE, (WPARAM) IsHorizontal, (LPARAM) &traySize);

        trayNotifySize = traySize;

        INT showDesktopButtonExtent = 0;
        if (g_TaskbarSettings.bShowDesktopButton)
        {
            showDesktopButtonExtent = m_ShowDesktopButton.WidthOrHeight();
            if (IsHorizontal)
            {
                showDesktopSize.cx = showDesktopButtonExtent;
                showDesktopSize.cy = pSize->cy;
            }
            else
            {
                showDesktopSize.cx = pSize->cx;
                showDesktopSize.cy = showDesktopButtonExtent;
            }
        }
        trayShowDesktopSize = showDesktopSize;

        if (IsHorizontal)
        {
            pSize->cx = ContentMargin.cxLeftWidth + TRAY_NOTIFY_WND_SPACING_X + traySize.cx;

            if (!bHideClock)
                pSize->cx += TRAY_NOTIFY_WND_SPACING_X + trayClockMinSize.cx;

            if (g_TaskbarSettings.bShowDesktopButton)
                pSize->cx += showDesktopButtonExtent;
            else
                pSize->cx += ContentMargin.cxRightWidth;
        }
        else
        {
            pSize->cy = ContentMargin.cyTopHeight + TRAY_NOTIFY_WND_SPACING_Y + traySize.cy;

            if (!bHideClock)
                pSize->cy += TRAY_NOTIFY_WND_SPACING_Y + trayClockMinSize.cy;

            if (g_TaskbarSettings.bShowDesktopButton)
                pSize->cy += showDesktopButtonExtent;
            else
                pSize->cy += ContentMargin.cyBottomHeight;
        }

        return TRUE;
    }

    VOID Size(IN OUT SIZE *pszClient)
    {
        RECT rcClient = {0, 0, pszClient->cx, pszClient->cy};
        AlignControls(&rcClient);
        pszClient->cx = rcClient.right - rcClient.left;
        pszClient->cy = rcClient.bottom - rcClient.top;
    }

    VOID AlignControls(IN CONST PRECT prcClient OPTIONAL)
    {
        RECT rcClient;
        if (prcClient != NULL)
            rcClient = *prcClient;
        else
            GetClientRect(&rcClient);

        if (m_bModern)
        {
            AlignModernControls(&rcClient);
            return;
        }

        rcClient.left += ContentMargin.cxLeftWidth;
        rcClient.top += ContentMargin.cyTopHeight;
        rcClient.right -= ContentMargin.cxRightWidth;
        rcClient.bottom -= ContentMargin.cyBottomHeight;

        CONST UINT swpFlags = SWP_DRAWFRAME | SWP_NOCOPYBITS | SWP_NOZORDER;

        if (g_TaskbarSettings.bShowDesktopButton)
        {
            POINT ptShowDesktop =
            {
                rcClient.left,
                rcClient.top
            };
            SIZE showDesktopSize =
            {
                rcClient.right - rcClient.left,
                rcClient.bottom - rcClient.top
            };

            INT cxyShowDesktop = m_ShowDesktopButton.WidthOrHeight();
            if (IsHorizontal)
            {
                if (!TrayTheme)
                {
                    ptShowDesktop.y -= ContentMargin.cyTopHeight;
                    showDesktopSize.cy += ContentMargin.cyTopHeight + ContentMargin.cyBottomHeight;
                }

                rcClient.right -= (cxyShowDesktop - ContentMargin.cxRightWidth);

                ptShowDesktop.x = rcClient.right;
                showDesktopSize.cx = cxyShowDesktop;
            }
            else
            {
                if (!TrayTheme)
                {
                    ptShowDesktop.x -= ContentMargin.cxLeftWidth;
                    showDesktopSize.cx += ContentMargin.cxLeftWidth + ContentMargin.cxRightWidth;
                }

                rcClient.bottom -= (cxyShowDesktop - ContentMargin.cyBottomHeight);

                ptShowDesktop.y = rcClient.bottom;
                showDesktopSize.cy = cxyShowDesktop;
            }

            /* Resize and reposition the button */
            ::SetWindowPos(m_hwndShowDesktop,
                NULL,
                ptShowDesktop.x,
                ptShowDesktop.y,
                showDesktopSize.cx,
                showDesktopSize.cy,
                swpFlags);
        }

        if (!GetHideClock())
        {
            POINT ptClock = { rcClient.left, rcClient.top };
            SIZE clockSize = { rcClient.right - rcClient.left, rcClient.bottom - rcClient.top };

            if (IsHorizontal)
            {
                rcClient.right -= trayClockMinSize.cx;

                ptClock.x = rcClient.right;
                clockSize.cx = trayClockMinSize.cx;
            }
            else
            {
                rcClient.bottom -= trayClockMinSize.cy;

                ptClock.y = rcClient.bottom;
                clockSize.cy = trayClockMinSize.cy;
            }

            ::SetWindowPos(m_hwndClock,
                NULL,
                ptClock.x,
                ptClock.y,
                clockSize.cx,
                clockSize.cy,
                swpFlags);
        }

        POINT ptPager;
        if (IsHorizontal)
        {
            ptPager.x = ContentMargin.cxLeftWidth + TRAY_NOTIFY_WND_SPACING_X;
            ptPager.y = ((rcClient.bottom - rcClient.top) - trayNotifySize.cy) / 2;
            if (g_TaskbarSettings.UseCompactTrayIcons())
                ptPager.y += ContentMargin.cyTopHeight;
        }
        else
        {
            ptPager.x = ((rcClient.right - rcClient.left) - trayNotifySize.cx) / 2;
            if (g_TaskbarSettings.UseCompactTrayIcons())
                ptPager.x += ContentMargin.cxLeftWidth;
            ptPager.y = ContentMargin.cyTopHeight + TRAY_NOTIFY_WND_SPACING_Y;
        }

        ::SetWindowPos(m_hwndPager,
            NULL,
            ptPager.x,
            ptPager.y,
            trayNotifySize.cx,
            trayNotifySize.cy,
            swpFlags);

        if (prcClient != NULL)
        {
            prcClient->left = rcClient.left - ContentMargin.cxLeftWidth;
            prcClient->top = rcClient.top - ContentMargin.cyTopHeight;
            prcClient->right = rcClient.right + ContentMargin.cxRightWidth;
            prcClient->bottom = rcClient.bottom + ContentMargin.cyBottomHeight;
        }
    }

    LRESULT OnEraseBackground(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        HDC hdc = (HDC) wParam;

        if (!TrayTheme)
        {
            bHandled = FALSE;
            return 0;
        }

        RECT rect;
        COLORREF crMaterial;

        GetClientRect(&rect);

        /* With a taskbar material the bar paints its own colour (light or dark), so the
           tray follows it in every orientation. Only the layout depends on the
           orientation (ShellIsModernTray): a vertical bar keeps the classic layout but
           must not paint the style's TrayNotifyVert part, which stays dark in Light mode. */
        if (m_bModern || ShellGetTaskbarMaterial(&crMaterial))
        {
            DrawThemeParentBackground(m_hWnd, hdc, &rect);
            return TRUE;
        }

        if (IsThemeBackgroundPartiallyTransparent(TrayTheme, TNP_BACKGROUND, 0))
            DrawThemeParentBackground(m_hWnd, hdc, &rect);

        DrawThemeBackground(TrayTheme, hdc, TNP_BACKGROUND, 0, &rect, 0);

        return TRUE;
    }

    LRESULT OnGetIconAnchor(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT *ppt = (POINT *)lParam;
        RECT rc;

        if (!ppt)
            return FALSE;
        if (m_bChevron && m_Chevron.IsWindowVisible() && m_Chevron.GetWindowRect(&rc))
        {
            ppt->x = (rc.left + rc.right) / 2;
            ppt->y = (rc.top + rc.bottom) / 2;
            return TRUE;
        }
        GetWindowRect(&rc);
        ppt->x = (rc.left + rc.right) / 2;
        ppt->y = (rc.top + rc.bottom) / 2;
        return TRUE;
    }

    LRESULT OnIconsChanged(INT uCode, LPNMHDR hdr, BOOL& bHandled)
    {
        if (!m_bModern)
            return 0;
        m_Chevron.Invalidate(FALSE);
        TrayOverflow_Refresh();
        if (m_QuickSettings.Refresh())
        {
            /* A network, volume or battery icon came or went: the button changes width */
            NMHDR nmh = { m_hWnd, 0, NTNWM_REALIGN };
            GetParent().SendMessage(WM_NOTIFY, 0, (LPARAM)&nmh);
        }
        return 0;
    }

    LRESULT OnGetMinimumSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        BOOL Horizontal = (BOOL) wParam;

        if (Horizontal != IsHorizontal)
            IsHorizontal = Horizontal;

        SetWindowTheme(m_hWnd,
                       IsHorizontal ? L"TrayNotifyHoriz" : L"TrayNotifyVert",
                       NULL);
        m_ShowDesktopButton.m_bHorizontal = Horizontal;

        return (LRESULT)GetMinimumSize((PSIZE)lParam);
    }

    LRESULT OnGetShowDesktopButton(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        if (wParam == NULL)
            return 0;

        CTrayShowDesktopButton** ptr = (CTrayShowDesktopButton**)wParam;
        if (!m_ShowDesktopButton)
        {
            *ptr = NULL;
            return 0;
        }

        *ptr = &m_ShowDesktopButton;
        bHandled = TRUE;
        return 0;
    }

    LRESULT OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        SIZE clientSize;

        clientSize.cx = LOWORD(lParam);
        clientSize.cy = HIWORD(lParam);

        Size(&clientSize);

        return TRUE;
    }

    LRESULT OnNcHitTest(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt;
        pt.x = GET_X_LPARAM(lParam);
        pt.y = GET_Y_LPARAM(lParam);

        if (m_ShowDesktopButton && m_ShowDesktopButton.PtInButton(&pt))
            return HTCLIENT;

        return HTTRANSPARENT;
    }

    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        POINT pt;
        ::GetCursorPos(&pt);

        if (m_ShowDesktopButton && m_ShowDesktopButton.PtInButton(&pt))
            m_ShowDesktopButton.StartHovering();

        return TRUE;
    }

    LRESULT OnCtxMenu(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        bHandled = TRUE;

        if (reinterpret_cast<HWND>(wParam) == m_hwndClock)
            return GetParent().SendMessage(uMsg, wParam, lParam);
        else
            return 0;
    }

    LRESULT OnClockMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return SendMessageW(m_hwndClock, uMsg, wParam, lParam);
    }

    LRESULT OnTaskbarSettingsChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        TaskbarSettings* newSettings = (TaskbarSettings*)lParam;

        /* Toggle show desktop button */
        if (newSettings->bShowDesktopButton != g_TaskbarSettings.bShowDesktopButton)
        {
            g_TaskbarSettings.bShowDesktopButton = newSettings->bShowDesktopButton;
            ::ShowWindow(m_hwndShowDesktop, g_TaskbarSettings.bShowDesktopButton ? SW_SHOW : SW_HIDE);

            /* Ask the parent to resize */
            NMHDR nmh = {m_hWnd, 0, NTNWM_REALIGN};
            SendMessage(WM_NOTIFY, 0, (LPARAM) &nmh);
        }

        g_TaskbarSettings.bHideInactiveIcons = newSettings->bHideInactiveIcons;

        return OnClockMessage(uMsg, wParam, lParam, bHandled);
    }

    LRESULT OnPagerMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled)
    {
        return SendMessageW(m_hwndPager, uMsg, wParam, lParam);
    }

    LRESULT OnRealign(INT uCode, LPNMHDR hdr, BOOL& bHandled)
    {
        hdr->hwndFrom = m_hWnd;
        return GetParent().SendMessage(WM_NOTIFY, 0, (LPARAM)hdr);
    }

    // *** IOleWindow methods ***

    STDMETHODIMP
    GetWindow(HWND* phwnd) override
    {
        if (!phwnd)
            return E_INVALIDARG;
        *phwnd = m_hWnd;
        return S_OK;
    }

    STDMETHODIMP
    ContextSensitiveHelp(BOOL fEnterMode) override
    {
        return E_NOTIMPL;
    }

    HRESULT Initialize(IN HWND hwndParent)
    {
        const DWORD dwStyle = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
        Create(hwndParent, 0, NULL, dwStyle, WS_EX_STATICEDGE);
        return m_hWnd ? S_OK : E_FAIL;
    }

    DECLARE_NOT_AGGREGATABLE(CTrayNotifyWnd)

    DECLARE_PROTECT_FINAL_CONSTRUCT()
    BEGIN_COM_MAP(CTrayNotifyWnd)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    END_COM_MAP()

    DECLARE_WND_CLASS_EX(szTrayNotifyWndClass, CS_DBLCLKS, COLOR_3DFACE)

    BEGIN_MSG_MAP(CTrayNotifyWnd)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnThemeChanged)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBackground)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_NCHITTEST, OnNcHitTest)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_NCMOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnCtxMenu)
        MESSAGE_HANDLER(WM_NCLBUTTONDBLCLK, OnClockMessage)
        MESSAGE_HANDLER(WM_SETFONT, OnClockMessage)
        MESSAGE_HANDLER(WM_TIMECHANGE, OnClockMessage)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnPagerMessage)
        MESSAGE_HANDLER(WM_COPYDATA, OnPagerMessage)
        MESSAGE_HANDLER(TWM_SETTINGSCHANGED, OnTaskbarSettingsChanged)
        NOTIFY_CODE_HANDLER(NTNWM_REALIGN, OnRealign)
        NOTIFY_CODE_HANDLER(NTNWM_ICONSCHANGED, OnIconsChanged)
        MESSAGE_HANDLER(TNWM_GETMINIMUMSIZE, OnGetMinimumSize)
        MESSAGE_HANDLER(TNWM_GETICONANCHOR, OnGetIconAnchor)
        MESSAGE_HANDLER(TNWM_GETSHOWDESKTOPBUTTON, OnGetShowDesktopButton)
    END_MSG_MAP()
};

HRESULT CTrayNotifyWnd_CreateInstance(HWND hwndParent, REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CTrayNotifyWnd>(hwndParent, riid, ppv);
}
