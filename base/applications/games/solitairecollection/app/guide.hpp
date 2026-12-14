#pragma once
#include "guided_table.hpp"

struct Guide {
  int game, page;
};
struct Lesson {
  const wchar_t *title;
  const wchar_t *body;
  int first, second;
};
constexpr Lesson lessons[5][3] = {
    {{L"Build alternating runs",
      L"Place a black five on a red six. You can carry the cards below it when "
      L"they already form a descending, alternating run.",
      4, 18},
     {L"Uncover the tableau",
      L"Move runs to reveal face-down cards. Only a king, alone or leading a "
      L"run, can fill an empty column.",
      12, -1},
     {L"Finish each suit",
      L"Start with an ace, then add the two of that suit. Relaxed draws one "
      L"card. Classic and Expert draw three. Expert permits two redeals.",
      0, 1}},
    {{L"Build downward",
      L"Place a five on any six. Matching the suits keeps the sequence movable "
      L"as one run.",
      4, 5},
     {L"Make a suited run",
      L"A complete king-to-ace run of one suit leaves the table. You need "
      L"eight complete runs to finish.",
      12, 0},
     {L"Prepare for a deal",
      L"Fill every empty column before dealing a row. Relaxed uses one suit, "
      L"Classic two and Expert four.",
      5, 18}},
    {{L"Build alternating runs",
      L"A red six accepts a black five. Keep free cells open to carry longer "
      L"sequences.",
      4, 18},
     {L"Use a free cell",
      L"Park one exposed card in an empty cell. Empty tableau columns also "
      L"increase how many cards you can carry.",
      7, -1},
     {L"Free the aces",
      L"Build each foundation upward in suit. Press F4 to move safe cards. "
      L"Relaxed gives four cells, Classic three and Expert two.",
      13, 14}},
    {{L"Pair to thirteen",
      L"Choose two exposed cards whose ranks add to thirteen. A four and a "
      L"nine make a pair.",
      3, 21},
     {L"Clear kings directly",
      L"A king is worth thirteen on its own. Tap an exposed king to remove it.",
      12, -1},
     {L"Open the next row",
      L"Remove both cards covering a card before using it. You can pair an "
      L"exposed card with the waste. Clear the pyramid to win.",
      10, 14}},
    {{L"Climb either way",
      L"If the waste shows a six, play an exposed five or seven of any suit.",
      5, 17},
     {L"Cross the ace",
      L"An ace connects to a king or a two. Look for a chain before drawing "
      L"from the stock.",
      0, 12},
     {L"Expose the peaks",
      L"Removing both cards below a covered card opens it. Draw only when you "
      L"need a new waste card. Clear all three peaks.",
      6, 7}}};
struct Exercise {
  const wchar_t *question;
  const wchar_t *choices[2];
  int cards[2];
  const wchar_t *retry;
};
constexpr Exercise practice[] = {
    {L"Where can the black five go?",
     {L"Black six", L"Red six"},
     {5, 18},
     L"Match the next rank in the opposite color."},
    {L"Where can the five go?",
     {L"Six", L"Seven"},
     {5, 6},
     L"Build down one rank at a time."},
    {L"Which column accepts the black five?",
     {L"Black six", L"Red six"},
     {5, 18},
     L"A tableau run alternates colors."},
    {L"What pairs with an exposed four?",
     {L"Nine", L"Eight"},
     {21, 20},
     L"Four needs a nine to make thirteen."},
    {L"The waste shows six. What can you play?",
     {L"Nine", L"Five"},
     {8, 17},
     L"Choose one rank above or below six."}};
