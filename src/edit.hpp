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
inline constexpr UINT EditorFinished = WM_APP + 22;
struct EditSession
{
    HWND w{};
    wstring result;
    bool closeViewer = false;
};
std::shared_ptr<EditSession> editImage(HWND owner, const Picture &, const wstring &path, int angle, bool dark);
} // namespace photos
