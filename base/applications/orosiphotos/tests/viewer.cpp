// Exercise the same window class in a private test process without injecting input.
#include "../src/viewer.cpp"
#include <cstdio>
#include <chrono>
#include <filesystem>
namespace
{
void verify(bool value, const char *description)
{
    printf("%s %s\n", value ? "PASS" : "FAIL", description);
    if (!value)
        throw E_FAIL;
}
void settle(Viewer &v, bool scan = false)
{
    ULONGLONG deadline = GetTickCount64() + 10000;
    while (v.busy || (scan && v.total() < 2))
    {
        v.done();
        if (GetTickCount64() > deadline)
            throw E_ABORT;
        Sleep(5);
    }
}
void checkInteraction(Viewer &v)
{
    printf("Displays=%d DPI=%u digitizer=0x%x maxTouches=%d highContrast=%d\n", GetSystemMetrics(SM_CMONITORS),
           GetDpiForWindow(v.w), GetSystemMetrics(SM_DIGITIZER), GetSystemMetrics(SM_MAXIMUMTOUCHES), int(v.hc));
    wchar_t name[512]{};
    GetWindowText(v.canvas, name, 512);
    verify(wstring(name).find(L"ordinary.bmp") != wstring::npos, "Accessible image description");
    GetWindowText(v.buttons.at(Custom), name, 512);
    verify(wstring(name).starts_with(tr(Custom)) && wstring(name).ends_with(L"100%"), "Named zoom value");
    for (auto [id, b] : v.buttons)
        if ((GetWindowLongPtr(b, GWL_STYLE) & WS_VISIBLE) && IsWindowEnabled(b))
            verify(GetWindowTextLength(b) > 0 && (GetWindowLongPtr(b, GWL_STYLE) & WS_TABSTOP),
                   "Named button in tab order");
    v.applyColors(true);
    verify(v.hc && !v.dark && v.base == GetSysColor(COLOR_WINDOW) && v.fg == GetSysColor(COLOR_WINDOWTEXT) &&
               v.accent == GetSysColor(COLOR_HIGHLIGHT) && v.bg == v.base && v.muted == v.fg,
           "Simulated high contrast uses system palette");
    v.event(WM_SYSCOLORCHANGE, 0, 0);
    GESTURECONFIG config[] = {{GID_ZOOM}, {GID_PAN}};
    UINT count = 2;
    constexpr DWORD pan = GC_PAN | GC_PAN_WITH_SINGLE_FINGER_HORIZONTALLY | GC_PAN_WITH_SINGLE_FINGER_VERTICALLY;
    verify(GetGestureConfig(v.w, 0, 0, &count, config, sizeof(GESTURECONFIG)) && count == 2 &&
               (config[0].dwWant & GC_ZOOM) && (config[1].dwWant & pan) == pan,
           "Windows reports zoom and single-finger pan enabled");
    // Feed decoded gestures to the same handler. No input is injected into the desktop.
    auto gesture = [&](DWORD type, DWORD flags, int x, int y, UINT distance) {
        POINT p{v.aw() / 2 + x, v.area.top + v.ah() / 2 + y};
        ClientToScreen(v.w, &p);
        GESTUREINFO g{sizeof g};
        g.dwID = type;
        g.dwFlags = flags;
        g.ptsLocation = {SHORT(p.x), SHORT(p.y)};
        g.ullArguments = distance;
        v.handleGesture(g);
    };
    v.zoom(16);
    gesture(GID_ZOOM, GF_BEGIN, 0, 0, 100);
    gesture(GID_ZOOM, 0, 0, 0, 150);
    verify(v.scale == 24, "Pinch expansion");
    gesture(GID_ZOOM, GF_END, 0, 0, 100);
    verify(v.scale == 16 && !v.gesture, "Pinch contraction and release");
    gesture(GID_PAN, GF_BEGIN, 0, 0, 0);
    gesture(GID_PAN, GF_END, 30, -20, 0);
    verify(v.dx == 30 && v.dy == -20, "Touch pan in both axes");
    gesture(GID_PAN, GF_BEGIN, 0, 0, 0);
    gesture(GID_PAN, GF_END, 4000, 4000, 0);
    verify(v.dx < 1000 && v.dy < 1000, "Touch pan bounded");
    v.command(Fit);
    RECT original{}, current{};
    GetWindowRect(v.w, &original);
    const int originalDpi = v.dpi;
    for (int dpi : {96, 144, 192, 120})
    {
        RECT suggested{-1500, -200, -1500 + MulDiv(720, dpi, 96), -200 + MulDiv(450, dpi, 96)};
        v.event(WM_DPICHANGED, MAKELONG(dpi, dpi), LPARAM(&suggested));
        GetWindowRect(v.w, &current);
        verify(EqualRect(&current, &suggested) && v.dpi == dpi && v.aw() > 0 && v.ah() > 0,
               "Simulated DPI transition with negative virtual coordinates");
    }
    v.event(WM_DPICHANGED, MAKELONG(originalDpi, originalDpi), LPARAM(&original));
    RECT monitor{};
    verify(v.monitorBounds(monitor), "Nearest monitor available");
    v.fullscreen();
    GetWindowRect(v.w, &current);
    verify(v.full && EqualRect(&current, &monitor), "Full screen uses physical monitor bounds");
    SetWindowPos(v.w, nullptr, monitor.left, monitor.top, 650, 420, SWP_NOACTIVATE | SWP_NOZORDER);
    v.event(WM_DISPLAYCHANGE, 0, 0);
    GetWindowRect(v.w, &current);
    verify(EqualRect(&current, &monitor), "Reflow on display change");
    v.fullscreen();
    GetWindowRect(v.w, &current);
    verify(!v.full && EqualRect(&current, &original), "Restore window after full screen");
}
void checkEditor(Viewer &v)
{
    RECT original{};
    GetWindowRect(v.w, &original);
    SetWindowPos(v.w, nullptr, 0, 0, v.px(960), v.px(680), SWP_NOACTIVATE | SWP_NOZORDER);
    POINT origin{};
    ClientToScreen(v.w, &origin);
    RECT outer{};
    GetWindowRect(v.w, &outer);
    verify(origin.y == outer.top && v.area.top == v.px(54), "Single title and action row");
    auto caption = MAKELPARAM(origin.x + (v.title.left + v.title.right) / 2, origin.y + v.px(26));
    verify(SendMessage(v.w, WM_NCHITTEST, 0, caption) == HTCAPTION, "Draggable filename");
    verify(SendMessage(v.w, WM_NCHITTEST, 0, MAKELPARAM(origin.x + v.width / 2, origin.y + 2)) == HTTOP,
           "Top resize edge");
    for (int id : {Edit, Rotate, Trash, Print, Rename, Copy, Slide, Open, Info, Full, More})
        verify((GetWindowLongPtr(v.buttons.at(id), GWL_STYLE) & WS_VISIBLE) && IsWindowEnabled(v.buttons.at(id)),
               "Enabled toolbar action");
    LOGFONT captionFont{};
    verify(GetObject(v.captionIcons, sizeof captionFont, &captionFont) && captionFont.lfHeight == -v.px(10),
           "Caption glyphs scale independently from toolbar icons");
    verify(IsWindowEnabled(v.buttons.at(Filename)) && IsWindowEnabled(v.buttons.at(Options)),
           "Rename and options enabled");
    for (const RECT &r : v.captionRects)
    {
        verify(abs(r.top + r.bottom - v.area.top) <= 1 && r.bottom - r.top <= v.px(42),
               "Compact caption button centered in toolbar");
        verify(v.captionHit({r.left, r.bottom - 1}) != HTNOWHERE && v.captionHit({r.left, r.bottom}) == HTNOWHERE,
               "Hit target follows visible button");
    }
    verify(GetWindowLongPtr(v.zoomBar, GWL_STYLE) & WS_VISIBLE, "Wide zoom slider");
    SendMessage(v.zoomBar, TBM_SETPOS, TRUE, 220);
    SendMessage(v.w, WM_HSCROLL, TB_THUMBTRACK, LPARAM(v.zoomBar));
    verify(v.scale == 2, "Slider doubles zoom");
    v.command(Fit);
    verify(SendMessage(v.zoomBar, TBM_GETPOS, 0, 0) == 200, "Fit synchronizes slider");
    if (GetEnvironmentVariable(L"OROSI_TEST_CAPTION", nullptr, 0))
    {
        for (int mode : {SW_SHOW, SW_MAXIMIZE, SW_RESTORE})
        {
            ShowWindow(v.w, mode);
            UpdateWindow(v.w);
            DwmFlush();
            POINT pt{v.width - v.px(23), v.px(27)};
            ClientToScreen(v.w, &pt);
            int i = 0;
            for (int expected : {HTCLOSE, HTMAXBUTTON, HTMINBUTTON})
            {
                auto coord = MAKELPARAM(pt.x - v.px(i * 46), pt.y);
                verify(SendMessage(v.w, WM_NCHITTEST, 0, coord) == expected, "Native caption hit target");
                ++i;
            }
        }
        ShowWindow(v.w, SW_HIDE);
    }
    auto originalFile = v.path;
    v.command(Edit);
    verify(v.editor && GetParent(v.editor->w) == v.w && GetAncestor(v.editor->w, GA_ROOT) == v.w,
           "Editor inside main window");
    auto child = v.editor->w;
    verify(SendMessage(child, WM_NCHITTEST, 0, caption) == HTTRANSPARENT, "Draggable editor header");
    auto visible = [child](int id) { return GetWindowLongPtr(GetDlgItem(child, id), GWL_STYLE) & WS_VISIBLE; };
    verify(visible(220) && !visible(221) && visible(213), "Crop tools and save menu");
    SendMessage(child, WM_COMMAND, 212, 0);
    verify(!visible(220) && !visible(203) && visible(221) && visible(223), "Adjustment tools");
    SendMessage(child, WM_COMMAND, 211, 0);
    verify(visible(203) && !visible(223), "Restore crop mode");
    SendMessage(child, WM_COMMAND, 200, 0);
    SetFocus(GetDlgItem(child, 204));
    SendMessage(child, WM_COMMAND, 204, 0);
    verify(GetFocus() == GetDlgItem(child, 211), "Reset preserves editor keyboard focus");
    SetFocus(v.w);
    verify(IsChild(child, GetFocus()), "Frame focus returns to editor controls");
    verify(!(GetWindowLongPtr(v.canvas, GWL_STYLE) & WS_VISIBLE) &&
               !(GetWindowLongPtr(v.buttons.at(Trash), GWL_STYLE) & WS_VISIBLE),
           "Viewer controls hidden while editing");
    v.command(Next);
    verify(v.path == originalFile, "No navigation during editing");
    SetWindowPos(v.w, nullptr, 0, 0, v.px(820), v.px(630), SWP_NOACTIVATE | SWP_NOZORDER);
    RECT area{}, editorArea{};
    GetClientRect(v.w, &area);
    GetClientRect(child, &editorArea);
    verify(EqualRect(&area, &editorArea), "Editor follows viewer size");
    SendMessage(child, WM_COMMAND, IDCANCEL, 0);
    MSG msg{};
    verify(PeekMessage(&msg, v.w, EditorFinished, EditorFinished, PM_REMOVE) != FALSE, "Cancel editor");
    DispatchMessage(&msg);
    verify(!v.editor && !IsWindow(child) && v.path == originalFile &&
               (GetWindowLongPtr(v.canvas, GWL_STYLE) & WS_VISIBLE),
           "Return to viewer without losing image");
    SetWindowPos(v.w, nullptr, original.left, original.top, original.right - original.left,
                 original.bottom - original.top, SWP_NOACTIVATE | SWP_NOZORDER);
}
void exercise(const std::filesystem::path &dir, const std::filesystem::path &optional, bool pdf)
{
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASS wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = Viewer::proc;
    wc.lpszClassName = L"OrosiPhotosTest";
    verify(RegisterClass(&wc) != 0, "Window class");
    Viewer v;
    auto hwnd = CreateWindow(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0, 0, 900, 650, nullptr,
                             nullptr, instance, &v);
    verify(hwnd != nullptr, "Native controls");
    struct Owner
    {
        HWND h;
        ~Owner()
        {
            DestroyWindow(h);
        }
    } owner{hwnd};
    RECT client{};
    GetClientRect(hwnd, &client);
    v.width = client.right;
    v.height = client.bottom;
    v.layout();
    v.open((dir / L"ordinary.bmp").wstring());
    settle(v, true);
    verify(!v.slots, "Image-first layout");
    v.command(Strip);
    verify(v.picture && v.slots > 1, "Async load and thumbnails");
    checkInteraction(v);
    checkEditor(v);
    v.software = true;
    checkHR(v.render());
    verify(v.bitmap && v.target, "D2D software renderer");
    v.command(Info);
    verify(v.info && v.aw() < v.width, "Information layout");
    v.command(Strip);
    verify(!v.slots, "Collapse thumbnails");
    v.command(Rotate);
    verify(v.angle == 90, "Rotation");
    if (pdf)
    {
        auto output = dir / (L"print-" + std::to_wstring(GetCurrentProcessId()) + L".pdf");
        verify(!std::filesystem::exists(output), "New PDF destination");
        std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)> dc(
            CreateDC(L"WINSPOOL", L"Microsoft Print to PDF", nullptr, nullptr), DeleteDC);
        verify(bool(dc), "Microsoft Print to PDF available");
        v.printPage(dc.get(), output.c_str());
        dc.reset();
        // The spooler may still be writing the PDF after EndDoc succeeds.
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        for (int attempt = 0; attempt < 200; ++attempt)
        {
            if (GetFileAttributesEx(output.c_str(), GetFileExInfoStandard, &attrs) && attrs.nFileSizeLow)
                break;
            Sleep(50);
        }
        verify(attrs.nFileSizeLow > 0, "Printed rotated photo to PDF");
    }
    v.command(Actual);
    v.command(Plus);
    verify(!v.fit && v.scale == 1.25, "Zoom in");
    v.command(Minus);
    verify(v.scale == 1, "Zoom out");
    v.zoom(64);
    v.dx = 100000;
    v.dy = -100000;
    v.bounds();
    verify(v.dx > 0 && v.dx < 5000 && v.dy < 0 && v.dy > -5000, "Pan limits");
    v.command(Fit);
    verify(v.fit && v.dx == 0 && v.dy == 0, "Fit resets pan");
    v.command(Pixel);
    checkHR(v.render());
    v.command(Light);
    verify(!v.dark || v.hc, "Light palette");
    v.command(Dark);
    verify(v.dark || v.hc, "Dark palette");
    v.command(SystemTheme);
    for (int dpi : {96, 120, 144, 168, 192})
    {
        v.dpi = dpi;
        v.fonts();
        v.width = v.px(800);
        v.height = v.px(540);
        v.layout();
        verify(v.aw() > 0 && v.ah() > 0 && v.px(96) == dpi, "DPI layout");
    }
    v.command(Prev);
    v.command(Next);
    settle(v);
    verify(v.picture && v.path.ends_with(L"ordinary.bmp"), "Newest navigation wins");
    v.open((dir / L"two.tiff").wstring());
    settle(v);
    v.command(ForwardPage);
    settle(v);
    verify(v.picture && v.page == 1, "Next TIFF page");
    v.command(BackPage);
    settle(v);
    verify(v.picture && v.page == 0, "Previous TIFF page");
    v.open((dir / L"broken.png").wstring());
    settle(v);
    verify(!v.picture && !v.message.empty(), "Decode error state");
    verify(!IsWindowEnabled(v.buttons.at(Print)) && !IsWindowEnabled(v.buttons.at(Edit)) &&
               IsWindowEnabled(v.buttons.at(Rename)),
           "Decode failure keeps file actions only");
    v.open((dir / L"loop.gif").wstring());
    settle(v);
    verify(v.picture && v.picture->frames.size() == 2, "Recovery");
    v.due = GetTickCount64();
    v.event(WM_TIMER, Animation, 0);
    verify(v.frame == 1, "GIF frame change");
    v.open((dir / L"alpha.png").wstring());
    settle(v, true);
    v.command(Strip);
    v.command(Thumb);
    settle(v);
    verify(v.index == 0 && v.picture, "Thumbnail selection");
    auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < 30; i++)
    {
        v.zoom(1 + i * .2);
        checkHR(v.render());
    }
    printf("30 software draw submissions %.3f ms\n",
           std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
    auto suffix = std::to_wstring(GetCurrentProcessId()) + L".bmp";
    auto original = dir / (L"fixture-" + suffix);
    auto renamed = dir / (L"renamed-" + suffix);
    verify(CopyFile((dir / L"ordinary.bmp").c_str(), original.c_str(), TRUE) != 0,
           "Create independent rename fixture");
    v.open(original.wstring());
    settle(v);
    SendMessage(v.buttons.at(Filename), BM_CLICK, 0, 0);
    DWORD start = 0, end = 0;
    SendMessage(v.nameBox, EM_GETSEL, WPARAM(&start), LPARAM(&end));
    verify(v.renaming && GetParent(v.nameBox) == v.w && (GetWindowLongPtr(v.nameBox, GWL_STYLE) & WS_VISIBLE) &&
               start == 0 && end == original.stem().wstring().size(),
           "Title edits only the stem initially");
    SetWindowText(v.nameBox, L"cancelled.bmp");
    v.cancelRename();
    verify(!v.renaming && v.path == original && std::filesystem::exists(original), "Cancel inline rename");
    bool refused = false;
    try
    {
        v.renameTo(L"..\\outside.bmp");
    }
    catch (HRESULT)
    {
        refused = true;
    }
    verify(refused && std::filesystem::exists(original), "Refuse traversal");
    refused = false;
    try
    {
        v.renameTo(L"ordinary.bmp");
    }
    catch (HRESULT)
    {
        refused = true;
    }
    verify(refused && std::filesystem::exists(original), "Refuse overwrite");
    v.command(Rename);
    verify(v.renaming, "Rename action shares title editor");
    SetWindowText(v.nameBox, L"ordinary.bmp");
    v.commitRename();
    verify(v.renaming && v.path == original && std::filesystem::exists(original), "Collision keeps field open");
    SendMessage(v.nameBox, EM_SETSEL, 0, 8);
    SendMessage(v.nameBox, EM_REPLACESEL, TRUE, LPARAM(renamed.stem().c_str()));
    v.commitRename();
    verify(!v.renaming, "Commit hides inline field");
    settle(v);
    verify(v.picture && v.path == renamed && !std::filesystem::exists(original), "Rename and reload");
    v.background.clear();
    v.scanner.clear();
    verify(DeleteFile(renamed.c_str()) != 0, "Remove test fixture");
    if (!optional.empty())
    {
        for (auto name : {L"color.webp", L"color.heic", L"color.avif", L"sensor.dng", L"preview.dng",
                          L"control.png", L"control.jpg"})
        {
            auto path = optional / name;
            verify(std::filesystem::is_regular_file(path), "Optional fixture present");
            v.open(path.wstring());
            settle(v);
            verify(v.path == path, "Selected fixture");
            if (!v.picture)
            {
                verify(path.extension() != L".png" && path.extension() != L".jpg" &&
                           path.filename() != L"preview.dng",
                       "Required control did not fail");
                verify(!v.canEdit() && !v.message.empty() &&
                           (v.message == tr(247) || (path.extension() == L".dng" && v.message == tr(248)) ||
                            (path.extension() == L".heic" && v.message == tr(249)) ||
                            (path.extension() == L".avif" && v.message == tr(250))),
                       "Localized codec error");
                continue;
            }
            checkHR(v.render());
            if (v.picture->container == GUID_ContainerFormatAdng)
            {
                wchar_t details[256]{};
                GetWindowText(v.panel, details, 256);
                verify(!v.canEdit() && !tr(246).empty() && wstring(details).starts_with(tr(246)),
                       "DNG preview labeled and read-only");
            }
            else
                verify(v.canEdit(), "Full still editable after codec errors");
        }
    }
}
} // namespace
int wmain(int argc, wchar_t **argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if ((argc != 2 && argc != 3) || FAILED(OleInitialize(nullptr)))
        return 2;
    instance = GetModuleHandle(nullptr);
    int code = 0;
    try
    {
        bool pdf = argc == 3 && wstring(argv[2]) == L"--pdf";
        exercise(std::filesystem::absolute(argv[1]).make_preferred(),
                 argc == 3 && !pdf ? std::filesystem::absolute(argv[2]).make_preferred() : std::filesystem::path{},
                 pdf);
    }
    catch (HRESULT e)
    {
        printf("Error 0x%08lx\n", e);
        code = 1;
    }
    OleUninitialize();
    return code;
}
