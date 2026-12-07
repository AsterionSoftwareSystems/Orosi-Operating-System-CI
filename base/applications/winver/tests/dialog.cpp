// In-process fixture for the same resource, callback and layout used by winver.exe.
#include "../src/main.cpp"
#include <cstdio>
namespace {
bool licenseOpened = false;
VOID CALLBACK closeLicense(HWND, UINT, UINT_PTR timer, DWORD) {
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND h, LPARAM) -> BOOL {
            auto edit = GetDlgItem(h, 40);
            if (!edit)
                return TRUE;
            licenseOpened =
                GetWindowTextLengthW(edit) > 0 && (GetWindowLongW(edit, GWL_STYLE) & ES_READONLY);
            PostMessageW(h, WM_COMMAND, IDOK, 0);
            return FALSE;
        },
        0);
    if (licenseOpened)
        KillTimer(nullptr, timer);
}
bool brandPaint(HWND h, winver::Dialog &state) {
    auto ctrl = GetDlgItem(h, 20);
    RECT r{};
    GetClientRect(ctrl, &r);
    HDC dc = GetDC(ctrl), mem = CreateCompatibleDC(dc);
    HBITMAP bm = CreateCompatibleBitmap(dc, r.right, r.bottom);
    auto old = SelectObject(mem, bm);
    DRAWITEMSTRUCT draw{};
    draw.CtlID = 20;
    draw.hDC = mem;
    draw.rcItem = r;
    state.draw(draw);
    bool foreground = false, background = GetPixel(mem, 0, 0) == state.colors.bg;
    for (int y = 0; y < r.bottom && !foreground; y += 2)
        for (int x = 0; x < r.right && !foreground; x += 2)
            foreground = GetPixel(mem, x, y) == state.colors.accent;
    SelectObject(mem, old);
    DeleteObject(bm);
    DeleteDC(mem);
    ReleaseDC(ctrl, dc);
    return foreground && background;
}
} // namespace
int wmain() {
    using namespace winver;
    instance = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_LINK_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&cc);
    for (auto lang : {LANGID(0x409), LANGID(0xc0a), LANGID(0x411), LANGID(0x804)}) {
        if (!FindResourceExW(instance, RT_STRING, MAKEINTRESOURCEW(7), lang))
            return 1;
        if (!SetThreadUILanguage(lang))
            return 2;
        Dialog state;
        state.os = version::read();
        HWND h = CreateDialogParamW(instance, MAKEINTRESOURCEW(10), nullptr, proc,
                                    reinterpret_cast<LPARAM>(&state));
        if (!h)
            return 3;
        ShowWindow(h, SW_SHOWNOACTIVATE);
        wchar_t caption[100]{};
        GetWindowTextW(h, caption, 100);
        const wchar_t *expected = lang == 0x409   ? L"About Orosi"
                                  : lang == 0xc0a ? L"Acerca de Orosi"
                                  : lang == 0x411 ? L"Orosi のバージョン情報"
                                                  : L"关于 Orosi";
        if (wcscmp(expected, caption))
            return 4;
        for (UINT dpi : {96u, 144u, 192u}) {
            RECT suggested{90, 90, 0, 0};
            SendMessageW(h, WM_DPICHANGED, MAKELONG(dpi, dpi), reinterpret_cast<LPARAM>(&suggested));
            RECT r{};
            GetClientRect(h, &r);
            if (dpi == resolution(h) && abs(r.right - MulDiv(458, dpi, 96)) > 1)
                return 5;
            RECT b{};
            GetWindowRect(GetDlgItem(h, IDOK), &b);
            if (abs((b.right - b.left) - MulDiv(75, dpi, 96)) > 1)
                return 6;
            for (int mode : {0, 1, 2}) {
                state.colors.select(h, mode == 1, mode == 2);
                state.applyTheme(h);
                if (!brandPaint(h, state))
                    return 7;
            }
        }
        SendMessageW(h, WM_COMMAND, 33, 0);
        if (!IsWindowVisible(GetDlgItem(h, 32)) || SendDlgItemMessageW(h, 32, LB_GETCOUNT, 0, 0) < 4)
            return 8;
        SendMessageW(h, WM_COMMAND, 33, 0);
        if (IsWindowVisible(GetDlgItem(h, 32)) || !IsWindowVisible(GetDlgItem(h, 28)))
            return 9;
        if (lang == 0x409 && !state.os.orosi) {
            UINT_PTR timer = SetTimer(nullptr, 0, 100, closeLicense);
            if (!timer)
                return 10;
            NMHDR n{GetDlgItem(h, 28), 28, NM_RETURN};
            SendMessageW(h, WM_NOTIFY, 28, reinterpret_cast<LPARAM>(&n));
            KillTimer(nullptr, timer);
            if (!licenseOpened)
                return 11;
        }
        DestroyWindow(h);
    }
    puts("Four languages, three DPI values, three palette inputs, author navigation and local RTF "
         "license passed.");
    return 0;
}
