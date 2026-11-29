/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Win32 views: sidebar, toolbar and detail pane bound to the view model
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <uxtheme.h>

HWND g_sidebar, g_toolbar, g_content;

/* Double-buffered paint: fn draws into a memory DC the size of the client area */
template <class F>
static void Buffered(HWND hwnd, F fn)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right > 0 ? rc.right : 1, rc.bottom > 0 ? rc.bottom : 1);
    HGDIOBJ old = SelectObject(mem, bmp);
    fn(mem, rc);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static void Fill(HDC dc, const RECT &r, COLORREF c)
{
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

static bool Contains(const std::wstring &hay, const std::wstring &needle)
{
    if (needle.empty())
        return true;
    std::wstring a = hay, b = needle;
    CharLowerBuffW(&a[0], (DWORD)a.size());
    CharLowerBuffW(&b[0], (DWORD)b.size());
    return a.find(b) != std::wstring::npos;
}

/* ================= Sidebar ================= */

static struct
{
    std::vector<SideRow> Rows;
    std::vector<RECT> Rects;
    HWND Find;
    std::wstring Filter;
    int Scroll = 0;
    int Hot = -1;
} s_side;

static int RowHeight(const SideRow &r)
{
    return Sc(r.Kind == RowKind::Group ? 30 : r.Kind == RowKind::Disk ? 44 : 32);
}

static void SideBuild()
{
    std::vector<SideRow> all = g_model.Sidebar(), rows;

    if (s_side.Filter.empty())
    {
        s_side.Rows = all;
        return;
    }
    /* keep a row when it or its disk matches; keep a group when anything under it stays */
    for (size_t i = 0; i < all.size(); i++)
    {
        const SideRow &r = all[i];
        if (r.Kind == RowKind::Group)
        {
            rows.push_back(r);
            continue;
        }
        bool keep = Contains(r.Title, s_side.Filter) || Contains(r.Badge, s_side.Filter);
        if (r.Kind == RowKind::Part)
            for (const SideRow &d : all)
                if (d.Kind == RowKind::Disk && d.Disk == r.Disk && Contains(d.Title, s_side.Filter))
                    keep = true;
        if (r.Kind == RowKind::Disk)
            for (const SideRow &p : all)
                if (p.Kind == RowKind::Part && p.Disk == r.Disk &&
                    (Contains(p.Title, s_side.Filter) || Contains(p.Badge, s_side.Filter)))
                    keep = true;
        if (keep)
            rows.push_back(r);
    }
    s_side.Rows.clear();
    for (size_t i = 0; i < rows.size(); i++)
    {
        if (rows[i].Kind == RowKind::Group && (i + 1 >= rows.size() || rows[i + 1].Kind == RowKind::Group))
            continue;
        s_side.Rows.push_back(rows[i]);
    }
}

static bool IsSelected(const SideRow &r)
{
    const Selection &s = g_model.Sel;
    if (r.Kind == RowKind::Disk)
        return s.Kind == SelKind::Disk && s.Disk == r.Disk;
    if (r.Kind == RowKind::Part)
        return s.Kind == SelKind::Part && s.Disk == r.Disk && s.Part == r.Part;
    return false;
}

static void SidePaint(HDC dc, const RECT &rc)
{
    const Theme &t = g_theme;
    Fill(dc, rc, t.Side);

    int top = Sc(52);
    int y = top - s_side.Scroll;
    s_side.Rects.assign(s_side.Rows.size(), RECT());
    HRGN clip = CreateRectRgn(0, top, rc.right, rc.bottom);
    SelectClipRgn(dc, clip);

    for (size_t i = 0; i < s_side.Rows.size(); i++)
    {
        const SideRow &r = s_side.Rows[i];
        int h = RowHeight(r);
        RECT row = { Sc(10), y, rc.right - Sc(10), y + h };
        s_side.Rects[i] = row;
        y += h;
        if (row.bottom < top || row.top > rc.bottom)
            continue;

        if (r.Kind == RowKind::Group)
        {
            std::wstring title = r.Title;
            CharUpperBuffW(&title[0], (DWORD)title.size());
            RECT tr = { row.left + Sc(8), row.top, row.right, row.bottom - Sc(5) };
            DrawText1(dc, title, tr, t.Group, t.Faint, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
            continue;
        }

        bool sel = IsSelected(r);
        if (sel)
        {
            FillRound(dc, row, Sc(8), t.Sel);
            RECT rail = { row.left, row.top + Sc(r.Kind == RowKind::Disk ? 10 : 7), row.left + Sc(3),
                          row.bottom - Sc(r.Kind == RowKind::Disk ? 10 : 7) };
            FillRound(dc, rail, Sc(2), t.Accent);
        }
        else if ((int)i == s_side.Hot)
        {
            FillRound(dc, row, Sc(8), t.Hover);
        }

        if (r.Kind == RowKind::Disk)
        {
            if (r.Expandable)
            {
                RECT cr = { row.left + Sc(4), row.top, row.left + Sc(18), row.bottom };
                DrawText1(dc, r.Expanded ? L"\x25BE" : L"\x25B8", cr, t.Small, t.Faint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            int is = Sc(28);
            HICON icon = DeviceIcon(r.Icon, is);
            DrawIconEx(dc, row.left + Sc(22), row.top + (h - is) / 2, icon, is, is, 0, NULL, DI_NORMAL);
            RECT t1 = { row.left + Sc(60), row.top + Sc(5), row.right - Sc(6), row.top + Sc(24) };
            RECT t2 = { row.left + Sc(60), row.top + Sc(23), row.right - Sc(6), row.bottom - Sc(3) };
            DrawText1(dc, r.Title, t1, t.BodySemi, t.Text, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
            DrawText1(dc, r.Sub, t2, t.Small, t.Sub, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        else
        {
            RECT dot = { row.left + Sc(40), row.top + (h - Sc(10)) / 2, row.left + Sc(50), row.top + (h + Sc(10)) / 2 };
            FillRound(dc, dot, Sc(3), r.Color >= 0 ? t.Part[r.Color] : t.Hatch);
            int bw = TextWidth(dc, r.Badge, t.Small) + Sc(12);
            RECT badge = { row.right - Sc(8) - bw, row.top + (h - Sc(18)) / 2, row.right - Sc(8), row.top + (h + Sc(18)) / 2 };
            FrameRound(dc, badge, Sc(9), t.Line, 1.0f);
            DrawText1(dc, r.Badge, badge, t.Small, t.Sub, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT tr = { row.left + Sc(60), row.top, badge.left - Sc(6), row.bottom };
            DrawText1(dc, r.Title, tr, t.Body, t.Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
    SelectClipRgn(dc, NULL);
    DeleteObject(clip);
}

static int SideContentHeight()
{
    int h = 0;
    for (const SideRow &r : s_side.Rows)
        h += RowHeight(r);
    return h;
}

static void SideClampScroll(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int view = rc.bottom - Sc(52);
    int max = SideContentHeight() - view + Sc(10);
    if (s_side.Scroll > max) s_side.Scroll = max;
    if (s_side.Scroll < 0) s_side.Scroll = 0;
}

static void SideSelectRow(int i)
{
    if (i < 0 || i >= (int)s_side.Rows.size() || s_side.Rows[i].Kind == RowKind::Group)
        return;
    Selection sel;
    sel.Disk = s_side.Rows[i].Disk;
    sel.Part = s_side.Rows[i].Part;
    sel.Kind = s_side.Rows[i].Kind == RowKind::Disk ? SelKind::Disk : SelKind::Part;
    g_model.Select(sel);
    ViewsRefresh();
}

static int SideCurrent()
{
    for (size_t i = 0; i < s_side.Rows.size(); i++)
        if (IsSelected(s_side.Rows[i]))
            return (int)i;
    return -1;
}

static void PostContextMenu(HWND from, POINT client);

static LRESULT CALLBACK SideProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_CREATE:
            s_side.Find = CreateWindowExW(0, WC_EDITW, NULL, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                          0, 0, 10, 10, hwnd, (HMENU)IDC_FIND, g_hinst, NULL);
            SendMessageW(s_side.Find, EM_SETCUEBANNER, TRUE, (LPARAM)Res(IDS_SEARCH).c_str());
            return 0;
        case WM_SIZE:
        {
            int w = LOWORD(lp);
            SetWindowPos(s_side.Find, NULL, Sc(22), Sc(16), w - Sc(44), Sc(20), SWP_NOZORDER);
            SendMessageW(s_side.Find, WM_SETFONT, (WPARAM)g_theme.Body, TRUE);
            SideClampScroll(hwnd);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_FIND && HIWORD(wp) == EN_CHANGE)
            {
                WCHAR text[128] = L"";
                GetWindowTextW(s_side.Find, text, ARRAYSIZE(text));
                s_side.Filter = text;
                s_side.Scroll = 0;
                SideBuild();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wp, g_theme.Text);
            SetBkColor((HDC)wp, g_theme.Card);
            SetDCBrushColor((HDC)wp, g_theme.Card);
            return (LRESULT)GetStockObject(DC_BRUSH);
        case WM_PAINT:
            Buffered(hwnd, [&](HDC dc, const RECT &rc)
            {
                SidePaint(dc, rc);
                RECT box = { Sc(12), Sc(8), rc.right - Sc(12), Sc(42) };
                FillRound(dc, box, Sc(8), g_theme.Card);
                FrameRound(dc, box, Sc(8), g_theme.Line, 1.0f);
            });
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEWHEEL:
            s_side.Scroll -= GET_WHEEL_DELTA_WPARAM(wp) * Sc(44) / WHEEL_DELTA;
            SideClampScroll(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hot = -1;
            for (size_t i = 0; i < s_side.Rects.size(); i++)
                if (s_side.Rows[i].Kind != RowKind::Group && PtInRect(&s_side.Rects[i], pt))
                    hot = (int)i;
            if (hot != s_side.Hot)
            {
                s_side.Hot = hot;
                InvalidateRect(hwnd, NULL, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            s_side.Hot = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
        {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            SetFocus(hwnd);
            if (pt.y < Sc(52))
                return 0;
            for (size_t i = 0; i < s_side.Rects.size(); i++)
            {
                const SideRow &r = s_side.Rows[i];
                if (r.Kind == RowKind::Group || !PtInRect(&s_side.Rects[i], pt))
                    continue;
                if (r.Kind == RowKind::Disk && r.Expandable && pt.x < s_side.Rects[i].left + Sc(20))
                {
                    g_model.Collapsed[r.Disk] = r.Expanded;
                    ViewsRefresh();
                }
                else
                {
                    SideSelectRow((int)i);
                }
                break;
            }
            return 0;
        }
        case WM_CONTEXTMENU:
        {
            /* right button only (left selects, middle does nothing): select the row, then its menu */
            POINT pt;
            int row = -1;
            if (lp == -1)
            {
                row = SideCurrent();
                if (row < 0 || row >= (int)s_side.Rects.size())
                    return 0;
                pt.x = s_side.Rects[row].left + Sc(24);
                pt.y = s_side.Rects[row].bottom;
            }
            else
            {
                pt.x = GET_X_LPARAM(lp);
                pt.y = GET_Y_LPARAM(lp);
                ScreenToClient(hwnd, &pt);
                if (pt.y < Sc(52))
                    return 0;
                for (size_t i = 0; i < s_side.Rects.size(); i++)
                    if (s_side.Rows[i].Kind != RowKind::Group && PtInRect(&s_side.Rects[i], pt))
                        row = (int)i;
                if (row < 0)
                    return 0;
                SetFocus(hwnd);
                SideSelectRow(row);
            }
            PostContextMenu(hwnd, pt);
            return 0;
        }
        case WM_SYSKEYDOWN:
            if (wp == VK_F10 && GetKeyState(VK_SHIFT) < 0)
            {
                SendMessageW(hwnd, WM_CONTEXTMENU, (WPARAM)hwnd, (LPARAM)-1);
                return 0;
            }
            break;
        case WM_KEYUP:
            if (wp == VK_APPS)
            {
                SendMessageW(hwnd, WM_CONTEXTMENU, (WPARAM)hwnd, (LPARAM)-1);
                return 0;
            }
            break;
        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;
        case WM_KEYDOWN:
        {
            int cur = SideCurrent(), n = (int)s_side.Rows.size();
            if (wp == VK_DOWN || wp == VK_UP)
            {
                int step = wp == VK_DOWN ? 1 : -1;
                for (int i = cur + step; i >= 0 && i < n; i += step)
                    if (s_side.Rows[i].Kind != RowKind::Group)
                    {
                        SideSelectRow(i);
                        break;
                    }
            }
            else if ((wp == VK_LEFT || wp == VK_RIGHT) && cur >= 0 && s_side.Rows[cur].Kind == RowKind::Disk &&
                     s_side.Rows[cur].Expandable)
            {
                g_model.Collapsed[s_side.Rows[cur].Disk] = (wp == VK_LEFT);
                ViewsRefresh();
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ================= Toolbar ================= */

/* Buttons that fit are drawn in order; the rest go to the » menu, so every command stays
   reachable at any width and DPI (Pam step 2, 150% at 1024x768). The elevation button sits
   at the right edge and overflows last. */
static struct
{
    std::vector<ActionVM> Actions;      /* the model's actions, then CmdElevate */
    std::vector<RECT> Rects;            /* empty rect: in the overflow menu */
    RECT Overflow = {};
    HWND Tip;
    int Hot = -1;                       /* index into Actions, -3 the » button */
    std::vector<std::wstring> Tips;
} s_tb;

#define TB_OVERFLOW (-3)

static ActionVM ElevateAction()
{
    ActionVM a;
    a.Id = CmdElevate;
    a.Label = Res(g_model.Elevated ? IDS_ELEV_YES : IDS_ELEV_NO);
    a.Enabled = !g_model.Elevated;
    a.Reason = Res(IDS_TIP_ELEVATED);
    return a;
}

/* sized so a full toolbar fits a 1024x768 window at 100%; the overflow is for 150% and up */
static int ButtonWidth(HDC dc, const ActionVM &a)
{
    int w = TextWidth(dc, a.Label, g_theme.Small) + Sc(12);
    return w < Sc(60) ? Sc(60) : w;
}

static void ToolbarLayout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC dc = GetDC(hwnd);
    size_t n = s_tb.Actions.size();
    std::vector<int> w(n);
    int total = Sc(14);
    for (size_t i = 0; i < n; i++)
    {
        w[i] = ButtonWidth(dc, s_tb.Actions[i]);
        total += w[i] + Sc(2) + (s_tb.Actions[i].GroupBreak ? Sc(13) : 0);
    }
    ReleaseDC(hwnd, dc);

    /* the elevation button is the last entry and is right-aligned */
    int right = rc.right - Sc(14);
    int overflowW = Sc(48);
    s_tb.Rects.assign(n, RECT());
    SetRectEmpty(&s_tb.Overflow);
    bool all = total + Sc(24) <= rc.right;
    int limit = all ? right : right - overflowW - Sc(4);
    size_t elev = n ? n - 1 : 0;
    bool elevFits = n && (all || w[elev] + Sc(200) < limit);
    if (elevFits)
    {
        RECT er = { right - w[elev], Sc(4), right, Sc(58) };
        if (!all)
            OffsetRect(&er, -(overflowW + Sc(4)), 0);
        s_tb.Rects[elev] = er;
        limit = er.left - Sc(8);
    }
    int x = Sc(14);
    bool hidden = false;
    for (size_t i = 0; i + 1 < n; i++)
    {
        const ActionVM &a = s_tb.Actions[i];
        int gx = x + (a.GroupBreak ? Sc(13) : 0);
        if (hidden || gx + w[i] > limit)
        {
            hidden = true;
            continue;
        }
        RECT r = { gx, Sc(4), gx + w[i], Sc(58) };
        s_tb.Rects[i] = r;
        x = gx + w[i] + Sc(2);
    }
    if (hidden || !elevFits)
    {
        RECT o = { right - overflowW, Sc(4), right, Sc(58) };
        s_tb.Overflow = o;
    }

    /* one tooltip tool per visible button: the label, or why it is disabled */
    int count = (int)SendMessageW(s_tb.Tip, TTM_GETTOOLCOUNT, 0, 0);
    for (int i = count - 1; i >= 0; i--)
    {
        TTTOOLINFOW ti = { sizeof(ti) };
        ti.hwnd = hwnd;
        ti.uId = i;
        SendMessageW(s_tb.Tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    s_tb.Tips.assign(n + 1, std::wstring());
    for (size_t i = 0; i < n; i++)
    {
        const ActionVM &a = s_tb.Actions[i];
        s_tb.Tips[i] = a.Id == CmdElevate ? Res(g_model.Elevated ? IDS_TIP_ELEVATED : IDS_TIP_ELEVATE)
                                          : (a.Enabled ? a.Label : a.Reason);
    }
    s_tb.Tips[n] = Res(IDS_TIP_OVERFLOW);
    for (size_t i = 0; i <= n; i++)
    {
        const RECT &r = i < n ? s_tb.Rects[i] : s_tb.Overflow;
        if (IsRectEmpty(&r))
            continue;
        TTTOOLINFOW ti = { sizeof(ti) };
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = hwnd;
        ti.uId = i;
        ti.rect = r;
        ti.lpszText = (LPWSTR)s_tb.Tips[i].c_str();
        SendMessageW(s_tb.Tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

static HICON ShieldIcon(int size)
{
    /* the stock UAC shield (IDI_SHIELD); the Forma shield is drawn when the system has none */
    static HICON icon;
    static int iconSize;
    if (icon && iconSize == size)
        return icon;
    if (icon)
        DestroyIcon(icon);
    icon = (HICON)LoadImageW(NULL, MAKEINTRESOURCEW(32518), IMAGE_ICON, size, size, 0);
    iconSize = size;
    return icon;
}

static void ToolbarPaint(HDC dc, const RECT &rc)
{
    const Theme &t = g_theme;
    Fill(dc, rc, t.Win);
    RECT line = { 0, rc.bottom - 1, rc.right, rc.bottom };
    Fill(dc, line, t.Line);
    int gs = Sc(22);

    bool first = true;
    for (size_t i = 0; i < s_tb.Actions.size(); i++)
    {
        const ActionVM &a = s_tb.Actions[i];
        const RECT &r = s_tb.Rects[i];
        if (IsRectEmpty(&r))
            continue;
        RECT gr = { (r.left + r.right - gs) / 2, r.top + Sc(7), (r.left + r.right + gs) / 2, r.top + Sc(7) + gs };
        RECT tr = { r.left, gr.bottom + Sc(3), r.right, r.bottom };
        if (a.Id == CmdElevate)
        {
            /* the former chip, as a button: same tint, the shield and a caption */
            FillRound(dc, r, Sc(8), (int)i == s_tb.Hot && a.Enabled ? t.Hover : t.Card);
            FrameRound(dc, r, Sc(8), t.Line, 1.0f);
            HICON sh = ShieldIcon(gs);
            if (sh)
                DrawIconEx(dc, gr.left, gr.top, sh, gs, gs, 0, NULL, DI_NORMAL);
            else
                DrawShield(dc, gr);
            DrawText1(dc, a.Label, tr, t.Small, a.Enabled ? t.Sub : t.Dis, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
            continue;
        }
        if (a.GroupBreak && !first)
        {
            RECT sep = { r.left - Sc(7), Sc(14), r.left - Sc(6), Sc(48) };
            Fill(dc, sep, t.Line);
        }
        first = false;
        if ((int)i == s_tb.Hot && a.Enabled)
            FillRound(dc, r, Sc(8), t.Hover);
        COLORREF c = a.Enabled ? t.Text : t.Dis;
        DrawGlyph(dc, a.Id, gr, c);
        DrawText1(dc, a.Label, tr, t.Small, c, DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
    if (!IsRectEmpty(&s_tb.Overflow))
    {
        const RECT &r = s_tb.Overflow;
        if (s_tb.Hot == TB_OVERFLOW)
            FillRound(dc, r, Sc(8), t.Hover);
        RECT gr = { r.left, r.top + Sc(4), r.right, r.top + Sc(4) + gs + Sc(4) };
        DrawText1(dc, L"\x00BB", gr, t.Title, t.Text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT tr = { r.left, gr.bottom, r.right, r.bottom };
        DrawText1(dc, Res(IDS_ACT_OVERFLOW), tr, t.Small, t.Text, DT_CENTER | DT_TOP | DT_SINGLELINE);
    }
}

/* every toolbar command, from a button or the » menu, ends here */
static void ToolbarInvoke(HWND hwnd, size_t i, POINT below)
{
    if (i >= s_tb.Actions.size() || !s_tb.Actions[i].Enabled)
        return;
    ClientToScreen(hwnd, &below);
    PostMessageW(g_main, WM_COMMAND, IDC_ACTION + s_tb.Actions[i].Id, MAKELPARAM(below.x, below.y));
}

static void ToolbarOverflow(HWND hwnd)
{
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < s_tb.Actions.size(); i++)
    {
        if (!IsRectEmpty(&s_tb.Rects[i]))
            continue;
        const ActionVM &a = s_tb.Actions[i];
        AppendMenuW(menu, MF_STRING | (a.Enabled ? 0 : MF_GRAYED), IDC_ACTION + a.Id, a.Label.c_str());
    }
    POINT pt = { s_tb.Overflow.right, s_tb.Overflow.bottom };
    ClientToScreen(hwnd, &pt);
    /* owned by the main window: it shows a greyed item's reason in the status bar */
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, g_main, NULL);
    DestroyMenu(menu);
    for (size_t i = 0; cmd && i < s_tb.Actions.size(); i++)
        if (IDC_ACTION + s_tb.Actions[i].Id == cmd)
        {
            POINT below = { s_tb.Overflow.left, s_tb.Overflow.bottom };
            ToolbarInvoke(hwnd, i, below);
        }
}

static LRESULT CALLBACK ToolbarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_CREATE:
            s_tb.Tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                       0, 0, 0, 0, hwnd, NULL, g_hinst, NULL);
            SendMessageW(s_tb.Tip, TTM_SETMAXTIPWIDTH, 0, 360);
            return 0;
        case WM_SIZE:
            ToolbarLayout(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_PAINT:
            Buffered(hwnd, [](HDC dc, const RECT &rc) { ToolbarPaint(dc, rc); });
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hot = -1;
            for (size_t i = 0; i < s_tb.Rects.size(); i++)
                if (PtInRect(&s_tb.Rects[i], pt))
                    hot = (int)i;
            if (hot < 0 && PtInRect(&s_tb.Overflow, pt))
                hot = TB_OVERFLOW;
            if (hot != s_tb.Hot)
            {
                s_tb.Hot = hot;
                InvalidateRect(hwnd, NULL, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            s_tb.Hot = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_LBUTTONUP:
            if (s_tb.Hot == TB_OVERFLOW)
                ToolbarOverflow(hwnd);
            else if (s_tb.Hot >= 0 && s_tb.Hot < (int)s_tb.Actions.size())
            {
                POINT below = { s_tb.Rects[s_tb.Hot].left, s_tb.Rects[s_tb.Hot].bottom };
                ToolbarInvoke(hwnd, (size_t)s_tb.Hot, below);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ================= Content ================= */

static struct
{
    int Scroll = 0;
    int Height = 0;
    std::vector<std::pair<RECT, int>> Segs;     /* hit rects for the partition map */
    int HotSeg = -1;
    RECT Header = {};                           /* header card and map card, for right-click */
    RECT MapCard = {};
    HWND Tip = NULL;                            /* the header's full title and subtitle */
    std::wstring TipText;
} s_ct;

/* right-click / Shift+F10: the main window shows the menu for the (new) selection */
static void PostContextMenu(HWND from, POINT client)
{
    ClientToScreen(from, &client);
    PostMessageW(g_main, WM_COMMAND, IDC_CTXMENU, MAKELPARAM(client.x, client.y));
}

void ViewsShowDetails()
{
    SendMessageW(g_content, WM_VSCROLL, SB_BOTTOM, 0);
}

static void Pill(HDC dc, const RECT &card, PillKind kind, const std::wstring &text)
{
    const Theme &t = g_theme;
    COLORREF c = kind == PillKind::Ok ? t.Ok : kind == PillKind::Warn ? t.Warn : kind == PillKind::Bad ? t.Bad : t.Sub;
    int w = TextWidth(dc, text, t.SmallSemi) + Sc(34);
    RECT r = { card.right - Sc(18) - w, (card.top + card.bottom) / 2 - Sc(13), card.right - Sc(18), (card.top + card.bottom) / 2 + Sc(13) };
    FillRound(dc, r, Sc(13), Mix(t.Card, c, 15));
    RECT dot = { r.left + Sc(12), r.top + Sc(9), r.left + Sc(20), r.top + Sc(17) };
    FillRound(dc, dot, Sc(4), c);
    RECT tr = { dot.right + Sc(6), r.top, r.right, r.bottom };
    DrawText1(dc, text, tr, t.SmallSemi, c, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

static void Card(HDC dc, const RECT &r)
{
    FillRound(dc, r, Sc(12), g_theme.Card);
    FrameRound(dc, r, Sc(12), g_theme.Line, 1.0f);
}

static int DetailHeight(const Section &s)
{
    return Sc(12 + 28 + 12) + (int)s.Rows.size() * Sc(27);
}

static void DetailCard(HDC dc, const RECT &r, const Section &s)
{
    const Theme &t = g_theme;
    Card(dc, r);
    RECT title = { r.left + Sc(18), r.top + Sc(12), r.right - Sc(18), r.top + Sc(36) };
    DrawText1(dc, s.Title, title, t.BodySemi, t.Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    int y = r.top + Sc(40);
    int labelW = (r.right - r.left - Sc(36)) * 42 / 100;
    for (size_t i = 0; i < s.Rows.size(); i++)
    {
        const DetailRow &row = s.Rows[i];
        if (i)
        {
            RECT l = { r.left + Sc(18), y, r.right - Sc(18), y + 1 };
            Fill(dc, l, Mix(t.Card, t.Line, 60));
        }
        RECT lr = { r.left + Sc(18), y, r.left + Sc(18) + labelW, y + Sc(27) };
        RECT vr = { lr.right, y, r.right - Sc(18), y + Sc(27) };
        DrawText1(dc, row.Label, lr, t.Body, t.Sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawText1(dc, row.Value, vr, row.Mono ? t.Mono : t.Body, row.Muted ? t.Faint : t.Text,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | (row.Mono ? DT_PATH_ELLIPSIS : DT_END_ELLIPSIS));
        y += Sc(27);
    }
}

/* Proportional widths with a floor so tiny partitions stay clickable */
static std::vector<int> SegWidths(const std::vector<SegmentVM> &segs, int total)
{
    std::vector<int> w(segs.size(), 0);
    int gap = Sc(3), minW = Sc(16);
    int avail = total - gap * ((int)segs.size() - 1);
    ULONGLONG sum = 0;
    for (const SegmentVM &s : segs)
        sum += s.Length;
    if (segs.empty() || avail <= 0 || !sum)
        return w;
    int rest = avail - minW * (int)segs.size();
    if (rest < 0)
        rest = 0;
    int used = 0;
    for (size_t i = 0; i < segs.size(); i++)
    {
        w[i] = minW + (int)((double)rest * (double)segs[i].Length / (double)sum);
        used += w[i];
    }
    w.back() += avail - used;
    return w;
}

static void ContentPaint(HDC dc, const RECT &rc)
{
    const Theme &t = g_theme;
    Fill(dc, rc, t.Win);
    s_ct.Segs.clear();

    int x0 = Sc(18), x1 = rc.right - Sc(18);
    int y = Sc(16) - s_ct.Scroll;
    HeaderVM h = g_model.Header();

    RECT hdr = { x0, y, x1, y + Sc(96) };
    Card(dc, hdr);
    s_ct.Header = hdr;
    SetRectEmpty(&s_ct.MapCard);
    int is = Sc(64);
    DrawIconEx(dc, hdr.left + Sc(18), hdr.top + Sc(16), DeviceIcon(h.Icon, is), is, is, 0, NULL, DI_NORMAL);
    int pillW = h.PillText.empty() ? 0 : TextWidth(dc, h.PillText, t.SmallSemi) + Sc(60);
    RECT tt = { hdr.left + Sc(98), hdr.top + Sc(18), hdr.right - pillW, hdr.top + Sc(52) };
    DrawText1(dc, h.Title, tt, t.Title, t.Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT st = { hdr.left + Sc(98), hdr.top + Sc(52), hdr.right - pillW, hdr.top + Sc(76) };
    DrawText1(dc, h.Sub, st, t.Body, t.Sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!h.PillText.empty())
        Pill(dc, hdr, h.Pill, h.PillText);
    y = hdr.bottom + Sc(14);

    std::vector<SegmentVM> segs = g_model.Map();
    const orostor::Disk *disk = (g_model.Sel.Disk >= 0 && g_model.Sel.Disk < (int)g_model.Snap.Disks.size())
                                ? &g_model.Snap.Disks[g_model.Sel.Disk] : nullptr;
    if (disk && !disk->IsOptical)
    {
        RECT map = { x0, y, x1, y + Sc(segs.empty() ? 70 : 150) };
        Card(dc, map);
        s_ct.MapCard = map;
        RECT head = { map.left + Sc(18), map.top + Sc(12), map.right - Sc(18), map.top + Sc(32) };
        std::wstring sub = disk->Id.Style == PARTITION_STYLE_GPT ? Res(IDS_SCHEME_GPT) :
                           disk->Id.Style == PARTITION_STYLE_MBR ? Res(IDS_SCHEME_MBR) : Res(IDS_SCHEME_RAW);
        int tw = TextWidth(dc, g_model.MapTitle(), t.BodySemi);
        DrawText1(dc, g_model.MapTitle(), head, t.BodySemi, t.Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT hs = { head.left + tw + Sc(10), head.top, head.right, head.bottom };
        DrawText1(dc, Fmt(IDS_MAP_SUB, sub.c_str(), (UINT)segs.size()), hs, t.Small, t.Sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (segs.empty())
        {
            RECT nr = { head.left, head.bottom + Sc(4), head.right, map.bottom - Sc(8) };
            DrawText1(dc, disk->LayoutRead.Ok() ? Res(IDS_MAP_NONE) : Unavailable(disk->LayoutRead.State, disk->LayoutRead.Contract),
                      nr, t.Body, t.Sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        else
        {
            if (x1 - x0 > Sc(640))
                DrawText1(dc, Res(IDS_MAP_HINT), head, t.Small, t.Sub, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            std::vector<int> w = SegWidths(segs, map.right - map.left - Sc(36));
            int sx = map.left + Sc(18), by = map.top + Sc(40);
            /* the caption follows the selection: a region too narrow for its own caption gets one
               that may cover its neighbours' (Pam step 2: OROSIBOOT showed Orosi's caption) */
            int capL = 0, capR = 0;
            int cx = sx;
            for (size_t i = 0; i < segs.size(); cx += w[i] + Sc(3), i++)
                if (segs[i].Selected && w[i] < Sc(70))
                {
                    capL = cx;
                    capR = capL + Sc(190);
                    if (capR > map.right - Sc(18))
                    {
                        capR = map.right - Sc(18);
                        capL = capR - Sc(190);
                    }
                    if (capL < map.left + Sc(18))
                        capL = map.left + Sc(18);
                }
            for (size_t i = 0; i < segs.size(); i++)
            {
                const SegmentVM &s = segs[i];
                RECT sr = { sx, by, sx + w[i], by + Sc(58) };
                if (s.Color < 0)
                {
                    FillHatch(dc, sr, Sc(7), t.Hatch);
                }
                else
                {
                    COLORREF c = t.Part[s.Color];
                    FillRound(dc, sr, Sc(7), Mix(t.Card, c, 22));
                    if (s.Used > 0)
                    {
                        RECT ur = sr;
                        ur.right = sr.left + (int)((sr.right - sr.left) * (s.Used > 1 ? 1 : s.Used));
                        if (ur.right - ur.left > Sc(4))
                        {
                            HRGN clip = CreateRoundRectRgn(sr.left, sr.top, sr.right + 1, sr.bottom + 1, Sc(14), Sc(14));
                            SelectClipRgn(dc, clip);
                            Fill(dc, ur, c);
                            SelectClipRgn(dc, NULL);
                            DeleteObject(clip);
                        }
                    }
                    if (!s.Letter.empty() && w[i] > Sc(30))
                    {
                        RECT lr = { sr.left + Sc(8), sr.top + Sc(6), sr.right, sr.top + Sc(24) };
                        DrawText1(dc, s.Letter, lr, t.SmallSemi, RGB(0xFF, 0xFF, 0xFF), DT_LEFT | DT_SINGLELINE);
                    }
                }
                if (s.Selected)
                {
                    RECT o = { sr.left - Sc(3), sr.top - Sc(3), sr.right + Sc(3), sr.bottom + Sc(3) };
                    FrameRound(dc, o, Sc(9), t.Accent, (float)Sc(2));
                }
                else if ((int)i == s_ct.HotSeg)
                {
                    FrameRound(dc, sr, Sc(7), t.Sub, 1.0f);
                }
                s_ct.Segs.push_back({ sr, s.Part });
                bool own = s.Selected && w[i] < Sc(70);
                bool covered = capR > capL && sr.left < capR && sr.right > capL;
                if (own || (w[i] >= Sc(70) && !covered))
                {
                    RECT l1 = { own ? capL : sr.left, sr.bottom + Sc(8), own ? capR : sr.right, sr.bottom + Sc(24) };
                    RECT l2 = { l1.left, sr.bottom + Sc(24), l1.right, sr.bottom + Sc(40) };
                    DrawText1(dc, s.Label, l1, t.SmallSemi, t.Text, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                    DrawText1(dc, s.Sub, l2, t.Small, t.Sub, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
                sx += w[i] + Sc(3);
            }
        }
        y = map.bottom + Sc(14);
    }

    ULONGLONG used, total;
    if (g_model.ShowSpace(used, total))
    {
        RECT sp = { x0, y, x1, y + Sc(70) };
        Card(dc, sp);
        RECT h1 = { sp.left + Sc(18), sp.top + Sc(12), sp.right - Sc(18), sp.top + Sc(32) };
        DrawText1(dc, Res(IDS_SEC_SPACE), h1, t.BodySemi, t.Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawText1(dc, Fmt(IDS_SPACE, SizeText(used).c_str(), SizeText(total).c_str(), SizeText(total - used).c_str()),
                  h1, t.Body, t.Sub, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        RECT bar = { sp.left + Sc(18), sp.top + Sc(42), sp.right - Sc(18), sp.top + Sc(54) };
        FillRound(dc, bar, Sc(6), Mix(t.Card, t.Accent2, 18));
        RECT fill = bar;
        fill.right = bar.left + (int)((bar.right - bar.left) * (double)used / (double)(total ? total : 1));
        if (fill.right - fill.left > Sc(6))
            FillRound(dc, fill, Sc(6), t.Accent);
        y = sp.bottom + Sc(14);
    }

    std::vector<Section> secs = g_model.Details();
    if (secs.size() >= 2 && x1 - x0 >= Sc(760))
    {
        int mid = (x0 + x1) / 2;
        int hh = DetailHeight(secs[0]) > DetailHeight(secs[1]) ? DetailHeight(secs[0]) : DetailHeight(secs[1]);
        RECT a = { x0, y, mid - Sc(7), y + hh }, b = { mid + Sc(7), y, x1, y + hh };
        DetailCard(dc, a, secs[0]);
        DetailCard(dc, b, secs[1]);
        y += hh + Sc(14);
        for (size_t i = 2; i < secs.size(); i++)
        {
            RECT c = { x0, y, x1, y + DetailHeight(secs[i]) };
            DetailCard(dc, c, secs[i]);
            y = c.bottom + Sc(14);
        }
    }
    else
    {
        for (const Section &s : secs)
        {
            RECT c = { x0, y, x1, y + DetailHeight(s) };
            DetailCard(dc, c, s);
            y = c.bottom + Sc(14);
        }
    }
    s_ct.Height = y + s_ct.Scroll + Sc(4);
}

static void ContentUpdateScroll(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    /* paint once off-screen to learn the height, then set the range */
    HDC dc = GetDC(hwnd);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right > 0 ? rc.right : 1, 1);
    HGDIOBJ old = SelectObject(mem, bmp);
    ContentPaint(mem, rc);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(hwnd, dc);

    int max = s_ct.Height - rc.bottom;
    if (max < 0)
        max = 0;
    if (s_ct.Scroll > max)
        s_ct.Scroll = max;
    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS, 0, s_ct.Height, (UINT)rc.bottom, s_ct.Scroll };
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);

    /* a narrow pane ellipsizes the header: its tooltip has the whole text */
    if (s_ct.Tip)
    {
        HeaderVM h = g_model.Header();
        s_ct.TipText = h.Title + L"\r\n" + h.Sub;
        TTTOOLINFOW ti = { sizeof(ti) };
        ti.hwnd = hwnd;
        ti.uId = 1;
        SendMessageW(s_ct.Tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
        ti.uFlags = TTF_SUBCLASS;
        ti.rect = s_ct.Header;
        ti.lpszText = (LPWSTR)s_ct.TipText.c_str();
        SendMessageW(s_ct.Tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
    }
}

static LRESULT CALLBACK ContentProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_PAINT:
            Buffered(hwnd, [](HDC dc, const RECT &rc) { ContentPaint(dc, rc); });
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            ContentUpdateScroll(hwnd);
            return 0;
        case WM_VSCROLL:
        {
            RECT rc;
            GetClientRect(hwnd, &rc);
            int pos = s_ct.Scroll;
            switch (LOWORD(wp))
            {
                case SB_LINEUP: pos -= Sc(40); break;
                case SB_LINEDOWN: pos += Sc(40); break;
                case SB_PAGEUP: pos -= rc.bottom; break;
                case SB_PAGEDOWN: pos += rc.bottom; break;
                case SB_TOP: pos = 0; break;
                case SB_BOTTOM: pos = s_ct.Height; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                {
                    SCROLLINFO si = { sizeof(si), SIF_TRACKPOS };
                    GetScrollInfo(hwnd, SB_VERT, &si);
                    pos = si.nTrackPos;
                    break;
                }
            }
            int max = s_ct.Height - rc.bottom;
            if (pos > max) pos = max;
            if (pos < 0) pos = 0;
            s_ct.Scroll = pos;
            SetScrollPos(hwnd, SB_VERT, pos, TRUE);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL:
            for (int n = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA; n; n += n > 0 ? -1 : 1)
                SendMessageW(hwnd, WM_VSCROLL, n > 0 ? SB_LINEUP : SB_LINEDOWN, 0);
            return 0;
        case WM_MOUSEMOVE:
        {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int hot = -1;
            for (size_t i = 0; i < s_ct.Segs.size(); i++)
                if (PtInRect(&s_ct.Segs[i].first, pt))
                    hot = (int)i;
            if (hot != s_ct.HotSeg)
            {
                s_ct.HotSeg = hot;
                SetCursor(LoadCursorW(NULL, hot >= 0 ? IDC_HAND : IDC_ARROW));
                InvalidateRect(hwnd, NULL, FALSE);
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && s_ct.HotSeg >= 0)
            {
                SetCursor(LoadCursorW(NULL, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_MOUSELEAVE:
            s_ct.HotSeg = -1;
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
        {
            /* the partition map is interactive: a click selects that region */
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            for (const auto &s : s_ct.Segs)
                if (PtInRect(&s.first, pt))
                {
                    Selection sel;
                    sel.Kind = SelKind::Part;
                    sel.Disk = g_model.Sel.Disk;
                    sel.Part = s.second;
                    g_model.Select(sel);
                    ViewsRefresh();
                    break;
                }
            return 0;
        }
        case WM_CONTEXTMENU:
        {
            /* a segment: that partition; the map card around it: the disk; the header: the selection */
            if (lp == -1)
                return 0;   /* the keyboard menu comes from the sidebar, which has the focus */
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            Selection sel = g_model.Sel;
            bool hit = false;
            for (const auto &s : s_ct.Segs)
                if (PtInRect(&s.first, pt))
                {
                    sel.Kind = SelKind::Part;
                    sel.Part = s.second;
                    hit = true;
                    break;
                }
            if (!hit && PtInRect(&s_ct.MapCard, pt))
            {
                sel.Kind = SelKind::Disk;
                sel.Part = -1;
                hit = true;
            }
            if (!hit && !PtInRect(&s_ct.Header, pt))
                return 0;
            if (sel.Disk < 0)
                return 0;
            g_model.Select(sel);
            ViewsRefresh();
            PostContextMenu(hwnd, pt);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ================= Shared ================= */

static HWND MakeChild(HWND parent, const WCHAR *cls, WNDPROC proc, DWORD style)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    if (!GetClassInfoExW(g_hinst, cls, &wc))
    {
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = proc;
        wc.hInstance = g_hinst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.lpszClassName = cls;
        RegisterClassExW(&wc);
    }
    return CreateWindowExW(0, cls, NULL, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | style, 0, 0, 0, 0, parent, NULL, g_hinst, NULL);
}

HWND SidebarCreate(HWND parent)
{
    return g_sidebar = MakeChild(parent, L"OrosiDiskUtilitySidebar", SideProc, WS_TABSTOP);
}

HWND ToolbarCreate(HWND parent)
{
    return g_toolbar = MakeChild(parent, L"OrosiDiskUtilityToolbar", ToolbarProc, 0);
}

HWND ContentCreate(HWND parent)
{
    g_content = MakeChild(parent, L"OrosiDiskUtilityContent", ContentProc, WS_VSCROLL);
    s_ct.Tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               0, 0, 0, 0, g_content, NULL, g_hinst, NULL);
    SendMessageW(s_ct.Tip, TTM_SETMAXTIPWIDTH, 0, 480);
    return g_content;
}

void ViewsRefresh()
{
    SideBuild();
    SideClampScroll(g_sidebar);
    s_tb.Actions = g_model.Actions();
    s_tb.Actions.push_back(ElevateAction());
    ToolbarLayout(g_toolbar);
    s_ct.HotSeg = -1;
    ContentUpdateScroll(g_content);
    InvalidateRect(g_sidebar, NULL, FALSE);
    InvalidateRect(g_toolbar, NULL, FALSE);
    InvalidateRect(g_content, NULL, FALSE);
    InvalidateRect(g_main, NULL, FALSE);
}

void ViewsRetheme()
{
    SendMessageW(s_side.Find, WM_SETFONT, (WPARAM)g_theme.Body, TRUE);
    RECT rc;
    GetClientRect(g_sidebar, &rc);
    SendMessageW(g_sidebar, WM_SIZE, 0, MAKELPARAM(rc.right, rc.bottom));
    SetWindowTheme(g_content, g_theme.Dark ? L"DarkMode_Explorer" : L"Explorer", NULL);
    ViewsRefresh();
}
