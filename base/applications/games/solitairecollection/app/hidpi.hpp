#pragma once
#include <gdiplus.h>
#include <string>

namespace orosi {
// Rasterize outlines once at the actual device size, never per animation frame.
inline bool drawHiDpiFace(Gdiplus::Graphics &g, Gdiplus::Bitmap &source,
                          int id, float w, float h, const std::string &deck) {
  using namespace Gdiplus;
  const bool large = deck == "large";
  const bool engraving = deck == "clasica_renovada/faces";
  const bool imported = engraving || deck == "orosi_geometrica/faces";
  const bool back = id == 52;
  if ((back ? deck != "jade" && deck != "indigo"
            : !imported && !large && deck != "classic") ||
      source.GetWidth() != (imported ? 72u : 180u) ||
      source.GetHeight() != (imported ? 112u : 250u))
    return false;

  constexpr const wchar_t *ranks[] = {L"A", L"2", L"3", L"4", L"5", L"6",
                                      L"7", L"8", L"9", L"10", L"J", L"Q", L"K"};
  constexpr const wchar_t *suits[] = {L"♠", L"♥", L"♣", L"♦"};
  const int suit = back ? 0 : id / 13, rank = id % 13 + 1;
  FontFamily letters(engraving ? L"Georgia" : L"Segoe UI");
  FontFamily symbols(L"Segoe UI Symbol");
  GraphicsPath index, pip;
  if (index.AddString(ranks[rank - 1], -1, &letters, FontStyleBold, 100.f,
                      PointF(), nullptr) != Ok ||
      pip.AddString(suits[suit], -1, &symbols, FontStyleRegular, 100.f,
                    PointF(), nullptr) != Ok)
    return false;

  Color paper = large ? Color(255, 255, 255)
                : engraving ? Color(252, 251, 246)
                : imported ? Color(248, 250, 253) : Color(255, 250, 240);
  SolidBrush fill(paper);
  SolidBrush ink(suit % 2 ? (imported ? Color(186, 22, 49) : Color(183, 50, 57))
                          : (imported ? Color(18, 25, 42) : Color(32, 61, 61)));
  g.SetSmoothingMode(SmoothingModeAntiAlias);
  float d = w * (imported ? .085f : .13f);
  float edge = (std::max)(1.f, w * (large ? .016f : .01f));
  GraphicsPath body;
  body.AddArc(edge, edge, d, d, 180.f, 90.f);
  body.AddArc(w - d - edge, edge, d, d, 270.f, 90.f);
  body.AddArc(w - d - edge, h - d - edge, d, d, 0.f, 90.f);
  body.AddArc(edge, h - d - edge, d, d, 90.f, 90.f);
  body.CloseFigure();
  Pen rim(large ? Color(85, 85, 85) : imported ? Color(203, 209, 218)
                                              : Color(188, 177, 150), edge);
  g.FillPath(&fill, &body);
  g.DrawPath(&rim, &body);
  auto mark = [&](GraphicsPath &shape, float x, float y, float height,
                  float maxWidth, bool invert = false) {
    RectF bounds;
    shape.GetBounds(&bounds);
    if (bounds.Height <= 0 || bounds.Width <= 0)
      return;
    float sy = height * h / bounds.Height;
    float sx = (std::min)(sy, maxWidth * w / bounds.Width);
    if (invert) {
      sx = -sx;
      sy = -sy;
    }
    Matrix transform(sx, 0, 0, sy, w * x - sx * (bounds.X + bounds.Width / 2),
                     h * y - sy * (bounds.Y + bounds.Height / 2));
    g.SetTransform(&transform);
    g.FillPath(&ink, &shape);
    g.ResetTransform();
  };
  if (back) {
    const bool jade = deck == "jade";
    SolidBrush ground(jade ? Color(23, 86, 83) : Color(66, 55, 88));
    ink.SetColor(jade ? Color(145, 192, 164) : Color(186, 161, 186));
    Pen thread(&ink, (std::max)(.7f, w / 180));
    g.FillRectangle(&ground, .04f*w, .03f*h, .92f*w, .94f*h);
    for (int i = 0; i < 13; ++i)
      for (int j = 0; j < 16; ++j) {
        float x = w * (.1f + i / 15.f), y = h * (.08f + j * .056f);
        PointF diamond[] = {{x, y - .016f*h}, {x + w/60, y},
                            {x, y + .016f*h}, {x - w/60, y}};
        g.DrawPolygon(&thread, diamond, 4);
      }
    RectF center(.3f*w, .356f*h, .4f*w, .288f*h);
    g.FillEllipse(&ground, center);
    g.DrawEllipse(&thread, center);
    mark(pip, .5f, .5f, .176f, .26f);
    return true;
  }
  if (imported) {
    for (bool bottom : {false, true}) {
      float x = rank == 10 ? .136f : .11f;
      float y = bottom ? .925f : .075f;
      mark(index, bottom ? 1-x : x, y, .087f, 2*x - .084f, bottom);
      float symbolX = 2*x + .044f;
      mark(pip, bottom ? 1-symbolX : symbolX, y, .072f, .11f, bottom);
    }
  } else {
    float x = rank == 10 ? (large ? .185f : .14f) : (large ? .14f : .11f);
    mark(index, x, large ? .108f : .088f, large ? .136f : .094f, 2*x - .09f);
    mark(pip, 2*x + .047f, large ? .108f : .088f, large ? .098f : .071f, .15f);
    if (!large)
      mark(index, 1-x, .899f, .088f, 2*x - .09f);
  }
  if (large || rank == 1) {
    mark(pip, .5f, large ? .57f : .5f, large ? .39f : .28f, .54f);
  } else if (rank > 10) {
    if (imported) {
      // Retain the original portrait between the two vector indices.
      g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
      g.DrawImage(&source, RectF(w * .195f, h * .132f, w * .61f, h * .736f),
                  14.f, 12.f, 44.f, 88.f, UnitPixel);
    } else {
      Pen frame(&ink, edge);
      g.DrawRectangle(&frame, w * .19f, h * .23f, w * .62f, h * .53f);
      mark(pip, .5f, .5f, .28f, .43f);
    }
  } else {
    int rows = rank / 2;
    for (int i = 0; i < rows; ++i) {
      float y = rows == 1 ? .5f : .252f + .496f * i / (rows - 1);
      for (float x : {.322f, .678f})
        mark(pip, x, y, .101f, .155f, imported && y > .5f);
    }
    if (rank % 2)
      mark(pip, .5f, .5f, .101f, .155f);
  }
  return true;
}
} // namespace orosi
