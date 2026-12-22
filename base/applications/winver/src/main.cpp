#include "theme.hpp"
#include <commctrl.h>
#include <uxtheme.h>
#include <array>
#include <algorithm>
namespace winver {
using version::Text;
HINSTANCE instance;
Text text(unsigned id) {
    wchar_t *p = nullptr;
    int n = LoadStringW(instance, id, reinterpret_cast<LPWSTR>(&p), 0);
    return n > 0 ? Text(p, n) : Text{};
}
namespace {
Text format(UINT id, const Text &a, const Text &b = {}, const Text &c = {}) {
    Text result, pattern = text(id);
    const Text *args[] = {&a, &b, &c};
    for (size_t j = 0; j < pattern.size(); ++j) {
        if (pattern[j] == L'%' && j + 1 < pattern.size() && pattern[j + 1] >= L'1' &&
            pattern[j + 1] <= L'3')
            result += *args[pattern[++j] - L'1'];
        else
            result += pattern[j];
    }
    return result;
}
UINT resolution(HWND h) {
    auto fn = user<UINT(WINAPI *)(HWND)>("GetDpiForWindow");
    if (fn)
        return fn(h);
    auto dc = GetDC(h);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc)
        ReleaseDC(h, dc);
    return dpi;
}
struct Dialog {
    version::Identity os;
    Colors colors;
    UINT dpi = 96;
    HFONT font{};
    bool authors = false;
    const BYTE *mask{};
    DWORD maskSize{};
    std::array<Text, 10> lines{};
    ~Dialog() {
        if (font)
            DeleteObject(font);
    }
    int px(int v) const {
        return MulDiv(v, dpi, 96);
    }
    void fill(HWND h) {
        SetWindowTextW(h, text(100).c_str());
        SetDlgItemTextW(h, IDOK, text(101).c_str());
        SetDlgItemTextW(h, 33, text(102).c_str());
        auto &i = os;
        lines[0] = i.product;
        lines[1] = i.build.empty()     ? (i.display.empty() ? text(115) : format(106, i.display))
                   : i.display.empty() ? format(105, i.build)
                                       : format(104, i.display, i.build);
        if (!i.stage.empty() && !i.build.empty()) {
            static const struct {
                const wchar_t *kind;
                UINT id;
            } kinds[] = {{L"Debug", 120}, {L"Milestone", 121}, {L"Beta", 122}, {L"RC", 123}, {L"Development", 124}};
            Text stage = i.stageNumber.empty() ? i.stage : i.stage + L" " + i.stageNumber;
            for (auto &k : kinds)
                if (i.stage == k.kind)
                    stage = format(k.id, i.stageNumber);
            lines[1] += L" " + stage;
        }
        lines[2] = i.copyright;
        lines[3] = i.edition.empty() ? Text{} : format(107, i.edition);
        if (!i.nt.empty() && !i.ntBuild.empty())
            lines[4] =
                format(108, i.nt, i.ntBuild, i.servicePack.empty() ? Text{} : L": " + i.servicePack);
        if (!i.lbi.empty())
            lines[5] = L"LBI " + i.lbi;
        lines[6] = text(i.orosi ? 111 : 110);
        if (i.orosi)
            lines[7] = text(112);
        lines[8] = i.owner;
        lines[9] = i.organization;
        for (int j = 0; j < 10; ++j)
            SetDlgItemTextW(h, 22 + j, lines[j].c_str());
        for (auto name :
             {L"Leeway Open Software", L"Wine team", L"ReactOS Team", L"Brian Paul and the Mesa project"
#ifdef ENABLE_FEX_ARM64EC
              ,
              L"Ryan Houdek (FEX-Emu)"
#endif
#ifdef ENABLE_MESA_LLVMPIPE
              ,
              L"Khronos Group, Valve, LunarG"
#endif
#ifdef ENABLE_FFMPEG
              ,
              L"FFmpeg developers"
#endif
             })
            SendDlgItemMessageW(h, 32, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        ShowWindow(GetDlgItem(h, 32), SW_HIDE);
        auto r = FindResourceW(instance, MAKEINTRESOURCEW(7), RT_RCDATA);
        if (r && (maskSize = SizeofResource(instance, r)) > 0)
            mask = static_cast<const BYTE *>(LockResource(LoadResource(instance, r)));
    }
    void theme(HWND h) {
        colors.update(h);
        applyTheme(h);
    }
    void applyTheme(HWND h) {
        LITEM item{};
        item.mask = LIF_ITEMINDEX | LIF_STATE;
        item.stateMask = LIS_DEFAULTCOLORS;
        item.state = (colors.dark || colors.hc) ? LIS_DEFAULTCOLORS : 0;
        SendDlgItemMessageW(h, 28, LM_SETITEM, 0, reinterpret_cast<LPARAM>(&item));
        for (int id : {IDOK, 32, 33})
            SetWindowTheme(GetDlgItem(h, id), colors.dark ? L"DarkMode_Explorer" : nullptr, nullptr);
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    int height(HDC dc, const Text &s, int width) {
        RECT r{0, 0, px(width), 0};
        DrawTextW(dc, s.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        return std::clamp(MulDiv(r.bottom, 96, dpi), 16, 64);
    }
    void layout(HWND h, UINT zoom, const RECT *pos = nullptr) {
        dpi = zoom ? zoom : 96;
        auto lang = PRIMARYLANGID(GetThreadUILanguage());
        auto face = lang == LANG_JAPANESE  ? L"Yu Gothic UI"
                    : lang == LANG_CHINESE ? L"Microsoft YaHei UI"
                                           : L"Segoe UI";
        HFONT next =
            CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, face);
        if (next) {
            for (int i = 20; i <= 33; ++i)
                SendDlgItemMessageW(h, i, WM_SETFONT, reinterpret_cast<WPARAM>(next), FALSE);
            SendDlgItemMessageW(h, IDOK, WM_SETFONT, reinterpret_cast<WPARAM>(next), FALSE);
            if (font)
                DeleteObject(font);
            font = next;
        }
        auto place = [&](int id, int x, int y, int width, int ht) {
            SetWindowPos(GetDlgItem(h, id), nullptr, px(x), px(y), px(width), px(ht),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        };
        place(20, 16, 6, 426, 70);
        place(21, 16, 83, 426, 1);
        int y = 98;
        auto dc = GetDC(h);
        auto old =
            SelectObject(dc, font ? static_cast<HGDIOBJ>(font) : GetStockObject(DEFAULT_GUI_FONT));
        for (int j = 0; j < 6; ++j) {
            int ht = lines[j].empty() ? 0 : height(dc, lines[j], 395);
            place(22 + j, 53, y, 395, ht);
            y += ht;
        }
        y = std::max(y + 4, 257);
        SIZE ideal{};
        SendDlgItemMessageW(h, 28, LM_GETIDEALSIZE, px(385), reinterpret_cast<LPARAM>(&ideal));
        int ht = std::max(32, MulDiv(ideal.cy + 1, 96, dpi));
        place(28, 53, y, 385, ht);
        y += ht;
        if (!lines[7].empty()) {
            place(29, 53, y, 395, 17);
            y += 17;
        } else
            place(29, 53, y, 1, 1);
        for (int j = 8; j < 10; ++j) {
            ht = height(dc, lines[j], 379);
            place(22 + j, 68, y, 379, ht);
            y += ht;
        }
        SelectObject(dc, old);
        ReleaseDC(h, dc);
        int bottom = std::max(383, y + 43);
        place(IDOK, 376, bottom - 32, 75, 22);
        place(33, 16, bottom - 32, 85, 22);
        place(32, 53, 98, 385, bottom - 146);
        RECT r{0, 0, px(458), px(bottom)};
        auto adjust = user<BOOL(WINAPI *)(LPRECT, DWORD, BOOL, DWORD, UINT)>("AdjustWindowRectExForDpi");
        auto style = GetWindowLongW(h, GWL_STYLE), ex = GetWindowLongW(h, GWL_EXSTYLE);
        if (adjust)
            adjust(&r, style, FALSE, ex, dpi);
        else
            AdjustWindowRectEx(&r, style, FALSE, ex);
        SetWindowPos(h, nullptr, pos ? pos->left : 0, pos ? pos->top : 0, r.right - r.left,
                     r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE | (pos ? 0 : SWP_NOMOVE));
    }
    void draw(const DRAWITEMSTRUCT &d) {
        auto dc = d.hDC;
        auto r = d.rcItem;
        FillRect(dc, &r, colors.brush(dc, d.CtlID == 21 ? colors.rule : colors.bg));
        if (d.CtlID != 20)
            return;
        auto fallback = [&] {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, colors.accent);
            DrawTextW(dc, L"Orosi", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        };
        if (!mask) {
            fallback();
            return;
        }
        struct Palette {
            BITMAPINFOHEADER info;
            RGBQUAD table[16];
        } p{};
        p.info.biSize = sizeof(p.info);
        p.info.biWidth = 522;
        p.info.biHeight = 96;
        p.info.biPlanes = 1;
        p.info.biBitCount = 4;
        p.info.biCompression = BI_RLE4;
        p.info.biSizeImage = maskSize;
        for (int i = 0; i < 16; ++i) {
            auto mix = [i](BYTE bg, BYTE fg) { return BYTE(((15 - i) * bg + i * fg + 7) / 15); };
            p.table[i] = {mix(GetBValue(colors.bg), GetBValue(colors.accent)),
                          mix(GetGValue(colors.bg), GetGValue(colors.accent)),
                          mix(GetRValue(colors.bg), GetRValue(colors.accent)), 0};
        }
        int width = px(261), ht = px(48);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        auto drawn =
            StretchDIBits(dc, (r.right - width) / 2, (r.bottom - ht) / 2, width, ht, 0, 0, 522, 96, mask,
                          reinterpret_cast<BITMAPINFO *>(&p), DIB_RGB_COLORS, SRCCOPY);
        if (!drawn || drawn == GDI_ERROR)
            fallback();
    }
    void toggle(HWND h) {
        authors = !authors;
        for (int id = 22; id <= 31; ++id)
            ShowWindow(GetDlgItem(h, id), authors ? SW_HIDE : SW_SHOWNA);
        ShowWindow(GetDlgItem(h, 32), authors ? SW_SHOWNA : SW_HIDE);
        SetDlgItemTextW(h, 33, text(authors ? 103 : 102).c_str());
        SetFocus(GetDlgItem(h, authors ? 32 : 33));
    }
};
INT_PTR CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    try {
        auto d = reinterpret_cast<Dialog *>(GetWindowLongPtrW(h, DWLP_USER));
        if (m == WM_INITDIALOG) {
            d = reinterpret_cast<Dialog *>(l);
            SetWindowLongPtrW(h, DWLP_USER, l);
            auto behavior = user<BOOL(WINAPI *)(HWND, int, int)>("SetDialogDpiChangeBehavior");
            if (behavior)
                behavior(h, 1, 1);
            d->fill(h);
            d->theme(h);
            d->layout(h, resolution(h));
            SetFocus(GetDlgItem(h, IDOK));
            return FALSE;
        }
        if (!d)
            return FALSE;
        switch (m) {
        case WM_DPICHANGED:
            d->layout(h, HIWORD(w), reinterpret_cast<RECT *>(l));
            return TRUE;
        case WM_SYSCOLORCHANGE:
            for (auto c = GetWindow(h, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
                SendMessageW(c, m, w, l);
            [[fallthrough]];
        case WM_THEMECHANGED:
        case WM_SETTINGCHANGE:
            d->theme(h);
            return TRUE;
        case WM_DRAWITEM:
            d->draw(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
            return TRUE;
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX: {
            auto dc = reinterpret_cast<HDC>(w);
            SetTextColor(dc, m == WM_CTLCOLORSTATIC && GetDlgCtrlID(reinterpret_cast<HWND>(l)) == 26
                                 ? d->colors.muted
                                 : d->colors.fg);
            SetBkColor(dc, d->colors.bg);
            return reinterpret_cast<INT_PTR>(d->colors.brush(dc, d->colors.bg));
        }
        case WM_NOTIFY: {
            auto n = reinterpret_cast<NMHDR *>(l);
            if (n->idFrom == 28 && (n->code == NM_CLICK || n->code == NM_RETURN)) {
                license(h, d->os.orosi);
                return TRUE;
            }
            break;
        }
        case WM_CLOSE:
            EndDialog(h, IDOK);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(w) == 33) {
                d->toggle(h);
                return TRUE;
            }
            if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) {
                EndDialog(h, LOWORD(w));
                return TRUE;
            }
            break;
        }
        return FALSE;
    } catch (...) {
        EndDialog(h, -1);
        return TRUE;
    }
}
} // namespace
int run(HINSTANCE module) {
    instance = module;
    INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_LINK_CLASS | ICC_STANDARD_CLASSES};
    if (!InitCommonControlsEx(&cc))
        return 1;
    try {
        Dialog d;
        d.os = version::read();
        auto rc =
            DialogBoxParamW(module, MAKEINTRESOURCEW(10), nullptr, proc, reinterpret_cast<LPARAM>(&d));
        if (rc == -1)
            return 1;
#ifdef OROSI_IN_TREE
        return TRUE;
#else
        return 0;
#endif
    } catch (...) {
        return 1;
    }
}
} // namespace winver
int WINAPI wWinMain(HINSTANCE h, HINSTANCE, LPWSTR, int) {
    return winver::run(h);
}
