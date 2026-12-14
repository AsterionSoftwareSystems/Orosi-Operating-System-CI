#pragma once
#include <algorithm>
#include <array>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <gdiplus.h>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace orosi {
namespace fs = std::filesystem;
struct Choice {
  std::string id;
  std::wstring name;
  fs::path path;
};
struct Catalog {
  std::vector<Choice> faces, backs, tables;
  static const Choice &find(const std::vector<Choice> &v,
                            const std::string &id) {
    for (auto &c : v)
      if (c.id == id)
        return c;
    return v.front();
  }
  static bool token(const std::string &s) {
    return !s.empty() && s.size() <= 64 &&
           s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstu"
                               "vwxyz0123456789_-") == s.npos;
  }
  void scan(const fs::path &root) {
    faces = {{"classic", L"Studio", root / "faces"},
             {"large", L"Large print", root / "large"}};
    for (auto k : {"jade", "indigo"}) {
      std::wstring name = k == std::string("jade") ? L"Jade" : L"Indigo";
      backs.push_back({k, name, root / "backs" / (std::string(k) + ".png")});
      tables.push_back(
          {k, name, root / "backgrounds" / (std::string(k) + ".png")});
    }
    tables.push_back(
        {"linen", L"Warm linen", root / "backgrounds" / "linen.png"});
    tables.push_back(
        {"slate", L"Minimal slate", root / "backgrounds" / "slate.png"});
    std::error_code ec;
    for (auto &entry : fs::directory_iterator(root / "packs", ec)) {
      auto pack = entry.path();
      auto id = pack.filename().u8string();
      std::string slug(id.begin(), id.end());
      if (!token(slug) || !entry.is_directory(ec))
        continue;
      auto ini = pack / L"pack.ini";
      if (GetPrivateProfileIntW(L"pack", L"version", 0, ini.c_str()) != 1)
        continue;
      wchar_t name[100];
      GetPrivateProfileStringW(L"pack", L"name", pack.filename().c_str(), name,
                               100, ini.c_str());
      bool complete = true;
      for (int i = 0; i < 52; ++i) {
        char f[12];
        sprintf_s(f, "%02d.png", i);
        if (!fs::is_regular_file(pack / "faces" / f, ec)) {
          complete = false;
          break;
        }
      }
      if (complete)
        faces.push_back({slug + "/faces", name, pack / "faces"});
      auto collect = [&](const char *sub, std::vector<Choice> &choices) {
        for (auto &e : fs::directory_iterator(pack / sub, ec)) {
          auto f = e.path();
          auto stem = f.stem().u8string();
          std::string key(stem.begin(), stem.end());
          if (f.extension() == L".png" && token(key) && e.is_regular_file(ec))
            choices.push_back({slug + "/" + key,
                               std::wstring(name) + L" · " + f.stem().wstring(),
                               f});
        }
      };
      collect("backs", backs);
      collect("tables", tables);
    }
    auto order = [](const Choice &a, const Choice &b) { return a.id < b.id; };
    std::sort(faces.begin() + 2, faces.end(), order);
    std::sort(backs.begin() + 2, backs.end(), order);
    std::sort(tables.begin() + 4, tables.end(), order);
  }
};
struct ArtSet {
  std::string faceStyle, backStyle;
  std::array<std::shared_ptr<Gdiplus::Bitmap>, 53> cards;
  std::unique_ptr<Gdiplus::Bitmap> table;
};
class ArtLoader {
  struct Request {
    fs::path faces, back, table;
    unsigned version{};
  };
  std::mutex mutex;
  std::condition_variable cv;
  Request requested;
  unsigned taken{};
  bool stopping{};
  HWND window{};
  std::thread worker;
  std::unique_ptr<ArtSet> result;
  static std::unique_ptr<Gdiplus::Bitmap> decode(const fs::path &p) {
    Gdiplus::Bitmap src(p.c_str());
    auto w = src.GetWidth(), h = src.GetHeight();
    if (src.GetLastStatus() != Gdiplus::Ok || !w || !h || w > 1024 ||
        h > 1024 || size_t(w) * h > 400000)
      return {};
    return std::unique_ptr<Gdiplus::Bitmap>(
        src.Clone(0, 0, int(w), int(h), PixelFormat32bppPARGB));
  }
  using Bank = std::array<std::shared_ptr<Gdiplus::Bitmap>, 52>;
  // Match the shipped art, not the path. Replaced PNGs keep their own artwork.
  static std::string vectorStyle(const fs::path &path) {
    std::ifstream input(path, std::ios::binary);
    uint32_t hash = 2166136261u;
    char buffer[8192];
    for (int chunk = 0; chunk < 32; ++chunk) {
      input.read(buffer, sizeof(buffer));
      for (std::streamsize i = 0; i < input.gcount(); ++i)
        hash = (hash ^ static_cast<unsigned char>(buffer[i])) * 16777619u;
      if (!input)
        break;
    }
    if (!input.eof())
      return {};
    switch (hash) {
    case 0x884105e8u: return "classic";
    case 0x654494a8u: return "large";
    case 0xcc73d575u: return "orosi_geometrica/faces";
    case 0xd9f174bcu: return "clasica_renovada/faces";
    case 0xf21fc823u: return "indigo";
    case 0xbc6959e4u: return "jade";
    default: return {};
    }
  }
  // The 72x112 RGB decks flatten the rounded corners onto white.
  static void restoreCorners(Gdiplus::Bitmap &card) {
    if (card.GetWidth() != 72 || card.GetHeight() != 112)
      return;
    for (int x : {0, 71})
      for (int y : {0, 111}) {
        card.SetPixel(x, y, Gdiplus::Color(0, 0, 0, 0));
        for (int i = 0; i < 2; ++i) {
          int px = i ? x : (x ? 70 : 1);
          int py = i ? (y ? 110 : 1) : y;
          Gdiplus::Color edge;
          if (card.GetPixel(px, py, &edge) == Gdiplus::Ok && edge.GetA() == 255)
            card.SetPixel(px, py, Gdiplus::Color(96, edge.GetR(), edge.GetG(),
                                                 edge.GetB()));
        }
      }
  }
  void loop() {
    fs::path cachedPath;
    std::string cachedStyle;
    Bank cached;
    for (;;) {
      Request r;
      {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return stopping || requested.version != taken; });
        if (stopping)
          return;
        r = requested;
        taken = r.version;
      }
      auto art = std::make_unique<ArtSet>();
      bool complete = true;
      if (cachedPath == r.faces)
        std::copy(cached.begin(), cached.end(), art->cards.begin());
      else {
        // Optional sheet avoids opening 52 tiny files on cold storage.
        Gdiplus::Bitmap sheet((r.faces / L"atlas.png").c_str());
        UINT w = sheet.GetWidth() / 13, h = sheet.GetHeight() / 4;
        bool hasSheet = sheet.GetLastStatus() == Gdiplus::Ok && w && h &&
                        w <= 1024 && h <= 1024 && sheet.GetWidth() == 13 * w &&
                        sheet.GetHeight() == 4 * h &&
                        size_t(w) * h * 52 <= 8000000;
        size_t pixels = 0;
        for (int i = 0; i < 52; ++i) {
          {
            std::lock_guard lock(mutex);
            if (stopping)
              return;
            if (requested.version != r.version)
              break;
          }
          char f[12];
          sprintf_s(f, "%02d.png", i);
          std::unique_ptr<Gdiplus::Bitmap> image;
          if (hasSheet)
            image.reset(sheet.Clone(int((i % 13) * w), int((i / 13) * h),
                                    int(w), int(h), PixelFormat32bppPARGB));
          if (!image || image->GetLastStatus() != Gdiplus::Ok)
            image = decode(r.faces / f);
          if (image)
            pixels += size_t(image->GetWidth()) * image->GetHeight();
          if (!image || pixels > 8000000) {
            complete = false;
            break;
          }
          restoreCorners(*image);
          art->cards[i] = std::move(image);
        }
        if (complete && art->cards[51]) {
          cachedPath = r.faces;
          cachedStyle = hasSheet ? vectorStyle(r.faces / L"atlas.png") : "";
          std::copy_n(art->cards.begin(), 52, cached.begin());
        }
      }
      if (cachedPath == r.faces)
        art->faceStyle = cachedStyle;
      art->backStyle = vectorStyle(r.back);
      art->cards[52] = decode(r.back);
      if (art->cards[52])
        restoreCorners(*art->cards[52]);
      art->table = decode(r.table);
      std::lock_guard lock(mutex);
      if (!stopping && requested.version == r.version) {
        result = std::move(art);
        PostMessageW(window, WM_APP + 1, 0, 0);
      }
    }
  }

public:
  void init(HWND h) {
    window = h;
    worker = std::thread([this] { loop(); });
  }
  void request(const Choice &f, const Choice &b, const Choice &t) {
    std::lock_guard lock(mutex);
    result.reset();
    requested = {f.path, b.path, t.path, requested.version + 1};
    cv.notify_one();
  }
  std::unique_ptr<ArtSet> take() {
    std::lock_guard lock(mutex);
    return std::move(result);
  }
  void stop() {
    if (worker.joinable()) {
      {
        std::lock_guard lock(mutex);
        stopping = true;
      }
      cv.notify_one();
      worker.join();
    }
    result.reset();
  }
  ~ArtLoader() { stop(); }
};
} // namespace orosi
