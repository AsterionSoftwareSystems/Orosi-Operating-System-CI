#pragma once
#include <array>
#include <cstdint>
#include <iosfwd>
#include <vector>
namespace orosi {
enum class Game { Klondike, Spider, FreeCell, Pyramid, TriPeaks };
constexpr int stock = 0, waste = 1, foundation = 2, table = 10, cell = 38,
              piles = 42;
struct Card {
  int id;
  bool up;
  bool operator==(const Card &) const = default;
};
using Pile = std::vector<Card>;
struct State {
  Game game{};
  int level{}, passes{}, moves{}, score{};
  std::uint32_t seed{};
  std::array<Pile, piles> p;
  bool operator==(const State &) const = default;
};
struct Move {
  int from, index, to;
  bool operator==(const Move &) const = default;
};
int suit(const State &, Card);
inline int rank(Card c) { return c.id % 13 + 1; }
int columns(Game);
int cells(const State &);
bool exposed(const State &, int pile);
State deal(Game, int level, std::uint32_t seed);
bool canLift(const State &, int pile, int index);
bool legal(const State &, Move);
bool apply(State &, Move);
std::vector<Move> options(const State &);
bool won(const State &);
bool write(std::ostream &, const State &);
bool read(std::istream &, State &);
std::uint32_t dailySeed(int year, int month, int day, Game, int level);
} // namespace orosi
