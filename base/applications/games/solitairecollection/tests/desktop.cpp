#include "../app/library.hpp"
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace orosi;
static void check(bool value, const char *why) {
  if (!value)
    throw std::runtime_error(why);
}
struct Child {
  PROCESS_INFORMATION pi{};
  HWND hwnd{};
  ~Child() {
    if (pi.hProcess) {
      if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 4000);
      }
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
    }
  }
  void start(const wchar_t *exe) {
    STARTUPINFOW si{sizeof(si)};
    check(CreateProcessW(exe, nullptr, nullptr, nullptr, FALSE, 0, nullptr,
                         nullptr, &si, &pi),
          "start GUI");
    for (int i = 0; i < 100 && !hwnd; ++i) {
      Sleep(60);
      EnumWindows(
          [](HWND w, LPARAM arg) -> BOOL {
            auto self = reinterpret_cast<Child *>(arg);
            DWORD pid;
            GetWindowThreadProcessId(w, &pid);
            wchar_t cls[96];
            GetClassNameW(w, cls, 96);
            if (self->pi.dwProcessId == pid &&
                !wcscmp(cls, L"OrosiSolitaireCollection")) {
              self->hwnd = w;
              return FALSE;
            }
            return TRUE;
          },
          reinterpret_cast<LPARAM>(this));
    }
    check(hwnd != nullptr, "window");
    SetWindowPos(hwnd, nullptr, 42, 42, 1060, 790, SWP_NOZORDER);
    sync();
  }
  void sync() {
    DWORD_PTR result;
    check(SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 4000,
                              &result) != 0,
          "responsive");
    Sleep(80);
    UpdateWindow(hwnd);
  }
  POINT xy(float x, float y) {
    RECT r;
    GetClientRect(hwnd, &r);
    auto z = std::min(r.right / 880.f, r.bottom / 635.f);
    return {LONG(x * z), LONG(y * z)};
  }
  void click(float x, float y) {
    auto p = xy(x, y);
    auto l = MAKELPARAM(p.x, p.y);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, l);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, l);
    sync();
  }
  void selectGame(int i) {
    RECT r;
    GetClientRect(hwnd, &r);
    auto z = std::min(r.right / 880.f, r.bottom / 635.f);
    float w = r.right / z, h = r.bottom / z;
    int cols = w > 1250 ? 5 : 3;
    float tw = (w - 56 - (cols - 1) * 15) / cols;
    float th = std::clamp((h - 216) / 2, 164.f, 226.f);
    click(50 + (i % cols) * (tw + 15), 169 + (i / cols) * (th + 15));
  }
  bool tap(float x, float y) {
    POINT p = xy(x, y);
    ClientToScreen(hwnd, &p);
    SetForegroundWindow(hwnd);
    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    Sleep(180);
    if (WindowFromPoint(p) != hwnd ||
        !InitializeTouchInjection(1, TOUCH_FEEDBACK_NONE))
      return false;
    POINTER_TOUCH_INFO info{};
    info.pointerInfo.pointerType = PT_TOUCH;
    info.pointerInfo.pointerId = 1;
    info.pointerInfo.ptPixelLocation = p;
    info.touchMask = TOUCH_MASK_CONTACTAREA;
    info.rcContact = {p.x - 2, p.y - 2, p.x + 2, p.y + 2};
    info.pointerInfo.pointerFlags =
        POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
    if (!InjectTouchInput(1, &info))
      return false;
    Sleep(50);
    info.pointerInfo.pointerFlags = POINTER_FLAG_UP;
    check(InjectTouchInput(1, &info) != FALSE, "touch release");
    Sleep(300);
    sync();
    return true;
  }
  void key(UINT k) {
    SendMessageW(hwnd, WM_KEYDOWN, k, 0);
    sync();
  }
  void drag(float x, float y, float destX, float destY) {
    auto a = xy(x, y), b = xy(destX, destY);
    auto from = MAKELPARAM(a.x, a.y), to = MAKELPARAM(b.x, b.y);
    SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, from);
    SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, to);
    SendMessageW(hwnd, WM_LBUTTONUP, 0, to);
    sync();
  }
  void close() {
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    check(WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0, "close");
  }
};
static Library saved() {
  Library data;
  check(data.load(), "read saved profile");
  return data;
}
int wmain(int argc, wchar_t **argv) {
  if (argc != 2)
    return 1;
  auto dir = fs::temp_directory_path() /
             (L"OrosiSolitaireTest-" + std::to_wstring(GetCurrentProcessId()) +
              L"-" + std::to_wstring(GetTickCount64()));
  try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    check(fs::create_directory(dir), "temp profile");
    SetEnvironmentVariableW(L"OROSI_SOLITAIRE_PROFILE", dir.c_str());
    {
      Child c;
      c.start(argv[1]);
      for (int i = 0; i < 5; ++i) {
        c.selectGame(i);
        auto data = saved();
        check(!data.home && data.active == i, "home card");
        c.key('H');
        c.key(VK_F11);
        c.key(VK_F11);
        c.click(56, 36);
        check(saved().home, "return to library");
      }
      if (c.tap(250, 104)) {
        check(saved().daily, "touch selected daily challenges");
        std::cout << "Native Windows touch injection passed.\n";
      } else {
        std::cout << "Touch injection unavailable on this desktop.\n";
        c.click(250, 104);
      }
      c.click(60, 165);
      auto data = saved();
      check(data.active == 5 && data.daily, "daily deal");
      c.click(56, 36);
      c.selectGame(4);
      auto daily = saved();
      check(daily.daily && daily.active == 9, "daily TriPeaks");
      const auto &challenge = daily.slots[9]->state;
      auto previous = daily.slots[4]->state;
      RECT r;
      GetClientRect(c.hwnd, &r);
      float width = r.right / std::min(r.right / 880.f, r.bottom / 635.f);
      for (int i = 0; i < 3; ++i) {
        c.click(width - 158, 36);
        auto current = saved();
        check(!current.daily && current.active == 4 &&
                  current.slots[9]->state == challenge,
              "new deal preserves daily TriPeaks");
        const auto &fresh = current.slots[4]->state;
        check(fresh.p != previous.p && fresh.p != challenge.p && !fresh.moves,
              "new deal changes card order");
        previous = fresh;
      }
      c.close();
    }
    // Final stock card leaves an ace stranded against a three.
    {
      auto data = saved();
      State s{};
      s.game = Game::TriPeaks;
      s.seed = 19;
      s.p[table + 18] = {{0, true}};
      s.p[stock] = {{2, false}};
      for (int i = 1; i < 52; ++i)
        if (i != 2)
          s.p[waste].push_back({i, true});
      data.daily = false;
      data.start(4, s);
      check(data.save(), "prepared TriPeaks");
      {
        Child launch;
        launch.start(argv[1]);
        launch.close();
        auto untouched = saved();
        check(untouched.home && untouched.slots[4]->state == s,
              "launch stays in library without changing the board");
      }
      Child c;
      c.start(argv[1]);
      c.selectGame(4);
      auto resumed = saved();
      check(!resumed.home && resumed.active == 4 && resumed.slots[4]->state == s,
            "resume TriPeaks from library");
      RECT r;
      GetClientRect(c.hwnd, &r);
      float z = std::min(r.right / 880.f, r.bottom / 635.f);
      float w = r.right / z, h = r.bottom / z;
      c.click(w / 2 - 65, h - 120);
      Sleep(350);
      c.sync();
      auto result = saved();
      check(result.slots[4]->state.p[stock].empty() && !result.wins[4] &&
                options(result.slots[4]->state).empty(), "TriPeaks exhausted");
      c.close();
      Child reopened;
      reopened.start(argv[1]);
      reopened.selectGame(4);
      reopened.click(w / 2 - 75, h / 2 + 126);
      check(saved().slots[4]->state == s, "undo from restored loss panel");
      reopened.click(w / 2 - 65, h - 120);
      Sleep(350);
      reopened.sync();
      reopened.click(w / 2 + 145, h / 2 + 126);
      check(saved().home, "main menu after loss");
      reopened.selectGame(4);
      reopened.click(w / 2 + 36, h / 2 + 126);
      auto next = saved();
      const auto &fresh = next.slots[4]->state;
      check(!next.home && fresh.seed != s.seed && !fresh.moves &&
                fresh == deal(Game::TriPeaks, 0, fresh.seed),
            "play again shuffles a new deal");
      reopened.close();
    }
    // Leave one legal move to win, with a full physical deck.
    {
      auto data = saved();
      State s{};
      s.game = Game::Klondike;
      s.seed = 17;
      for (int j = 0; j < 4; ++j)
        for (int i = 0; i < (j == 0 ? 12 : 13); ++i)
          s.p[foundation + j].push_back({j * 13 + i, true});
      s.p[table] = {{12, true}};
      data.daily = false;
      data.start(0, s);
      check(data.save(), "prepared board");
    }
    {
      Child c;
      c.start(argv[1]);
      c.selectGame(0);
      RECT r;
      GetClientRect(c.hwnd, &r);
      float z = std::min(r.right / 880.f, r.bottom / 635.f), w = r.right / z,
            h = r.bottom / z;
      float cw = std::min({95.f, (w - 52) / 8.65f, (h - 170) / 3.5f}),
            step = std::min(cw * 1.18f, (w - 52 - cw) / 7),
            left = (w - 7 * step - cw) / 2;
      c.drag(left + cw / 2, 103 + cw * 1.39f + 45, left + 4 * step + cw / 2,
             130);
      auto data = saved();
      check(won(data.slots[0]->state) && data.wins[0] == 1, "drag and victory");
      // Closing the process without WM_CLOSE verifies the last move was
      // durable.
      check(TerminateProcess(c.pi.hProcess, 0) &&
                WaitForSingleObject(c.pi.hProcess, 4000) == WAIT_OBJECT_0,
            "interruption");
    }
    {
      Child c;
      c.start(argv[1]);
      c.selectGame(0);
      auto data = saved();
      check(!data.home && won(data.slots[0]->state), "recovery from library");
      RECT r;
      GetClientRect(c.hwnd, &r);
      float w = r.right / std::min(r.right / 880.f, r.bottom / 635.f);
      c.click(w - 340, 36);
      check(!won(saved().slots[0]->state), "undo");
      float z = std::min(r.right / 880.f, r.bottom / 635.f);
      float cw =
          std::min({95.f, (w - 52) / 8.65f, (r.bottom / z - 170) / 3.5f});
      float step = std::min(cw * 1.18f, (w - 52 - cw) / 7);
      float x = (w - 7 * step) / 2, y = 103 + cw * 1.39f + 45;
      c.click(x, y);
      auto point = c.xy(x, y);
      auto packed = MAKELPARAM(point.x, point.y);
      SendMessageW(c.hwnd, WM_LBUTTONDBLCLK, MK_LBUTTON, packed);
      SendMessageW(c.hwnd, WM_LBUTTONUP, 0, packed);
      c.sync();
      check(won(saved().slots[0]->state) && saved().wins[0] == 1,
            "quick placement and single win credit");
      c.click(w - 340, 36);
      c.click(w - 246, 36);
      Sleep(420);
      c.sync();
      check(won(saved().slots[0]->state) && saved().wins[0] == 1,
            "finish without duplicate credit");
      c.key(VK_RETURN);
      check(saved().home, "continue after victory");
      c.key(VK_TAB);
      c.key(VK_RETURN);
      check(saved().level == 1, "keyboard activation");
      c.close();
    }
    {
      auto data = saved();
      data.start(2, deal(Game::FreeCell, 0, 314));
      auto first = data.slots[2]->state;
      auto choices = options(first);
      check(choices.size() > 1 && data.move(choices[0]), "first history move");
      auto next = data.slots[2]->state;
      check(data.back() && data.save(), "persist undo");
      data = saved();
      check(data.forward() && data.slots[2]->state == next, "durable redo");
      check(data.back() && data.move(choices[1]) && !data.forward(),
            "branch discards redo");
      check(data.fewest[0] == 1 && data.longest[0] == 1, "win records");
      data.largeDeck = true;
      data.theme = 1;
      check(data.idleHints, "idle hints enabled by default");
      data.idleHints = false;
      check(data.save(), "save for migration");
      std::ifstream in(data.file, std::ios::binary);
      std::string content((std::istreambuf_iterator<char>(in)), {});
      in.close();
      auto records = content.find("RECORDS1");
      check(records != content.npos, "records trailer");
      check(data.records[0][0].wins == 1 && data.records[0][0].fewest == 1,
            "records recovered after restart");
      data.checkpoint(150, true);
      data.checkpoint(9150, false);
      check(data.save(), "save timed slot");
      data = saved();
      check(!data.idleHints, "idle hint opt-out survives restart");
      check(data.slots[2]->elapsedMs == 9000 && data.timedSlot == -1,
            "saved active time excludes closed interval");
      std::ofstream(data.file, std::ios::binary).write(content.data(), records);
      data = saved();
      check(data.idleHints && data.wins[0] == 1 && data.fewest[0] == 1 &&
                data.records[0][0].wins == 0 &&
                data.slots[2]->elapsedMs == -1 &&
                data.slots[2]->undo.size() == 1,
            "EXTRA1 migration preserves existing records and undo");
      auto trailer = content.find("EXTRA1");
      check(trailer != content.npos, "profile trailer");
      std::ofstream(data.file, std::ios::binary).write(content.data(), trailer);
      data = saved();
      check(data.faceId == "large" && data.backId == "indigo" &&
                data.tableId == "indigo",
            "legacy settings");
      check(data.back() && data.slots[2]->state == first, "legacy undo");
    }
    fs::remove(dir / L"library.dat");
    fs::remove(dir);
    std::cout
        << "Five home cards, fullscreen, hints, daily, drag, win, forced "
           "interruption, recovery, undo, finish and keyboard verified.\n";
    return 0;
  } catch (std::exception &e) {
    std::cerr << e.what() << " error " << GetLastError() << " profile "
              << dir.string();
    return 1;
  }
}
