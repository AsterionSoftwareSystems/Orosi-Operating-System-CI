/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Destructive-change confirmation window and the change dialogs
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <shlobj.h>

using namespace orostor;

struct ConfirmState
{
    const ChangeRequest *Request;
    const Proposal *Proposal;
    bool Typed;         /* the disk name must be typed (delete, format) */
    HFONT Title;
};

static void DrawMap(const DRAWITEMSTRUCT *di, const ConfirmState *st)
{
    const Theme &t = g_theme;
    RECT rc = di->rcItem;
    HDC dc = di->hDC;
    SetDCBrushColor(dc, GetSysColor(COLOR_BTNFACE));
    FillRect(dc, &rc, (HBRUSH)GetStockObject(DC_BRUSH));

    ULONGLONG sum = 0;
    for (const ProposalRegion &r : st->Proposal->Regions)
        sum += r.Length;
    int n = (int)st->Proposal->Regions.size(), gap = 3, minW = 10;
    int avail = (rc.right - rc.left) - gap * (n - 1) - 6;
    int rest = avail - minW * n;
    if (rest < 0)
        rest = 0;
    int x = rc.left + 3;
    COLORREF mark = st->Typed ? t.Bad : t.Accent;   /* red only where data goes */
    for (int i = 0; i < n; i++)
    {
        const ProposalRegion &r = st->Proposal->Regions[i];
        int w = minW + (sum ? (int)((double)rest * (double)r.Length / (double)sum) : 0);
        if (i == n - 1)
            w = rc.right - 3 - x;
        RECT seg = { x, rc.top + 4, x + w, rc.bottom - 4 };
        if (r.Color < 0)
            FillHatch(dc, seg, 5, t.Hatch);
        else
            FillRound(dc, seg, 5, t.Part[r.Color]);
        if (r.Affected)
        {
            RECT o = { seg.left - 2, seg.top - 3, seg.right + 2, seg.bottom + 3 };
            FrameRound(dc, o, 6, mark, 2.5f);
        }
        x += w + gap;
    }
}

