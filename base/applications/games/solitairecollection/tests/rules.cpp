#include "../engine/finish.hpp"
#include "../engine/advice.hpp"
#include "../app/library.hpp"
#include <sstream>
#include <iostream>
#include <stdexcept>
using namespace orosi;
static void check(bool v, const char *msg) {
  if (!v)
    throw std::runtime_error(msg);
}
int main() {
  try {
    for (int g = 0; g < 5; ++g)
      for (int l = 0; l < 3; ++l)
        for (unsigned seed = 0; seed < 12; ++seed) {
          State s = deal(Game(g), l, seed);
          check(s == deal(Game(g), l, seed), "reproducible");
          auto hints = rankedOptions(s);
          check(hints.size() == options(s).size(), "hint count");
          for (auto m : hints)
            check(legal(s, m), "ranked hint illegal");
          State promoted = s;
          for (auto m : safeFoundations(s)) {
            check(g == 0 || g == 2, "wrong game promotion");
            check(safeFoundation(promoted, m) && apply(promoted, m),
                  "unsafe promotion");
          }
          for (int n = 0; n < 30; ++n) {
            std::stringstream data;
            check(write(data, s), "write");
            State restored;
            check(read(data, restored) && s == restored, "round trip");
            auto opts = options(s);
            if (opts.empty())
              break;
            check(apply(s, opts[(seed + n) % opts.size()]), "generated move");
          }
        }
    State assistance{};
    assistance.game = Game::FreeCell;
    assistance.p[table] = {{4, true}};
    assistance.p[table + 1] = {{18, true}};
    check(quickPlacement(assistance, table, 0) == Move{table, 0, table + 1},
          "unique placement");
    assistance.p[table + 2] = {{44, true}};
    check(!quickPlacement(assistance, table, 0), "ambiguous destinations");
    assistance.p[table] = {{0, true}};
    check(quickPlacement(assistance, table, 0) == Move{table, 0, foundation},
          "safe ace");
    check(!quickPlacement(assistance, table, 9), "bad card index");
    State s{};
    s.game = Game::Pyramid;
    s.p[table + 21] = {{5, true}};
    s.p[table + 22] = {{6, true}};
    s.p[table + 15] = {{12, true}};
    check(!exposed(s, table + 15), "pyramid coverage");
    check(!canLift(s, table + 15, 0) && canLift(s, table + 21, 0),
          "only exposed pyramid cards lift");
    check(apply(s, {table + 21, 0, table + 22}), "pair");
    check(apply(s, {table + 15, 0, foundation}) && won(s), "king");
    s = {};
    s.game = Game::TriPeaks;
    s.p[table + 18] = {{12, true}};
    s.p[waste] = {{0, true}};
    check(apply(s, {table + 18, 0, waste}) && won(s), "tri wrap");
    s = {};
    s.game = Game::Spider;
    for (int i = 12; i >= 1; --i)
      s.p[table].push_back({i, true});
    s.p[table + 1] = {{0, true}};
    check(apply(s, {table + 1, 0, table}) && s.p[foundation].size() == 13,
          "spider run");
    s = {};
    s.game = Game::Klondike;
    s.p[table] = {{6, true}, {18, true}};
    s.p[waste] = {{3, true}, {8, true}};
    check(options(s).size() == 1 && canLift(s, table, 0) &&
              canLift(s, waste, 1) && !canLift(s, waste, 0),
          "lift stranded run and waste without a destination");
    auto original = s;
    check(!apply(s, {table, 0, table + 1}) && s == original,
          "rejected drop preserves board");
    s.p[waste].clear();
    s.p[table] = {{12, false}, {0, true}};
    check(!canLift(s, table, 0) && !canLift(s, stock, 0) &&
              !canLift(s, -1, 0) && !canLift(s, table, 2), "invalid pickup");
    check(apply(s, {table, 1, foundation}) && s.p[table][0].up, "flip");
    check(!legal(s, {table, 0, foundation}), "wrong rank");
    s = {};
    s.game = Game::FreeCell;
    s.level = 2;
    s.p[table] = {{3, true}, {15, true}};
    s.p[table + 1] = {{17, true}};
    for (int i = 2; i < 8; ++i)
      s.p[table + i] = {{6, true}};
    s.p[cell] = {{7, true}};
    s.p[cell + 1] = {{8, true}};
    check(canLift(s, table, 0) && !legal(s, {table, 0, table + 1}),
          "freecell capacity limits placement only");
    s.p[cell].clear();
    check(legal(s, {table, 0, table + 1}), "free cell enables run");
    for (auto game : {Game::Klondike, Game::FreeCell, Game::Spider,
                      Game::Pyramid, Game::TriPeaks}) {
      s = {};
      s.game = game;
      if (game == Game::Klondike || game == Game::FreeCell) {
        for (int j = 0; j < 4; ++j)
          for (int i = 0; i < (j == 3 ? 12 : 13); ++i)
            s.p[foundation + j].push_back({j * 13 + i, true});
        s.p[table] = {{51, true}};
      }
      if (game == Game::Spider) {
        for (int j = 0; j < 7; ++j)
          for (int i = 12; i >= 0; --i)
            s.p[foundation + j].push_back({j * 13 + i, true});
        for (int i = 12; i > 0; --i)
          s.p[table].push_back({91 + i, true});
        s.p[table + 1] = {{91, true}};
      }
      if (game == Game::Pyramid)
        s.p[table + 27] = {{12, true}};
      if (game == Game::TriPeaks) {
        s.p[table + 27] = {{1, true}};
        s.p[waste] = {{0, true}};
      }
      Library history;
      for (int level = 0; level < 3; ++level) {
        s.level = level;
        int g = int(game);
        auto plan = finishPlan(s);
        check(!plan.empty(), "record fixture has a legal finish");
        for (int trial : {2000, 3500, 1200}) {
          history.start(g, s);
          history.checkpoint(100, true);
          history.checkpoint(600, false);
          history.checkpoint(60000, true);
          history.checkpoint(60000 + trial - 500, false);
          for (auto m : plan)
            check(history.move(m), "timed finish");
          auto &record = history.records[g][level];
          check(record.bestMs == (trial == 3500 ? 2000 : trial),
                "fastest active play");
          check(record.score == history.slots[g]->state.score &&
                    record.fewest == int(plan.size()),
                "level results");
          check(history.back() && history.forward(), "timed undo and redo");
        }
        check(history.records[g][level].wins == 3 &&
                  history.records[g][level].starts == 3 &&
                  history.records[g][level].longest == 3 &&
                  history.wins[g] == 4 * level + 3,
              "level isolation");
        history.start(g + 5, s);
        history.slots[g + 5]->elapsedMs = -1;
        for (auto m : plan)
          check(history.move(m), "legacy daily win");
        auto wins = history.records[g][level].wins;
        history.start(g + 5, s);
        for (auto m : plan)
          check(history.move(m), "repeat daily win");
        check(history.records[g][level].wins == wins &&
                  history.records[g][level].bestMs == 1200,
              "daily credit and untimed deals");
        s.seed++; // Distinct daily identity for next level.
      }
      auto plan = finishPlan(s);
      check(!plan.empty(), "finish found");
      for (auto m : plan)
        check(apply(s, m), "finish legal");
      check(won(s), "finish won");
    }
    std::istringstream bad("OROSI1 9 0");
    check(!read(bad, s), "malformed");
    std::cout << "Five rule sets, fifteen difficulty profiles, 180 deals, "
                 "recovery, legal moves and all five finish paths passed.\n";
    return 0;
  } catch (std::exception &e) {
    std::cerr << e.what();
    return 1;
  }
}