bool tryPracticeMove(int game, int choice) {
  State sample{};
  sample.game = Game(game);
  int card = practice[game].cards[choice];
  if (sample.game == Game::TriPeaks) {
    sample.p[waste] = {{5, true}};
    sample.p[table + 21] = {{card, true}};
    return apply(sample, {table + 21, 0, waste});
  }
  if (sample.game == Game::Pyramid) {
    sample.p[table + 21] = {{3, true}};
    sample.p[table + 22] = {{card, true}};
    return apply(sample, {table + 21, 0, table + 22});
  }
  sample.p[table] = {{4, true}};
  sample.p[table + 1] = {{card, true}};
  return apply(sample, {table, 0, table + 1});
}
INT_PTR CALLBACK guideProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  auto *data = reinterpret_cast<Guide *>(GetWindowLongPtrW(h, DWLP_USER));
  if (msg == WM_INITDIALOG) {
    data = reinterpret_cast<Guide *>(l);
    SetWindowLongPtrW(h, DWLP_USER, l);
    for (auto name : names)
      SendDlgItemMessageW(h, 330, CB_ADDSTRING, 0,
                          reinterpret_cast<LPARAM>(name));
    SendDlgItemMessageW(h, 330, CB_SETCURSEL, data->game, 0);
  } else if (!data)
    return FALSE;
  else if (msg == WM_COMMAND) {
    int id = LOWORD(w);
    if (id == IDOK || id == IDCANCEL) {
      EndDialog(h, id);
      return TRUE;
    }
    if (id == 339 || id == 340) {
      GuidedTable practiceTable(Game(data->game), id == 340);
      DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(205), h,
                      guidedTableProc,
                      reinterpret_cast<LPARAM>(&practiceTable));
      return TRUE;
    }
    if ((id == 336 || id == 337) && data->page == 0) {
      bool success = tryPracticeMove(data->game, id - 336);
      SetDlgItemTextW(h, 338,
                      success ? L"Legal move. Choose Next to continue."
                              : practice[data->game].retry);
      if (success)
        SetFocus(GetDlgItem(h, 335));
      return TRUE;
    }
    if (id == 330 && HIWORD(w) == CBN_SELCHANGE) {
      data->game = int(SendDlgItemMessageW(h, 330, CB_GETCURSEL, 0, 0));
      data->page = 0;
    } else if (id == 334 && data->page > 0)
      --data->page;
    else if (id == 335 && data->page < 3)
      ++data->page;
    else
      return FALSE;
  } else if (msg == WM_DRAWITEM && w == 332) {
    auto d = reinterpret_cast<DRAWITEMSTRUCT *>(l);
    Graphics g(d->hDC);
    g.Clear(dark);
    float height = float(d->rcItem.bottom), width = float(d->rcItem.right);
    const auto &lesson = lessons[data->game][std::min(data->page, 2)];
    int ids[] = {lesson.first, lesson.second};
    if (data->page == 0 && data->game <= int(Game::FreeCell))
      std::swap(ids[0], ids[1]);
    for (int n = 0; n < 2; ++n) {
      int id = ids[n];
      if (id < 0)
        continue;
      float cw = std::min(width * .48f, height * .52f), ch = cw * 1.39f;
      Box r{width * .10f + n * width * .33f, height * .10f + n * height * .17f,
            cw, ch};
      if (artwork && artwork->cards[id])
        g.DrawImage(artwork->cards[id].get(), RectF(r.x, r.y, r.w, r.h));
      else {
        panel(g, r, cream);
        text(g, wstring(ranks[id % 13]) + suits[id / 13], r, 16, dark, false,
             true, true);
      }
    }
    return TRUE;
  } else
    return FALSE;
  const auto &lesson = lessons[data->game][std::min(data->page, 2)];
  auto title = number(data->page + 1) + L" of 4    " +
               (data->page == 3 ? L"Table controls" : lesson.title);
  SetDlgItemTextW(h, 331, title.c_str());
  SetDlgItemTextW(
      h, 333,
      data->page == 3
          ? L"Click a card and its destination, or drag. In Klondike, FreeCell "
            L"and Spider, double-click or press M on a selection for a quick "
            L"placement. H cycles hints. Ctrl+Z undoes and Ctrl+Y redoes. Tab "
            L"and Enter navigate. F2 opens Table Studio. F3 opens numbered "
            L"deals. Ctrl+R restarts. F11 toggles fullscreen."
          : lesson.body);
  for (int id : {336, 337, 338})
    ShowWindow(GetDlgItem(h, id), data->page == 0 ? SW_SHOW : SW_HIDE);
  SetDlgItemTextW(h, 336, practice[data->game].choices[0]);
  SetDlgItemTextW(h, 337, practice[data->game].choices[1]);
  SetDlgItemTextW(h, 338, practice[data->game].question);
  EnableWindow(GetDlgItem(h, 334), data->page > 0);
  EnableWindow(GetDlgItem(h, 335), data->page < 3);
  InvalidateRect(GetDlgItem(h, 332), nullptr, FALSE);
  return TRUE;
}
