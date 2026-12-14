#include "library.hpp"
#include "surface.hpp"
#include "card_art.hpp"
#include "packs.hpp"
#include "audio.hpp"
#include <commctrl.h>
#include "table_texture.hpp"
#include <tuple>
#include "../engine/finish.hpp"
#include "../engine/advice.hpp"
#include <gdiplus.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <random>
using namespace orosi;
using namespace Gdiplus;
using std::wstring;
namespace {
const wchar_t *names[] = {L"Klondike", L"Spider", L"FreeCell", L"Pyramid",
                          L"TriPeaks"};
const wchar_t *keys[] = {L"klondike", L"spider", L"freecell", L"pyramid",
                         L"tripeaks"};
const wchar_t *details[] = {
    L"Build four ascending suits.", L"Gather eight suited runs.",
    L"Plan around the free cells.", L"Pair cards that total thirteen.",
    L"Climb one rank up or down."};
const wchar_t *levels[] = {L"Relaxed", L"Classic", L"Expert"};
const wchar_t *ranks[] = {L"A", L"2", L"3",  L"4", L"5", L"6", L"7",
                          L"8", L"9", L"10", L"J", L"Q", L"K"};
const wchar_t *suits[] = {L"♠", L"♥", L"♣", L"♦"};
enum {
  Home = 10,
  Hint,
  Undo,
  Auto,
  New,
  Settings,
  Level,
  Daily,
  Stats,
  Theme,
  Sound,
  Motion,
  Fullscreen,
  Help,
  Deck,
  StudioCmd,
  Restart,
  Numbered,
  Redo,
  Foundations
};
struct Box {
  float x{}, y{}, w{}, h{};
  bool has(float a, float b) const {
    return a >= x && b >= y && a < x + w && b < y + h;
  }
};
struct Hit {
  Box box;
  int command{}, pile = -1, index = -1;
};
struct Sprite {
  Box r;
  int p, i;
  Card c;
};
HWND window;
Library lib;
fs::path assets;
std::map<wstring, std::unique_ptr<Image>> images;
CardArt cardArt;
Catalog catalog;
ArtLoader loader;
std::unique_ptr<ArtSet> artwork;
Audio audio;
int artVersion = 0, baseMoveMs = 165;
ULONGLONG celebration = 0;
// Opt-in local qualification. Collect bounded samples only in an isolated
// profile.
struct Measurements {
  bool enabled{};
  LARGE_INTEGER hz{};
  std::array<std::vector<double>, 6> samples;
  long long artStart{};
  long long selectionStart{};
  long long clock() const {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
  }
  long long begin() const { return enabled ? clock() : 0; }
  void end(int index, long long t) {
    if (t && samples[index].size() < 2048)
      samples[index].push_back(1000. * (clock() - t) / hz.QuadPart);
  }
  void flush(const fs::path &path) {
    if (!enabled)
      return;
    std::ofstream out(path / "timings.tsv");
    const char *labels[] = {"asset_ms",          "save_ms",
                            "audio_dispatch_ms", "animated_paint_ms",
                            "static_paint_ms",   "select_to_paint_ms"};
    for (int i = 0; i < int(samples.size()); ++i)
      for (double t : samples[i])
        out << labels[i] << ' ' << t << '\n';
  }
} metrics;
void requestArt() {
  metrics.artStart = metrics.begin();
  loader.request(Catalog::find(catalog.faces, lib.faceId),
                 Catalog::find(catalog.backs, lib.backId),
                 Catalog::find(catalog.tables, lib.tableId));
}
void cue(Cue e) {
  if (!lib.muted && (e == Cue::Interface ? lib.interfaceSound : lib.sound)) {
    auto start = metrics.begin();
    audio.play(e);
    metrics.end(2, start);
  }
}
std::map<std::tuple<float, bool, bool>, std::unique_ptr<Font>> fonts;
std::vector<Hit> hits;
std::vector<Sprite> sprites;
std::map<int, Sprite> origins;
bool dealing = false, cascade = false;
int returningPile = -1;
std::vector<Move> autoMoves;
float W, H, scale, mx, my, downX, downY;
bool highResolution = false;
int selection = -1, selIndex = -1, pressed = -1, pressIndex = -1, focus = -1;
DWORD touchId = 0;
bool touchActive = false, dispatchTouch = false;
bool dragging = false, keyboard = false, readonly = false, full = false;
RECT normal{};
DWORD style{};
ULONGLONG animStart = 0, transition = 0, nextAuto = 0;
int moveMs = 165, fadeMs = 200;
wstring note;
std::optional<Move> hinted;
Color cream(255, 245, 239, 221), muted(255, 180, 196, 183),
    gold(255, 225, 193, 130), dark(255, 21, 39, 36);
State &state() { return lib.slots[lib.active]->state; }
Surface scene, frame;
TableTexture tableTexture;
bool sceneDirty = true, sceneAnimating = false;
std::vector<Sprite> overlays;
void refresh() {
  sceneDirty = true;
  InvalidateRect(window, nullptr, FALSE);
}
void animate() { SetTimer(window, 1, 20, nullptr); }
DWORD motionDuration() {
  if (returningPile >= 0)
    return DWORD(moveMs * 3 / 2);
  return DWORD(moveMs * (dealing ? 4 : cascade ? 2 : 1));
}
void beginMotion(bool dealCards) {
  origins.clear();
  dealing = dealCards && lib.motion;
  cascade = false;
  returningPile = -1;
  animStart = lib.motion ? GetTickCount64() : 0;
  if (!lib.motion)
    return;
  if (!dealing) {
    for (const auto &sp : sprites) {
      origins.insert_or_assign(sp.c.id, sp);
      // Include hidden cards when a draw or undo exposes several at once.
      if ((sp.p == stock && state().game != Game::TriPeaks) ||
          sp.p == waste || (sp.p >= foundation && sp.p < table))
        for (auto card : state().p[sp.p])
          origins.emplace(card.id, Sprite{sp.r, sp.p, 0, card});
    }
  }
  animate();
}
wstring number(int n) { return std::to_wstring(n); }
wstring file(const wchar_t *folder, const wstring &name) {
  return (fs::path(folder) / name).wstring();
}
Image *asset(const wstring &key) {
  auto it = images.find(key);
  if (it != images.end())
    return it->second.get();
  auto im = std::make_unique<Image>((assets / key).c_str());
  if (im->GetLastStatus() != Ok)
    im.reset();
  auto ptr = im.get();
  images.emplace(key, std::move(im));
  return ptr;
}
void panel(Graphics &g, Box r, Color c) {
  SolidBrush b(c);
  g.FillRectangle(&b, r.x, r.y, r.w, r.h);
}
void outline(Graphics &g, Box r, Color c, float width = 2) {
  Pen p(c, width);
  g.DrawRectangle(&p, r.x, r.y, r.w, r.h);
}
void text(Graphics &g, const wstring &str, Box r, float size, Color col,
          bool serif = false, bool bold = false, bool center = false) {
  if (str.empty())
    return;
  auto &f = fonts[{size, serif, bold}];
  if (!f) {
    FontFamily family(serif ? L"Georgia" : L"Segoe UI");
    f = std::make_unique<Font>(
        &family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
  }
  SolidBrush b(col);
  StringFormat fmt;
  fmt.SetFormatFlags(StringFormatFlagsNoWrap);
  fmt.SetTrimming(StringTrimmingEllipsisCharacter);
  fmt.SetLineAlignment(StringAlignmentCenter);
  if (center)
    fmt.SetAlignment(StringAlignmentCenter);
  g.DrawString(str.c_str(), -1, f.get(), RectF(r.x, r.y, r.w, r.h), &fmt, &b);
}
void pic(Graphics &g, const wstring &path, Box r) {
  if (auto im = asset(path))
    g.DrawImage(im, RectF(r.x, r.y, r.w, r.h));
}
void button(Graphics &g, int cmd, Box r, const wstring &label,
            bool active = false) {
  panel(g, r, active ? gold : Color(255, 46, 69, 63));
  text(g, label, r, 15, active ? dark : cream, false, true, true);
  hits.push_back({r, cmd});
}
bool boardActive = false, boardMinimized = false;
bool finished = false;
bool dealFinished(const State &s) {
  if (won(s))
    return true;
  if (legal(s, {stock, 0, stock}))
    return false;
  // Hints omit some legal relocations. Check the actual moves before ending.
  for (int from = 1; from < piles; ++from)
    for (int index = 0; index < int(s.p[from].size()); ++index)
      for (int to = 1; to < piles; ++to)
        if (legal(s, {from, index, to}))
          return false;
  return true;
}
int clockPauses = 0;
constexpr UINT idleDelay = 20000, glowDuration = 2200;
ULONGLONG idleDue = 0, glowStart = 0;
std::optional<Move> glow;
bool canSuggest() {
  return lib.idleHints && !lib.home && !finished && boardActive &&
         !boardMinimized && !clockPauses;
}
void resetIdle() {
  KillTimer(window, 2);
  if (glow) {
    glow.reset();
    InvalidateRect(window, nullptr, FALSE);
  }
  if (canSuggest()) {
    idleDue = GetTickCount64() + idleDelay;
    SetTimer(window, 2, idleDelay, nullptr);
  }
}
void updateClock(bool allow = true) {
  ULONGLONG ticks;
  if (QueryUnbiasedInterruptTime(&ticks))
    lib.checkpoint(ticks / 10000,
                   allow && boardActive && !boardMinimized && !clockPauses &&
                       !finished);
}
struct PauseBoardClock {
  PauseBoardClock() {
    ++clockPauses;
    updateClock();
  }
  ~PauseBoardClock() {
    --clockPauses;
    updateClock();
    resetIdle();
  }
};
void persist() {
  updateClock();
  const auto start = metrics.begin();
  if (readonly || !lib.save())
    note = L"Session could not be saved.";
  metrics.end(1, start);
}
void clearInput() {
  selection = pressed = -1;
  dragging = false;
  hinted.reset();
  autoMoves.clear();
  focus = -1;
}
void location() {
  RECT rc;
  GetClientRect(window, &rc);
  float w = float(std::max(1L, rc.right)), h = float(std::max(1L, rc.bottom));
  highResolution = w > 800 || h > 600;
  scale = std::min(w / 880.f, h / 635.f);
  W = w / scale;
  H = h / scale;
}
void home(Graphics &g) {
  panel(g, {0, 0, W, H}, lib.light ? Color(255, 240, 235, 217) : dark);
  text(g, L"Orosi Solitaire", {28, 18, W - 320, 52}, 39,
       lib.light ? dark : cream, true);
  button(g, Level, {W - 298, 30, 119, 34}, levels[lib.level]);
  button(g, Settings, {W - 165, 30, 137, 34}, L"Preferences");
  button(g, Daily, {28, 87, 148, 35}, L"Game library", !lib.daily);
  button(g, Daily, {182, 87, 182, 35}, L"Daily challenges", lib.daily);
  button(g, Help, {W - 165, 87, 137, 35}, L"Learn to play");
  int cols = W > 1250 ? 5 : 3;
  float gap = 15, tw = (W - 56 - (cols - 1) * gap) / cols;
  float th = std::clamp((H - 216) / 2, 164.f, 226.f);
  for (int i = 0; i < 5; ++i) {
    Box r{28 + (i % cols) * (tw + gap), 140 + (i / cols) * (th + gap), tw, th};
    panel(g, r, Color(255, 246, 240, 223));
    pic(g, file(L"thumbnails", wstring(keys[i]) + L".png"),
        {r.x, r.y, r.w, r.h - 66});
    text(g, names[i], {r.x + 13, r.y + r.h - 65, r.w - 24, 39}, 26, dark, true);
    const auto &slot = lib.slots[i + (lib.daily ? 5 : 0)];
    SYSTEMTIME today{};
    GetLocalTime(&today);
    auto challenge =
        dailySeed(today.wYear, today.wMonth, today.wDay, Game(i), lib.level);
    wstring subtitle = details[i];
    if (slot && slot->state.level == lib.level &&
        (!lib.daily || slot->state.seed == challenge)) {
      const auto &saved = slot->state;
      subtitle = won(saved)
                     ? L"Completed  ·  " + number(saved.score) + L" points"
                 : dealFinished(saved) ? L"No moves left  ·  View results"
                 : saved.moves ? L"Resume  ·  " + number(saved.moves) +
                                     (saved.moves == 1 ? L" move" : L" moves")
                               : L"Continue this deal";
    }
    text(g, subtitle, {r.x + 14, r.y + r.h - 30, r.w - 24, 24}, 14,
         Color(255, 72, 86, 74));
    hits.push_back({r, 100 + i});
  }
  if (cols == 3) {
    Box r{28 + 2 * (tw + gap), 140 + th + gap, tw, th};
    int total = std::accumulate(lib.wins.begin(), lib.wins.end(), 0);
    panel(g, r, Color(255, 35, 60, 51));
    text(g, L"Collection progress", {r.x + 15, r.y + 12, tw - 30, 33}, 22,
         cream, true);
    const wchar_t *awards[] = {L"first_win.png", L"five_wins.png",
                               L"daily_win.png"};
    for (int j = 0; j < 3; ++j) {
      Box b{r.x + 16 + j * (tw - 25) / 3, r.y + 58, 45, 45};
      pic(g, file(L"achievements", awards[j]), b);
      if (!(j == 0 ? total > 0 : j == 1 ? total >= 5 : !lib.dailyWins.empty()))
        panel(g, b, Color(150, 35, 60, 51));
    }
    wstring tier = total >= 25  ? L"Master"
                   : total >= 5 ? L"Expert"
                   : total      ? L"Apprentice"
                                : L"New player";
    text(g, tier + L"  •  " + number(total) + (total == 1 ? L" win" : L" wins"),
         {r.x + 15, r.y + r.h - 42, tw - 30, 30}, 16, cream);
    hits.push_back({r, Stats});
  }
  button(g, Stats, {28, H - 48, 194, 33}, L"Statistics & awards");
  text(g, note, {242, H - 49, W - 265, 35}, 15, lib.light ? dark : cream);
}
void tile(Graphics &g, Box r, int p) {
  hits.push_back({r, 0, p, -1});
  if (!state().p[p].empty())
    return;
  panel(g, r, Color(55, 12, 29, 28));
  outline(g, r, Color(90, 202, 221, 193), 1);
  wstring label = p == stock   ? L"Deal"
                  : p == waste ? L"Waste"
                  : p >= cell  ? L"Cell"
                  : p >= foundation && p < table
                      ? (state().game == Game::Pyramid  ? L"Pairs"
                         : state().game == Game::Spider ? L"Run"
                                                        : suits[p - foundation])
                      : L"";
  text(g, label, r, 15, muted, false, false, true);
}
void layout(Graphics &g, bool animating) {
  auto &s = state();
  float margin = 26;
  int cols = columns(s.game);
  bool peak = s.game == Game::TriPeaks || s.game == Game::Pyramid;
  bool tri = s.game == Game::TriPeaks;
  float aspect = artwork && artwork->cards[0] &&
                         artwork->cards[0]->GetWidth() == 72 &&
                         artwork->cards[0]->GetHeight() == 112
                     ? 112.f / 72
                     : 1.39f;
  int grid = peak ? 10 : std::max(8, cols);
  float cw = std::min(
            {(lib.cardSize == 0   ? 73.f
              : lib.cardSize == 2 ? 125.f
                                  : 95.f),
             (W - margin * 2) / (grid + (lib.cardSize == 2 ? 0.05f : 0.65f)),
             (H - 170) / (peak ? 4.4f : 3.5f) * (1.39f / aspect)}),
        ch = cw * aspect;
  float step = std::min(cw * 1.18f, (W - 2 * margin - cw) / (grid - 1));
  float left = (W - (grid - 1) * step - cw) / 2;
  auto pile = [&](int p, float x, float y, bool fan) {
    Box r{x, y, cw, ch};
    tile(g, r, p);
    auto &v = s.p[p];
    float dy =
        fan ? std::min(24.f, (H - 72 - y - ch) / std::max(1, int(v.size()) - 1))
            : 0;
    int begin = fan ? 0 : std::max(0, int(v.size()) - 1);
    // Uncover the card under a lifted waste or foundation card.
    if (!fan && begin > 0 &&
        ((dragging && p == pressed) || (animating && p == returningPile)))
      --begin;
    // Keep the previous top visible while incoming cards land.
    if (animating && !dealing && !fan && p != stock && p < table)
      while (begin > 0) {
        auto it = origins.find(v[begin].id);
        if (it == origins.end() || it->second.p == p)
          break;
        --begin;
      }
    for (int i = begin; i < int(v.size()); ++i) {
      Box b{x, y + std::max(2.f, dy) * (fan ? i : 0), cw, ch};
      sprites.push_back({b, p, i, v[i]});
      if (fan || i == int(v.size()) - 1)
        hits.push_back({b, 0, p, i});
    }
  };
  float top = 103;
  if (peak) {
    float bottom = H - 68 - ch;
    if (tri) {
      // The rightmost back travels left to the fixed waste pile.
      const auto &cards = s.p[stock];
      float gap = cw * .28f, offset = cw * .13f;
      float x = (W - 2 * cw - gap - 22 * offset) / 2;
      pile(waste, x, bottom, false);
      x += cw + gap;
      if (cards.empty())
        tile(g, {x, bottom, cw, ch}, stock);
      else {
        for (int i = 0; i < int(cards.size()); ++i)
          sprites.push_back({{x + i * offset, bottom, cw, ch}, stock, i,
                             cards[i]});
        hits.push_back({{x, bottom, cw + (cards.size() - 1) * offset, ch},
                        0, stock, -1});
      }
    } else {
      pile(stock, left, top, false);
      pile(waste, left, top + ch + 10, false);
      pile(foundation, left, top + 2 * (ch + 10), false);
    }
    float boardLeft = tri ? margin : left + step * 1.4f;
    float dx = std::min(cw * 1.12f, (W - boardLeft - margin - cw) /
                                        (tri ? 9 : 6));
    if (tri)
      boardLeft = (W - 9 * dx - cw) / 2;
    for (int i = 0; i < 28; ++i) {
      int row, col;
      float units;
      if (s.game == Game::Pyramid) {
        row = 0;
        col = i;
        while (col > row) {
          col -= row + 1;
          ++row;
        }
        units = col + (6 - row) * .5f;
      } else {
        row = i < 3 ? 0 : i < 9 ? 1 : i < 18 ? 2 : 3;
        col = i - (row == 0 ? 0 : row == 1 ? 3 : row == 2 ? 9 : 18);
        units = row == 0   ? 1.5f + 3 * col
                : row == 1 ? 1.f + col + col / 2
                : row == 2 ? .5f + col
                           : float(col);
      }
      float dy = std::min(ch * .53f, tri ? (bottom - 16 - top - ch) / 3
                                         : (H - 67 - top - ch) / 6);
      if (!s.p[table + i].empty())
        pile(table + i, boardLeft + units * dx, top + row * dy, false);
    }
  } else {
    if (s.game != Game::FreeCell) {
      pile(stock, left, top, false);
      if (s.game == Game::Klondike)
        pile(waste, left + step, top, false);
    } else
      for (int j = 0; j < cells(s); ++j)
        pile(cell + j, left + j * step, top, false);
    int count = s.game == Game::Spider ? 8 : 4;
    for (int i = 0; i < count; ++i)
      pile(foundation + i, left + (grid - count + i) * step, top, false);
    for (int j = 0; j < cols; ++j)
      pile(table + j, left + j * step, top + ch + 20, true);
  }
}
void face(Graphics &g, const Sprite &sp, Box b, bool movable = false,
          float width = 1.f) {
  auto &s = state();
  int id = suit(s, sp.c) * 13 + rank(sp.c) - 1;
  int w = std::max(1, int(std::round(b.w * scale))),
      h = std::max(1, int(std::round(b.h * scale)));
  int key = sp.c.up ? id : 52;
  auto im = artwork
                ? cardArt.get(key, w, h, artVersion, artwork->cards[key].get(),
                              key == 52 ? artwork->backStyle : artwork->faceStyle,
                              highResolution)
                : nullptr;
  // Keep the cache at full resolution throughout a flip.
  b.x += b.w * (1 - width) * .5f;
  b.w *= width;
  if (im && width < 1.f) {
    g.DrawImage(im, RectF(b.x, b.y, b.w, b.h), 0.f, 0.f, float(w), float(h),
                UnitPixel);
  } else if (im) {
    auto saved = g.Save();
    g.ResetTransform();
    g.DrawImage(im, int(std::round(b.x * scale)), int(std::round(b.y * scale)),
                0, 0, w, h, UnitPixel);
    g.Restore(saved);
  } else {
    panel(g, b, sp.c.up ? cream : dark);
    text(g,
         sp.c.up ? wstring(ranks[rank(sp.c) - 1]) + suits[suit(s, sp.c)] : L"◆",
         b, 20, dark, false, true, true);
  }
  if (movable && sp.p == selection && sp.i == selIndex)
    outline(g, b, gold, 3);
}
void results(Graphics &g) {
  const auto &s = state();
  const bool win = won(s);
  const float x = (W - 520) / 2, y = (H - 300) / 2 + 20;
  panel(g, {0, 93, W, H - 143}, Color(135, 6, 18, 17));
  panel(g, {x + 4, y + 7, 520, 300}, Color(85, 0, 0, 0));
  panel(g, {x, y, 520, 300}, dark);
  outline(g, {x, y, 520, 300}, gold);
  text(g, wstring(names[int(s.game)]) + L"   ·   " + levels[s.level] +
              (lib.daily ? L"   ·   Daily" : L""),
       {x, y + 15, 520, 24}, 15, muted, false, true, true);
  text(g, win ? L"You won!" : L"No moves left", {x, y + 40, 520, 54},
       36, gold, true, false, true);
  auto ms = lib.slots[lib.active]->elapsedMs;
  wstring elapsed = L"—";
  if (ms >= 0)
    elapsed = std::to_wstring(ms / 60000) + (ms / 1000 % 60 < 10 ? L":0" : L":") +
              std::to_wstring(ms / 1000 % 60);
  const wchar_t *labels[] = {L"Score", L"Moves", L"Time"};
  wstring values[] = {number(s.score), number(s.moves), elapsed};
  panel(g, {x + 26, y + 104, 468, 78}, Color(255, 34, 60, 54));
  for (int i = 0; i < 3; ++i) {
    float left = x + 26 + 156 * i;
    text(g, labels[i], {left, y + 110, 156, 24}, 15, muted, false, false, true);
    text(g, values[i], {left, y + 133, 156, 40}, 24, cream, false, true, true);
  }
  const auto &record = lib.records[int(s.game)][s.level];
  text(g, L"Wins   " + number(record.wins) + L"      ·      Best winning score   " +
              (record.wins ? number(record.score) : L"—"),
       {x, y + 188, 520, 32}, 15, cream, false, false, true);
  button(g, Stats, {x + 26, y + 236, 104, 40}, L"Records");
  if (!lib.slots[lib.active]->undo.empty())
    button(g, Undo, {x + 138, y + 236, 94, 40}, L"Undo");
  button(g, lib.daily ? Restart : New, {x + 240, y + 236, 112, 40},
         lib.daily ? L"Replay" : L"Play again");
  button(g, Home, {x + 360, y + 236, 134, 40}, L"Main menu", true);
}
void board(Graphics &g, bool animating) {
  auto &s = state();
  panel(g, {0, 0, W, 93},
        lib.light ? Color(255, 240, 235, 217) : Color(255, 32, 54, 49));
  button(g, Home, {22, 19, 74, 34}, L"Library");
  text(g, names[int(s.game)], {107, 11, 180, 48}, 28, lib.light ? dark : cream,
       true);
  int ids[] = {Hint, Undo, Auto, New, Settings};
  const wchar_t *labels[] = {L"Hint", L"Undo", L"Finish", L"New deal",
                             L"Options"};
  for (int i = 0; i < 5; ++i)
    if ((ids[i] == Undo && lib.slots[lib.active]->undo.empty()) ||
        (finished && (ids[i] == Hint || ids[i] == Auto))) {
      Box r{W - 462 + i * 88, 20, 81, 33};
      panel(g, r, Color(255, 55, 70, 64));
      text(g, labels[i], r, 15, Color(255, 180, 185, 174), false, false, true);
    } else
      button(g, ids[i], {W - 462 + i * 88, 20, 81, 33}, labels[i]);
  wstring status = wstring(levels[s.level]) +
                   (lib.active >= 5 ? L"  •  Daily" : L"") + L"    #" +
                   std::to_wstring(s.seed) + L"    Score " + number(s.score) +
                   L"    Moves " + number(s.moves);
  text(g, status, {24, 58, W - 48, 28}, 15, lib.light ? dark : muted);
  const auto headerHits = hits.size();
  layout(g, animating);
  for (const auto &sp : sprites) {
    const auto it = origins.find(sp.c.id);
    bool moving = animating &&
                  (dealing ? sp.p != stock
                           : it != origins.end() &&
                                 (it->second.r.x != sp.r.x ||
                                  it->second.r.y != sp.r.y ||
                                  it->second.c.up != sp.c.up));
    if (moving || (dragging && sp.p == pressed && sp.i >= pressIndex))
      overlays.push_back(sp);
    else
      face(g, sp, sp.r);
  }
  if (animating && dealing)
    std::stable_sort(overlays.begin(), overlays.end(),
                     [](const Sprite &a, const Sprite &b) { return a.i < b.i; });
  if (hinted) {
    const auto m = *hinted;
    auto src = std::find_if(hits.rbegin(), hits.rend(), [&](const Hit &h) {
      return h.pile == m.from && (m.from == stock || h.index == m.index);
    });
    auto dst = std::find_if(hits.rbegin(), hits.rend(),
                            [&](const Hit &h) { return h.pile == m.to; });
    if (src != hits.rend() && dst != hits.rend()) {
      auto anchor = [](Box r) { return PointF(r.x + r.w * .72f, r.y + 10); };
      auto mark = [&](PointF pt, const wchar_t *label) {
        SolidBrush ink(dark);
        g.FillEllipse(&ink, pt.X - 11, pt.Y - 11, 22.f, 22.f);
        Pen rim(gold, 2);
        g.DrawEllipse(&rim, pt.X - 11, pt.Y - 11, 22.f, 22.f);
        text(g, label, {pt.X - 11, pt.Y - 11, 22, 22}, 13, cream, false, true,
             true);
      };
      auto from = anchor(src->box), to = anchor(dst->box);
      if (m.from != m.to) {
        Pen shadow(dark, 4), route(gold, 2);
        route.SetDashStyle(DashStyleDash);
        g.DrawLine(&shadow, from, to);
        g.DrawLine(&route, from, to);
        mark(to, L"2");
      }
      mark(from, L"1");
    }
  }
  panel(g, {0, H - 50, W, 50}, Color(255, 30, 50, 45));
  if (finished) {
    hits.resize(headerHits);
    text(g, lib.daily ? L"Replay restarts today's challenge."
                      : L"Play again deals a new shuffle.",
         {23, H - 49, W - 46, 44}, 16, cream);
    if (!animating)
      results(g);
  } else {
    const wchar_t *guide[] = {
        L"Build by alternating colors. Move aces to the foundations.",
        L"Build suited runs from king to ace. Keep a column open for "
        L"rearranging.",
        L"Use cells to free buried cards. Empty spaces increase your carrying "
        L"capacity.",
        L"Pair exposed cards totaling thirteen. A king clears on its own.",
        L"Play one rank above or below the waste. Ace connects king and two."};
    text(g, note.empty() ? guide[int(s.game)] : note, {23, H - 49, W - 200, 44},
         16, cream);
    button(g, Help, {W - 157, H - 41, 133, 31}, L"Table guide  F1");
  }
}
void configure(Graphics &g) {
  g.SetSmoothingMode(SmoothingModeAntiAlias);
  g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
  g.ScaleTransform(scale, scale);
}
void drawScene(Graphics &g, bool animating, bool backgroundReady = false) {
  configure(g);
  overlays.clear();
  if (!backgroundReady) {
    g.Clear(lib.theme ? Color(255, 57, 46, 69) : Color(255, 31, 67, 58));
    if (auto bg = artwork ? artwork->table.get() : nullptr) {
      TextureBrush brush(bg);
      g.FillRectangle(&brush, 0.f, 0.f, W, H);
    }
  }
  hits.clear();
  sprites.clear();
  if (lib.home)
    home(g);
  else
    board(g, animating);
}
void drawSelection(Graphics &g) {
  if (selection < 0)
    return;
  auto it = std::find_if(sprites.begin(), sprites.end(), [](const Sprite &s) {
    return s.p == selection && s.i == selIndex;
  });
  if (it == sprites.end() ||
      std::any_of(overlays.begin(), overlays.end(),
                  [&](const Sprite &s) { return s.c.id == it->c.id; }))
    return;
  auto save = g.Save();
  for (auto front = it + 1; front != sprites.end(); ++front) {
    const auto &a = it->r;
    const auto &b = front->r;
    if (b.x < a.x + a.w && b.x + b.w > a.x && b.y < a.y + a.h &&
        b.y + b.h > a.y)
      g.ExcludeClip(RectF(b.x, b.y, b.w, b.h));
  }
  outline(g, it->r, gold, 3);
  g.Restore(save);
}
RECT screenBounds(Box r) {
  return {LONG(std::floor(r.x * scale)), LONG(std::floor(r.y * scale)),
          LONG(std::ceil((r.x + r.w) * scale)),
          LONG(std::ceil((r.y + r.h) * scale))};
}
void staticSelection(HDC dc) {
  auto it = std::find_if(sprites.begin(), sprites.end(), [](const Sprite &sp) {
    return sp.p == selection && sp.i == selIndex;
  });
  if (it == sprites.end())
    return;
  int saved = SaveDC(dc);
  if (!saved)
    return;
  RECT border = screenBounds(it->r);
  for (auto next = it + 1; next != sprites.end(); ++next) {
    RECT r = screenBounds(next->r), intersection{};
    if (IntersectRect(&intersection, &r, &border))
      ExcludeClipRect(dc, r.left, r.top, r.right, r.bottom);
  }
  SetDCBrushColor(dc, RGB(gold.GetR(), gold.GetG(), gold.GetB()));
  auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
  int thickness = std::max(2, int(std::round(3 * scale)));
  for (int n = 0; n < thickness; ++n) {
    FrameRect(dc, &border, brush);
    InflateRect(&border, -1, -1);
  }
  RestoreDC(dc, saved);
}
void drawFocus(Graphics &g) {
  if (keyboard && focus >= 0 && focus < int(hits.size()))
    outline(g, hits[focus].box, Color(255, 255, 255), 3);
}
void drawSuggestion(Graphics &g, ULONGLONG now) {
  if (!glow || now - glowStart >= glowDuration)
    return;
  const auto m = *glow;
  float phase = float(now - glowStart) / glowDuration;
  float pulse = lib.motion ? std::abs(std::sin(phase * 6.2831853f)) : .85f;
  auto halo = [&](Box r, Color tint) {
    for (int i = 5; i >= 0; --i) {
      float spread = float(i) * (1 + .55f * pulse);
      Pen pen(Color(BYTE((i ? 12 + (5 - i) * 9 : 225) * pulse),
                    tint.GetR(), tint.GetG(), tint.GetB()), 2.5f + spread);
      pen.SetLineJoin(LineJoinRound);
      g.DrawRectangle(&pen, r.x, r.y, r.w, r.h);
    }
  };
  auto src = std::find_if(sprites.rbegin(), sprites.rend(), [&](const Sprite &sp) {
    return sp.p == m.from && (m.from == stock || sp.i == m.index);
  });
  if (src != sprites.rend()) {
    Box r = src->r;
    if (m.from >= table && m.from < cell)
      for (const auto &sp : sprites)
        if (sp.p == m.from && sp.i > m.index)
          r.h = std::max(r.h, sp.r.y + sp.r.h - r.y);
    halo(r, Color(255, 218, 105));
  } else if (m.from == stock) {
    for (const auto &h : hits)
      if (h.pile == stock)
        halo(h.box, Color(255, 218, 105));
  }
  if (m.to != m.from) {
    auto dst = std::find_if(hits.rbegin(), hits.rend(),
                            [&](const Hit &h) { return h.pile == m.to; });
    if (dst != hits.rend())
      halo(dst->box, Color(117, 238, 206));
  }
}
void drawOverlay(Graphics &g, ULONGLONG now, bool fading) {
  configure(g);
  drawSelection(g);
  auto saved = g.Save();
  g.SetClip(RectF(0, 0, W, H - 50), CombineModeIntersect);
  const auto deck = std::find_if(sprites.rbegin(), sprites.rend(),
                                 [](const Sprite &s) { return s.p == stock; });
  size_t order = 0;
  for (auto sp : overlays) {
    Box r = sp.r;
    float width = 1.f;
    bool returning = sp.p == returningPile;
    float t = float(now - animStart) /
              (returning ? motionDuration() : DWORD(moveMs));
    if (dealing || cascade)
      t -= (dealing ? 3.f : 1.f) * float(order++) /
           float(std::max<size_t>(2, overlays.size()) - 1);
    if (dragging && sp.p == pressed && sp.i >= pressIndex) {
      r.x += mx - downX;
      r.y += my - downY;
    } else if (t < 1.f) {
      if (dealing && t < 0)
        continue;
      t = std::max(0.f, t);
      Box from = deck != sprites.rend() ? deck->r
                                       : Box{(W - r.w) / 2, 103, r.w, r.h};
      bool wasUp = false;
      if (auto it = origins.find(sp.c.id); it != origins.end()) {
        from = it->second.r;
        wasUp = it->second.c.up;
      }
      float progress = t * t * (3 - 2 * t);
      if (returning) {
        // A short overshoot, limited to six logical pixels even on long drops.
        float distance = std::hypot(r.x - from.x, r.y - from.y);
        float bounce = std::min(.95f, std::cbrt(40.f / std::max(1.f, distance)));
        progress = 1 + (1 - t) * (1 - t) * ((1 + bounce) * t - 1);
      }
      float lift = 4 * t * (1 - t);
      bool travels = from.x != r.x || from.y != r.y;
      r.x = from.x + (r.x - from.x) * progress;
      r.y = from.y + (r.y - from.y) * progress;
      if (travels && !returning)
        r.y -= lift * r.h * .09f;
      if (wasUp != sp.c.up) {
        width = std::max(.025f, std::abs(std::cos(t * 3.14159265f)));
        if (t < .5f)
          sp.c.up = wasUp;
      }
      if (travels)
        panel(g, {r.x + r.w * (1 - width) / 2 + 3 * lift, r.y + 6 * lift,
                  r.w * width, r.h}, Color(BYTE(65 * lift), 0, 0, 0));
    }
    face(g, sp, r, true, width);
  }
  g.Restore(saved);
  if (!lib.home && lib.motion && lib.victoryEffects && celebration &&
      now - celebration < 900 && won(state())) {
    float phase = float(now - celebration) / 900;
    for (int i = 0; i < 72; ++i) {
      float t = phase - (i % 6) * .025f;
      if (t < 0)
        continue;
      float side = i % 2 ? 1.f : -1.f;
      float x = W * (.5f + side * (.38f - (.2f + (i * 37 % 55) * .01f) * t));
      float y = H * (.85f - (1.3f + (i * 53 % 85) * .01f) * t + 1.65f * t * t);
      float angle = i + 13 * t;
      float dx = 5 * std::cos(angle), dy = 5 * std::sin(angle);
      Color tint = i % 3 == 0 ? gold : i % 3 == 1 ? cream : Color(83, 207, 179);
      Pen ribbon(Color(BYTE(255 * (1 - phase * phase)), tint.GetR(),
                       tint.GetG(), tint.GetB()), 1 + 4 * std::abs(std::cos(2 * angle)));
      g.DrawLine(&ribbon, x - dx, y - dy, x + dx, y + dy);
    }
  }
  drawSuggestion(g, now);
  drawFocus(g);
  if (fading)
    panel(g, {0, 0, W, H},
          Color(BYTE(95 * (1 - float(now - transition) / fadeMs)), 21, 39, 36));
}
void paint(HDC target) {
  location();
  RECT rc{};
  GetClientRect(window, &rc);
  if (!rc.right || !rc.bottom)
    return;
  auto now = GetTickCount64();
  bool animating = !lib.home && lib.motion && animStart &&
                   now - animStart < motionDuration();
  bool fading = lib.motion && now - transition < DWORD(fadeMs);
  bool resized = scene.w != rc.right || scene.h != rc.bottom;
  if (!scene.ensure(rc.right, rc.bottom)) {
    Graphics direct(target);
    drawScene(direct, animating);
    direct.ResetTransform();
    drawOverlay(direct, now, fading);
    sceneDirty = true;
    return;
  }
  if (resized || sceneDirty || animating != sceneAnimating) {
    auto *texture = artwork ? artwork->table.get() : nullptr;
    bool filled = tableTexture.fill(scene.dc, rc, texture, scale,
                                    lib.theme ? Color(255, 57, 46, 69)
                                              : Color(255, 31, 67, 58));
    GdiFlush();
    Graphics g(scene.image.get());
    drawScene(g, animating, filled);
    sceneDirty = false;
    sceneAnimating = animating;
  }
  RECT clip{};
  if (GetClipBox(target, &clip) == ERROR)
    clip = rc;
  if (!IntersectRect(&clip, &clip, &rc))
    return;
  auto copy = [&](HDC dst, HDC src) {
    BitBlt(dst, clip.left, clip.top, clip.right - clip.left,
           clip.bottom - clip.top, src, clip.left, clip.top, SRCCOPY);
  };
  bool celebrating = !lib.home && lib.motion && lib.victoryEffects &&
                     celebration && now - celebration < 900 && won(state());
  if (overlays.empty() && !fading && !celebrating && !glow) {
    copy(target, scene.dc);
    if (selection >= 0)
      staticSelection(target);
    if (keyboard) {
      Graphics g(target);
      configure(g);
      drawFocus(g);
    }
    return;
  }
  if (!frame.ensure(rc.right, rc.bottom)) {
    copy(target, scene.dc);
    Graphics direct(target);
    drawOverlay(direct, now, fading);
    return;
  }
  copy(frame.dc, scene.dc);
  GdiFlush();
  {
    Graphics g(frame.image.get());
    g.SetClip(Rect(clip.left, clip.top, clip.right - clip.left,
                   clip.bottom - clip.top));
    drawOverlay(g, now, fading);
  }
  copy(target, frame.dc);
}
int hitAt(float x, float y) {
  for (int j = int(hits.size()) - 1; j >= 0; --j)
    if (hits[j].box.has(x, y))
      return j;
  return -1;
}
wstring pileName(int p) {
  if (p == stock)
    return L"stock";
  if (p == waste)
    return L"waste";
  if (p >= cell)
    return L"cell " + number(p - cell + 1);
  if (p >= table)
    return L"column " + number(p - table + 1);
  return L"foundation " + number(p - foundation + 1);
}
void startGame(int idx, bool fresh,
               std::optional<std::uint32_t> numberId = {}) {
  SYSTEMTIME now;
  GetLocalTime(&now);
  // Only library selection opens a daily slot. New deal leaves it intact.
  bool daily = lib.daily && !fresh && !numberId;
  int slot = idx + (daily ? 5 : 0);
  auto seed = dailySeed(now.wYear, now.wMonth, now.wDay, Game(idx), lib.level);
  auto &session = lib.slots[slot];
  bool replace = numberId.has_value() || fresh || !session ||
                 session->state.level != lib.level ||
                 (lib.daily && session->state.seed != seed);
  if (replace && session && session->state.moves && !dealFinished(session->state) &&
      MessageBoxW(window, L"Replace the saved deal in this slot?", names[idx],
                  MB_YESNO | MB_ICONQUESTION) != IDYES)
    return;
  if (replace) {
    if (numberId)
      seed = *numberId;
    else if (!daily) {
      seed = std::random_device{}();
      const auto &challenge = lib.slots[idx + 5];
      // At most two seeds are reserved by this game's saved deals.
      for (int i = 0; i < 2; ++i) {
        if ((!session || seed != session->state.seed) &&
            (!challenge || seed != challenge->state.seed))
          break;
        ++seed;
      }
    }
    lib.daily = daily;
    lib.start(slot, deal(Game(idx), lib.level, seed));
    cue(Cue::Deal);
  } else {
    lib.active = slot;
    lib.home = false;
  }
  clearInput();
  finished = dealFinished(state());
  animStart = 0;
  if (replace)
    beginMotion(true);
  note.clear();
  transition = GetTickCount64();
  animate();
  persist();
  refresh();
}
bool moveCard(Move m) {
  if (!legal(state(), m))
    return false;
  beginMotion(false);
  const int previousScore = state().score;
  const int previousWins = lib.wins[lib.active % 5];
  int hidden = 0;
  for (const auto &pile : state().p)
    for (auto c : pile)
      hidden += !c.up;
  updateClock();
  if (!lib.move(m))
    return false;
  finished = dealFinished(state());
  resetIdle();
  if (finished) {
    autoMoves.clear();
    focus = -1;
  }
  cascade = lib.motion &&
            ((state().game == Game::Pyramid && m.from != stock &&
              m.to != foundation && m.from != m.to) ||
             (state().game == Game::Spider &&
              (m.from == stock || state().score - previousScore >= 100)) ||
             (state().game == Game::Klondike && m.from == stock &&
              state().p[waste].size() >= 3 && state().level != 0));
  selection = -1;
  hinted.reset();
  note = L"";
  if (won(state())) {
    cue(Cue::Victory);
    if (lib.motion && lib.victoryEffects)
      celebration = GetTickCount64();
    if (lib.wins[lib.active % 5] > previousWins) {
      auto total = std::accumulate(lib.wins.begin(), lib.wins.end(), 0);
      if (total == 1 || total == 5 || total == 25 || lib.active >= 5)
        cue(Cue::Achievement);
    }
  } else {
    int earned = state().score - previousScore;
    if (earned > 0) {
      wstring action = state().game == Game::Pyramid    ? L"Cards cleared"
                       : state().game == Game::TriPeaks ? L"Peak card cleared"
                       : (m.to >= foundation && m.to < table)
                           ? L"Foundation advanced"
                       : (state().game == Game::Spider && earned >= 100)
                           ? L"Suited run complete"
                           : L"Card revealed";
      note = action + L"   +" + number(earned);
    }
    cue(m.from == stock                        ? Cue::Deal
        : (m.to >= foundation && m.to < table) ? Cue::Foundation
                                               : Cue::Place);
    if (m.from != stock) {
      int after = 0;
      for (const auto &pile : state().p)
        for (auto c : pile)
          after += !c.up;
      if (after < hidden)
        cue(Cue::Flip);
    }
  }
  persist();
  refresh();
  return true;
}
void damageSelection() {
  for (const auto &sprite : sprites) {
    if (sprite.p != selection || sprite.i != selIndex)
      continue;
    const auto &r = sprite.r;
    RECT damage{LONG(std::floor(r.x * scale)) - 4,
                LONG(std::floor(r.y * scale)) - 4,
                LONG(std::ceil((r.x + r.w) * scale)) + 4,
                LONG(std::ceil((r.y + r.h) * scale)) + 4};
    InvalidateRect(window, &damage, FALSE);
    break;
  }
}
void activate(Hit h) {
  if (h.pile < 0)
    return;
  int p = h.pile, i = h.index;
  auto &s = state();
  autoMoves.clear();
  if (p == stock) {
    if (!moveCard({stock, 0, stock}))
      note = s.game == Game::Spider && !s.p[stock].empty()
                 ? L"Fill every empty column before dealing another row."
                 : L"No draws remain. Try a board move or undo.";
    selection = -1;
    refresh();
    return;
  }
  if (selection >= 0 && moveCard({selection, selIndex, p}))
    return;
  if (i < 0 || i >= int(s.p[p].size()) || !s.p[p][i].up) {
    damageSelection();
    selection = -1;
    return;
  }
  if (s.game == Game::TriPeaks && moveCard({p, i, waste}))
    return;
  if (s.game == Game::Pyramid && moveCard({p, i, foundation}))
    return;
  if (p >= foundation && p < table && s.game != Game::Klondike)
    return;
  if ((s.game == Game::Pyramid || s.game == Game::TriPeaks) && p >= table &&
      !exposed(s, p))
    return;
  metrics.selectionStart = metrics.begin();
  damageSelection();
  if (selection == p && selIndex == i)
    selection = -1;
  else {
    selection = p;
    selIndex = i;
  }
  damageSelection();
  UpdateWindow(window);
}
bool consumeRelease = false;
void placeSelection() {
  if (selection < 0)
    return;
  if (auto m = quickPlacement(state(), selection, selIndex)) {
    moveCard(*m);
    return;
  }
  note = L"Choose a destination, or press H for a hint.";
  refresh();
}
#include "studio.hpp"
#include "guide.hpp"
void stats() {
  DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(203), window,
                  recordsProc, reinterpret_cast<LPARAM>(&lib));
}
void studio() {
  Studio data{lib, catalog};
  auto f = lib.faceId, b = lib.backId, t = lib.tableId;
  if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(201), window,
                      studioProc, reinterpret_cast<LPARAM>(&data)) == IDOK) {
    if (f != lib.faceId || b != lib.backId || t != lib.tableId)
      requestArt();
    moveMs = std::clamp(baseMoveMs *
                            (lib.speed == 0   ? 160
                             : lib.speed == 2 ? 55
                                              : 100) /
                            100,
                        40, 1000);
    audio.gain(lib.muted ? 0 : lib.volume);
    cue(Cue::Interface);
    persist();
    refresh();
  }
}
void command(int cmd) {
  PauseBoardClock pause;
  cue(Cue::Interface);
  if (cmd >= 100 && cmd < 105) {
    startGame(cmd - 100, false);
    return;
  }
  if (cmd != Auto)
    autoMoves.clear();
  if (cmd == Home) {
    clearInput();
    finished = false;
    lib.home = true;
    note = L"";
    transition = GetTickCount64();
    animate();
  } else if (cmd == Level) {
    lib.level = (lib.level + 1) % 3;
  } else if (cmd == Daily) {
    lib.daily = !lib.daily;
    note = lib.daily ? L"Today's challenge: win the local daily deal." : L"";
  } else if (cmd == Deck)
    lib.largeDeck = !lib.largeDeck;
  else if (cmd == Theme)
    lib.theme = 1 - lib.theme;
  else if (cmd == Sound)
    lib.sound = !lib.sound;
  else if (cmd == Motion)
    lib.motion = !lib.motion;
  else if (cmd == Stats) {
    stats();
    return;
  } else if (cmd == Help) {
    Guide lesson{lib.home ? 0 : int(state().game), 0};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(204), window,
                    guideProc, reinterpret_cast<LPARAM>(&lesson));
    return;
  } else if (cmd == StudioCmd) {
    studio();
    return;
  } else if (cmd == Settings) {
    if (lib.home) {
      studio();
      return;
    }
    HMENU menu = CreatePopupMenu();
    if (!lib.home) {
      AppendMenuW(menu, MF_STRING, Restart, L"Restart this deal");
      AppendMenuW(menu, MF_STRING, Numbered, L"Numbered deal…");
      AppendMenuW(menu,
                  MF_STRING |
                      (lib.slots[lib.active]->redo.empty() ? MF_GRAYED : 0),
                  Redo, L"Redo     Ctrl+Y");
      if (state().game == Game::Klondike || state().game == Game::FreeCell)
        AppendMenuW(menu, MF_STRING, Foundations, L"Safe foundation moves");
      AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    for (auto item : {std::pair{StudioCmd, L"Table studio…"},
                      std::pair{Fullscreen, L"Fullscreen   F11"},
                      std::pair{Stats, L"Statistics & achievements"},
                      std::pair{Help, L"How to play   F1"}}) {
      bool mark = item.first == Deck         ? lib.largeDeck
                  : item.first == Theme      ? lib.theme
                  : item.first == Sound      ? lib.sound
                  : item.first == Motion     ? lib.motion
                  : item.first == Fullscreen ? full
                                             : false;
      AppendMenuW(menu, MF_STRING | (mark ? MF_CHECKED : 0), item.first,
                  item.second);
    }
    POINT pt{LONG((W - 160) * scale), LONG(60 * scale)};
    ClientToScreen(window, &pt);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x,
                                pt.y, 0, window, nullptr);
    DestroyMenu(menu);
    if (choice)
      command(choice);
    return;
  } else if (cmd == Fullscreen) {
    if (!full) {
      GetWindowRect(window, &normal);
      style = DWORD(GetWindowLongPtrW(window, GWL_STYLE));
      MONITORINFO mi{sizeof(mi)};
      GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi);
      auto r = mi.rcMonitor;
      SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE);
      SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left,
                   r.bottom - r.top, SWP_FRAMECHANGED);
    } else {
      SetWindowLongPtrW(window, GWL_STYLE, style);
      SetWindowPos(window, nullptr, normal.left, normal.top,
                   normal.right - normal.left, normal.bottom - normal.top,
                   SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    full = !full;
  } else if (!lib.home) {
    if (cmd == New) {
      startGame(lib.active % 5, true);
      return;
    }
    if (cmd == Numbered) {
      UINT id = state().seed;
      auto response =
          DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(202),
                          window, seedProc, reinterpret_cast<LPARAM>(&id));
      if (response == IDOK)
        startGame(lib.active % 5, true, id);
      return;
    }
    if (cmd == Restart) {
      if (MessageBoxW(window, L"Restart this deal from the original shuffle?",
                      L"Restart deal", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
      auto idx = lib.active;
      bool credited = lib.slots[idx]->credited;
      auto s = deal(state().game, state().level, state().seed);
      lib.start(idx, std::move(s));
      lib.slots[idx]->credited = credited;
      clearInput();
      beginMotion(true);
      note = L"Deal restarted.";
    }
    if (cmd == Foundations) {
      autoMoves = safeFoundations(state());
      nextAuto = GetTickCount64();
      animate();
      note = autoMoves.empty() ? L"No safe foundation moves."
                               : L"Moving safe cards to foundations…";
    }
    if (cmd == Redo) {
      clearInput();
      beginMotion(false);
      note = lib.forward() ? L"Move restored." : L"No move to redo.";
      cue(Cue::Undo);
    }
    if (cmd == Undo) {
      cue(Cue::Undo);
      clearInput();
      beginMotion(false);
      note = lib.back() ? L"Move undone." : L"No move to undo.";
    }
    if (cmd == Restart || cmd == Redo || cmd == Undo)
      finished = dealFinished(state());
    if (cmd == Hint) {
      cue(Cue::Hint);
      auto opts = rankedOptions(state());
      if (opts.empty())
        note = L"No legal move found.";
      else {
        auto next =
            hinted ? std::find(opts.begin(), opts.end(), *hinted) : opts.end();
        if (next != opts.end())
          ++next;
        size_t index = next == opts.end() ? 0 : size_t(next - opts.begin());
        hinted = opts[index];
        auto m = *hinted;
        note = m.from == stock
                   ? L"Deal from the stock."
                   : L"Move " +
                         wstring(ranks[rank(state().p[m.from][m.index]) - 1]) +
                         suits[suit(state(), state().p[m.from][m.index])] +
                         L" from " + pileName(m.from) + L" to " +
                         pileName(m.to) + L".";
        if (opts.size() > 1)
          note = L"Hint " + number(int(index + 1)) + L"/" +
                 number(int(opts.size())) + L"   " + note;
      }
    }
    if (cmd == Auto) {
      autoMoves = finishPlan(state());
      nextAuto = GetTickCount64();
      animate();
      note = autoMoves.empty() ? L"No finish found within the search limit."
                               : L"Playing the finish…";
    }
  }
  if (cmd != Hint && cmd != Auto && cmd != Fullscreen)
    persist();
  refresh();
}
LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && !dispatchTouch &&
      (static_cast<ULONG_PTR>(GetMessageExtraInfo()) & 0xffffff80) ==
          0xff515780)
    return 0;
  switch (msg) {
  case WM_TOUCH: {
    UINT n = LOWORD(w);
    TOUCHINPUT contacts[32];
    if (n <= 32 && GetTouchInputInfo(reinterpret_cast<HTOUCHINPUT>(l), n,
                                     contacts, sizeof(TOUCHINPUT))) {
      for (UINT i = 0; i < n; ++i) {
        const auto &t = contacts[i];
        bool down = (t.dwFlags & TOUCHEVENTF_DOWN) != 0,
             up = (t.dwFlags & TOUCHEVENTF_UP) != 0;
        if (down && !touchActive) {
          touchId = t.dwID;
          touchActive = true;
        }
        if (!touchActive || t.dwID != touchId)
          continue;
        POINT p{TOUCH_COORD_TO_PIXEL(t.x), TOUCH_COORD_TO_PIXEL(t.y)};
        ScreenToClient(h, &p);
        dispatchTouch = true;
        SendMessageW(h,
                     down ? WM_LBUTTONDOWN
                     : up ? WM_LBUTTONUP
                          : WM_MOUSEMOVE,
                     up ? 0 : MK_LBUTTON, MAKELPARAM(p.x, p.y));
        dispatchTouch = false;
        if (up)
          touchActive = false;
      }
    }
    CloseTouchInputHandle(reinterpret_cast<HTOUCHINPUT>(l));
    return 0;
  }
  case WM_APP + 1:
    if (auto ready = loader.take()) {
      metrics.end(0, metrics.artStart);
      tableTexture.reset();
      artwork = std::move(ready);
      ++artVersion;
      if (metrics.enabled)
        SetPropW(h, L"OrosiSolitaire.ArtGeneration",
                 reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(artVersion)));
      cardArt.clear();
      refresh();
    }
    return 0;
  case WM_CREATE:
    window = h;
    RegisterTouchWindow(h, 0);
    return 0;
  case WM_PRINTCLIENT:
    if (w)
      paint(reinterpret_cast<HDC>(w));
    return 0;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    auto dc = BeginPaint(h, &ps);
    auto start = metrics.begin();
    paint(dc);
    metrics.end((sceneAnimating ||
                 (lib.motion && GetTickCount64() - transition < DWORD(fadeMs)))
                    ? 3
                    : 4,
                start);
    EndPaint(h, &ps);
    if (metrics.selectionStart) {
      metrics.end(5, metrics.selectionStart);
      metrics.selectionStart = 0;
    }
    return 0;
  }
  case WM_SETCURSOR: {
    if (LOWORD(l) != HTCLIENT)
      break;
    POINT cursor{};
    if (!GetCursorPos(&cursor) || !ScreenToClient(h, &cursor))
      break;
    const auto index = hitAt(cursor.x / scale, cursor.y / scale);
    if (index < 0)
      break;
    const auto &item = hits[index];
    if (item.command ||
        (!lib.home && (item.pile == stock ||
                       (item.index >= 0 && item.pile >= 0 &&
                        item.index < int(state().p[item.pile].size()) &&
                        state().p[item.pile][item.index].up)))) {
      SetCursor(LoadCursorW(nullptr, IDC_HAND));
      return TRUE;
    }
    break;
  }
  case WM_ERASEBKGND:
    return 1;
  case WM_ACTIVATE:
    boardActive = LOWORD(w) != WA_INACTIVE;
    updateClock();
    resetIdle();
    break;
  case WM_SIZE:
    boardMinimized = w == SIZE_MINIMIZED;
    updateClock();
    resetIdle();
    refresh();
    return 0;
  case WM_DPICHANGED: {
    auto r = reinterpret_cast<RECT *>(l);
    SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left,
                 r->bottom - r->top, SWP_NOZORDER);
    return 0;
  }
  case WM_GETMINMAXINFO: {
    auto p = reinterpret_cast<MINMAXINFO *>(l);
    p->ptMinTrackSize = {560, 420};
    return 0;
  }
  case WM_TIMER: {
    auto now = GetTickCount64();
    if (w == 2) {
      if (now < idleDue || !canSuggest() || dragging || hinted ||
          !autoMoves.empty() || GetCapture() == h)
        return 0;
      auto moves = rankedOptions(state());
      auto pick = std::find_if(moves.begin(), moves.end(), [](Move m) {
        return selection < 0 || (m.from == selection && m.index == selIndex);
      });
      if (pick != moves.end() && legal(state(), *pick)) {
        glow = *pick;
        glowStart = now;
        animate();
      }
      return 0;
    }
    if (glow && now - glowStart >= glowDuration)
      glow.reset();
    if (!lib.home && !autoMoves.empty() && now >= nextAuto) {
      auto m = autoMoves.front();
      autoMoves.erase(autoMoves.begin());
      if (!moveCard(m))
        autoMoves.clear();
      nextAuto = now + 210;
    }
    if (glow || (lib.motion && (now - animStart < motionDuration() + 35 ||
                       now - transition < DWORD(fadeMs + 35) ||
                       (celebration && now - celebration < 940))))
      InvalidateRect(h, nullptr, FALSE);
    else if (autoMoves.empty()) {
      InvalidateRect(h, nullptr, FALSE);
      KillTimer(h, 1);
    }
    return 0;
  }
  case WM_LBUTTONDBLCLK: {
    int k = hitAt(GET_X_LPARAM(l) / scale, GET_Y_LPARAM(l) / scale);
    if (!lib.home && k >= 0 && selection >= 0 && hits[k].pile == selection &&
        hits[k].index == selIndex && state().game != Game::Pyramid &&
        state().game != Game::TriPeaks) {
      consumeRelease = true;
      SetCapture(h);
      placeSelection();
      return 0;
    }
    [[fallthrough]];
  }
  case WM_LBUTTONDOWN: {
    SetFocus(h);
    resetIdle();
    if (dealing && animStart) {
      animStart = 0;
      dealing = false;
      if (sceneAnimating)
        refresh();
    }
    if (keyboard)
      InvalidateRect(h, nullptr, FALSE);
    keyboard = false;
    mx = downX = GET_X_LPARAM(l) / scale;
    my = downY = GET_Y_LPARAM(l) / scale;
    int k = hitAt(mx, my);
    pressed = -1;
    pressIndex = -1;
    if (k >= 0) {
      if (hits[k].pile >= 0 && hits[k].index >= 0)
        cue(Cue::Pickup);
      focus = k;
      pressed = hits[k].pile;
      pressIndex = hits[k].index;
    }
    SetCapture(h);
    return 0;
  }
  case WM_MOUSEMOVE:
    if (GetCapture() == h && pressed >= 1 && pressIndex >= 0 && !lib.home) {
      float previousX = mx, previousY = my;
      mx = GET_X_LPARAM(l) / scale;
      my = GET_Y_LPARAM(l) / scale;
      if (!dragging && std::abs(mx - downX) + std::abs(my - downY) > 6 &&
          canLift(state(), pressed, pressIndex)) {
        autoMoves.clear();
        dragging = true;
        sceneDirty = true;
      }
      if (dragging) {
        if (sceneDirty || overlays.empty() || sceneAnimating)
          InvalidateRect(h, nullptr, FALSE);
        else {
          const LONG pad = LONG(std::ceil(1.5f * scale)) + 1;
          RECT damage{};
          for (const auto &sp : overlays) {
            RECT r{LONG(std::floor((sp.r.x + std::min(mx, previousX) - downX) *
                                   scale)) -
                       pad,
                   LONG(std::floor((sp.r.y + std::min(my, previousY) - downY) *
                                   scale)) -
                       pad,
                   LONG(std::ceil(
                       (sp.r.x + sp.r.w + std::max(mx, previousX) - downX) *
                       scale)) +
                       pad,
                   LONG(std::ceil(
                       (sp.r.y + sp.r.h + std::max(my, previousY) - downY) *
                       scale)) +
                       pad};
            UnionRect(&damage, &damage, &r);
          }
          InvalidateRect(h, &damage, FALSE);
        }
      }
    }
    return 0;
  case WM_LBUTTONUP: {
    if (consumeRelease) {
      consumeRelease = false;
      ReleaseCapture();
      return 0;
    }
    int k = hitAt(GET_X_LPARAM(l) / scale, GET_Y_LPARAM(l) / scale);
    bool wasDrag = dragging;
    int a = pressed, i = pressIndex;
    ReleaseCapture();
    dragging = false;
    pressed = -1;
    if (wasDrag) {
      int dest = k >= 0 ? hits[k].pile : -1;
      if (dest < 0 || !moveCard({a, i, dest})) {
        if (dest >= 0)
          cue(Cue::Invalid);
        beginMotion(false);
        returningPile = lib.motion ? a : -1;
        refresh();
      }
      for (auto &entry : origins) {
        auto &sp = entry.second;
        if (sp.p == a && sp.i >= i) {
          sp.r.x += GET_X_LPARAM(l) / scale - downX;
          sp.r.y += GET_Y_LPARAM(l) / scale - downY;
        }
      }
      return 0;
    }
    if (k >= 0) {
      auto h1 = hits[k];
      if (h1.command && focus == k) {
        if (h1.command == Daily) {
          bool want = h1.box.x > 100;
          if (want != lib.daily)
            command(Daily);
        } else
          command(h1.command);
      } else if (!h1.command && !lib.home)
        activate(h1);
    }
    return 0;
  }
  case WM_CAPTURECHANGED:
    consumeRelease = false;
    if (dragging)
      refresh();
    dragging = false;
    pressed = -1;
    return 0;
  case WM_KEYDOWN: {
    resetIdle();
    if (finished && w == VK_RETURN && (!keyboard || focus < 0)) {
      command(Home);
      return 0;
    }
    if (!lib.home && w == 'M' && selection >= 0) {
      placeSelection();
      return 0;
    }
    if (w == VK_F11)
      command(Fullscreen);
    else if (w == VK_F1)
      command(Help);
    else if (w == VK_ESCAPE) {
      if (selection >= 0) {
        damageSelection();
        selection = -1;
      } else if (!lib.home)
        command(Home);
    } else if (!lib.home && w == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000))
      command(Undo);
    else if (!lib.home && w == 'Y' && (GetKeyState(VK_CONTROL) & 0x8000))
      command(Redo);
    else if (!lib.home && w == VK_F3)
      command(Numbered);
    else if (!lib.home && w == VK_F4)
      command(Foundations);
    else if (!lib.home && w == 'R' && (GetKeyState(VK_CONTROL) & 0x8000))
      command(Restart);
    else if (w == VK_F2)
      command(StudioCmd);
    else if (!lib.home && w == 'H')
      command(Hint);
    else if (w == VK_TAB || w == VK_LEFT || w == VK_RIGHT || w == VK_DOWN ||
             w == VK_UP) {
      keyboard = true;
      if (!hits.empty()) {
        int n = int(hits.size()),
            d = w == VK_LEFT || w == VK_UP ||
                        (w == VK_TAB && (GetKeyState(VK_SHIFT) & 0x8000))
                    ? -1
                    : 1;
        focus = (std::max(-1, std::min(focus, n - 1)) + d + n) % n;
      }
      InvalidateRect(h, nullptr, FALSE);
    } else if ((w == VK_RETURN || w == VK_SPACE) && focus >= 0 &&
               focus < int(hits.size())) {
      auto item = hits[focus];
      if (item.command == Daily) {
        if ((item.box.x > 100) != lib.daily)
          command(Daily);
      } else if (item.command)
        command(item.command);
      else
        activate(item);
    }
    return 0;
  }
  case WM_CLOSE:
    persist();
    DestroyWindow(h);
    return 0;
  case WM_DESTROY:
    KillTimer(h, 1);
    KillTimer(h, 2);
    PostQuitMessage(0);
    return 0;
  }
  return DefWindowProcW(h, msg, w, l);
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  HANDLE mutex =
      CreateMutexW(nullptr, FALSE, L"Local\\OrosiSolitaireCollection-v1");
  if (!mutex)
    return 1;
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    if (auto other = FindWindowW(L"OrosiSolitaireCollection", nullptr)) {
      ShowWindow(other, SW_RESTORE);
      SetForegroundWindow(other);
    }
    CloseHandle(mutex);
    return 0;
  }
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  GdiplusStartupInput input;
  ULONG_PTR token;
  if (GdiplusStartup(&token, &input, nullptr) != Ok)
    return 1;
  wchar_t exe[32768];
  GetModuleFileNameW(nullptr, exe, 32768);
  assets = fs::path(exe).parent_path() / L"Assets";
  auto ini = (assets / L"animations" / L"movement.ini").wstring();
  moveMs = std::clamp(
      int(GetPrivateProfileIntW(L"motion", L"move_ms", 165, ini.c_str())), 40,
      1000);
  fadeMs = std::clamp(
      int(GetPrivateProfileIntW(L"motion", L"transition_ms", 200, ini.c_str())),
      40, 1000);
  if (!lib.load()) {
    readonly = true;
    note = L"Save unavailable. Existing data preserved.";
  }
  // Restore a saved board only when its game is selected in the library.
  lib.home = true;
  wchar_t flag[2];
  metrics.enabled =
      GetEnvironmentVariableW(L"OROSI_SOLITAIRE_MEASURE", flag, 2) == 1 &&
      flag[0] == L'1' &&
      GetEnvironmentVariableW(L"OROSI_SOLITAIRE_PROFILE", nullptr, 0) > 1 &&
      !readonly;
  QueryPerformanceFrequency(&metrics.hz);
  baseMoveMs = moveMs;
  moveMs = std::clamp(moveMs *
                          (lib.speed == 0   ? 160
                           : lib.speed == 2 ? 55
                                            : 100) /
                          100,
                      40, 1000);
  catalog.scan(assets);
  INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_LISTVIEW_CLASSES};
  InitCommonControlsEx(&cc);
  WNDCLASSW wc{};
  wc.style = CS_DBLCLKS;
  wc.lpfnWndProc = proc;
  wc.hInstance = instance;
  wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.lpszClassName = L"OrosiSolitaireCollection";
  if (!RegisterClassW(&wc))
    return 1;
  window = CreateWindowW(wc.lpszClassName, L"Orosi Solitaire Collection",
                         WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                         1100, 800, nullptr, nullptr, instance, nullptr);
  if (!window)
    return 1;
  loader.init(window);
  requestArt();
  audio.start(assets / L"sounds");
  audio.gain(lib.muted ? 0 : lib.volume);
  ShowWindow(window, show);
  UpdateWindow(window);
  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  metrics.flush(lib.file.parent_path());
  loader.stop();
  tableTexture.reset();
  artwork.reset();
  frame.reset();
  scene.reset();
  cardArt.clear();
  fonts.clear();
  images.clear();
  GdiplusShutdown(token);
  CloseHandle(mutex);
  return 0;
}