static INT_PTR CALLBACK ConfirmProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    ConfirmState *st = (ConfirmState *)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            st = (ConfirmState *)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            const ChangeRequest &r = *st->Request;
            const Proposal &p = *st->Proposal;
            const wchar_t *scheme = r.Style == PARTITION_STYLE_MBR ? L"MBR" : L"GPT";
            /* title, button, sub text; the kinds from Unmount on list their paths instead of losses */
            UINT title = IDS_CONF_FORMAT, button = IDS_CONF_BTN_FORMAT, pathsFmt = 0;
            std::wstring sub;
            switch (r.Kind)
            {
                case ChangeKind::DeletePartition: title = IDS_CONF_DELETE; button = IDS_CONF_BTN_DELETE; sub = Res(IDS_CONF_DELETE_SUB); break;
                case ChangeKind::CreateVolume: title = IDS_CONF_CREATE; button = IDS_CONF_BTN_CREATE;
                    sub = Fmt(IDS_CONF_CREATE_SUB, SizeText(r.Length).c_str(), r.FileSystem.c_str()); break;
                case ChangeKind::FormatVolume: sub = Fmt(IDS_CONF_FORMAT_SUB, r.FileSystem.c_str()); break;
                case ChangeKind::EraseDisk: title = IDS_CONF_ERASE; button = IDS_CONF_BTN_ERASE; sub = Fmt(IDS_CONF_ERASE_SUB, scheme); break;
                case ChangeKind::InitializeDisk: title = IDS_CONF_INIT; button = IDS_CONF_BTN_INIT; sub = Fmt(IDS_CONF_INIT_SUB, scheme); break;
                case ChangeKind::UnmountVolume: title = IDS_CONF_UNMOUNT; button = IDS_CONF_BTN_UNMOUNT;
                    sub = Res(IDS_CONF_UNMOUNT_SUB); pathsFmt = IDS_CONF_PATHS_UNMOUNT; break;
                case ChangeKind::UnmountAll: title = IDS_CONF_UNMOUNTALL; button = IDS_CONF_BTN_UNMOUNT;
                    sub = Res(IDS_CONF_UNMOUNT_SUB); pathsFmt = IDS_CONF_PATHS_UNMOUNT; break;
                case ChangeKind::MountVolume: title = IDS_CONF_MOUNT; button = IDS_CONF_BTN_MOUNT;
                    sub = Res(IDS_CONF_MOUNT_SUB); pathsFmt = IDS_CONF_PATHS_MOUNT; break;
                case ChangeKind::MountAll: title = IDS_CONF_MOUNTALL; button = IDS_CONF_BTN_MOUNT;
                    sub = Res(IDS_CONF_MOUNT_SUB); pathsFmt = IDS_CONF_PATHS_MOUNT; break;
                case ChangeKind::AddPath:
                case ChangeKind::RemovePath:
                case ChangeKind::ChangePath: title = IDS_CONF_PATHS; button = IDS_CONF_BTN_APPLY;
                    sub = Res(IDS_CONF_PATHS_SUB); pathsFmt = IDS_CONF_PATHS_CHANGE; break;
                case ChangeKind::EjectDisk: title = IDS_CONF_EJECT; button = IDS_CONF_BTN_EJECT;
                    sub = Res(IDS_CONF_EJECT_SUB); pathsFmt = IDS_CONF_PATHS_EJECT; break;
                case ChangeKind::RestoreImage: title = IDS_CONF_RESTORE; button = IDS_CONF_BTN_RESTORE;
                    sub = Fmt(IDS_CONF_RESTORE_SUB, p.Paths.empty() ? L"" : p.Paths[0].c_str()); break;  /* Lost lists the target volumes */
            }

            LOGFONTW lf;
            GetObjectW((HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0), sizeof(lf), &lf);
            lf.lfWeight = FW_BOLD;
            lf.lfHeight = lf.lfHeight * 4 / 3;
            st->Title = CreateFontIndirectW(&lf);
            SendDlgItemMessageW(dlg, IDC_CTITLE, WM_SETFONT, (WPARAM)st->Title, FALSE);

            SetDlgItemTextW(dlg, IDC_CTITLE, Res(title).c_str());
            SetDlgItemTextW(dlg, IDC_CSUB, sub.c_str());
            SetDlgItemTextW(dlg, IDC_CDEVICE, p.Device.c_str());
            std::wstring lost;
            for (const std::wstring &l : p.Lost)
                lost += (lost.empty() ? L"" : L"; ") + l;
            SetDlgItemTextW(dlg, IDC_CLOST, lost.empty() || r.Kind == ChangeKind::CreateVolume
                                            ? L"" : Fmt(IDS_CONF_LOST, lost.c_str()).c_str());
            if (pathsFmt)
            {
                std::wstring paths;
                for (const std::wstring &l : p.Paths)
                    paths += (paths.empty() ? L"" : L"; ") + l;
                SetDlgItemTextW(dlg, IDC_CLOST, Fmt(pathsFmt, paths.c_str()).c_str());
            }
            SetDlgItemTextW(dlg, IDOK, Res(button).c_str());
            if (st->Typed)
            {
                SetDlgItemTextW(dlg, IDC_CPROMPT, Fmt(IDS_CONF_PROMPT, p.ConfirmText.c_str()).c_str());
                SetFocus(GetDlgItem(dlg, IDC_VALUE));
            }
            else
            {
                SetDlgItemTextW(dlg, IDC_CPROMPT, Res(IDS_CONF_NOPROMPT).c_str());
                ShowWindow(GetDlgItem(dlg, IDC_VALUE), SW_HIDE);
                EnableWindow(GetDlgItem(dlg, IDOK), TRUE);
                SetFocus(GetDlgItem(dlg, IDCANCEL));
            }
            SendMessageW(dlg, DM_SETDEFID, IDCANCEL, 0);    /* the default button never destroys */
            return FALSE;
        }
        case WM_DRAWITEM:
            if (wp == IDC_CMAP && st)
            {
                DrawMap((const DRAWITEMSTRUCT *)lp, st);
                return TRUE;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_VALUE && HIWORD(wp) == EN_CHANGE && st)
            {
                WCHAR text[128] = L"";
                GetDlgItemTextW(dlg, IDC_VALUE, text, ARRAYSIZE(text));
                EnableWindow(GetDlgItem(dlg, IDOK), _wcsicmp(text, st->Proposal->ConfirmText.c_str()) == 0);
                return TRUE;
            }
            if (LOWORD(wp) == IDOK && IsWindowEnabled(GetDlgItem(dlg, IDOK)))
            {
                EndDialog(dlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wp) == IDCANCEL)
            {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            if (st && st->Title)
                DeleteObject(st->Title);
            break;
    }
    return FALSE;
}

