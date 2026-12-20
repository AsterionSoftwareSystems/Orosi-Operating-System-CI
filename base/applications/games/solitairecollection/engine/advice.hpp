#pragma once
#include "game.hpp"
#include <algorithm>
#include <optional>
#include <cmath>
namespace orosi {
inline bool safeFoundation(const State &s, Move m) {
  if ((s.game != Game::Klondike && s.game != Game::FreeCell) ||
      m.to < foundation || m.to >= foundation + 4 || !legal(s, m))
    return false;
  auto c = s.p[m.from][m.index];
  int r = rank(c), color = suit(s, c) % 2;
  if (r <= 2)
    return true;
  for (int i = 0; i < 4; ++i)
    if (i != suit(s, c) &&
        int(s.p[foundation + i].size()) < r - (i % 2 == color ? 2 : 1))
      return false;
  return true;
}
// Only infer destinations when the placement preserves a meaningful choice.
inline std::optional<Move> quickPlacement(const State &s, int from, int index) {
  if (s.game == Game::Pyramid || s.game == Game::TriPeaks || from <= stock ||
      from >= piles || (from >= foundation && from < table) || index < 0 ||
      index >= int(s.p[from].size()))
    return {};
  Move promotion{from, index, foundation + suit(s, s.p[from][index])};
  if (safeFoundation(s, promotion))
    return promotion;
  std::optional<Move> result;
  for (int dest = table; dest < table + columns(s.game); ++dest) {
    Move move{from, index, dest};
    if (s.p[dest].empty() || !legal(s, move))
      continue;
    if (result)
      return {};
    result = move;
  }
  return result;
}
inline std::vector<Move> safeFoundations(State s) {
  std::vector<Move> out;
  for (;;) {
    bool found = false;
    for (int p = 1; p < piles && !found; ++p) {
      if (s.p[p].empty() || (p >= foundation && p < table))
        continue;
      auto c = s.p[p].back();
      Move m{p, int(s.p[p].size()) - 1, foundation + suit(s, c)};
      if (safeFoundation(s, m)) {
        apply(s, m);
        out.push_back(m);
        found = true;
      }
    }
    if (!found)
      return out;
  }
}
inline std::vector<Move> rankedOptions(const State &s) {
  auto result = options(s);
  std::vector<std::pair<int, Move>> ranked;
  for (auto m : result) {
    int value = 0;
    if (m.from == stock)
      value = -30;
    else {
      if (m.from >= foundation && m.from < table)
        value -= 90;
      if (safeFoundation(s, m))
        value += 90;
      if (m.from >= table && m.from < cell && m.index > 0 &&
          !s.p[m.from][m.index - 1].up)
        value += 45;
      if (m.from >= cell)
        value += 12;
      if (m.to >= cell)
        value -= 18;
      if (s.game == Game::Spider && m.to >= table && !s.p[m.to].empty() &&
          suit(s, s.p[m.to].back()) == suit(s, s.p[m.from][m.index]))
        value += 30;
      State n = s;
      apply(n, m);
      if (won(n))
        value += 1000;
      value += (n.score - s.score) * 2;
      if (s.game == Game::Pyramid || s.game == Game::TriPeaks) {
        for (int p = table; p < table + 28; ++p)
          if (exposed(n, p)) {
            if (!exposed(s, p))
              value += 10;
            if (n.game == Game::TriPeaks && legal(n, {p, 0, waste}))
              value += 12;
          }
      }
    }
    ranked.emplace_back(value, m);
  }
  std::stable_sort(ranked.begin(), ranked.end(),
                   [](auto &a, auto &b) { return a.first > b.first; });
  for (size_t i = 0; i < result.size(); ++i)
    result[i] = ranked[i].second;
  return result;
}
} // namespace orosi
