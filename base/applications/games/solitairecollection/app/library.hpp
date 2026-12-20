#pragma once
#include "../engine/game.hpp"
#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
namespace fs = std::filesystem;
namespace orosi {
struct Session {
  State state;
  std::vector<State> undo;
  bool credited{};
  std::vector<State> redo;
  int64_t elapsedMs = -1; // Legacy deals have no reliable starting time.
};
struct LevelRecord {
  int starts{}, wins{}, score{}, fewest{}, streak{}, longest{};
  int64_t bestMs = -1;
};
struct Library {
  static constexpr int64_t maxDuration = 3155760000000LL;
  std::array<std::array<LevelRecord, 3>, 5> records{};
  // Only accumulated play time is serialized. Monotonic timestamps are
  // process-local.
  int timedSlot = -1;
  uint64_t lastTick{};
  void checkpoint(uint64_t now, bool playing) {
    if (timedSlot >= 0 && slots[timedSlot] && now >= lastTick) {
      auto &ms = slots[timedSlot]->elapsedMs;
      if (ms >= 0)
        ms += static_cast<int64_t>(
            std::min<uint64_t>(now - lastTick, maxDuration - ms));
    }
    lastTick = now;
    timedSlot = -1;
    if (playing && !home && active >= 0 && slots[active] &&
        !slots[active]->credited && slots[active]->elapsedMs >= 0)
      timedSlot = active;
  }

