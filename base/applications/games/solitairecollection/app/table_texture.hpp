#pragma once
#include "surface.hpp"
#include <cmath>

class TableTexture {
  Surface tile;
  HBRUSH pattern{};
  const Gdiplus::Image *source{};
  float zoom{};

public:
  ~TableTexture() { reset(); }
  void reset() {
    if (pattern)
      DeleteObject(pattern);
    pattern = nullptr;
    source = nullptr;
    tile.reset();
  }
  bool fill(HDC dest, RECT client, Gdiplus::Image *image, float scale,
            Gdiplus::Color base) {
    if (!image)
      return false;
    if (source != image || zoom != scale || !pattern) {
      reset();
      double w = std::round(image->GetWidth() * double(scale)),
             h = std::round(image->GetHeight() * double(scale));
      if (w < 1 || h < 1 || w * h > 2000000 || !tile.ensure(int(w), int(h)))
        return false;
      {
        Gdiplus::Graphics g(tile.image.get());
        g.Clear(base);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
        Gdiplus::ImageAttributes edges;
        edges.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        if (g.DrawImage(image, Gdiplus::Rect(0, 0, int(w), int(h)), 0, 0,
                        int(image->GetWidth()), int(image->GetHeight()),
                        Gdiplus::UnitPixel, &edges) != Gdiplus::Ok)
          return false;
      }
      pattern = CreatePatternBrush(
          static_cast<HBITMAP>(GetCurrentObject(tile.dc, OBJ_BITMAP)));
      if (!pattern)
        return false;
      source = image;
      zoom = scale;
    }
    return FillRect(dest, &client, pattern) != 0;
  }
};
