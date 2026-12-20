#include "theme.hpp"
#include <richedit.h>
#include <shellapi.h>
namespace winver {
namespace {
struct Document {
    HANDLE file = INVALID_HANDLE_VALUE;
    Colors colors;
    bool loaded = false;
    ~Document() {
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }
};
DWORD CALLBACK input(DWORD_PTR cookie, LPBYTE dst, LONG len, LONG *n) {
    DWORD read{};
    BOOL ok = ReadFile(reinterpret_cast<HANDLE>(cookie), dst, len, &read, nullptr);
    *n = LONG(read);
    return ok ? 0 : GetLastError();
}
INT_PTR CALLBACK viewer(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto d = reinterpret_cast<Document *>(GetWindowLongPtrW(h, DWLP_USER));
    if (m == WM_INITDIALOG) {
        d = reinterpret_cast<Document *>(l);
        SetWindowLongPtrW(h, DWLP_USER, l);
        SetWindowTextW(h, text(113).c_str());
        SetDlgItemTextW(h, IDOK, text(101).c_str());
        EDITSTREAM stream{reinterpret_cast<DWORD_PTR>(d->file), 0, input};
        auto edit = GetDlgItem(h, 40);
        SendMessageW(edit, EM_EXLIMITTEXT, 0, 4 * 1024 * 1024);
        SendMessageW(edit, EM_STREAMIN, SF_RTF, reinterpret_cast<LPARAM>(&stream));
        d->loaded = !stream.dwError && GetWindowTextLengthW(edit) > 0;
        if (!d->loaded) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        m = WM_THEMECHANGED;
    }
    if (!d)
        return FALSE;
    if (m == WM_THEMECHANGED || m == WM_SYSCOLORCHANGE || m == WM_SETTINGCHANGE) {
        d->colors.update(h);
        auto edit = GetDlgItem(h, 40);
        SendMessageW(edit, EM_SETBKGNDCOLOR, 0, d->colors.bg);
        CHARFORMAT2W cf{};
        cf.cbSize = sizeof(cf);
        cf.dwMask = CFM_COLOR | CFM_BACKCOLOR;
        cf.crTextColor = d->colors.fg;
        cf.crBackColor = d->colors.bg;
        SendMessageW(edit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
        InvalidateRect(h, nullptr, TRUE);
        return TRUE;
    }
    if (m == WM_CTLCOLORDLG)
        return reinterpret_cast<INT_PTR>(d->colors.brush(reinterpret_cast<HDC>(w), d->colors.bg));
    if (m == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) {
        EndDialog(h, LOWORD(w));
        return TRUE;
    }
    return FALSE;
}
} // namespace
void license(HWND owner, bool orosi) {
    auto path = version::licensePath(orosi);
    bool ok = false;
    if (orosi) {
        auto target = path.empty() ? L"https://www.gnu.org/licenses/gpl-3.0.html" : path.c_str();
        ok = reinterpret_cast<INT_PTR>(
                 ShellExecuteW(owner, L"open", target, nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    } else if (!path.empty()) {
        Document d;
        d.file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
        LARGE_INTEGER n{};
        if (d.file != INVALID_HANDLE_VALUE && GetFileSizeEx(d.file, &n) && n.QuadPart > 0 &&
            n.QuadPart <= 4 * 1024 * 1024) {
            auto rich = LoadLibraryExW(L"msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (rich) {
                DialogBoxParamW(instance, MAKEINTRESOURCEW(11), owner, viewer,
                                reinterpret_cast<LPARAM>(&d));
                ok = d.loaded;
                FreeLibrary(rich);
            }
        }
    }
    if (!ok)
        MessageBoxW(owner, text(114).c_str(), text(100).c_str(), MB_ICONINFORMATION | MB_OK);
}
} // namespace winver
