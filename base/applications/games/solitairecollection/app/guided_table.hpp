#pragma once

// Each lesson owns its board. No Library, slot, clock or save handle is
// involved.
struct GuidedMove {
  int from, to;
  const wchar_t *instruction;
  const wchar_t *reason = L"";
  int cardCount = 1;
};
struct GuidedTable {
  Game game;
  bool strategy;
  State board{};
  std::vector<int> pilesShown;
  std::vector<GuidedMove> moves;
  int step = 0, selected = -1;
  std::wstring feedback;

  GuidedTable(Game variant, bool advanced) : game(variant), strategy(advanced) { reset(); }
  void setupStrategy() {
    auto &p = board.p;
    switch (game) {
    case Game::Klondike:
      pilesShown = {table, table+1, table+2, foundation};
      p[table] = {{6,true}};
      p[table+1] = {{20,true}};
      p[table+2] = {{0,false},{12,true},{24,true}};
      moves = {
        {table,table+1,L"Move the seven onto the red eight.",L"Clearing column 1 creates a landing place for the king."},
        {table+2,table,L"Move the king and queen together into column 1.",L"Only a king can lead into an empty column. Moving the whole run uncovers the hidden card.",2},
        {table+2,foundation,L"Send the exposed ace to its foundation.",L"The ace starts its suit and frees the column for another king."}};
      break;
    case Game::Spider:
      board.level = 1;
      pilesShown = {table,table+1,table+2,table+3};
      p[table] = {{5,true}};
      p[table+1] = {{4,false},{6,true}};
      p[table+2] = {{19,true}};
      p[table+3] = {{7,true}};
      moves = {
        {table,table+1,L"Choose the spade seven for the spade six.",L"Both sevens can take the six. Matching suits lets the pair travel together."},
        {table+1,table+3,L"Move the seven and six together onto the eight.",L"Moving the suited pair uncovers a card while keeping the run intact.",2},
        {table+1,table+3,L"Add the revealed five to the six.",L"Extending the suited run also frees column 2 for rearranging cards."}};
      break;
    case Game::FreeCell:
      pilesShown = {table,table+1,table+2,cell};
      p[table] = {{3,true}};
      p[table+1] = {{17,true}};
      p[table+2] = {{5,true},{21,true}};
      moves = {
        {table,table+1,L"Place the black four on the red five.",L"This empties column 1 while keeping the free cell available."},
        {table+2,table,L"Move the nine to the empty column.",L"Parking the blocker there exposes a black six without occupying a free cell."},
        {table+1,table+2,L"Move the five and four together onto the six.",L"The alternating run stays mobile and leaves column 2 free for the next maneuver.",2}};
      break;
    case Game::Pyramid:
      pilesShown = {table+15,table+21,table+22,table+24,table+25,table+26};
      p[table+15] = {{4,false}};
      p[table+21] = {{3,true}};
      p[table+22] = {{8,true}};
      p[table+24] = {{21,true}};
      p[table+25] = {{7,true}};
      p[table+26] = {{16,true}};
      moves = {
        {table+21,table+22,L"Pair the four at Base 1 with the nine at Base 2.",L"Either nine makes thirteen. These neighbors uncover the same upper card."},
        {table+15,table+25,L"Pair the newly uncovered five with the eight.",L"The exposed five now clears the eight without spending a stock card."},
        {table+24,table+26,L"Pair the remaining nine and four.",L"Saving this second nine kept a partner for the other four and clears the board."}};
      break;
    case Game::TriPeaks:
      pilesShown = {waste,table+18,table+19,table+9,table+22,table+24};
      p[waste] = {{5,true}};
      p[table+18] = {{4,true}};
      p[table+19] = {{3,true}};
      p[table+9] = {{1,false}};
      p[table+22] = {{2,true}};
      p[table+24] = {{6,true}};
      moves = {
        {table+18,waste,L"Play the five on the six instead of the seven.",L"The seven has no follow-up. The five leads to the four and starts opening the upper row."},
        {table+19,waste,L"Continue down to the four.",L"Clearing both neighboring base cards reveals the upper card."},
        {table+22,waste,L"Take the exposed three.",L"The three bridges the gap between the waste four and the newly revealed two."},
        {table+9,waste,L"Play the upper two.",L"Looking ahead extended the chain to four cards without a draw."}};
      break;
    }
  }
  void reset() {
    step = 0;
    selected = -1;
    feedback.clear();
    board = {};
    board.game = game;
    if (strategy) {
      setupStrategy();
      return;
    }
    auto &p = board.p;
    switch (game) {
    case Game::Klondike:
      pilesShown = {table, table + 1, foundation, stock, waste};
      p[table] = {{0, false}, {4, true}};
      p[table + 1] = {{18, true}};
      p[stock] = {{1, false}};
      moves = {
          {table, table + 1,
           L"Move the black five onto the red six to uncover the ace."},
          {table, foundation,
           L"Move the newly exposed ace to the empty foundation."},
          {stock, stock, L"Draw from the stock to turn over the next card."},
          {waste, foundation, L"Place the two of spades on its ace."}};
      break;
    case Game::Spider:
      pilesShown = {table, table + 1, table + 2, foundation};
      for (int id = 12; id >= 3; --id)
        p[table].push_back({id, true});
      p[table + 1] = {{1, false}, {2, true}};
      p[table + 2] = {{0, true}};
      moves = {
          {table + 1, table,
           L"Column 1 already runs from king to four. Add the three from "
           L"column 2."},
          {table + 1, table,
           L"The two is exposed. Add it to the same suited run."},
          {table + 2, table,
           L"Move the ace onto the two. The complete run leaves the table."}};
      break;
    case Game::FreeCell:
      pilesShown = {table, cell, foundation, table + 1, table + 2};
      p[table] = {{0, true}, {4, true}};
      p[table + 1] = {{18, true}};
      p[table + 2] = {{1, true}};
      moves = {
          {table, cell,
           L"Park the five in the empty free cell to reach the ace beneath "
           L"it."},
          {table, foundation, L"Move the ace to its foundation."},
          {cell, table + 1,
           L"Free the cell again by putting the black five on the red six."},
          {table + 2, foundation, L"Move the two of spades onto its ace."}};
      break;
    case Game::Pyramid:
      pilesShown = {table + 15, table + 21, table + 22,
                    table + 25, stock,      waste};
      p[table + 15] = {{12, false}};
      p[table + 21] = {{3, true}};
      p[table + 22] = {{21, true}};
      p[table + 25] = {{6, true}};
      p[stock] = {{18, false}};
      moves = {
          {table + 21, table + 22,
           L"Pair the exposed four and nine. Together they uncover the king."},
          {table + 15, foundation,
           L"A king is thirteen by itself. Select the newly exposed king."},
          {stock, stock,
           L"Draw a card to the waste to find a partner for the seven."},
          {table + 25, waste,
           L"Pair the seven with the six in the waste to clear the pyramid."}};
      break;
    case Game::TriPeaks:
      pilesShown = {waste,     table + 18, table + 19,
                    table + 9, stock,      table + 22};
      p[waste] = {{18, true}};
      p[table + 18] = {{4, true}};
      p[table + 19] = {{3, true}};
      p[table + 9] = {{2, false}};
      p[stock] = {{12, false}};
      p[table + 22] = {{0, true}};
      moves = {
          {table + 18, waste, L"The waste shows six. Select the exposed five."},
          {table + 19, waste, L"Continue the chain by selecting the four."},
          {table + 9, waste, L"The three is now exposed. Play it on the four."},
          {stock, stock,
           L"The ace cannot follow the three. Draw a new waste card."},
          {table + 22, waste,
           L"An ace can follow a king. Select it to clear the peaks."}};
      break;
    }
  }
  bool finished() const { return step == int(moves.size()); }
  bool single() const {
    const auto &m = moves[step];
    return m.from == stock || game == Game::TriPeaks ||
           (game == Game::Pyramid && m.to == foundation);
  }
  bool pair() const { return game == Game::Pyramid && !single(); }
  bool expected(int pile) const {
    if (finished())
      return false;
    const auto &m = moves[step];
    if (selected >= 0)
      return pile == (selected == m.from ? m.to : m.from);
    return pile == m.from || (pair() && pile == m.to);
  }
  void choose(int pile) {
    if (finished())
      return;
    if (selected == pile) {
      selected = -1;
      feedback.clear();
      return;
    }
    if (!expected(pile)) {
      feedback = L"Try the outlined pile. ";
      return;
    }
    const auto m = moves[step];
    if (!single() && selected < 0) {
      selected = pile;
      feedback = L"Now choose the destination. ";
      return;
    }
    int i = m.from == stock ? 0 : int(board.p[m.from].size()) - m.cardCount;
    if (!apply(board, {m.from, i, m.to})) {
      feedback = L"This move is unavailable. Restart the exercise.";
      return;
    }
    ++step;
    selected = -1;
    feedback.clear();
  }
};

