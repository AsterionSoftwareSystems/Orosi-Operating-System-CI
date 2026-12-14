#pragma once
#include <filesystem>
#include <gdiplus.h>
#include <map>
#include <memory>
#include "hidpi.hpp"

class CardArt {
  int width{}, height{}, style = -1;
  bool highResolution = false;
  std::map<int, std::unique_ptr<Gdiplus::Bitmap>> images;

public:
  void clear() { images.clear(); }
  Gdiplus::Bitmap *get(int id, int w, int h, int skin,
                       Gdiplus::Bitmap *source, const std::string &deck,
                       bool hd) {
    if (width != w || height != h || style != skin || highResolution != hd) {
      clear();
      highResolution = hd;
      width = w;
      height = h;
      style = skin;
    }
    auto [it, added] = images.try_emplace(id);
    if (added) {
      if (source && source->GetLastStatus() == Gdiplus::Ok) {
        auto bitmap =
            std::make_unique<Gdiplus::Bitmap>(w, h, PixelFormat32bppPARGB);
        Gdiplus::Graphics g(bitmap.get());
        if (hd && orosi::drawHiDpiFace(g, *source, id, float(w), float(h), deck)) {
          it->second = std::move(bitmap);
          return it->second.get();
        }
        g.SetInterpolationMode(hd ? Gdiplus::InterpolationModeHighQualityBicubic
                                  : Gdiplus::InterpolationModeHighQualityBilinear);
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        Gdiplus::ImageAttributes edges;
        edges.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        if (g.DrawImage(source, Gdiplus::Rect(0, 0, w, h), 0, 0,
                        int(source->GetWidth()), int(source->GetHeight()),
                        Gdiplus::UnitPixel, &edges) == Gdiplus::Ok)
          it->second = std::move(bitmap);
      }
    }
    return it->second.get();
  }
};