bool ShowConfirm(HWND owner, const ChangeRequest &request, const Proposal &proposal)
{
    /* the typed name guards every change that destroys data; create, initialize, mount and
       unmount destroy none */
    bool typed = request.Kind == ChangeKind::DeletePartition || request.Kind == ChangeKind::FormatVolume ||
                 request.Kind == ChangeKind::EraseDisk || request.Kind == ChangeKind::RestoreImage;
    ConfirmState st = { &request, &proposal, typed, NULL };
    return DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_CONFIRM), owner, ConfirmProc, (LPARAM)&st) == IDOK;
}

/* The broker's ConfirmFn: its own window, no owner from the client, no focus stealing */
bool BrokerConfirm(const ChangeRequest &request, const Proposal &proposal, void *context)
{
    UNREFERENCED_PARAMETER(context);
    return ShowConfirm(NULL, request, proposal);
}

/* ---- change dialogs (client side, before any request) ---- */

static void FillFs(HWND combo, ULONGLONG volumeBytes)
{
    /* enumerate what fmifs reports, then offer only the Windows set, in Windows order */
    WCHAR enumerated[16][32];
    int count = 0;
    HMODULE fmifs = LoadLibraryW(L"fmifs.dll");
    if (fmifs)
    {
        typedef BOOLEAN (WINAPI *QUERYAVAILFS)(DWORD, PWCHAR, PUCHAR, PUCHAR, PBOOLEAN);
        QUERYAVAILFS query = (QUERYAVAILFS)GetProcAddress(fmifs, "QueryAvailableFileSystemFormat");
        if (query)
        {
            for (DWORD i = 0; count < (int)ARRAYSIZE(enumerated); i++)
            {
                UCHAR major, minor;
                BOOLEAN latest;
                if (!query(i, enumerated[count], &major, &minor, &latest))
                    break;
                count++;
            }
        }
        FreeLibrary(fmifs);
    }
    static const struct { const WCHAR *Name; ULONGLONG MaxBytes; } allow[] =
    {
        { L"NTFS", 0 },
        { L"FAT32", 0 },
        { L"exFAT", 0 },
        { L"FAT", 4ULL * 1024 * 1024 * 1024 },   /* as Windows: FAT only for volumes up to 4 GB */
    };
    for (int a = 0; a < (int)ARRAYSIZE(allow); a++)
    {
        if (allow[a].MaxBytes && volumeBytes > allow[a].MaxBytes)
            continue;
        for (int e = 0; e < count; e++)
        {
            if (_wcsicmp(allow[a].Name, enumerated[e]) == 0)
            {
                SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)allow[a].Name);
                break;
            }
        }
    }
    if (SendMessageW(combo, CB_GETCOUNT, 0, 0) == 0)
    {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"NTFS");
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"FAT32");
    }
    WCHAR ntfs[] = L"NTFS";
    int def = (int)SendMessageW(combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)ntfs);
    SendMessageW(combo, CB_SETCURSEL, def >= 0 ? def : 0, 0);
}

static void FillLetters(HWND combo)
{
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)Res(IDS_LETTER_NONE).c_str());
    DWORD used = GetLogicalDrives();
    int first = 0;
    for (wchar_t c = L'D'; c <= L'Z'; c++)
    {
        if (used & (1u << (c - L'A')))
            continue;
        WCHAR item[3] = { c, L':', 0 };
        int i = (int)SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)item);
        if (!first)
            first = i;
    }
    SendMessageW(combo, CB_SETCURSEL, first, 0);
}

