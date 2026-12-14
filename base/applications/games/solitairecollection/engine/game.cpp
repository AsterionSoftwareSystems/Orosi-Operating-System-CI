#include "game.hpp"
#include <algorithm>
#include <istream>
#include <ostream>
#include <random>
namespace orosi {
using G = Game;
int suit(const State &s, Card c) {
  int n = c.id / 13 % 4;
  return s.game == G::Spider ? (s.level == 0   ? 0
                                : s.level == 1 ? n % 2
                                               : n)
                             : n;
}
int columns(G g) {
  return g == G::Klondike ? 7 : g == G::Spider ? 10 : g == G::FreeCell ? 8 : 28;
}
int cells(const State &s) { return s.game == G::FreeCell ? 4 - s.level : 0; }
static bool peaks(const State &s) {
  return s.game == G::TriPeaks || s.game == G::Pyramid;
}
static int drawCount(const State &s) {
  return s.game == G::Klondike && s.level > 0 ? 3 : 1;
}
std::uint32_t dailySeed(int y, int m, int d, Game g, int l) {
  std::uint32_t hash = 2166136261u;
  for (auto x : {y, m, d, int(g), l})
    hash = (hash ^ std::uint32_t(x)) * 16777619u;
  return hash;
}
State deal(Game g, int l, std::uint32_t seed) {
  State s{};
  s.game = g;
  s.level = std::clamp(l, 0, 2);
  s.seed = seed;
  auto &deck = s.p[stock];
  for (int i = 0; i < (g == G::Spider ? 104 : 52); ++i)
    deck.push_back({i, false});
  std::mt19937 rng(seed);
  for (unsigned i = unsigned(deck.size()); i > 1; --i) {
    // Rejection sampling keeps daily deals portable across standard libraries.
    std::uint32_t v, threshold = (0u - i) % i;
    do {
      v = rng();
    } while (v < threshold);
    std::swap(deck[i - 1], deck[v % i]);
  }
  auto put = [&](int p, bool up) {
    auto c = deck.back();
    deck.pop_back();
    c.up = up;
    s.p[p].push_back(c);
  };
  if (g == G::Klondike) {
    for (int j = 0; j < 7; ++j)
      for (int i = 0; i <= j; ++i)
        put(table + j, i == j);
  } else if (g == G::FreeCell) {
    for (int i = 0; i < 52; ++i)
      put(table + i % 8, true);
  } else if (g == G::Spider) {
    for (int i = 0; i < 54; ++i)
      put(table + i % 10, i >= 44);
  } else {
    for (int i = 0; i < 28; ++i)
      put(table + i, g == G::Pyramid || i >= (s.level == 0   ? 0
                                              : s.level == 1 ? 9
                                                             : 18));
    if (g == G::TriPeaks)
      put(waste, true);
  }
  return s;
}
bool exposed(const State &s, int p) {
  int i = p - table;
  if (i < 0 || i >= columns(s.game) || s.p[p].empty())
    return false;
  auto clear = [&](int j) { return s.p[table + j].empty(); };
  if (s.game == G::Pyramid) {
    int row = 0, start = 0;
    while (i >= start + row + 1) {
      start += ++row;
    }
    return row == 6 || (clear(i + row + 1) && clear(i + row + 2));
  }
  if (s.game == G::TriPeaks) {
    if (i >= 18)
      return true;
    int child = i < 3   ? 3 + i * 2
                : i < 9 ? 9 + (i - 3) + (i - 3) / 2
                        : 18 + i - 9;
    return clear(child) && clear(child + 1);
  }
  return true;
}
static bool sequence(const State &s, int p, int i) {
  auto &v = s.p[p];
  for (int j = i + 1; j < int(v.size()); ++j) {
    if (!v[j].up || rank(v[j - 1]) != rank(v[j]) + 1)
      return false;
    int a = suit(s, v[j - 1]), b = suit(s, v[j]);
    if (s.game == G::Spider ? a != b : (a % 2 == b % 2))
      return false;
  }
  return true;
}
static bool canDraw(const State &s) {
  if (s.game == G::Spider) {
    for (int i = 0; i < 10; ++i)
      if (s.p[table + i].empty())
        return false;
    return s.p[stock].size() >= 10;
  }
  if (!s.p[stock].empty())
    return true;
  if (s.p[waste].empty())
    return false;
  if (s.game == G::Klondike)
    return s.level < 2 || s.passes < 2;
  return s.game == G::Pyramid && s.passes < 2 - s.level;
}
bool canLift(const State &s, int a, int i) {
  if (a <= stock || a >= piles || i < 0 || i >= int(s.p[a].size()) ||
      !s.p[a][i].up)
    return false;
  const bool last = i + 1 == int(s.p[a].size());
  if (a >= table && a < table + columns(s.game))
    return peaks(s) ? last && exposed(s, a) : sequence(s, a, i);
  if (!last)
    return false;
  if (a == waste)
    return s.game == G::Klondike || s.game == G::Pyramid;
  if (a >= foundation && a < foundation + 4)
    return s.game == G::Klondike;
  return a >= cell && a < cell + cells(s);
}
bool legal(const State &s, Move m) {
  int a = m.from, b = m.to, i = m.index;
  if (a == stock)
    return b == stock && i == 0 && canDraw(s);
  if (b < 0 || b >= piles || !canLift(s, a, i))
    return false;
  auto &v = s.p[a];
  Card c = v[i];
  bool last = i + 1 == int(v.size());
  if (peaks(s)) {
    if (s.game == G::TriPeaks) {
      if (b != waste || s.p[waste].empty())
        return false;
      int diff = std::abs(rank(c) - rank(s.p[waste].back()));
      return diff == 1 || diff == 12;
    }
    if (b == foundation || a == b)
      return rank(c) == 13;
    return (b == waste || exposed(s, b)) && !s.p[b].empty() &&
           rank(c) + rank(s.p[b].back()) == 13;
  }
  if (a == b)
    return false;
  auto &dst = s.p[b];
  if (b >= foundation && b < foundation + 4)
    return s.game != G::Spider && last && b == foundation + suit(s, c) &&
           rank(c) == int(dst.size()) + 1;
  if (b >= cell && b < cell + cells(s))
    return last && dst.empty();
  if (b < table || b >= table + columns(s.game))
    return false;
  if (s.game == G::FreeCell) {
    int capacity = 1;
    for (int j = 0; j < cells(s); ++j)
      capacity += s.p[cell + j].empty();
    for (int j = table; j < table + 8; ++j)
      if (j != b && s.p[j].empty())
        capacity *= 2;
    if (int(v.size()) - i > capacity)
      return false;
  }
  if (dst.empty())
    return s.game != G::Klondike || rank(c) == 13;
  return rank(dst.back()) == rank(c) + 1 &&
         (s.game == G::Spider || suit(s, c) % 2 != suit(s, dst.back()) % 2);
}
static void transfer(State &s, int a, int b, bool up = true) {
  auto c = s.p[a].back();
  s.p[a].pop_back();
  c.up = up;
  s.p[b].push_back(c);
}
bool apply(State &s, Move m) {
  if (!legal(s, m))
    return false;
  int a = m.from, b = m.to;
  if (a == stock) {
    if (s.game == G::Spider) {
      for (int j = 0; j < 10; ++j)
        transfer(s, stock, table + j);
    } else if (s.p[stock].empty()) {
      while (!s.p[waste].empty())
        transfer(s, waste, stock, false);
      ++s.passes;
    } else
      for (int j = 0; j < drawCount(s) && !s.p[stock].empty(); ++j)
        transfer(s, stock, waste);
  } else if (s.game == G::Pyramid) {
    transfer(s, a, foundation);
    if (a != b && b != foundation)
      transfer(s, b, foundation);
    s.score += 10;
  } else {
    auto &v = s.p[a];
    s.p[b].insert(s.p[b].end(), v.begin() + m.index, v.end());
    v.erase(v.begin() + m.index, v.end());
    if (a >= foundation && a < table)
      s.score = std::max(0, s.score - 10);
    if ((b >= foundation && b < table) || s.game == G::TriPeaks)
      s.score += 10;
  }
  for (int j = table; j < table + columns(s.game); ++j) {
    auto &v = s.p[j];
    if (v.empty())
      continue;
    if (exposed(s, j) && !v.back().up) {
      v.back().up = true;
      s.score += 5;
    }
    if (s.game != G::Spider || v.size() < 13)
      continue;
    int i = int(v.size()) - 13;
    if (v[i].up && rank(v[i]) == 13 && sequence(s, j, i)) {
      int f = foundation;
      while (f < table && !s.p[f].empty())
        ++f;
      if (f < table) {
        s.p[f].assign(v.begin() + i, v.end());
        v.erase(v.begin() + i, v.end());
        s.score += 100;
        if (!v.empty())
          v.back().up = true;
      }
    }
  }
  ++s.moves;
  return true;
}
bool won(const State &s) {
  if (peaks(s)) {
    for (int i = 0; i < 28; ++i)
      if (!s.p[table + i].empty())
        return false;
    return true;
  }
  int n = 0;
  for (int i = foundation; i < table; ++i)
    n += int(s.p[i].size());
  return n == (s.game == G::Spider ? 104 : 52);
}
std::vector<Move> options(const State &s) {
  std::vector<Move> out;
  for (int a = 1; a < piles; ++a)
    for (int i = 0; i < int(s.p[a].size()); ++i)
      for (int b = 1; b < piles; ++b) {
        if (!legal(s, {a, i, b}))
          continue;
        if (s.game == G::Pyramid && a == b)
          continue;
        if (!peaks(s) && b >= table && b < cell && s.p[b].empty() &&
            a >= table && a < cell && i == 0)
          continue;
        out.push_back({a, i, b});
      }
  std::stable_sort(out.begin(), out.end(), [&](Move x, Move y) {
    auto priority = [&](Move m) {
      if (m.from >= foundation && m.from < table)
        return 0;
      if (m.to < table)
        return 4;
      if (m.index > 0 && !s.p[m.from][m.index - 1].up)
        return 3;
      return m.to < cell ? 2 : 1;
    };
    return priority(x) > priority(y);
  });
  if (canDraw(s))
    out.push_back({stock, 0, stock});
  return out;
}
bool write(std::ostream &o, const State &s) {
  o << "OROSI1 " << int(s.game) << ' ' << s.level << ' ' << s.seed << ' '
    << s.moves << ' ' << s.score << ' ' << s.passes << '\n';
  for (auto &v : s.p) {
    o << v.size();
    for (auto c : v)
      o << ' ' << 2 * c.id + int(c.up);
    o << '\n';
  }
  return bool(o);
}
bool read(std::istream &in, State &dest) {
  State s{};
  std::string tag;
  int g;
  if (!(in >> tag >> g >> s.level >> s.seed >> s.moves >> s.score >>
        s.passes) ||
      tag != "OROSI1" || g < 0 || g > 4 || s.level < 0 || s.level > 2 ||
      s.moves < 0 || s.moves > 10000000 || s.score < 0 || s.score > 10000000 ||
      s.passes < 0 || s.passes > s.moves)
    return false;
  s.game = G(g);
  bool used[104]{};
  int count = 0, max = g == 1 ? 104 : 52;
  for (int j = 0; j < piles; ++j) {
    int n;
    if (!(in >> n) || n < 0 || n > max - count)
      return false;
    if (n && ((j >= cell && j >= cell + cells(s)) ||
              (j >= table && j < cell && j >= table + columns(s.game))))
      return false;
    if ((j >= cell || (peaks(s) && j >= table)) && n > 1)
      return false;
    for (int k = 0; k < n; ++k) {
      int x;
      if (!(in >> x) || x < 0 || x >= 2 * max || used[x / 2])
        return false;
      used[x / 2] = true;
      s.p[j].push_back({x / 2, bool(x % 2)});
    }
    count += n;
  }
  if (count != max)
    return false;
  dest = std::move(s);
  return true;
}
} // namespace orosi