std::wstring guidedPileName(const GuidedTable &t, int p) {
  if (p == stock)
    return L"Stock";
  if (p == waste)
    return L"Waste";
  if (p == foundation)
    return t.game == Game::Spider ? L"Completed run" : L"Foundation";
  if (p == cell)
    return L"Free cell";
  if (t.game == Game::Pyramid || t.game == Game::TriPeaks)
    return p == table + 15 || p == table + 9
               ? L"Upper row"
               : L"Base " + number(p - table -
                                   (t.game == Game::Pyramid ? 21 : 18) + 1);
  return L"Column " + number(p - table + 1);
}
void showGuidedTable(HWND h, const GuidedTable &t) {
  auto header = wstring(names[int(t.game)]) + L"   ·   " +
                (t.finished() ? L"Practice complete"
                              : L"Move " + number(t.step + 1) + L" of " +
                                    number(int(t.moves.size())));
  if (t.strategy) header = L"Strategy   ·   " + header;
  SetDlgItemTextW(h, 351, header.c_str());
  SetDlgItemTextW(h, 354, t.strategy ?
      t.moves[t.finished() ? t.moves.size()-1 : t.step].reason : L"");
  SetDlgItemTextW(
      h, 352,
      t.finished()
          ? L"All moves completed. Replay this lesson or return to the guide."
          : (t.feedback + t.moves[t.step].instruction).c_str());
  for (int i = 0; i < 6; ++i) {
    HWND b = GetDlgItem(h, 360 + i);
    if (i >= int(t.pilesShown.size())) {
      ShowWindow(b, SW_HIDE);
      continue;
    }
    int p = t.pilesShown[i];
    const auto &v = t.board.p[p];
    wstring name = guidedPileName(t, p);
    name += L" · ";
    name += v.empty()      ? L"Empty"
            : !v.back().up ? L"Face down"
                           : wstring(ranks[rank(v.back()) - 1]) +
                                 suits[suit(t.board, v.back())];
    if (v.size() > 1)
      name += L" (" + number(int(v.size())) + L")";
    SetWindowTextW(b, name.c_str());
    InvalidateRect(b, nullptr, FALSE);
  }
}
INT_PTR CALLBACK guidedTableProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  auto *t = reinterpret_cast<GuidedTable *>(GetWindowLongPtrW(h, DWLP_USER));
  if (msg == WM_INITDIALOG) {
    t = reinterpret_cast<GuidedTable *>(l);
    SetWindowLongPtrW(h, DWLP_USER, l);
    showGuidedTable(h, *t);
    return TRUE;
  }
  if (!t)
    return FALSE;
  if (msg == WM_COMMAND) {
    int id = LOWORD(w);
    if (id == IDCANCEL || id == IDOK) {
      EndDialog(h, id);
      return TRUE;
    }
    if (id == 353)
      t->reset();
    else if (id >= 360 && id < 360 + int(t->pilesShown.size()) &&
             HIWORD(w) == BN_CLICKED)
      t->choose(t->pilesShown[id - 360]);
    else
      return FALSE;
    showGuidedTable(h, *t);
    return TRUE;
  }
  if (msg == WM_DRAWITEM && w >= 360 && w < 366) {
    int i = int(w) - 360;
    if (i >= int(t->pilesShown.size()))
      return TRUE;
    auto d = reinterpret_cast<DRAWITEMSTRUCT *>(l);
    Graphics g(d->hDC);
    float width = float(d->rcItem.right), height = float(d->rcItem.bottom);
    int p = t->pilesShown[i];
    const auto &v = t->board.p[p];
    g.Clear(dark);
    float ch = height * .68f, cw = ch * .72f;
    Box r{(width - cw) / 2, height * .06f, cw, ch};
    if (!v.empty()) {
      int count = p >= table && p < cell ? std::min(3, int(v.size())) : 1;
      float offset = height * .065f;
      r.h -= offset * (count - 1);
      r.w = r.h * .72f;
      r.x = (width - r.w) / 2;
      for (int j = 0; j < count; ++j) {
        const Card c = v[v.size() - count + j];
        int id = c.up ? suit(t->board, c) * 13 + rank(c) - 1 : 52;
        if (artwork && artwork->cards[id])
          g.DrawImage(artwork->cards[id].get(), RectF(r.x, r.y, r.w, r.h));
        else {
          panel(g, r, cream);
          text(g,
               c.up ? wstring(ranks[rank(c) - 1]) + suits[suit(t->board, c)]
                    : L"◆",
               r, ch * .24f, dark, false, true, true);
        }
        r.y += offset;
      }
    } else
      outline(g, r, muted);
    wchar_t caption[100];
    GetWindowTextW(d->hwndItem, caption, 100);
    text(g, caption, {0, height * .75f, width, height * .24f}, height * .13f,
         cream, false, false, true);
    if (t->expected(p) || t->selected == p)
      outline(g, {2, 2, width - 4, height - 4}, t->selected == p ? cream : gold,
              3);
    if (d->itemState & ODS_FOCUS) {
      RECT focusRect = d->rcItem;
      InflateRect(&focusRect, -6, -6);
      DrawFocusRect(d->hDC, &focusRect);
    }
    return TRUE;
  }
  return FALSE;
}
