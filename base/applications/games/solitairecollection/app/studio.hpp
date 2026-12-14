#pragma once
#include <commctrl.h>
#include <limits>
namespace {
struct Studio {
  Library &profile;
  Catalog &catalog;
};
INT_PTR CALLBACK studioProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  auto *ctx = reinterpret_cast<Studio *>(GetWindowLongPtrW(h, DWLP_USER));
  auto box = [&](int id) { return GetDlgItem(h, id); };
  auto selectedItem = [&](int id) {
    return int(SendMessageW(box(id), CB_GETCURSEL, 0, 0));
  };
  if (msg == WM_INITDIALOG) {
    ctx = reinterpret_cast<Studio *>(l);
    SetWindowLongPtrW(h, DWLP_USER, l);
    auto &p = ctx->profile;
    auto fill = [&](int id, const auto &values, const auto &current) {
      int i = 0, sel = 0;
      for (auto &v : values) {
        SendMessageW(box(id), CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(v.name.c_str()));
        if (v.id == current)
          sel = i;
        ++i;
      }
      SendMessageW(box(id), CB_SETCURSEL, sel, 0);
    };
    fill(301, ctx->catalog.faces, p.faceId);
    fill(302, ctx->catalog.backs, p.backId);
    fill(303, ctx->catalog.tables, p.tableId);
    auto labels = [&](int id, std::initializer_list<const wchar_t *> list,
                      int i) {
      for (auto str : list)
        SendMessageW(box(id), CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(str));
      SendMessageW(box(id), CB_SETCURSEL, i, 0);
    };
    labels(305, {L"Dark", L"Light"}, p.light);
    labels(306, {L"Compact", L"Standard", L"Large"}, p.cardSize);
    labels(307, {L"Slow", L"Normal", L"Fast"}, p.speed);
    labels(313,
           {L"0%", L"10%", L"20%", L"30%", L"40%", L"50%", L"60%", L"70%",
            L"80%", L"90%", L"100%"},
           p.volume / 10);
    CheckDlgButton(h, 308, !p.motion);
    CheckDlgButton(h, 309, p.victoryEffects);
    CheckDlgButton(h, 310, p.muted);
    CheckDlgButton(h, 311, p.sound);
    CheckDlgButton(h, 312, p.interfaceSound);
    CheckDlgButton(h, 314, p.idleHints);
    return TRUE;
  }
  if (!ctx)
    return FALSE;
  if (msg == WM_DRAWITEM && w == 304) {
    auto d = reinterpret_cast<DRAWITEMSTRUCT *>(l);
    Graphics g(d->hDC);
    float width = float(d->rcItem.right), height = float(d->rcItem.bottom);
    auto &cat = ctx->catalog;
    int f = selectedItem(301), b = selectedItem(302), t = selectedItem(303);
    if (f < 0 || b < 0 || t < 0)
      return TRUE;
    Image bg(cat.tables[t].path.c_str());
    if (bg.GetLastStatus() == Ok) {
      TextureBrush brush(&bg);
      g.FillRectangle(&brush, 0.f, 0.f, width, height);
    } else
      g.Clear(Color(255, 55, 65, 57));
    float ch = height - 8, cw = ch * .72f;
    auto card = [&](fs::path path, float x) {
      Image im(path.c_str());
      g.DrawImage(&im, RectF(x, 4, cw, ch));
    };
    card(cat.faces[f].path / "00.png", width * .5f - cw * 1.7f);
    card(cat.faces[f].path / "24.png", width * .5f - cw * .6f);
    card(cat.backs[b].path, width * .5f + cw * .65f);
    return TRUE;
  }
  if (msg == WM_COMMAND) {
    int id = LOWORD(w);
    if (HIWORD(w) == CBN_SELCHANGE && id >= 301 && id <= 303) {
      InvalidateRect(box(304), nullptr, FALSE);
      return TRUE;
    }
    if (id == IDOK) {
      auto &p = ctx->profile;
      auto &c = ctx->catalog;
      p.faceId = c.faces[selectedItem(301)].id;
      p.backId = c.backs[selectedItem(302)].id;
      p.tableId = c.tables[selectedItem(303)].id;
      p.light = selectedItem(305) != 0;
      p.cardSize = selectedItem(306);
      p.speed = selectedItem(307);
      p.volume = 10 * selectedItem(313);
      p.motion = !IsDlgButtonChecked(h, 308);
      p.victoryEffects = !!IsDlgButtonChecked(h, 309);
      p.muted = !!IsDlgButtonChecked(h, 310);
      p.sound = !!IsDlgButtonChecked(h, 311);
      p.interfaceSound = !!IsDlgButtonChecked(h, 312);
      p.idleHints = !!IsDlgButtonChecked(h, 314);
    }
    if (id == IDOK || id == IDCANCEL) {
      EndDialog(h, id);
      return TRUE;
    }
  }
  return FALSE;
}
INT_PTR CALLBACK seedProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_INITDIALOG) {
    SetWindowLongPtrW(h, DWLP_USER, l);
    SetDlgItemInt(h, 320, *reinterpret_cast<UINT *>(l), FALSE);
    SendDlgItemMessageW(h, 320, EM_SETLIMITTEXT, 10, 0);
    return TRUE;
  }
  if (m == WM_COMMAND && LOWORD(w) == IDOK) {
    wchar_t buf[12];
    GetDlgItemTextW(h, 320, buf, 12);
    wchar_t *end;
    auto value = wcstoull(buf, &end, 10);
    if (!*buf || *end || value > UINT32_MAX) {
      MessageBeep(MB_ICONWARNING);
      return TRUE;
    }
    *reinterpret_cast<UINT *>(GetWindowLongPtrW(h, DWLP_USER)) = UINT(value);
    EndDialog(h, IDOK);
    return TRUE;
  }
  if (m == WM_COMMAND && LOWORD(w) == IDCANCEL) {
    EndDialog(h, IDCANCEL);
    return TRUE;
  }
  return FALSE;
}
INT_PTR CALLBACK recordsProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
  if (msg == WM_INITDIALOG) {
    SetWindowLongPtrW(h, DWLP_USER, l);
    SendDlgItemMessageW(h, 323, CB_ADDSTRING, 0,
                        reinterpret_cast<LPARAM>(L"All difficulties"));
    for (auto name : levels)
      SendDlgItemMessageW(h, 323, CB_ADDSTRING, 0,
                          reinterpret_cast<LPARAM>(name));
    SendDlgItemMessageW(h, 323, CB_SETCURSEL, 0, 0);
    auto list = GetDlgItem(h, 321);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT |
                                                LVS_EX_DOUBLEBUFFER);
    const wchar_t *heads[] = {L"Game",        L"Started",      L"Wins",
                              L"Best score",  L"Fewest moves", L"Streak",
                              L"Best streak", L"Best time"};
    RECT rc;
    GetClientRect(list, &rc);
    int widths[] = {15, 10, 8, 12, 14, 9, 13, 19};
    for (int j = 0; j < 8; ++j) {
      LVCOLUMNW c{};
      c.mask = LVCF_TEXT | LVCF_WIDTH;
      c.pszText = const_cast<wchar_t *>(heads[j]);
      c.cx = (rc.right - 5) * widths[j] / 100;
      ListView_InsertColumn(list, j, &c);
    }
  }
  if (msg == WM_INITDIALOG ||
      (msg == WM_COMMAND && LOWORD(w) == 323 && HIWORD(w) == CBN_SELCHANGE)) {
    auto &p = *reinterpret_cast<Library *>(GetWindowLongPtrW(h, DWLP_USER));
    HWND list = GetDlgItem(h, 321);
    int level = int(SendDlgItemMessageW(h, 323, CB_GETCURSEL, 0, 0)) - 1;
    if (level < -1 || level > 2)
      return FALSE;
    ListView_DeleteAllItems(list);
    for (int i = 0; i < 5; ++i) {
      LVITEMW item{};
      item.mask = LVIF_TEXT;
      item.iItem = i;
      item.pszText = const_cast<wchar_t *>(names[i]);
      ListView_InsertItem(list, &item);
      LevelRecord r;
      if (level >= 0)
        r = p.records[i][level];
      else {
        r = {p.played[i], p.wins[i],    p.best[i], p.fewest[i],
             p.streak[i], p.longest[i], -1};
        for (const auto &entry : p.records[i])
          if (entry.bestMs >= 0 && (r.bestMs < 0 || entry.bestMs < r.bestMs))
            r.bestMs = entry.bestMs;
      }
      int counts[] = {r.starts, r.wins, r.score, r.fewest, r.streak, r.longest};
      for (int j = 0; j < 6; ++j) {
        auto value = (j == 2 && !r.wins) || (j == 3 && !r.fewest)
                         ? std::wstring(L"—")
                         : std::to_wstring(counts[j]);
        ListView_SetItemText(list, i, j + 1, value.data());
      }
      std::wstring duration = L"—";
      if (r.bestMs >= 0) {
        wchar_t buffer[40];
        swprintf_s(buffer, L"%lld:%02lld:%02lld.%03lld",
                   static_cast<long long>(r.bestMs / 3600000),
                   static_cast<long long>(r.bestMs / 60000 % 60),
                   static_cast<long long>(r.bestMs / 1000 % 60),
                   static_cast<long long>(r.bestMs % 1000));
        duration = buffer;
      }
      ListView_SetItemText(list, i, 7, duration.data());
    }
    auto total = std::accumulate(p.wins.begin(), p.wins.end(), 0);
    auto label = L"Victories: " + std::to_wstring(total) + L"    Daily wins: " +
                 std::to_wstring(p.dailyWins.size()) + L"    Next milestone: " +
                 (total < 1    ? L"first win"
                  : total < 5  ? L"five wins"
                  : total < 25 ? L"25 wins"
                               : L"Master achieved");
    SetDlgItemTextW(h, 322,
                    level < 0 ? label.c_str()
                              : L"Best time counts active play on a winning "
                                L"deal. Earlier results without a recorded "
                                L"difficulty remain in All difficulties.");
    return TRUE;
  }
  if (msg == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) {
    EndDialog(h, IDOK);
    return TRUE;
  }
  return FALSE;
}
} // namespace
