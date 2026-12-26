#pragma once
#include "image.hpp"
#include <array>

namespace photos
{
struct Crop
{
    int x = 0, y = 0, w = 0, h = 0;
    bool operator==(const Crop &) const = default;
};
struct EditState
{
    int turns = 0;
    bool flipX = false, flipY = false;
    // Tenths of a degree, then brightness, contrast and saturation in percent.
    std::array<int, 4> adjustments{};
    Crop crop;
    int aspect = 0;
    bool operator==(const EditState &) const = default;
    int width(const Image &i) const
    {
        return int(turns % 2 ? i.height : i.width);
    }
    int height(const Image &i) const
    {
        return int(turns % 2 ? i.width : i.height);
    }
    void rotate(const Image &);
    void mirror(const Image &, bool horizontal);
    void selectAspect(const Image &, int index);
    double ratio(const Image &) const;
};
vector<DWORD> preview(const Image &, const EditState &, int w, int h, bool cropped = false);
void exportImage(const Image &, const EditState &, const wstring &destination, bool replace);
inline constexpr int captionWidth = 144;
// GDI writes RGB with zero alpha. Preserve RGB and mark the extended frame opaque for DWM.
inline void opaqueHeader(HDC dc, int width, int height, int caption = 0)
{
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), 1, 1, 1, 32, BI_RGB};
    constexpr DWORD alpha = 0xff000000;
    // Zero RGBA exposes the native caption buttons and their hover feedback.
    if (caption)
        PatBlt(dc, width - caption, 0, caption, height, BLACKNESS);
    StretchDIBits(dc, 0, 0, width - caption, height, 0, 0, 1, 1, &alpha, &info, DIB_RGB_COLORS, SRCPAINT);
}
inline constexpr UINT EditorFinished = WM_APP + 22;
struct EditSession
{
    HWND w{};
    wstring result;
    bool closeViewer = false;
};
std::shared_ptr<EditSession> editImage(HWND owner, const Picture &, const wstring &path, int angle, bool dark,
                                       bool integrated);
} // namespace photos