static INT_PTR CALLBACK ChangeDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    ChangeRequest *r = (ChangeRequest *)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            r = (ChangeRequest *)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            if (GetDlgItem(dlg, IDC_SCHEME))
            {
                /* erase / initialize: the new table, and for erase an optional file system */
                HWND scheme = GetDlgItem(dlg, IDC_SCHEME);
                SendMessageW(scheme, CB_ADDSTRING, 0, (LPARAM)Res(IDS_SCHEME_GPT).c_str());
                SendMessageW(scheme, CB_ADDSTRING, 0, (LPARAM)Res(IDS_SCHEME_MBR).c_str());
                SendMessageW(scheme, CB_SETCURSEL, r->Style == PARTITION_STYLE_MBR ? 1 : 0, 0);   /* MBR for removable */
                if (r->Kind == ChangeKind::InitializeDisk)
                {
                    SetWindowTextW(dlg, Res(IDS_DLG_INIT).c_str());
                    static const int hide[] = { IDC_FS, IDC_LABEL, IDC_CSUB, IDC_CDEVICE };
                    for (int id : hide)
                        ShowWindow(GetDlgItem(dlg, id), SW_HIDE);
                }
                else
                {
                    HWND fs = GetDlgItem(dlg, IDC_FS);
                    FillFs(fs, r->Length);
                    SendMessageW(fs, CB_ADDSTRING, 0, (LPARAM)Res(IDS_FS_NONE).c_str());
                    const WCHAR *def = r->Style == PARTITION_STYLE_MBR ? L"FAT32" : L"NTFS";
                    int sel = (int)SendMessageW(fs, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)def);
                    SendMessageW(fs, CB_SETCURSEL, sel >= 0 ? sel : 0, 0);   /* FAT32 for sticks, NTFS otherwise */
                }
                SendDlgItemMessageW(dlg, IDC_LABEL, EM_LIMITTEXT, 32, 0);
                return TRUE;
            }
            FillFs(GetDlgItem(dlg, IDC_FS), r->Length);
            SendDlgItemMessageW(dlg, IDC_LABEL, EM_LIMITTEXT, 32, 0);
            if (GetDlgItem(dlg, IDC_VOLSIZE))
            {
                SetDlgItemInt(dlg, IDC_VOLSIZE, (UINT)(r->Length / (1024 * 1024)), FALSE);
                SetDlgItemTextW(dlg, IDC_SIZEMAX, (L"\x2264 " + SizeText(r->Length)).c_str());
                FillLetters(GetDlgItem(dlg, IDC_LETTER));
            }
            if (GetDlgItem(dlg, IDC_QUICK))
                CheckDlgButton(dlg, IDC_QUICK, BST_CHECKED);
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK && r && GetDlgItem(dlg, IDC_SCHEME))
            {
                WCHAR text[64] = L"";
                r->Style = SendDlgItemMessageW(dlg, IDC_SCHEME, CB_GETCURSEL, 0, 0) == 1 ? PARTITION_STYLE_MBR
                                                                                        : PARTITION_STYLE_GPT;
                if (r->Kind == ChangeKind::EraseDisk)
                {
                    WCHAR fsText[16] = L"";
                    LRESULT fs = SendDlgItemMessageW(dlg, IDC_FS, CB_GETCURSEL, 0, 0);
                    LRESULT last = SendDlgItemMessageW(dlg, IDC_FS, CB_GETCOUNT, 0, 0) - 1;
                    GetDlgItemTextW(dlg, IDC_FS, fsText, ARRAYSIZE(fsText));
                    r->FileSystem = fs == last ? std::wstring() : std::wstring(fsText);    /* last entry: no file system */
                    GetDlgItemTextW(dlg, IDC_LABEL, text, ARRAYSIZE(text));
                    r->Label = r->FileSystem.empty() ? std::wstring() : std::wstring(text);
                }
                EndDialog(dlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wp) == IDOK && r)
            {
                WCHAR text[64] = L"";
                GetDlgItemTextW(dlg, IDC_FS, text, ARRAYSIZE(text));
                r->FileSystem = text;
                GetDlgItemTextW(dlg, IDC_LABEL, text, ARRAYSIZE(text));
                r->Label = text;
                if (GetDlgItem(dlg, IDC_VOLSIZE))
                {
                    BOOL ok = FALSE;
                    ULONGLONG mb = GetDlgItemInt(dlg, IDC_VOLSIZE, &ok, FALSE);
                    if (!ok || !mb || mb * 1024 * 1024 > r->Length)
                    {
                        SetFocus(GetDlgItem(dlg, IDC_VOLSIZE));
                        MessageBeep(MB_ICONWARNING);
                        return TRUE;
                    }
                    r->Length = mb * 1024 * 1024;
                    GetDlgItemTextW(dlg, IDC_LETTER, text, ARRAYSIZE(text));
                    r->Letter = (text[1] == L':') ? text[0] : 0;
                }
                if (GetDlgItem(dlg, IDC_QUICK))
                    r->Quick = IsDlgButtonChecked(dlg, IDC_QUICK) == BST_CHECKED;
                EndDialog(dlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wp) == IDCANCEL)
            {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

bool AskChange(HWND owner, ChangeRequest &request)
{
    if (request.Kind != ChangeKind::CreateVolume && request.Kind != ChangeKind::FormatVolume &&
        request.Kind != ChangeKind::EraseDisk && request.Kind != ChangeKind::InitializeDisk)
        return true;    /* nothing to choose: straight to the confirmation */
    UINT id = request.Kind == ChangeKind::CreateVolume ? IDD_NEWVOL
            : (request.Kind == ChangeKind::EraseDisk || request.Kind == ChangeKind::InitializeDisk) ? IDD_ERASE : IDD_FORMAT;
    return DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(id), owner, ChangeDlgProc, (LPARAM)&request) == IDOK;
}

