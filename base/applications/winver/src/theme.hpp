#pragma once
#include "system.hpp"
#include <dwmapi.h>
namespace winver {
extern HINSTANCE instance;
version::Text text(unsigned id);
void license(HWND, bool);
template <class T> T user(const char *n) {
    return reinterpret_cast<T>(GetProcAddress(GetModuleHandleW(L"user32.dll"), n));
}
struct Colors {
    bool dark{}, hc{};
    COLORREF bg{}, fg{}, accent{}, muted{}, rule{};
    void update(HWND h) {
        DWORD light = 1, size = 4;
        RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
        HIGHCONTRASTW high{sizeof(high)};
        SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high), &high, 0);
        select(h, !light, (high.dwFlags & HCF_HIGHCONTRASTON) != 0);
    }
    void select(HWND h, bool wantDark, bool highContrast) {
        hc = highContrast;
        dark = wantDark && !hc;
        bg = dark ? RGB(32, 32, 32) : GetSysColor(COLOR_WINDOW);
        fg = dark ? RGB(247, 247, 247) : GetSysColor(COLOR_WINDOWTEXT);
        accent = hc ? fg : dark ? RGB(255, 255, 255) : RGB(0, 141, 224);
        muted = hc ? fg : dark ? RGB(202, 202, 202) : RGB(83, 83, 83);
        rule = hc ? fg : dark ? RGB(90, 90, 90) : RGB(204, 204, 204);
        BOOL enable = dark;
        DwmSetWindowAttribute(h, 20, &enable, sizeof(enable));
    }
    HBRUSH brush(HDC dc, COLORREF c) const {
        SetDCBrushColor(dc, c);
        return static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    }
};
} // namespace winver
