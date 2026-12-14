#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <memory>

// Both GDI+ and BitBlt operate on this single top-down pixel allocation.
class Surface {
public:
  Surface() = default;
  Surface(const Surface &) = delete;
  Surface &operator=(const Surface &) = delete;
  ~Surface() { reset(); }
  bool ensure(int width, int height) {
    if (image && width == w && height == h)
      return true;
    reset();
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc = CreateCompatibleDC(nullptr);
    void *pixels = nullptr;
    if (dc)
      dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!dib || !pixels) {
      reset();
      return false;
    }
    previous = SelectObject(dc, dib);
    if (!previous || previous == HGDI_ERROR) {
      previous = nullptr;
      reset();
      return false;
    }
    image = std::make_unique<Gdiplus::Bitmap>(width, height, width * 4,
                                              PixelFormat32bppPARGB,
                                              static_cast<BYTE *>(pixels));
    if (image->GetLastStatus() != Gdiplus::Ok) {
      reset();
      return false;
    }
    w = width;
    h = height;
    return true;
  }
  void reset() {
    image.reset();
    if (previous)
      SelectObject(dc, previous);
    if (dib)
      DeleteObject(dib);
    if (dc)
      DeleteDC(dc);
    previous = nullptr;
    dib = nullptr;
    dc = nullptr;
    w = h = 0;
  }
  std::unique_ptr<Gdiplus::Bitmap> image;
  HDC dc{};
  int w{}, h{};

private:
  HBITMAP dib{};
  HGDIOBJ previous{};
};
