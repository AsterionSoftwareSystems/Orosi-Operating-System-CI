/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     First Aid report window and the Journal (plain-text operation log)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <shlobj.h>

using namespace orostor;

/* %LOCALAPPDATA%\Orosi\Disk Utility\Journal.txt, UTF-8, appended; returns the path or "" */
std::wstring JournalAppend(const std::wstring &title, const std::vector<std::wstring> &body)
{
    WCHAR base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, base)))
        return std::wstring();
    std::wstring dir = std::wstring(base) + L"\\Orosi";
    CreateDirectoryW(dir.c_str(), NULL);
    dir += L"\\Disk Utility";
    CreateDirectoryW(dir.c_str(), NULL);
    std::wstring path = dir + L"\\Journal.txt";

    HANDLE f = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return std::wstring();
    SYSTEMTIME t;
    GetLocalTime(&t);
    WCHAR stamp[64];
    StringCchPrintfW(stamp, ARRAYSIZE(stamp), L"%04u-%02u-%02u %02u:%02u:%02u  ", t.wYear, t.wMonth, t.wDay,
                     t.wHour, t.wMinute, t.wSecond);
    std::wstring text = std::wstring(stamp) + title + L"\r\n";
    for (const std::wstring &l : body)
        text += L"    " + l + L"\r\n";
    text += L"\r\n";
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), NULL, 0, NULL, NULL);
    std::vector<char> utf8(n > 0 ? n : 1);
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), n, NULL, NULL);
    DWORD written;
    WriteFile(f, utf8.data(), (DWORD)n, &written, NULL);
    CloseHandle(f);
    return path;
}

struct FirstAidView
{
    std::wstring Title, Summary, Dirty, Output, Note, Journal;
    HFONT TitleFont = NULL;
};

static INT_PTR CALLBACK FirstAidProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    FirstAidView *v = (FirstAidView *)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            v = (FirstAidView *)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            LOGFONTW lf;
            GetObjectW((HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0), sizeof(lf), &lf);
            lf.lfWeight = FW_BOLD;
            lf.lfHeight = lf.lfHeight * 4 / 3;
            v->TitleFont = CreateFontIndirectW(&lf);
            SendDlgItemMessageW(dlg, IDC_CTITLE, WM_SETFONT, (WPARAM)v->TitleFont, FALSE);
            SetDlgItemTextW(dlg, IDC_CTITLE, v->Title.c_str());
            SetDlgItemTextW(dlg, IDC_CSUB, v->Summary.c_str());
            SetDlgItemTextW(dlg, IDC_CDEVICE, v->Dirty.c_str());
            SetDlgItemTextW(dlg, IDC_VALUE, v->Output.c_str());
            SetDlgItemTextW(dlg, IDC_CLOST, v->Note.c_str());
            SetDlgItemTextW(dlg, IDC_CPROMPT, v->Journal.c_str());
            SetDlgItemTextW(dlg, IDOK, Res(IDS_FA_REPAIR).c_str());
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDOK)
            {
                EndDialog(dlg, LOWORD(wp));
                return TRUE;
            }
            break;
        case WM_DESTROY:
            if (v && v->TitleFont)
                DeleteObject(v->TitleFont);
            break;
    }
    return FALSE;
}

/* Shows the verify report and writes it to the Journal; the report is the checker's own
   words plus what we know for sure, nothing derived */
void ShowFirstAid(HWND owner, const std::wstring &volumeName, HRESULT hr, const VerifyResult &r)
{
    FirstAidView v;     /* not "= {}": the msvc STLport wstring has no value-init path (C2512) */
    v.Title = Fmt(IDS_FA_TITLE, volumeName.c_str());
    if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED))
        v.Summary = Res(IDS_FA_NEEDADMIN);
    else if (FAILED(hr))
        v.Summary = Fmt(IDS_FA_INCOMPLETE, (UINT)hr);
    else if (r.Clean)
        v.Summary = Res(IDS_FA_CLEAN);
    else
        v.Summary = Fmt(IDS_FA_PROBLEMS, (UINT)r.Status);
    if (r.Dirty.Ok())
        v.Dirty = Res(r.Dirty.Value ? IDS_FA_DIRTY : IDS_FA_NOTDIRTY);
    else
        v.Dirty = Fmt(IDS_FA_DIRTYNA, Unavailable(r.Dirty.State, r.Dirty.Contract).c_str());
    for (const std::wstring &l : r.Lines)
        v.Output += l + L"\r\n";
    if (v.Output.empty())
        v.Output = Res(IDS_FA_NOOUTPUT);
    v.Note = Res(IDS_FA_READONLY);
    if (r.TempLetter)
        v.Note += L" " + Res(IDS_FA_TEMPLETTER);
    if (SUCCEEDED(hr) && r.InUse)
        v.Summary += L" " + Res(IDS_FA_INUSE);
    if (SUCCEEDED(hr) && r.SystemVolume)
        v.Summary += L" " + Res(IDS_FA_SYSTEM);

    std::vector<std::wstring> body;
    body.push_back(v.Summary);
    body.push_back(v.Dirty);
    if (!r.FileSystem.empty())
        body.push_back(r.FileSystem);
    for (const std::wstring &l : r.Lines)
        body.push_back(l);
    std::wstring path = JournalAppend(v.Title, body);
    if (!path.empty())
        v.Journal = Fmt(IDS_FA_JOURNAL, path.c_str());

    DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_FIRSTAID), owner, FirstAidProc, (LPARAM)&v);
}