  std::array<std::optional<Session>, 10> slots;
  std::array<int, 5> played{}, wins{};
  std::array<int, 5> best{};
  int active = -1, level = 0, theme = 0;
  bool largeDeck = false;
  bool sound = true, motion = true, daily = false, home = true;
  std::set<std::uint32_t> dailyWins;
  std::string faceId = "classic", backId = "jade", tableId = "jade";
  bool light = false, interfaceSound = true, muted = false,
       victoryEffects = true, idleHints = true;
  int volume = 70, speed = 1, cardSize = 1;
  std::array<int, 5> streak{}, longest{}, fewest{};
  fs::path file;
  bool load() {
    wchar_t profile[32768];
    DWORD n =
        GetEnvironmentVariableW(L"OROSI_SOLITAIRE_PROFILE", profile, 32768);
    if (n && n < 32768 && fs::path(profile).is_absolute())
      file = fs::path(profile) / L"library.dat";
    else {
      PWSTR directory{};
      if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr,
                                      &directory)))
        return false;
      file = fs::path(directory) / L"Orosi" / L"Solitaire Collection" /
             L"library.dat";
      CoTaskMemFree(directory);
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec)
      return false;
    if (!fs::exists(file, ec))
      return !ec;
    if (fs::file_size(file, ec) > 8 * 1024 * 1024 || ec)
      return false;
    Library tmp;
    tmp.file = file;
    std::ifstream in(file);
    int count;
    std::string tag;
    if (!(in >> tag >> tmp.active >> tmp.level >> tmp.theme >> tmp.sound >>
          tmp.motion >> tmp.daily >> tmp.home) ||
        tag != "COLLECTION1" || tmp.active < -1 || tmp.active >= 10 ||
        tmp.level < 0 || tmp.level > 2 || tmp.theme < 0 || tmp.theme > 1)
      return false;
    for (int g = 0; g < 5; ++g)
      if (!(in >> tmp.played[g] >> tmp.wins[g] >> tmp.best[g]) ||
          tmp.played[g] < 0 || tmp.played[g] > 100000000 || tmp.wins[g] < 0 ||
          tmp.wins[g] > tmp.played[g] || tmp.best[g] < 0)
        return false;
    if (!(in >> count) || count < 0 || count > 100000)
      return false;
    for (int i = 0; i < count; ++i) {
      std::uint32_t seed;
      if (!(in >> seed))
        return false;
      tmp.dailyWins.insert(seed);
    }
    for (int i = 0; i < 10; ++i) {
      bool has;
      if (!(in >> has))
        return false;
      if (!has)
        continue;
      auto &s = tmp.slots[i].emplace();
      int history;
      if (!(in >> s.credited >> history) || history < 0 || history > 48 ||
          !read(in, s.state) || int(s.state.game) != i % 5)
        return false;
      for (int j = 0; j < history; ++j) {
        State prev;
        if (!read(in, prev) || prev.game != s.state.game ||
            prev.seed != s.state.seed)
          return false;
        s.undo.push_back(std::move(prev));
      }
    }
    if (!tmp.home && (tmp.active < 0 || !tmp.slots[tmp.active]))
      return false;
    in >> std::ws;
    if (in.peek() != std::char_traits<char>::eof() && !(in >> tmp.largeDeck))
      return false;
    tmp.faceId = tmp.largeDeck ? "large" : "classic";
    tmp.tableId = tmp.backId = tmp.theme ? "indigo" : "jade";
    in >> std::ws;
    if (in.peek() != std::char_traits<char>::eof()) {
      if (!(in >> tag >> tmp.faceId >> tmp.backId >> tmp.tableId >> tmp.light >>
            tmp.interfaceSound >> tmp.muted >> tmp.victoryEffects >>
            tmp.volume >> tmp.speed >> tmp.cardSize) ||
          tag != "EXTRA1" || tmp.volume < 0 || tmp.volume > 100 ||
          tmp.speed < 0 || tmp.speed > 2 || tmp.cardSize < 0 ||
          tmp.cardSize > 2)
        return false;
      for (int i = 0; i < 5; ++i)
        if (!(in >> tmp.streak[i] >> tmp.longest[i] >> tmp.fewest[i]) ||
            tmp.streak[i] < 0 || tmp.longest[i] < tmp.streak[i] ||
            tmp.fewest[i] < 0)
          return false;
      for (auto &slot : tmp.slots)
        if (slot) {
          int remaining;
          if (!(in >> remaining) || remaining < 0 || remaining > 48 ||
              slot->undo.size() + remaining > 48)
            return false;
          while (remaining--) {
            State next;
            if (!read(in, next) || next.game != slot->state.game ||
                next.seed != slot->state.seed)
              return false;
            slot->redo.push_back(std::move(next));
          }
        }
    }
    in >> std::ws;
    if (in.peek() != std::char_traits<char>::eof()) {
      if (!(in >> tag) || tag != "RECORDS1")
        return false;
      for (auto &game : tmp.records)
        for (auto &r : game) {
          if (!(in >> r.starts >> r.wins >> r.score >> r.fewest >> r.streak >>
                r.longest >> r.bestMs) ||
              r.starts < 0 || r.starts > 100000000 || r.wins < 0 ||
              r.wins > r.starts || r.score < 0 || r.fewest < 0 ||
              r.streak < 0 || r.streak > r.longest || r.longest > r.wins ||
              r.bestMs < -1 || r.bestMs > maxDuration ||
              (!r.wins && r.bestMs != -1))
            return false;
        }
      for (auto &slot : tmp.slots)
        if (slot && (!(in >> slot->elapsedMs) || slot->elapsedMs < -1 ||
                     slot->elapsedMs > maxDuration))
          return false;
      in >> std::ws;
      if (in.peek() != std::char_traits<char>::eof()) {
        if (!(in >> tag >> tmp.idleHints) || tag != "IDLE1")
          return false;
        in >> std::ws;
      }
      if (in.peek() != std::char_traits<char>::eof())
        return false;
    }
    *this = std::move(tmp);
    return true;
  }
  bool save() const {
    if (file.empty())
      return false;
    auto temp = file;
    temp += L".tmp";
    std::ofstream out(temp, std::ios::trunc);
    out << "COLLECTION1 " << active << ' ' << level << ' ' << theme << ' '
        << sound << ' ' << motion << ' ' << daily << ' ' << home << '\n';
    for (int i = 0; i < 5; ++i)
      out << played[i] << ' ' << wins[i] << ' ' << best[i] << '\n';
    out << dailyWins.size() << '\n';
    for (auto seed : dailyWins)
      out << seed << ' ';
    out << '\n';
    for (auto &slot : slots) {
      out << bool(slot) << '\n';
      if (slot) {
        out << slot->credited << ' ' << slot->undo.size() << '\n';
        write(out, slot->state);
        for (auto &prev : slot->undo)
          write(out, prev);
      }
    }
    out << largeDeck << '\n';
    out << "EXTRA1 " << faceId << ' ' << backId << ' ' << tableId << ' '
        << light << ' ' << interfaceSound << ' ' << muted << ' '
        << victoryEffects << ' ' << volume << ' ' << speed << ' ' << cardSize
        << '\n';
    for (int i = 0; i < 5; ++i)
      out << streak[i] << ' ' << longest[i] << ' ' << fewest[i] << '\n';
    for (auto &slot : slots)
      if (slot) {
        out << slot->redo.size() << '\n';
        for (auto &next : slot->redo)
          write(out, next);
      }
    out << "RECORDS1\n";
    for (const auto &game : records)
      for (const auto &r : game)
        out << r.starts << ' ' << r.wins << ' ' << r.score << ' ' << r.fewest
            << ' ' << r.streak << ' ' << r.longest << ' ' << r.bestMs << '\n';
    for (const auto &slot : slots)
      if (slot)
        out << slot->elapsedMs << '\n';
    if (!idleHints)
      out << "IDLE1 0\n";
    out.close();
    if (!out)
      return false;
    // A reader can briefly prevent replacement immediately after a save.
    // Retry only the atomic rename, keeping the existing profile intact.
    for (DWORD delay : {0UL, 10UL, 20UL, 40UL, 80UL}) {
      if (delay)
        Sleep(delay);
      if (MoveFileExW(temp.c_str(), file.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
      DWORD error = GetLastError();
      if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED)
        return false;
    }
    return false;
  }
  void start(int slot, State state) {
    timedSlot = -1;
    if (slots[slot] && slots[slot]->state.moves && !slots[slot]->credited) {
      streak[slot % 5] = 0;
      records[slot % 5][slots[slot]->state.level].streak = 0;
    }
    ++records[slot % 5][state.level].starts;
    slots[slot] = Session{std::move(state)};
    slots[slot]->elapsedMs = 0;
    active = slot;
    home = false;
    ++played[slot % 5];
  }
  bool move(Move m) {
    auto &session = *slots[active];
    if (!legal(session.state, m))
      return false;
    if (session.undo.size() == 48)
      session.undo.erase(session.undo.begin());
    session.undo.push_back(session.state);
    session.redo.clear();
    apply(session.state, m);
    if (won(session.state) && !session.credited) {
      timedSlot = -1;
      session.credited = true;
      int g = active % 5;
      if (active < 5 || dailyWins.insert(session.state.seed).second) {
        auto &r = records[g][session.state.level];
        if (session.elapsedMs < 0)
          ++r.starts; // Classify this legacy deal only when its result is
                      // known.
        ++r.wins;
        ++r.streak;
        r.longest = std::max(r.longest, r.streak);
        r.score = std::max(r.score, session.state.score);
        if (!r.fewest || session.state.moves < r.fewest)
          r.fewest = session.state.moves;
        if (session.elapsedMs > 0 &&
            (r.bestMs < 0 || session.elapsedMs < r.bestMs))
          r.bestMs = session.elapsedMs;
        ++wins[g];
        ++streak[g];
        longest[g] = std::max(longest[g], streak[g]);
        if (!fewest[g] || session.state.moves < fewest[g])
          fewest[g] = session.state.moves;
        best[g] = (std::max)(best[g], session.state.score);
      }
    }
    return true;
  }
  bool forward() {
    auto &s = *slots[active];
    if (s.redo.empty())
      return false;
    s.undo.push_back(std::move(s.state));
    s.state = std::move(s.redo.back());
    s.redo.pop_back();
    return true;
  }
  bool back() {
    auto &session = *slots[active];
    if (session.undo.empty())
      return false;
    session.redo.push_back(std::move(session.state));
    session.state = std::move(session.undo.back());
    session.undo.pop_back();
    return true;
  }
};
} // namespace orosi
