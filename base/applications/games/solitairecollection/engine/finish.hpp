#pragma once
#include "game.hpp"
#include <unordered_set>
#include <chrono>
namespace orosi {
inline bool finishSearch(const State &s, std::vector<Move> &path,
                         std::unordered_set<std::uint64_t> &seen,
                         std::chrono::steady_clock::time_point end) {
  if (won(s))
    return true;
  if (path.size() > 120 || seen.size() >= 1800 ||
      std::chrono::steady_clock::now() > end)
    return false;
  std::uint64_t h = 1469598103934665603ull;
  for (auto &v : s.p) {
    for (auto c : v)
      h = (h ^ (1 + 2 * c.id + c.up)) * 1099511628211ull;
    h = (h ^ 255) * 1099511628211ull;
  }
  h ^= std::uint64_t(s.passes & 3) << 56;
  if (!seen.insert(h).second)
    return false;
  for (auto m : options(s)) {
    if (std::chrono::steady_clock::now() > end)
      break;
    State next = s;
    apply(next, m);
    path.push_back(m);
    if (finishSearch(next, path, seen, end))
      return true;
    path.pop_back();
  }
  return false;
}
inline std::vector<Move> finishPlan(const State &s) {
  std::unordered_set<std::uint64_t> seen;
  std::vector<Move> path;
  finishSearch(s, path, seen,
               std::chrono::steady_clock::now() +
                   std::chrono::milliseconds(110));
  return path;
}
} // namespace orosi