/* ---- Change Drive Letter and Paths (the diskmgmt dialog) ---- */

static void FillFreeLetters(HWND combo)
{
    DWORD used = GetLogicalDrives();
    for (wchar_t c = L'D'; c <= L'Z'; c++)
    {
        WCHAR item[3] = { c, L':', 0 };
        if (!(used & (1u << (c - L'A'))))
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)item);
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

static void BrowseFolder(HWND dlg)
{
    HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    std::wstring title = Res(IDS_PATHS_BROWSE);
    BROWSEINFOW bi = {};
    bi.hwndOwner = dlg;
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl)
    {
        WCHAR path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path))
            SetDlgItemTextW(dlg, IDC_FOLDER, path);
        CoTaskMemFree(pidl);
    }
    if (SUCCEEDED(co))
        CoUninitialize();
}

static bool s_hasLetter;    /* the volume already has a letter: Add offers folders only */

/* Add (a letter or an empty NTFS folder) or Change (a letter only) */
static INT_PTR CALLBACK AddPathProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    ChangeRequest *r = (ChangeRequest *)GetWindowLongPtrW(dlg, DWLP_USER);
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            r = (ChangeRequest *)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            FillFreeLetters(GetDlgItem(dlg, IDC_LETTER));
            CheckRadioButton(dlg, IDC_RLETTER, IDC_RFOLDER, IDC_RLETTER);
            SendDlgItemMessageW(dlg, IDC_FOLDER, EM_LIMITTEXT, MAX_PATH - 2, 0);
            if (r->Kind == ChangeKind::ChangePath)
            {
                SetWindowTextW(dlg, Fmt(IDS_PATHS_CHANGETITLE, r->Path.c_str()).c_str());
                static const int hide[] = { IDC_RFOLDER, IDC_FOLDER, IDC_BROWSE };
                for (int id : hide)
                    ShowWindow(GetDlgItem(dlg, id), SW_HIDE);
            }
            bool folderOnly = r->Kind == ChangeKind::AddPath && s_hasLetter;
            if (folderOnly)
            {
                CheckRadioButton(dlg, IDC_RLETTER, IDC_RFOLDER, IDC_RFOLDER);
                EnableWindow(GetDlgItem(dlg, IDC_RLETTER), FALSE);
                EnableWindow(GetDlgItem(dlg, IDC_LETTER), FALSE);
            }
            EnableWindow(GetDlgItem(dlg, IDC_FOLDER), folderOnly);
            EnableWindow(GetDlgItem(dlg, IDC_BROWSE), folderOnly);
            return TRUE;
        }
        case WM_COMMAND:
            switch (LOWORD(wp))
            {
                case IDC_RLETTER:
                case IDC_RFOLDER:
                {
                    BOOL folder = IsDlgButtonChecked(dlg, IDC_RFOLDER) == BST_CHECKED;
                    EnableWindow(GetDlgItem(dlg, IDC_LETTER), !folder);
                    EnableWindow(GetDlgItem(dlg, IDC_FOLDER), folder);
                    EnableWindow(GetDlgItem(dlg, IDC_BROWSE), folder);
                    return TRUE;
                }
                case IDC_BROWSE:
                    BrowseFolder(dlg);
                    return TRUE;
                case IDOK:
                {
                    WCHAR text[MAX_PATH] = L"";
                    if (IsDlgButtonChecked(dlg, IDC_RFOLDER) == BST_CHECKED)
                    {
                        GetDlgItemTextW(dlg, IDC_FOLDER, text, ARRAYSIZE(text));
                        if (wcslen(text) < 3 || text[1] != L':')
                        {
                            MessageBeep(MB_ICONWARNING);
                            SetFocus(GetDlgItem(dlg, IDC_FOLDER));
                            return TRUE;
                        }
                        r->Path = text;
                    }
                    else
                    {
                        GetDlgItemTextW(dlg, IDC_LETTER, text, ARRAYSIZE(text));
                        if (text[1] != L':')
                        {
                            MessageBeep(MB_ICONWARNING);
                            return TRUE;
                        }
                        if (r->Kind == ChangeKind::ChangePath)
                            r->Letter = text[0];
                        else
                        {
                            WCHAR root[4] = { text[0], L':', L'\\', 0 };
                            r->Path = root;
                        }
                    }
                    EndDialog(dlg, IDOK);
                    return TRUE;
                }
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

struct PathsState
{
    const std::vector<std::wstring> *Paths;
    ChangeRequest *Request;
};

static INT_PTR CALLBACK PathsProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    PathsState *st = (PathsState *)GetWindowLongPtrW(dlg, DWLP_USER);
    auto selected = [&]() -> std::wstring
    {
        LRESULT i = SendDlgItemMessageW(dlg, IDC_PATHLIST, LB_GETCURSEL, 0, 0);
        return (i >= 0 && i < (LRESULT)st->Paths->size()) ? (*st->Paths)[(size_t)i] : std::wstring();
    };
    auto update = [&]()
    {
        std::wstring s = selected();
        bool letter = s.size() == 3 && s[1] == L':';
        EnableWindow(GetDlgItem(dlg, IDC_PCHANGE), letter);
        EnableWindow(GetDlgItem(dlg, IDC_PREMOVE), !s.empty());
    };
    switch (msg)
    {
        case WM_INITDIALOG:
            st = (PathsState *)lp;
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            for (const std::wstring &p : *st->Paths)
                SendDlgItemMessageW(dlg, IDC_PATHLIST, LB_ADDSTRING, 0, (LPARAM)p.c_str());
            if (!st->Paths->empty())
                SendDlgItemMessageW(dlg, IDC_PATHLIST, LB_SETCURSEL, 0, 0);
            update();
            return TRUE;
        case WM_COMMAND:
            switch (LOWORD(wp))
            {
                case IDC_PATHLIST:
                    if (HIWORD(wp) == LBN_SELCHANGE)
                        update();
                    return TRUE;
                case IDC_PADD:
                    st->Request->Kind = ChangeKind::AddPath;
                    st->Request->Path.clear();
                    if (DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_ADDPATH), dlg, AddPathProc, (LPARAM)st->Request) == IDOK)
                        EndDialog(dlg, IDOK);
                    return TRUE;
                case IDC_PCHANGE:
                    st->Request->Kind = ChangeKind::ChangePath;
                    st->Request->Path = selected();
                    if (DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_ADDPATH), dlg, AddPathProc, (LPARAM)st->Request) == IDOK)
                        EndDialog(dlg, IDOK);
                    return TRUE;
                case IDC_PREMOVE:
                    st->Request->Kind = ChangeKind::RemovePath;
                    st->Request->Path = selected();
                    /* Win11 warns that programs relying on the letter may stop working */
                    if (MessageBoxW(dlg, Res(IDS_WARN_LETTER).c_str(), Res(IDS_APPTITLE).c_str(),
                                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)
                        EndDialog(dlg, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

bool AskPaths(HWND owner, const std::vector<std::wstring> &paths, ChangeRequest &request)
{
    PathsState st = { &paths, &request };
    s_hasLetter = false;
    for (const std::wstring &p : paths)
        if (p.size() == 3 && p[1] == L':')
            s_hasLetter = true;
    return DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_PATHS), owner, PathsProc, (LPARAM)&st) == IDOK;
}
