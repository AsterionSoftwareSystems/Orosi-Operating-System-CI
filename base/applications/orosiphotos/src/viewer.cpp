#include "edit.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <oleacc.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <dwmapi.h>
#include <mferror.h>
#include <d2d1_1.h>
#include <uxtheme.h>
#include <algorithm>
#include <format>
#include <cmath>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <map>
#include <deque>
#pragma comment(                                                                                                   \
    linker,                                                                                                        \
    "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
using namespace photos;
void registerViewer(bool remove);
enum Cmd
{
    Open = 1,
    Prev,
    Next,
    Rotate,
    Info,
    Strip,
    Slide,
    Full,
    Minus,
    Plus,
    Fit,
    Actual,
    More,
    NewWindow,
    Copy,
    Path,
    Locate,
    With,
    Rename,
    Trash,
    BackPage,
    ForwardPage,
    SystemTheme,
    Light,
    Dark,
    Pixel,
    Empty,
    Loading,
    Bad,
    Failed,
    Ask,
    Images,
    All,
    Stop,
    Name,
    CancelBtn,
    Large,
    Retry,
    Custom,
    Details,
    Filename,
    Edit,
    Print,
    Options,
    MinimizeWindow,
    MaximizeWindow,
    CloseFrame,
    RestoreWindow,
    RenameFailed,
    Thumb = 100
};
constexpr UINT Done = WM_APP + 1;
constexpr UINT Animation = 1, Show = 2;
HINSTANCE instance;
wstring tr(int id)
{
    wchar_t b[256]{};
    LoadString(instance, id, b, 256);
    return b;
}
enum Kind
{
    Main,
    Scan,
    Small,
    Ahead
};
struct Result
{
    Kind kind;
    wstring file;
    UINT page;
    Picture picture;
    vector<wstring> list;
    HRESULT error = S_OK;
};
class Worker
{
    std::mutex lock;
    std::condition_variable ready;
    std::atomic_uint64_t version{};
    std::deque<Result> jobs, results;
    HWND target{};
    bool exit = false;
    std::thread thread;
    void run()
    {
        auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;)
        {
            std::unique_lock guard(lock);
            ready.wait(guard, [&] { return exit || !jobs.empty(); });
            if (exit)
                break;
            auto job = std::move(jobs.front());
            jobs.pop_front();
            auto token = version.load();
            guard.unlock();
            auto cancel = [&] { return version.load() != token; };
            try
            {
                checkHR(hr);
                if (job.kind == Scan)
                    job.list = siblings(job.file, cancel);
                else
                    job.picture =
                        decode(job.file, job.page, job.kind == Small ? 144 : 0, cancel, job.kind == Ahead);
            }
            catch (HRESULT code)
            {
                job.error = code;
            }
            catch (...)
            {
                job.error = E_FAIL;
            }
            guard.lock();
            if (!cancel())
            {
                results.push_back(std::move(job));
                PostMessage(target, Done, 0, 0);
            }
        }
        if (SUCCEEDED(hr))
            CoUninitialize();
    }

  public:
    void start(HWND w)
    {
        target = w;
        thread = std::thread([this] { run(); });
    }
    void clear()
    {
        std::lock_guard guard(lock);
        ++version;
        jobs.clear();
        results.clear();
    }
    void add(Kind k, const wstring &path, UINT page = 0)
    {
        std::lock_guard guard(lock);
        jobs.push_back({k, path, page, {}, {}});
        ready.notify_one();
    }
    bool pop(Result &job)
    {
        std::lock_guard guard(lock);
        if (results.empty())
            return false;
        job = std::move(results.front());
        results.pop_front();
        return true;
    }
    ~Worker()
    {
        {
            std::lock_guard guard(lock);
            exit = true;
            ++version;
        }
        ready.notify_one();
        if (thread.joinable())
            thread.join();
    }
};
struct Prompt
{
    wstring label, value;
};
INT_PTR CALLBACK promptProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG)
    {
        auto p = reinterpret_cast<Prompt *>(lp);
        SetWindowLongPtr(w, DWLP_USER, lp);
        SetDlgItemText(w, 103, p->label.c_str());
        SendDlgItemMessage(w, 102, EM_SETLIMITTEXT, 255, 0);
        SetDlgItemText(w, 102, p->value.c_str());
        return TRUE;
    }
    if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))
    {
        wchar_t b[256]{};
        GetDlgItemText(w, 102, b, 256);
        reinterpret_cast<Prompt *>(GetWindowLongPtr(w, DWLP_USER))->value = b;
        EndDialog(w, LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}
struct Viewer
{
    HWND w{}, panel{}, tips{}, zoomBar{}, nameBox{};
    bool renaming = false;
    ComPtr<IAccPropServices> accessibility;
    std::shared_ptr<EditSession> editor;
    bool restoreAfterEdit = false;
    HFONT font{}, icons{}, captionIcons{}, heading{};
    HBRUSH surface{};
    std::map<int, HWND> buttons;
    std::map<int, wstring> labels, menuLabels;
    int dpi = 96, width = 0, height = 0, index = 0, first = 0, slots = 0, angle = 0, theme = SystemTheme;
    bool info = false, strip = false, full = false, slide = false, nearest = false, dark = false, hc = false,
         drag = false, software = false, busy = false;
    RECT area{};
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    LONG_PTR style{};
    COLORREF bg{}, fg{}, base{}, accent{}, muted{}, hot{};
    POINT mouse{};
    double scale = 1, dx = 0, dy = 0, announcedScale = 0;
    bool fit = true;
    UINT page = 0, frame = 0, loops = 0;
    ULONGLONG due = 0, gesture = 0;
    vector<wstring> files;
    wstring path, message, ahead;
    Picture picture, prefetched;
    std::map<wstring, Picture> thumbnails;
    Worker loader, scanner, background;
    ComPtr<ID2D1Factory> factory;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<ID2D1Bitmap> bitmap;
    int px(int n) const
    {
        return MulDiv(n, dpi, 96);
    }
    int aw() const
    {
        return area.right - area.left;
    }
    int ah() const
    {
        return area.bottom - area.top;
    }
    int total() const
    {
        return int(files.size());
    }
    void redraw()
    {
        if (canvas)
            InvalidateRect(canvas, nullptr, FALSE);
        InvalidateRect(w, nullptr, FALSE);
    }
    void error()
    {
        MessageBox(w, tr(Failed).c_str(), L"Orosi Photos", MB_ICONWARNING);
    }
    void colors()
    {
        HIGHCONTRAST c{sizeof c};
        SystemParametersInfo(SPI_GETHIGHCONTRAST, sizeof c, &c, 0);
        applyColors((c.dwFlags & HCF_HIGHCONTRASTON) != 0);
    }
    void applyColors(bool highContrast)
    {
        hc = highContrast;
        DWORD light = 1, size = 4;
        RegGetValue(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        dark = !hc && (theme == Dark || (theme == SystemTheme && !light));
        BOOL d = dark;
        DwmSetWindowAttribute(w, 20, &d, sizeof d);
        base = hc ? GetSysColor(COLOR_WINDOW) : dark ? RGB(34, 37, 44) : RGB(248, 249, 252);
        bg = hc ? base : dark ? RGB(20, 22, 27) : RGB(231, 235, 241);
        fg = hc ? GetSysColor(COLOR_WINDOWTEXT) : dark ? RGB(246, 248, 252) : RGB(24, 35, 44);
        muted = hc ? fg : dark ? RGB(181, 192, 207) : RGB(73, 89, 106);
        DWORD a = 0;
        BOOL opaque;
        accent = SUCCEEDED(DwmGetColorizationColor(&a, &opaque)) ? RGB((a >> 16) & 255, (a >> 8) & 255, a & 255)
                                                                 : RGB(0, 99, 157);
        if (hc)
            accent = GetSysColor(COLOR_HIGHLIGHT);
        hot = hc ? accent : dark ? RGB(59, 69, 83) : RGB(217, 227, 240);
        if (surface)
            DeleteObject(surface);
        surface = CreateSolidBrush(base);
        DwmSetWindowAttribute(w, 35, &base, sizeof base);
        SetWindowTheme(tips, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    void fonts()
    {
        auto set = [&](HFONT &f, int n, int weight, LPCWSTR face) {
            if (f)
                DeleteObject(f);
            f = CreateFont(-px(n), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
        };
        set(font, 14, 400, L"Segoe UI");
        set(heading, 21, 600, L"Segoe UI");
        set(icons, 17, 400, L"Segoe MDL2 Assets");
        set(captionIcons, 10, 400, L"Segoe MDL2 Assets");
        SendMessage(panel, WM_SETFONT, WPARAM(font), TRUE);
        SendMessage(nameBox, WM_SETFONT, WPARAM(font), TRUE);
    }
    void create()
    {
        dpi = GetDpiForWindow(w);
        checkHR(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()));
        panel = CreateWindowEx(0, L"EDIT", L"",
                               WS_CHILD | WS_TABSTOP | ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL, 0,
                               0, 0, 0, w, nullptr, instance, nullptr);
        tips = CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0,
                              0, 0, w, nullptr, instance, nullptr);
        for (int id : vector<int>{Edit,
                                  Rotate,
                                  Trash,
                                  Print,
                                  Rename,
                                  Copy,
                                  Slide,
                                  Open,
                                  Info,
                                  Full,
                                  More,
                                  Options,
                                  Filename,
                                  MinimizeWindow,
                                  MaximizeWindow,
                                  CloseFrame,
                                  Strip,
                                  Prev,
                                  Next,
                                  BackPage,
                                  ForwardPage,
                                  Minus,
                                  Custom,
                                  Plus,
                                  Fit,
                                  Actual,
                                  100,
                                  101,
                                  102,
                                  103,
                                  104,
                                  105,
                                  106,
                                  107,
                                  108})
        {
            labels[id] = tr(id);
            auto b = CreateWindowEx(0, L"BUTTON", labels[id].c_str(), WS_CHILD | BS_OWNERDRAW | WS_TABSTOP, 0, 0, 0,
                                    0, w, HMENU(INT_PTR(id)), instance, nullptr);
            if (!b)
                throw E_FAIL;
            buttons[id] = b;
            TOOLINFO ti{sizeof ti};
            ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            ti.hwnd = w;
            ti.uId = UINT_PTR(b);
            ti.lpszText = LPSTR_TEXTCALLBACK;
            SendMessage(tips, TTM_ADDTOOL, 0, LPARAM(&ti));
        }
        nameBox = CreateWindowEx(0, L"EDIT", L"", WS_CHILD | ES_CENTER | ES_AUTOHSCROLL, 0, 0, 0, 0, w,
                                 HMENU(INT_PTR(Name)), instance, nullptr);
        if (!nameBox)
            throw E_FAIL;
        SendMessage(nameBox, EM_SETLIMITTEXT, 255, 0);
        zoomBar = CreateWindowEx(0, TRACKBAR_CLASS, tr(215).c_str(), WS_CHILD | WS_TABSTOP | TBS_NOTICKS, 0, 0, 0,
                                 0, w, nullptr, instance, nullptr);
        if (!zoomBar)
            throw E_FAIL;
        // Twenty steps per doubling, with 100% at step 200.
        SendMessage(zoomBar, TBM_SETRANGE, TRUE, MAKELPARAM(0, 320));
        SendMessage(zoomBar, TBM_SETPAGESIZE, 0, 20);
        CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&accessibility));
        if (accessibility)
            accessibility->SetHwndPropStr(nameBox, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, PROPID_ACC_NAME,
                                          tr(Name).c_str());
        canvas =
            CreateWindowEx(0, L"STATIC", nullptr, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, w, nullptr, instance, nullptr);
        if (!canvas || !panel || !tips)
            throw E_FAIL;
        SetWindowSubclass(canvas, canvasProc, 1, DWORD_PTR(this));
        SetWindowText(canvas, tr(Empty).c_str());
        for (auto [id, b] : buttons)
            SetWindowSubclass(b, hoverProc, 1, DWORD_PTR(this));
        fonts();
        colors();
        loader.start(w);
        scanner.start(w);
        background.start(w);
        DragAcceptFiles(w, TRUE);
        GESTURECONFIG config[] = {
            {GID_ZOOM, GC_ZOOM, 0},
            {GID_PAN, GC_PAN | GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY, 0}};
        SetGestureConfig(w, 0, 2, config, sizeof(GESTURECONFIG));
    }
    ~Viewer()
    {
        for (auto f : {font, heading, icons, captionIcons})
            DeleteObject(f);
        DeleteObject(surface);
    }
    void position(int id, int x, int y, int size = 40, int high = 38, bool show = true, bool enabled = true)
    {
        auto b = buttons.at(id);
        if ((!show || !enabled) && GetFocus() == b)
            SetFocus(w);
        if (!show)
        {
            ShowWindow(b, SW_HIDE);
            return;
        }
        EnableWindow(b, enabled);
        SetWindowPos(b, nullptr, x, y, px(size), px(high), SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        InvalidateRect(b, nullptr, TRUE);
    }
    void bounds()
    {
        if (!picture)
        {
            announcedScale = 0;
            SetWindowText(buttons.at(Custom), labels.at(Custom).c_str());
            return;
        }
        double iw = angle % 180 ? picture->height : picture->width,
               ih = angle % 180 ? picture->width : picture->height;
        if (fit)
            scale = std::min({1., aw() / iw, ah() / ih});
        double mx = std::max(0., (iw * scale - aw()) / 2), my = std::max(0., (ih * scale - ah()) / 2);
        dx = std::clamp(dx, -mx, mx);
        dy = std::clamp(dy, -my, my);
        if (scale == announcedScale)
            return;
        announcedScale = scale;
        auto zoomName = std::format(L"{} {:.0f}%", labels.at(Custom), scale * 100);
        SetWindowText(buttons.at(Custom), zoomName.c_str());
        int step = std::clamp(int(std::round(200 + 20 * std::log2(scale))), 0, 320);
        if (SendMessage(zoomBar, TBM_GETPOS, 0, 0) != step)
            SendMessage(zoomBar, TBM_SETPOS, TRUE, step);
        if (accessibility)
            accessibility->SetHwndPropStr(zoomBar, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF, PROPID_ACC_NAME,
                                          (std::format(L"{} {:.1f}%. {}", tr(215), scale * 100, tr(251))).c_str());
    }
    RECT title{};
    int captionHover = 0;
    HWND previousFocus{};
    POINT titlePress{};
    RECT captionRects[3]{};
    int captionHit(POINT p) const
    {
        constexpr int hits[] = {HTMINBUTTON, HTMAXBUTTON, HTCLOSE};
        for (int i = 0; i < 3; ++i)
            if (PtInRect(&captionRects[i], p))
                return hits[i];
        return HTNOWHERE;
    }
    void layoutCaption()
    {
        // DWM reports the group in window coordinates, including the side frame.
        int buttonWidth = px(46), buttonHeight = px(30);
        RECT bounds{}, outer{};
        if (integrated && !full && GetWindowRect(w, &outer) &&
            SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CAPTION_BUTTON_BOUNDS, &bounds, sizeof bounds)))
        {
            int frameWidth = (outer.right - outer.left - width) / 2;
            int nativeWidth = (bounds.right - bounds.left - frameWidth + 1) / 3;
            int nativeHeight = bounds.bottom - bounds.top;
            if (nativeWidth >= px(36) && nativeWidth <= px(captionWidth / 3) && nativeHeight >= px(20) &&
                nativeHeight <= px(42))
            {
                buttonWidth = nativeWidth;
                buttonHeight = nativeHeight;
            }
        }
        int top = (px(54) - buttonHeight) / 2;
        for (int id : {MinimizeWindow, MaximizeWindow, CloseFrame})
        {
            HWND button = buttons.at(id);
            if (full || !integrated)
            {
                ShowWindow(button, SW_HIDE);
                continue;
            }
            if (id == MaximizeWindow)
            {
                labels[id] = tr(IsZoomed(w) ? RestoreWindow : MaximizeWindow);
                SetWindowText(button, labels[id].c_str());
            }
            int x = width - (CloseFrame - id + 1) * buttonWidth;
            captionRects[id - MinimizeWindow] = {x, top, x + buttonWidth, top + buttonHeight};
            SetWindowPos(button, HWND_TOP, x, top, buttonWidth, buttonHeight, SWP_SHOWWINDOW | SWP_NOACTIVATE);
            InvalidateRect(button, nullptr, FALSE);
        }
    }
    bool integrated = true;
    bool wideBar() const
    {
        return width >= px(900);
    }
    void layout()
    {
        if (!panel || width <= 0 || height <= 0)
            return;
        if (editor)
        {
            SetWindowPos(editor->w, HWND_TOP, 0, 0, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            layoutCaption();
            return;
        }
        layoutCaption();
        int top = full ? 0 : px(54), bottom = full ? 0 : px(52);
        bool film = strip && !full && total() > 1 && height > px(315);
        int side = info && !full ? std::min(width / 2, px(306)) : 0;
        area = {0, top, std::max(1, width - side), std::max(top + 1, height - bottom - (film ? px(78) : 0))};
        SetWindowPos(canvas, nullptr, 0, top, aw(), ah(), SWP_NOZORDER | SWP_NOACTIVATE);
        if (target && FAILED(target->Resize(D2D1::SizeU(aw(), ah()))))
            reset();
        if (side)
            SetWindowPos(panel, nullptr, area.right + px(16), top + px(52), side - px(28),
                         std::max(1, ah() - px(64)), SWP_NOZORDER | SWP_SHOWWINDOW);
        else
            ShowWindow(panel, SW_HIDE);
        bool ok = bool(picture), pages = ok && picture->pages > 1;
        bool file = !path.empty() && !busy;
        position(Edit, px(12), px(8), 100, 38, !full, canEdit());
        position(Rotate, px(120), px(8), 40, 38, !full, ok);
        int y = height - px(45);
        bool wide = wideBar();
        int right = width - px(integrated ? captionWidth : 8);
        auto endAction = [&](int id, bool enabled, bool visible) {
            if (visible)
                right -= px(44);
            position(id, right, px(8), 40, 38, visible && !full, enabled);
        };
        endAction(Options, true, width >= px(512));
        endAction(More, true, true);
        endAction(Open, true, width >= px(556));
        if (wide)
        {
            position(Full, width - px(55), y, 40, 38, !full);
            position(Info, width - px(457), y, 40, 38, !full, !path.empty());
            position(Slide, px(143), y, 40, 38, !full, total() > 1);
        }
        else
        {
            endAction(Full, true, width >= px(640));
            endAction(Info, !path.empty(), width >= px(684));
        }
        int left = px(164);
        auto action = [&](int id, bool enabled) {
            bool visible = right - left >= px(132);
            position(id, left, px(8), 40, 38, !full && visible, enabled);
            if (visible)
                left += px(44);
        };
        action(Trash, file);
        action(Print, ok);
        action(Rename, file);
        action(Copy, ok);
        if (!wide)
            action(Slide, total() > 1);
        title = {left + px(6), 0, right - px(10), px(54)};
        if (width >= 2 * title.left + px(160))
            title.right = width - title.left;
        if (renaming)
        {
            ShowWindow(buttons.at(Filename), SW_HIDE);
            int span = std::clamp(int(title.right - title.left) - px(12), 1, px(360));
            SetWindowPos(nameBox, HWND_TOP, (title.left + title.right - span) / 2, px(17), span, px(21),
                         SWP_SHOWWINDOW | SWP_NOACTIVATE);
        }
        else if (integrated && !full && !path.empty())
        {
            auto name = PathFindFileName(path.c_str());
            auto dc = GetDC(w);
            SIZE extent{};
            auto old = SelectObject(dc, font);
            GetTextExtentPoint32(dc, name, lstrlen(name), &extent);
            SelectObject(dc, old);
            ReleaseDC(w, dc);
            int span = std::clamp(int(extent.cx) + px(26), 1, std::max(1, int(title.right - title.left)));
            HWND b = buttons.at(Filename);
            labels[Filename] = tr(Rename) + L"  " + name;
            SetWindowText(b, labels[Filename].c_str());
            EnableWindow(b, file);
            SetWindowPos(b, nullptr, (title.left + title.right - span) / 2, px(8), span, px(38),
                         SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOACTIVATE);
            InvalidateRect(b, nullptr, FALSE);
        }
        else
            ShowWindow(buttons.at(Filename), SW_HIDE);
        position(Strip, px(10), y, 40, 38, !full, total() > 1);
        position(Prev, px(55), y, 40, 38, !full, index > 0);
        position(Next, px(99), y, 40, 38, !full, index + 1 < total());
        position(BackPage, px(wide ? 189 : 145), y, 40, 38, pages && !full && width >= px(565), page > 0);
        position(ForwardPage, px(wide ? 233 : 189), y, 40, 38, pages && !full && width >= px(565),
                 pages && page + 1 < picture->pages);
        position(Minus, width - px(wide ? 249 : 265), y, 40, 38, !full, ok);
        position(Custom, width - px(wide ? 325 : 221), y, 72, 38, !full, ok);
        position(Plus, width - px(wide ? 99 : 145), y, 40, 38, !full, ok);
        position(Fit, width - px(wide ? 369 : 99), y, 40, 38, !full, ok);
        position(Actual, width - px(wide ? 413 : 55), y, 40, 38, !full, ok);
        if (wide && !full && ok)
            SetWindowPos(zoomBar, nullptr, width - px(205), y + px(6), px(102), px(28),
                         SWP_NOZORDER | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        else
        {
            if (GetFocus() == zoomBar)
                SetFocus(w);
            ShowWindow(zoomBar, SW_HIDE);
        }
        slots = film ? std::min({9, total(), width / px(82)}) : 0;
        first = std::clamp(index - slots / 2, 0, total() - slots);
        for (int i = 0; i < 9; i++)
        {
            if (i < slots)
            {
                labels[Thumb + i] = PathFindFileName(files[first + i].c_str());
                SetWindowText(buttons.at(Thumb + i), labels[Thumb + i].c_str());
            }
            position(Thumb + i, (width - slots * px(82)) / 2 + i * px(82), area.bottom + px(9), 76, 60, i < slots);
        }
        bounds();
        redraw();
    }

    static void fill(HDC dc, RECT r, COLORREF c)
    {
        SetDCBrushColor(dc, c);
        FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
    }
    void text(HDC dc, RECT r, const wstring &s, COLORREF color, HFONT type, UINT align = DT_CENTER)
    {
        auto old = SelectObject(dc, type);
        SetTextColor(dc, color);
        SetBkMode(dc, TRANSPARENT);
        DrawText(dc, s.c_str(), -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, old);
    }
    void button(const DRAWITEMSTRUCT &b)
    {
        int id = b.CtlID;
        RECT r = b.rcItem;
        auto dc = b.hDC;
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(b.hwndItem, &p);
        bool over = PtInRect(&r, p) && IsWindowEnabled(b.hwndItem);
        bool thumb = id >= Thumb;
        bool selected = (id == Open && !picture) || (id == Edit && canEdit()) || (id == Info && info) ||
                        (id == Strip && strip && slots) || (id == Slide && slide) ||
                        (id == Fit && fit && picture) || (thumb && first + id - Thumb == index);
        bool down = b.itemState & ODS_SELECTED;
        COLORREF color = down ? (hc ? accent : muted) : over ? hot : selected ? accent : base;
        COLORREF ink = (b.itemState & ODS_DISABLED) ? (hc ? GetSysColor(COLOR_GRAYTEXT) : RGB(135, 143, 156))
                       : hc && color == accent      ? GetSysColor(COLOR_HIGHLIGHTTEXT)
                       : selected || down ? (GetRValue(color) * 3 + GetGValue(color) * 6 + GetBValue(color) > 1400
                                                 ? RGB(10, 19, 28)
                                                 : RGB(255, 255, 255))
                                          : fg;
        fill(dc, r, base);
        auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
        auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, color);
        RoundRect(dc, 0, 0, r.right + 1, r.bottom + 1, px(14), px(14));
        SelectObject(dc, brush);
        SelectObject(dc, pen);
        if (id >= MinimizeWindow && id <= CloseFrame)
        {
            if (id == CloseFrame && over && !hc)
            {
                color = RGB(196, 43, 28);
                ink = RGB(255, 255, 255);
            }
            fill(dc, r, color);
            auto glyph = id == MinimizeWindow ? L"\uE921"
                         : id == CloseFrame   ? L"\uE8BB"
                         : IsZoomed(w)        ? L"\uE923"
                                              : L"\uE922";
            text(dc, r, glyph, ink, captionIcons);
        }
        else if (id == Filename)
        {
            InflateRect(&r, -px(6), 0);
            text(dc, r, PathFindFileName(path.c_str()), ink, font);
        }
        else if (id == Open)
        {
            POINT folderIcon[] = {{px(11), px(25)}, {px(11), px(13)}, {px(18), px(13)}, {px(20), px(15)},
                                  {px(28), px(15)}, {px(28), px(18)}, {px(14), px(18)}, {px(11), px(25)},
                                  {px(27), px(25)}, {px(30), px(18)}, {px(28), px(18)}};
            auto stroke = CreatePen(PS_SOLID, px(1), ink);
            auto previous = SelectObject(dc, stroke);
            Polyline(dc, folderIcon, ARRAYSIZE(folderIcon));
            SelectObject(dc, previous);
            DeleteObject(stroke);
        }
        else if (thumb)
        {
            int k = first + id - Thumb;
            if (k >= total())
                return;
            auto it = thumbnails.find(files[k]);
            if (it != thumbnails.end() && it->second)
            {
                auto &im = *it->second;
                double factor =
                    std::min((r.right - px(8)) / double(im.width), (r.bottom - px(8)) / double(im.height));
                int tw = int(im.width * factor), th = int(im.height * factor);
                BITMAPINFO bi{};
                bi.bmiHeader = {sizeof(BITMAPINFOHEADER), LONG(im.width), -LONG(im.height), 1, 32, BI_RGB};
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
                StretchDIBits(dc, (r.right - tw) / 2, (r.bottom - th) / 2, tw, th, 0, 0, im.width, im.height,
                              im.frames[0].pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
            }
            else
                text(dc, r, std::to_wstring(k + 1), ink, font);
        }
        else if (id == Edit)
        {
            text(dc, {px(8), 0, px(36), r.bottom}, L"\uE70F", ink, icons);
            text(dc, {px(36), 0, r.right - px(7), r.bottom}, labels.at(Edit), ink, font);
        }
        else if (id == Custom || id == Actual)
        {
            wchar_t name[80]{};
            GetWindowText(b.hwndItem, name, 80);
            if (id == Custom)
                text(dc, r, picture ? std::format(L"{:.0f}%", scale * 100) : L"—", ink, font);
            else
                text(dc, r, id == Actual ? L"1:1" : name, ink, font);
        }
        else
        {
            constexpr wchar_t glyphs[] = L"  \uE76B\uE76C\uE7AD\uE946\uE8A9\uE768\uE740\uE738\uE710\uE9A6 \uE712";
            wchar_t glyph = id == Options          ? L'\uE713'
                            : id == Print          ? L'\uE749'
                            : id == Trash          ? L'\uE74D'
                            : id == Rename         ? L'\uE8AC'
                            : id == Copy           ? L'\uE8C8'
                            : id == BackPage       ? L'\uE70E'
                            : id == ForwardPage    ? L'\uE70D'
                            : id == Slide && slide ? L'\uE71A'
                                                   : glyphs[id];
            text(dc, r, wstring(1, glyph), ink, icons);
        }
        if (b.itemState & ODS_FOCUS)
        {
            InflateRect(&r, -2, -2);
            DrawFocusRect(dc, &r);
        }
    }
    HWND canvas{};
    void reset()
    {
        bitmap.Reset();
        target.Reset();
    }
    HRESULT render()
    {
        if (!target)
        {
            auto props = D2D1::RenderTargetProperties(software ? D2D1_RENDER_TARGET_TYPE_SOFTWARE
                                                               : D2D1_RENDER_TARGET_TYPE_HARDWARE);
            HRESULT hr = factory->CreateHwndRenderTarget(
                props, D2D1::HwndRenderTargetProperties(canvas, D2D1::SizeU(aw(), ah())), &target);
            if (FAILED(hr))
                return hr;
            target->SetDpi(96, 96);
        }
        if (picture && !bitmap)
        {
            auto props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            HRESULT hr =
                target->CreateBitmap(D2D1::SizeU(picture->width, picture->height),
                                     picture->frames[frame].pixels.data(), picture->width * 4, props, &bitmap);
            if (FAILED(hr))
                return hr;
        }
        target->BeginDraw();
        target->Clear(D2D1::ColorF(GetRValue(bg) / 255.f, GetGValue(bg) / 255.f, GetBValue(bg) / 255.f));
        if (picture && bitmap)
        {
            float cx = float(aw() / 2. + dx), cy = float(ah() / 2. + dy), x = float(scale * picture->width / 2),
                  y = float(scale * picture->height / 2);
            target->SetTransform(D2D1::Matrix3x2F::Rotation(float(angle), D2D1::Point2F(cx, cy)));
            auto rect = D2D1::RectF(cx - x, cy - y, cx + x, cy + y);
            ComPtr<ID2D1DeviceContext> context;
            if (!software && !nearest && scale < 1 && SUCCEEDED(target.As(&context)))
                context->DrawBitmap(bitmap.Get(), &rect, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr,
                                    nullptr);
            else
                target->DrawBitmap(bitmap.Get(), rect, 1,
                                   nearest || scale >= 8 ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                                         : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        return target->EndDraw();
    }
    void paintCanvas(HDC dc)
    {
        RECT r{0, 0, aw(), ah()};
        if (!picture)
        {
            fill(dc, r, bg);
            RECT box = r;
            box.bottom -= px(48);
            text(dc, box, path.empty() ? L"Orosi Photos" : PathFindFileName(path.c_str()), fg, heading);
            r.top += px(40);
            text(dc, r, path.empty() ? tr(Empty) : message, muted, font);
            return;
        }
        HRESULT hr = render();
        if (FAILED(hr))
        {
            reset();
            if (hr != D2DERR_RECREATE_TARGET)
                software = true;
            if (FAILED(render()))
            {
                reset();
                fill(dc, r, bg);
                text(dc, r, tr(Failed), fg, font);
            }
        }
    }
    void paint(HDC dc)
    {
        RECT r{0, 0, width, height};
        fill(dc, r, base);
        if (full || editor)
            return;
        if (renaming)
        {
            RECT box{};
            GetWindowRect(nameBox, &box);
            MapWindowPoints(nullptr, w, reinterpret_cast<POINT *>(&box), 2);
            InflateRect(&box, px(5), px(6));
            fill(dc, box, accent);
            InflateRect(&box, -px(1), -px(2));
            fill(dc, box, base);
        }
        if (integrated && path.empty())
            text(dc, title, L"Orosi Photos", fg, font);
        if (info)
            text(dc, {area.right + px(16), area.top, width, area.top + px(52)}, tr(Details), fg, heading, DT_LEFT);
        if (picture)
        {
            bool pages = picture->pages > 1;
            auto status = pages ? std::format(L"{} / {}", page + 1, picture->pages)
                                : std::format(L"{} / {}", index + 1, total());
            if (width > px(690))
                status += std::format(L"     ·     {} × {}{}", picture->originalWidth, picture->originalHeight,
                                      picture->preview ? L"   ◇" : L"");
            if (picture->container == GUID_ContainerFormatAdng)
                status = tr(246) + L"   " + status;
            if (wideBar() && !pages)
            {
                auto ext = PathFindExtension(path.c_str());
                if (*ext && wcslen(ext) <= 6)
                {
                    wstring type(ext + 1);
                    CharUpperBuff(type.data(), DWORD(type.size()));
                    status = type + L"   ·   " + status;
                }
                if (width >= px(1024))
                {
                    wchar_t bytes[64]{};
                    if (StrFormatByteSizeW(picture->fileBytes, bytes, ARRAYSIZE(bytes)))
                        status += wstring(L"   ·   ") + bytes;
                }
            }
            RECT box{px((pages ? 240 : 150) + (wideBar() ? 44 : 0)), height - px(52),
                     width - px(wideBar() ? 464 : 275), height};
            if (box.right > box.left)
                text(dc, box, status, muted, font, DT_LEFT);
        }
    }
    void queue()
    {
        background.clear();
        if (editor)
            return;
        if (thumbnails.size() + slots > 24)
            thumbnails.clear();
        for (int i = first; i < first + slots; i++)
            if (!thumbnails.contains(files[i]))
                background.add(Small, files[i]);
        if (picture && index + 1 < total() && (!prefetched || ahead != files[index + 1]) &&
            picture->width * picture->height <= 12000000)
        {
            prefetched.reset();
            ahead = files[index + 1];
            background.add(Ahead, ahead);
        }
    }
    void showPicture(Picture im, HRESULT hr)
    {
        picture = std::move(im);
        busy = false;
        bitmap.Reset();
        if (!picture)
        {
            int reason = Bad;
            if (hr == WINCODEC_ERR_IMAGESIZEOUTOFRANGE || hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE))
                reason = Large;
            else if (hr == WINCODEC_ERR_COMPONENTINITIALIZEFAILURE)
                reason = 247;
            else if (hr == MF_E_TOPO_CODEC_NOT_FOUND)
                reason = !_wcsicmp(PathFindExtension(path.c_str()), L".heic") ? 249 : 250;
            else if (hr == WINCODEC_ERR_COMPONENTNOTFOUND && !_wcsicmp(PathFindExtension(path.c_str()), L".dng"))
                reason = 248;
            message = tr(reason);
        }
        auto description = picture ? std::format(L"{}  {} × {}", PathFindFileName(path.c_str()),
                                                 picture->originalWidth, picture->originalHeight)
                                   : message;
        if (picture && picture->container == GUID_ContainerFormatAdng)
            description = tr(246) + L"  " + description;
        SetWindowText(canvas, description.c_str());
        if (picture && picture->container == GUID_ContainerFormatAdng)
            SetWindowText(panel, (tr(246) + L"\r\n" + picture->info).c_str());
        else
            SetWindowText(panel, picture ? picture->info.c_str() : message.c_str());
        if (picture && picture->frames.size() > 1)
        {
            UINT delay = picture->frames[0].ms;
            due = GetTickCount64() + delay;
            SetTimer(w, Animation, delay, nullptr);
        }
        layout();
        queue();
    }
    void load(int k, UINT which = 0)
    {
        if (k < 0 || k >= total())
            return;
        cancelRename();
        index = k;
        page = which;
        path = files[index];
        angle = 0;
        fit = true;
        dx = dy = 0;
        frame = loops = 0;
        KillTimer(w, Animation);
        loader.clear();
        background.clear();
        picture.reset();
        bitmap.Reset();
        message = tr(Loading);
        SetWindowText(canvas, message.c_str());
        SetWindowText(panel, message.c_str());
        SetWindowText(w, (wstring(PathFindFileName(path.c_str())) + L"  —  Orosi Photos").c_str());
        if (!page && path == ahead && prefetched)
        {
            ahead.clear();
            showPicture(std::move(prefetched), S_OK);
            return;
        }
        ahead.clear();
        prefetched.reset();
        busy = true;
        layout();
        loader.add(Main, path, page);
    }
    void open(const wstring &file)
    {
        if (file.empty())
            return;
        DWORD attrs = GetFileAttributes(file.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
        {
            error();
            return;
        }
        wchar_t buf[32768];
        DWORD n = GetFullPathName(file.c_str(), 32768, buf, nullptr);
        if (!n || n >= 32768)
        {
            error();
            return;
        }
        scanner.clear();
        ahead.clear();
        prefetched.reset();
        thumbnails.clear();
        files = {buf};
        load(0);
        scanner.add(Scan, path);
    }
    void done()
    {
        Result r{};
        while (scanner.pop(r))
            if (!r.list.empty())
            {
                auto it = std::find(r.list.begin(), r.list.end(), path);
                if (it != r.list.end())
                {
                    index = int(it - r.list.begin());
                    files = std::move(r.list);
                    layout();
                    if (!busy)
                        queue();
                }
            }
        while (loader.pop(r))
            if (r.file == path && r.page == page)
                showPicture(std::move(r.picture), r.error);
        while (background.pop(r))
        {
            if (r.kind == Ahead)
            {
                if (r.file == ahead && r.picture && r.picture->frames.size() == 1 &&
                    r.picture->width * r.picture->height <= 12000000)
                    prefetched = std::move(r.picture);
            }
            else
            {
                thumbnails[r.file] = std::move(r.picture);
                for (int i = 0; i < slots; i++)
                    if (files[first + i] == r.file)
                        InvalidateRect(buttons.at(Thumb + i), nullptr, TRUE);
            }
        }
    }
    void zoom(double value, double x = 0, double y = 0)
    {
        if (!picture || !std::isfinite(value) || value <= 0)
            return;
        double next = std::clamp(value, 0.001, 64.);
        fit = false;
        dx = x + (dx - x) * next / scale;
        dy = y + (dy - y) * next / scale;
        scale = next;
        bounds();
        redraw();
        InvalidateRect(buttons.at(Fit), nullptr, TRUE);
    }
    void handleGesture(const GESTUREINFO &g)
    {
        POINT pt{g.ptsLocation.x, g.ptsLocation.y};
        ScreenToClient(w, &pt);
        if (!(g.dwFlags & GF_BEGIN))
        {
            if (g.dwID == GID_ZOOM && gesture)
                zoom(scale * double(g.ullArguments) / double(gesture), pt.x - aw() / 2.,
                     pt.y - area.top - ah() / 2.);
            if (g.dwID == GID_PAN)
            {
                dx += pt.x - mouse.x;
                dy += pt.y - mouse.y;
                bounds();
                redraw();
            }
        }
        gesture = g.dwID == GID_ZOOM && !(g.dwFlags & GF_END) ? g.ullArguments : 0;
        mouse = pt;
    }
    bool monitorBounds(RECT &r) const
    {
        MONITORINFO mi{sizeof mi};
        if (!GetMonitorInfo(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
            return false;
        r = mi.rcMonitor;
        return true;
    }
    void updateFrame()
    {
        // Keep native EDIT text and selection outside the DWM glass region.
        MARGINS margins{0, 0, full ? 0 : 1, 0};
        bool available = SUCCEEDED(DwmExtendFrameIntoClientArea(w, &margins));
        if (!full && integrated != available)
        {
            integrated = available;
            SetWindowPos(w, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    void fullscreen()
    {
        RECT r{};
        if (!full && !monitorBounds(r))
            return;
        full = !full;
        updateFrame();
        if (full)
        {
            SetFocus(w);
            GetWindowPlacement(w, &placement);
            style = GetWindowLongPtr(w, GWL_STYLE);
            SetWindowLongPtr(w, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(w, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        }
        else
        {
            slide = false;
            KillTimer(w, Show);
            SetWindowLongPtr(w, GWL_STYLE, style);
            SetWindowPlacement(w, &placement);
            SetWindowPos(w, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        }
        layout();
        queue();
    }

    void orientedPixels(DWORD *data, bool whitePaper) const
    {
        auto &src = picture->frames[frame].pixels;
        UINT x = picture->width, y = picture->height;
        for (UINT j = 0; j < y; j++)
            for (UINT i = 0; i < x; i++)
            {
                UINT k = angle == 90    ? i * y + y - 1 - j
                         : angle == 180 ? x * y - 1 - j * x - i
                         : angle == 270 ? (x - 1 - i) * y + j
                                        : j * x + i;
                DWORD pixel = src[j * x + i];
                data[k] = whitePaper ? (pixel & 0xffffff) + (255 - (pixel >> 24)) * 0x010101 : pixel;
            }
    }
    void printPage(HDC dc, PCWSTR output = nullptr) const
    {
        int x = GetDeviceCaps(dc, HORZRES), y = GetDeviceCaps(dc, VERTRES);
        int sx = GetDeviceCaps(dc, LOGPIXELSX), sy = GetDeviceCaps(dc, LOGPIXELSY);
        if (x <= 0 || y <= 0 || sx <= 0 || sy <= 0)
            throw E_FAIL;
        int iw = picture->width, ih = picture->height;
        if (angle % 180)
            std::swap(iw, ih);
        double factor = std::min(x / double(sx) / iw, y / double(sy) / ih);
        int pw = std::clamp(int(std::lround(iw * factor * sx)), 1, x);
        int ph = std::clamp(int(std::lround(ih * factor * sy)), 1, y);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), iw, -ih, 1, 32, BI_RGB};
        vector<DWORD> pixels(size_t(iw) * ih);
        orientedPixels(pixels.data(), true);
        DOCINFO doc{sizeof doc, PathFindFileName(path.c_str()), output};
        if (StartDoc(dc, &doc) <= 0)
            throw E_FAIL;
        if (StartPage(dc) <= 0)
        {
            AbortDoc(dc);
            throw E_FAIL;
        }
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        int lines = StretchDIBits(dc, (x - pw) / 2, (y - ph) / 2, pw, ph, 0, 0, iw, ih, pixels.data(), &bi,
                                  DIB_RGB_COLORS, SRCCOPY);
        if (!lines || lines == int(GDI_ERROR) || EndPage(dc) <= 0)
        {
            AbortDoc(dc);
            throw E_FAIL;
        }
        if (EndDoc(dc) <= 0)
            throw E_FAIL;
    }
    static UINT_PTR CALLBACK printCaption(HWND dlg, UINT msg, WPARAM, LPARAM lp)
    {
        if (msg == WM_INITDIALOG)
        {
            auto pd = reinterpret_cast<PRINTDLG *>(lp);
            SetWindowText(dlg, reinterpret_cast<PCWSTR>(pd->lCustData));
        }
        return 0;
    }
    void print()
    {
        auto caption = tr(Print) + L"   " + PathFindFileName(path.c_str());
        PRINTDLG dialog{sizeof dialog};
        dialog.hwndOwner = w;
        dialog.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE |
                       PD_HIDEPRINTTOFILE | PD_ENABLEPRINTHOOK;
        dialog.lpfnPrintHook = printCaption;
        dialog.lCustData = LPARAM(caption.c_str());
        dialog.nCopies = 1;
        BOOL accepted = PrintDlg(&dialog);
        DWORD failure = accepted ? 0 : CommDlgExtendedError();
        if (dialog.hDevMode)
            GlobalFree(dialog.hDevMode);
        if (dialog.hDevNames)
            GlobalFree(dialog.hDevNames);
        std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)> dc(dialog.hDC, DeleteDC);
        if (failure || (accepted && !dc))
            throw E_FAIL;
        if (accepted)
            printPage(dc.get());
    }
    void clipboard(bool asPath)
    {
        if (path.empty() || (!asPath && !picture))
            return;
        size_t bytes = asPath ? (path.size() + 1) * sizeof(wchar_t)
                              : sizeof(BITMAPV5HEADER) + picture->frames[frame].pixels.size() * 4;
        HGLOBAL h = GlobalAlloc(GHND, bytes);
        if (!h)
        {
            error();
            return;
        }
        auto dst = GlobalLock(h);
        if (!dst)
        {
            GlobalFree(h);
            error();
            return;
        }
        if (asPath)
            memcpy(dst, path.c_str(), bytes);
        else
        {
            auto header = static_cast<BITMAPV5HEADER *>(dst);
            UINT x = picture->width, y = picture->height;
            header->bV5Size = sizeof *header;
            header->bV5Width = angle % 180 ? y : x;
            header->bV5Height = -LONG(angle % 180 ? x : y);
            header->bV5Planes = 1;
            header->bV5BitCount = 32;
            header->bV5Compression = BI_BITFIELDS;
            header->bV5RedMask = 0xff0000;
            header->bV5GreenMask = 0xff00;
            header->bV5BlueMask = 255;
            header->bV5AlphaMask = 0xff000000;
            header->bV5CSType = LCS_sRGB;
            orientedPixels(reinterpret_cast<DWORD *>(header + 1), false);
        }
        GlobalUnlock(h);
        bool success = false;
        if (OpenClipboard(w))
        {
            success = EmptyClipboard() && SetClipboardData(asPath ? CF_UNICODETEXT : CF_DIBV5, h);
            CloseClipboard();
        }
        if (!success)
        {
            GlobalFree(h);
            error();
        }
    }
    void requireFile()
    {
        DWORD attrs = GetFileAttributes(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
            throw E_ACCESSDENIED;
    }
    void removeFile()
    {
        requireFile();
        wchar_t root[32768]{};
        if (!GetVolumePathName(path.c_str(), root, 32768) || GetDriveType(root) != DRIVE_FIXED)
            throw E_ACCESSDENIED;
        if (MessageBox(w, (tr(Ask) + L"\n\n" + path).c_str(), L"Orosi Photos",
                       MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
            return;
        requireFile();
        ComPtr<IFileOperation> op;
        ComPtr<IShellItem> item;
        checkHR(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&op)));
        checkHR(op->SetOwnerWindow(w));
        checkHR(op->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO | FOF_NOERRORUI | FOF_SILENT));
        checkHR(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)));
        checkHR(op->DeleteItem(item.Get(), nullptr));
        checkHR(op->PerformOperations());
        BOOL aborted = TRUE;
        checkHR(op->GetAnyOperationsAborted(&aborted));
        if (aborted)
            return;
        if (GetFileAttributes(path.c_str()) != INVALID_FILE_ATTRIBUTES)
            throw E_FAIL;
        if (total() > 1)
            open(files[index + 1 < total() ? index + 1 : index - 1]);
        else
        {
            loader.clear();
            scanner.clear();
            background.clear();
            KillTimer(w, Animation);
            picture.reset();
            bitmap.Reset();
            prefetched.reset();
            thumbnails.clear();
            path.clear();
            files.clear();
            busy = false;
            info = false;
            SetWindowText(panel, L"");
            SetWindowText(canvas, tr(Empty).c_str());
            SetWindowText(w, L"Orosi Photos");
            layout();
        }
    }
    void renameTo(const wstring &name)
    {
        if (name.empty() || name.size() > 255 || name.find_first_of(L"\\/:*?\"<>|") != wstring::npos ||
            name.back() == '.' || name.back() == ' ' ||
            std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; }))
            throw E_INVALIDARG;
        auto dest = folder(path) + name;
        if (dest == path)
            return;
        requireFile();
        if (!MoveFileEx(path.c_str(), dest.c_str(), 0))
            throw E_FAIL;
        open(dest);
    }
    void cancelRename()
    {
        if (!renaming)
            return;
        renaming = false;
        SendMessage(nameBox, EM_HIDEBALLOONTIP, 0, 0);
        if (GetFocus() == nameBox)
            SetFocus(w);
        ShowWindow(nameBox, SW_HIDE);
        layout();
    }
    void renameFile()
    {
        if (full)
            fullscreen();
        auto name = PathFindFileName(path.c_str());
        SetWindowText(nameBox, name);
        renaming = true;
        layout();
        SetFocus(nameBox);
        auto extension = PathFindExtension(name);
        SendMessage(nameBox, EM_SETSEL, 0, extension > name ? extension - name : -1);
    }
    void commitRename()
    {
        wchar_t name[256]{};
        GetWindowText(nameBox, name, ARRAYSIZE(name));
        try
        {
            renameTo(name);
            cancelRename();
        }
        catch (HRESULT)
        {
            auto headingText = tr(Name), reason = tr(RenameFailed);
            EDITBALLOONTIP tip{sizeof tip, headingText.c_str(), reason.c_str(), TTI_ERROR};
            SendMessage(nameBox, EM_SHOWBALLOONTIP, 0, LPARAM(&tip));
        }
    }
    void browse()
    {
        ComPtr<IFileOpenDialog> dlg;
        checkHR(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)));
        auto images = tr(Images), all = tr(All);
        COMDLG_FILTERSPEC types[] = {{images.c_str(), formats}, {all.c_str(), L"*.*"}};
        checkHR(dlg->SetFileTypes(2, types));
        checkHR(dlg->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT));
        HRESULT hr = dlg->Show(w);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return;
        checkHR(hr);
        ComPtr<IShellItem> item;
        checkHR(dlg->GetResult(&item));
        PWSTR name = nullptr;
        checkHR(item->GetDisplayName(SIGDN_FILESYSPATH, &name));
        wstring file = name;
        CoTaskMemFree(name);
        open(file);
    }
    void drawMenu(const DRAWITEMSTRUCT &b)
    {
        auto dc = b.hDC;
        auto r = b.rcItem;
        bool over = b.itemState & ODS_SELECTED, disabled = b.itemState & ODS_DISABLED;
        auto ink = disabled ? muted : fg;
        fill(dc, r, base);
        if (over)
        {
            InflateRect(&r, -px(4), -1);
            auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
            auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
            SetDCBrushColor(dc, hot);
            RoundRect(dc, r.left, r.top, r.right, r.bottom, px(10), px(10));
            SelectObject(dc, brush);
            SelectObject(dc, pen);
        }
        r = b.rcItem;
        if (b.itemState & ODS_CHECKED)
            text(dc, {r.left, r.top, r.left + px(32), r.bottom}, L"\uE73E", ink, icons);
        r.left += px(34);
        r.right -= px(18);
        auto &label = menuLabels.at(int(b.itemID));
        auto pos = label.find(L'\t');
        text(dc, r, label.substr(0, pos), ink, font, DT_LEFT);
        if (pos != wstring::npos)
            text(dc, r, label.substr(pos + 1), muted, font, DT_RIGHT);
    }
    void menu(POINT p, bool alignRight = false, bool options = false)
    {
        HMENU m = CreatePopupMenu();
        if (!m)
            return;
        MENUINFO settings{sizeof settings};
        settings.fMask = MIM_BACKGROUND;
        settings.hbrBack = surface;
        if (!hc)
            SetMenuInfo(m, &settings);
        auto add = [&](int id, PCWSTR key = L"", bool enabled = true, bool selected = false) {
            auto &label = menuLabels[id];
            label = tr(id) + key;
            AppendMenu(m, MF_STRING | (enabled ? 0 : MF_GRAYED) | (selected ? MF_CHECKED : 0), id, label.c_str());
            if (!hc)
            {
                MENUITEMINFO mi{sizeof mi};
                mi.fMask = MIIM_FTYPE;
                mi.fType = MFT_OWNERDRAW;
                SetMenuItemInfo(m, id, FALSE, &mi);
            }
        };
        auto sep = [&] { AppendMenu(m, MF_SEPARATOR, 0, nullptr); };
        if (options)
        {
            for (int id : {SystemTheme, Light, Dark})
                add(id, L"", !hc, id == theme);
            sep();
            add(Strip, L"\tF", true, strip);
            add(Pixel, L"", true, nearest);
            sep();
            add(Fit, L"", bool(picture), fit && picture);
            add(Actual, L"\t100%", bool(picture), !fit && picture && scale == 1);
            add(Custom, L"", bool(picture));
        }
        else
        {
            bool file = !path.empty();
            add(Open, L"\tCtrl+O");
            add(NewWindow, L"\tCtrl+N");
            add(Edit, L"\tCtrl+E", canEdit());
            add(Print, L"\tCtrl+P", bool(picture));
            sep();
            add(Copy, L"\tCtrl+C", bool(picture));
            add(Path, L"\tCtrl+Shift+C", file);
            add(Locate, L"\tCtrl+L", file);
            add(With, L"", file);
            add(Rename, L"\tF2", file && !busy);
            add(Trash, L"\tDel", file && !busy);
            sep();
            add(Info, L"\tI", file, info);
            add(Strip, L"\tF", total() > 1, strip);
            add(Slide, L"\tF5", total() > 1, slide);
            add(Full, L"\tF11", true, full);
            add(Pixel, L"", true, nearest);
            add(Retry, L"\tCtrl+R", file);
            if (picture && picture->pages > 1)
            {
                add(BackPage, L"\tPgUp", page > 0);
                add(ForwardPage, L"\tPgDn", page + 1 < picture->pages);
            }
            sep();
            for (int id : {SystemTheme, Light, Dark})
                add(id, L"", !hc, id == theme);
            sep();
            add(Options);
        }
        int result =
            TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | (alignRight ? TPM_RIGHTALIGN : TPM_LEFTALIGN), p.x,
                           p.y, 0, w, nullptr);
        DestroyMenu(m);
        if (result)
            command(result);
    }
    bool canEdit() const
    {
        return picture && !picture->preview && picture->frames.size() == 1 && picture->pages == 1;
    }
    void command(int id)
    {
        if (id >= MinimizeWindow && id <= CloseFrame)
        {
            auto cmd = id == CloseFrame       ? SC_CLOSE
                       : id == MinimizeWindow ? SC_MINIMIZE
                       : IsZoomed(w)          ? SC_RESTORE
                                              : SC_MAXIMIZE;
            PostMessage(w, WM_SYSCOMMAND, cmd, 0);
            return;
        }
        if (editor)
            return;
        cancelRename();
        if (id == Filename)
            id = Rename;
        if (slide && id != Slide && id != Full && id != Next && id != Prev)
        {
            slide = false;
            KillTimer(w, Show);
        }
        if (id >= Thumb)
        {
            if (id - Thumb < slots)
                load(first + id - Thumb);
            return;
        }
        switch (id)
        {
        case Open:
            browse();
            break;
        case NewWindow: {
            wchar_t exe[32768];
            if (!GetModuleFileName(nullptr, exe, 32768) ||
                INT_PTR(ShellExecute(w, L"open", exe, nullptr, nullptr, SW_SHOW)) <= 32)
                throw E_FAIL;
            break;
        }
        case Options:
        case More: {
            RECT r;
            if (full)
                GetWindowRect(w, &r);
            else
                GetWindowRect(buttons.at(IsWindowVisible(buttons.at(id)) ? id : More), &r);
            menu({r.right, full ? r.top : r.bottom}, true, id == Options);
            break;
        }
        case Full:
            fullscreen();
            break;
        case Slide:
            if (total() > 1)
            {
                if (slide)
                {
                    fullscreen();
                    return;
                }
                if (!full)
                    fullscreen();
                slide = true;
                SetTimer(w, Show, 4000, nullptr);
            }
            break;
        case Strip:
            strip = !strip;
            layout();
            queue();
            break;
        case Info:
            if (!path.empty())
            {
                if (full)
                    fullscreen();
                info = !info;
                layout();
                SetFocus(info ? panel : buttons.at(Info));
            }
            break;
        case Next:
            load(index + 1);
            break;
        case Prev:
            load(index - 1);
            break;
        case BackPage:
            if (page && !busy)
                load(index, page - 1);
            break;
        case ForwardPage:
            if (picture && page + 1 < picture->pages)
                load(index, page + 1);
            break;
        case Edit: {
            if (!canEdit())
            {
                if (picture)
                    MessageBox(w, tr(245).c_str(), L"Orosi Photos", MB_ICONINFORMATION);
                break;
            }
            if (full)
                fullscreen();
            background.clear();
            editor = editImage(w, picture, path, angle, dark, integrated);
            restoreAfterEdit = !IsZoomed(w) && (width < px(660) || height < px(530));
            ShowWindow(canvas, SW_HIDE);
            ShowWindow(zoomBar, SW_HIDE);
            ShowWindow(panel, SW_HIDE);
            for (auto [cmd, button] : buttons)
                ShowWindow(button, SW_HIDE);
            DragAcceptFiles(w, FALSE);
            if (restoreAfterEdit)
                ShowWindow(w, SW_MAXIMIZE);
            layout();
            SetFocus(GetNextDlgTabItem(editor->w, nullptr, FALSE));
            break;
        }
        case Rotate:
            if (picture)
            {
                angle = (angle + 90) % 360;
                dx = dy = 0;
                layout();
            }
            break;
        case Fit:
            fit = true;
            dx = dy = 0;
            layout();
            break;
        case Actual:
            zoom(1);
            break;
        case Custom: {
            Prompt p{tr(Custom), std::to_wstring(int(scale * 100 + .5))};
            if (DialogBoxParam(instance, MAKEINTRESOURCE(101), w, promptProc, LPARAM(&p)) == IDOK)
            {
                wchar_t *end = nullptr;
                double percent = wcstod(p.value.c_str(), &end);
                if (*end || !std::isfinite(percent) || percent < .1 || percent > 6400)
                    throw E_INVALIDARG;
                zoom(percent / 100);
            }
            break;
        }
        case Plus:
            zoom(scale * 1.25);
            break;
        case Minus:
            zoom(scale / 1.25);
            break;
        case Pixel:
            nearest = !nearest;
            redraw();
            break;
        case SystemTheme:
        case Light:
        case Dark:
            theme = id;
            colors();
            break;
        case Copy:
            clipboard(false);
            break;
        case Print:
            if (picture)
                print();
            break;
        case Path:
            clipboard(true);
            break;
        case Retry:
            if (!path.empty())
                open(path);
            break;
        default:
            if (path.empty())
                return;
            if (id == Rename && !busy)
                renameFile();
            if (id == Trash && !busy)
                removeFile();
            if (id == Locate)
            {
                auto pidl = ILCreateFromPath(path.c_str());
                if (!pidl)
                    throw E_FAIL;
                HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
                ILFree(pidl);
                checkHR(hr);
            }
            if (id == With)
            {
                OPENASINFO oa{path.c_str(), nullptr, OAIF_EXEC | OAIF_HIDE_REGISTRATION};
                auto hr = SHOpenWithDialog(w, &oa);
                if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                    checkHR(hr);
            }
        }
    }
    bool key(int k)
    {
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (renaming && GetFocus() == nameBox)
        {
            if (k == VK_RETURN)
                commitRename();
            else if (k == VK_ESCAPE || k == VK_TAB)
                cancelRename();
            else if (ctrl && k == 'A')
                SendMessage(nameBox, EM_SETSEL, 0, -1);
            else
                return false;
            return true;
        }
        if (k == VK_ESCAPE)
        {
            if (full)
                fullscreen();
            else if (info)
                command(Info);
            else
                SetFocus(w);
            return true;
        }
        if (k == VK_TAB)
        {
            auto b = GetNextDlgTabItem(w, GetFocus() == w ? nullptr : GetFocus(), shift);
            if (b)
                SetFocus(b);
            return true;
        }
        if (GetFocus() == zoomBar && k >= VK_PRIOR && k <= VK_DOWN)
            return false;
        if (GetFocus() == panel &&
            (k == VK_UP || k == VK_DOWN || k == VK_NEXT || k == VK_PRIOR || (ctrl && k == 'C')))
            return false;
        int cmd = 0;
        switch (k)
        {
        case 'O':
            if (ctrl)
                cmd = Open;
            break;
        case 'P':
            if (ctrl)
                cmd = Print;
            break;
        case 'N':
            if (ctrl)
                cmd = NewWindow;
            break;
        case 'E':
            cmd = Edit;
            break;
        case 'R':
            cmd = ctrl ? Retry : Rotate;
            break;
        case 'C':
            if (ctrl)
                cmd = shift ? Path : Copy;
            break;
        case 'L':
            if (ctrl)
                cmd = Locate;
            break;
        case 'I':
            cmd = Info;
            break;
        case 'F':
        case 'T':
            cmd = Strip;
            break;
        case '0':
            cmd = Fit;
            break;
        case '1':
            cmd = Actual;
            break;
        case VK_F11:
            cmd = Full;
            break;
        case VK_F5:
            cmd = Slide;
            break;
        case VK_DELETE:
            cmd = Trash;
            break;
        case VK_F2:
            cmd = Rename;
            break;
        case VK_PRIOR:
            cmd = BackPage;
            break;
        case VK_NEXT:
            cmd = ForwardPage;
            break;
        case VK_HOME:
            load(0);
            return true;
        case VK_END:
            load(total() - 1);
            return true;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
            if (ctrl)
            {
                dx += px(48) * ((k == VK_LEFT) - (k == VK_RIGHT));
                dy += px(48) * ((k == VK_UP) - (k == VK_DOWN));
                bounds();
                redraw();
                return true;
            }
            if (k == VK_LEFT || k == VK_RIGHT)
                cmd = k == VK_LEFT ? Prev : Next;
            break;
        case VK_ADD:
        case VK_OEM_PLUS:
            cmd = Plus;
            break;
        case VK_SUBTRACT:
        case VK_OEM_MINUS:
            cmd = Minus;
            break;
        case VK_RETURN:
            if (GetFocus() != w && GetFocus() != panel)
                cmd = GetDlgCtrlID(GetFocus());
            else
                cmd = Full;
            break;
        }
        if (cmd)
        {
            command(cmd);
            return true;
        }
        return false;
    }

    static LRESULT CALLBACK hoverProc(HWND b, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
    {
        auto self = reinterpret_cast<Viewer *>(ref);
        int id = GetDlgCtrlID(b);
        if (msg == WM_NCHITTEST && id >= MinimizeWindow && id <= CloseFrame)
            return HTTRANSPARENT;
        if (msg == WM_CAPTURECHANGED && id >= MinimizeWindow && id <= CloseFrame)
        {
            auto old = self->previousFocus;
            self->previousFocus = nullptr;
            auto result = DefSubclassProc(b, msg, wp, lp);
            if (GetFocus() == b && old && (old == self->w || IsChild(self->w, old)) && IsWindowEnabled(old))
                SetFocus(old);
            return result;
        }
        if (id == Filename)
        {
            if (msg == WM_LBUTTONDOWN)
                GetCursorPos(&self->titlePress);
            if (msg == WM_MOUSEMOVE && GetCapture() == b && (wp & MK_LBUTTON))
            {
                POINT p;
                GetCursorPos(&p);
                if (abs(p.x - self->titlePress.x) >= GetSystemMetricsForDpi(SM_CXDRAG, self->dpi) ||
                    abs(p.y - self->titlePress.y) >= GetSystemMetricsForDpi(SM_CYDRAG, self->dpi))
                {
                    ReleaseCapture();
                    return SendMessage(self->w, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(p.x, p.y));
                }
            }
        }
        if (msg == WM_MOUSEMOVE)
        {
            TRACKMOUSEEVENT ev{sizeof ev, TME_LEAVE, b, 0};
            TrackMouseEvent(&ev);
            InvalidateRect(b, nullptr, FALSE);
        }
        if (msg == WM_MOUSELEAVE)
            InvalidateRect(b, nullptr, FALSE);
        return DefSubclassProc(b, msg, wp, lp);
    }
    static LRESULT CALLBACK canvasProc(HWND b, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
    {
        if (msg == WM_NCHITTEST)
            return HTTRANSPARENT;
        if (msg == WM_ERASEBKGND)
            return 1;
        if (msg == WM_PAINT)
        {
            PAINTSTRUCT ps;
            auto dc = BeginPaint(b, &ps);
            reinterpret_cast<Viewer *>(ref)->paintCanvas(dc);
            EndPaint(b, &ps);
            return 0;
        }
        return DefSubclassProc(b, msg, wp, lp);
    }
    LRESULT event(UINT m, WPARAM a, LPARAM l)
    {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        LRESULT result = 0;
        if (renaming && m == WM_NCLBUTTONDOWN)
            cancelRename();
        // Let the button track the entire centered rectangle, including drag-out cancellation.
        if (integrated && !full && m == WM_NCLBUTTONDOWN && (a == HTMINBUTTON || a == HTMAXBUTTON || a == HTCLOSE))
        {
            int id = a == HTCLOSE ? CloseFrame : a == HTMAXBUTTON ? MaximizeWindow : MinimizeWindow;
            HWND button = buttons.at(id);
            previousFocus = GetFocus();
            ScreenToClient(button, &p);
            return SendMessage(button, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
        }
        if (integrated && !full && m != WM_NCHITTEST && DwmDefWindowProc(w, m, a, l, &result))
            return result;
        switch (m)
        {
        case WM_DWMCOMPOSITIONCHANGED:
            updateFrame();
            break;
        case WM_NCCALCSIZE:
            if (integrated && !full)
            {
                auto &r = *reinterpret_cast<RECT *>(l);
                RECT outer = r;
                DefWindowProc(w, m, a, l);
                r.top = outer.top + (IsZoomed(w) ? r.left - outer.left : 0);
                return 0;
            }
            break;
        case WM_NCHITTEST:
            if (integrated && !full)
            {
                LRESULT hit = DefWindowProc(w, m, a, l);
                if (hit != HTCLIENT)
                    return hit;
                ScreenToClient(w, &p);
                if (!IsZoomed(w) && p.y < px(6))
                    return p.x < px(8) ? HTTOPLEFT : p.x >= width - px(8) ? HTTOPRIGHT : HTTOP;
                if (auto hitButton = captionHit(p))
                    return hitButton;
                if (p.y < px(54))
                    return HTCAPTION;
                return HTCLIENT;
            }
            break;
        case WM_NCMOUSEMOVE:
        case WM_NCMOUSELEAVE: {
            int hit = m == WM_NCMOUSEMOVE ? int(a) : HTNOWHERE;
            if (hit != HTMINBUTTON && hit != HTMAXBUTTON && hit != HTCLOSE)
                hit = HTNOWHERE;
            if (captionHover != hit && panel)
            {
                captionHover = hit;
                for (int id : {MinimizeWindow, MaximizeWindow, CloseFrame})
                    InvalidateRect(buttons.at(id), nullptr, FALSE);
                if (hit)
                {
                    TRACKMOUSEEVENT track{sizeof track, TME_LEAVE | TME_NONCLIENT, w, 0};
                    TrackMouseEvent(&track);
                }
            }
            break;
        }
        case WM_CREATE:
            create();
            updateFrame();
            return 0;
        case WM_SETFOCUS:
            // A dismissed prompt can return focus to the frame instead of its embedded editor.
            if (editor && IsWindowEnabled(editor->w))
            {
                auto firstControl = GetNextDlgTabItem(editor->w, nullptr, FALSE);
                if (firstControl)
                    SetFocus(firstControl);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto mm = reinterpret_cast<MINMAXINFO *>(l);
            mm->ptMinTrackSize = editor ? POINT{px(680), px(590)} : POINT{px(452), px(302)};
            return 0;
        }
        case WM_SIZE:
            if (a != SIZE_MINIMIZED)
            {
                int old = slots;
                width = LOWORD(l);
                height = HIWORD(l);
                layout();
                if (slots != old && !busy)
                    queue();
            }
            return 0;
        case WM_DISPLAYCHANGE: {
            RECT r{};
            if (full && monitorBounds(r))
                SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            break;
        }
        case WM_DPICHANGED: {
            dpi = LOWORD(a);
            updateFrame();
            fonts();
            auto r = reinterpret_cast<RECT *>(l);
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
            layout();
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SYSCOLORCHANGE:
            if (panel)
                colors();
            if (editor)
                SendMessage(editor->w, m, a, l);
            break;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
            SetTextColor(HDC(a), fg);
            SetBkColor(HDC(a), base);
            return LRESULT(surface);
        case WM_NOTIFY: {
            auto nm = reinterpret_cast<NMHDR *>(l);
            if (nm->code == TTN_GETDISPINFO)
            {
                auto tt = reinterpret_cast<NMTTDISPINFO *>(l);
                tt->lpszText = labels[GetDlgCtrlID(HWND(nm->idFrom))].data();
                return 0;
            }
            break;
        }
        case WM_MEASUREITEM: {
            auto b = reinterpret_cast<MEASUREITEMSTRUCT *>(l);
            if (b->CtlType == ODT_MENU)
            {
                b->itemWidth = px(276);
                b->itemHeight = px(32);
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            auto &b = *reinterpret_cast<DRAWITEMSTRUCT *>(l);
            if (b.CtlType == ODT_MENU)
                drawMenu(b);
            else
            {
                button(b);
                opaqueHeader(b.hDC, b.rcItem.right, b.rcItem.bottom);
            }
            return TRUE;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            auto dc = BeginPaint(w, &ps);
            paint(dc);
            if (integrated && !full && !editor)
                opaqueHeader(dc, width, px(54));
            EndPaint(w, &ps);
            return 0;
        }
        case WM_CLOSE:
            if (editor)
            {
                SendMessage(editor->w, WM_CLOSE, 0, 0);
                return 0;
            }
            break;
        case EditorFinished: {
            if (!editor || editor->w != HWND(l))
                return 0;
            auto session = std::move(editor);
            DestroyWindow(session->w);
            if (session->closeViewer)
            {
                DestroyWindow(w);
                return 0;
            }
            if (restoreAfterEdit && IsZoomed(w))
                ShowWindow(w, SW_RESTORE);
            DragAcceptFiles(w, TRUE);
            ShowWindow(canvas, SW_SHOWNA);
            layout();
            if (!session->result.empty())
                open(session->result);
            else
                queue();
            SetFocus(canEdit() ? buttons.at(Edit) : w);
            return 0;
        }
        case WM_COMMAND:
            if (HWND(l) == nameBox && HIWORD(a) == EN_KILLFOCUS)
                cancelRename();
            else if (HIWORD(a) == BN_CLICKED && LOWORD(a))
                command(LOWORD(a));
            return 0;
        case Done:
            done();
            return 0;
        case WM_DROPFILES: {
            auto drop = HDROP(a);
            wchar_t file[32768]{};
            UINT n = DragQueryFile(drop, 0, nullptr, 0);
            if (n && n < 32768)
                DragQueryFile(drop, 0, file, 32768);
            DragFinish(drop);
            if (!editor)
                open(file);
            return 0;
        }
        case WM_CONTEXTMENU:
            if (editor)
                return 0;
            if (p.x == -1 && p.y == -1)
            {
                p = {width / 2, height / 2};
                ClientToScreen(w, &p);
            }
            menu(p);
            return 0;
        case WM_LBUTTONDBLCLK:
            if (PtInRect(&area, p))
                command(fit ? Actual : Fit);
            else if (p.y < px(54))
                ShowWindow(w, IsZoomed(w) ? SW_RESTORE : SW_MAXIMIZE);
            return 0;
        case WM_LBUTTONDOWN:
            SetFocus(w);
            if (PtInRect(&area, p))
            {
                mouse = p;
                drag = true;
                SetCapture(w);
            }
            else if (p.y < px(54))
                SendMessage(w, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        case WM_LBUTTONUP:
            if (drag)
                ReleaseCapture();
            return 0;
        case WM_CAPTURECHANGED:
            drag = false;
            return 0;
        case WM_MOUSEMOVE:
            if (drag)
            {
                dx += p.x - mouse.x;
                dy += p.y - mouse.y;
                mouse = p;
                bounds();
                redraw();
            }
            return 0;
        case WM_HSCROLL:
            if (HWND(l) == zoomBar && !editor && LOWORD(a) != TB_ENDTRACK)
                zoom(std::exp2((SendMessage(zoomBar, TBM_GETPOS, 0, 0) - 200) / 20.));
            return 0;
        case WM_MOUSEWHEEL:
            if (editor)
                return 0;
            ScreenToClient(w, &p);
            zoom(scale * std::pow(1.2, GET_WHEEL_DELTA_WPARAM(a) / 120.), p.x - aw() / 2.,
                 p.y - area.top - ah() / 2.);
            return 0;
        case WM_GESTURE: {
            if (editor)
                break;
            GESTUREINFO g{sizeof g};
            if (!GetGestureInfo(HGESTUREINFO(l), &g))
                break;
            if (g.dwID != GID_ZOOM && g.dwID != GID_PAN)
                break;
            CloseGestureInfoHandle(HGESTUREINFO(l));
            handleGesture(g);
            return 0;
        }
        case WM_TIMER:
            if (!IsWindowEnabled(w))
                return 0;
            if (a == Show && slide && !busy && total() > 1)
                load((index + 1) % total());
            if (a == Animation && picture && picture->frames.size() > 1)
            {
                auto now = GetTickCount64();
                if (now < due)
                {
                    SetTimer(w, Animation, UINT(due - now), nullptr);
                    return 0;
                }
                UINT next = (frame + 1) % UINT(picture->frames.size());
                if (!next && picture->plays && ++loops >= picture->plays)
                {
                    KillTimer(w, Animation);
                    return 0;
                }
                frame = next;
                bitmap.Reset();
                redraw();
                due += picture->frames[frame].ms;
                if (due <= now)
                    due = now + 10;
                SetTimer(w, Animation, UINT(due - now), nullptr);
            }
            return 0;
        case WM_DESTROY:
            if (accessibility)
                accessibility->ClearHwndProps(nameBox, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF,
                                              &PROPID_ACC_NAME, 1);
            if (accessibility)
                accessibility->ClearHwndProps(zoomBar, static_cast<DWORD>(OBJID_CLIENT), CHILDID_SELF,
                                              &PROPID_ACC_NAME, 1);
            loader.clear();
            scanner.clear();
            background.clear();
            reset();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProc(w, m, a, l);
    }
    static LRESULT CALLBACK proc(HWND hwnd, UINT m, WPARAM a, LPARAM l)
    {
        auto self = reinterpret_cast<Viewer *>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
        if (m == WM_NCCREATE)
        {
            self = static_cast<Viewer *>(reinterpret_cast<CREATESTRUCT *>(l)->lpCreateParams);
            self->w = hwnd;
            SetWindowLongPtr(hwnd, GWLP_USERDATA, LONG_PTR(self));
        }
        if (!self)
            return DefWindowProc(hwnd, m, a, l);
        try
        {
            return self->event(m, a, l);
        }
        catch (...)
        {
            if (m == WM_CREATE)
                return -1;
            if (m == WM_COMMAND || m == WM_CONTEXTMENU)
                self->error();
            return 0;
        }
    }
};
int run(int show)
{
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    SetCurrentProcessExplicitAppUserModelID(L"Orosi.Photos");
    WNDCLASSEX wc{sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = Viewer::proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIcon(instance, MAKEINTRESOURCE(1));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"OrosiPhotos";
    if (!RegisterClassEx(&wc))
        return 1;
    Viewer viewer;
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLine(), &argc);
    wstring file;
    if (argc == 2 && (wstring(argv[1]) == L"--register" || wstring(argv[1]) == L"--unregister"))
    {
        bool remove = wstring(argv[1]) == L"--unregister";
        LocalFree(argv);
        try
        {
            registerViewer(remove);
            return 0;
        }
        catch (...)
        {
            return 5;
        }
    }
    for (int i = 1; i < argc; i++)
        if (wstring(argv[i]) == L"--software")
            viewer.software = true;
        else if (file.empty())
            file = argv[i];
    LocalFree(argv);
    RECT work{};
    SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    viewer.dpi = GetDpiForSystem();
    HWND window = CreateWindowEx(
        WS_EX_CONTROLPARENT, wc.lpszClassName, L"Orosi Photos", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, std::min(viewer.px(1040), int(work.right - work.left)),
        std::min(viewer.px(710), int(work.bottom - work.top)), nullptr, nullptr, instance, &viewer);
    if (!window)
        return 2;
    if (!file.empty())
        viewer.open(file);
    ShowWindow(window, show);
    UpdateWindow(window);
    MSG msg{};
    while (GetMessage(&msg, nullptr, 0, 0) > 0)
    {
        try
        {
            if (viewer.editor && IsDialogMessage(viewer.editor->w, &msg))
                continue;
            if (!viewer.editor && msg.message == WM_KEYDOWN && viewer.key(int(msg.wParam)))
                continue;
        }
        catch (...)
        {
            viewer.error();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return int(msg.wParam);
}
int WINAPI wWinMain(HINSTANCE h, HINSTANCE, PWSTR, int show)
{
    instance = h;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr)))
        return 3;
    int rc = 4;
    try
    {
        rc = run(show);
    }
    catch (...)
    {
        MessageBox(nullptr, L"Startup failed", L"Orosi Photos", MB_ICONERROR);
    }
    OleUninitialize();
    return rc;
}
