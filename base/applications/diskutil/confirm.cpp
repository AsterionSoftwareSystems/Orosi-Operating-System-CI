/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Destructive-change confirmation window and the change dialogs
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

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
            bool mount = r.Kind == ChangeKind::UnmountVolume || r.Kind == ChangeKind::MountVolume ||
                         r.Kind == ChangeKind::UnmountAll || r.Kind == ChangeKind::MountAll;
            bool unmount = r.Kind == ChangeKind::UnmountVolume || r.Kind == ChangeKind::UnmountAll;
            UINT title = mount ? (r.Kind == ChangeKind::UnmountVolume ? IDS_CONF_UNMOUNT
                                : r.Kind == ChangeKind::MountVolume ? IDS_CONF_MOUNT
                                : r.Kind == ChangeKind::UnmountAll ? IDS_CONF_UNMOUNTALL : IDS_CONF_MOUNTALL)
                       : r.Kind == ChangeKind::DeletePartition ? IDS_CONF_DELETE
                       : r.Kind == ChangeKind::CreateVolume ? IDS_CONF_CREATE
                       : r.Kind == ChangeKind::EraseDisk ? IDS_CONF_ERASE
                       : r.Kind == ChangeKind::InitializeDisk ? IDS_CONF_INIT : IDS_CONF_FORMAT;
            UINT button = mount ? (unmount ? IDS_CONF_BTN_UNMOUNT : IDS_CONF_BTN_MOUNT)
                        : r.Kind == ChangeKind::DeletePartition ? IDS_CONF_BTN_DELETE
                        : r.Kind == ChangeKind::CreateVolume ? IDS_CONF_BTN_CREATE
                        : r.Kind == ChangeKind::EraseDisk ? IDS_CONF_BTN_ERASE
                        : r.Kind == ChangeKind::InitializeDisk ? IDS_CONF_BTN_INIT : IDS_CONF_BTN_FORMAT;
            std::wstring sub = mount ? Res(unmount ? IDS_CONF_UNMOUNT_SUB : IDS_CONF_MOUNT_SUB)
                             : r.Kind == ChangeKind::DeletePartition ? Res(IDS_CONF_DELETE_SUB)
                             : r.Kind == ChangeKind::CreateVolume ? Fmt(IDS_CONF_CREATE_SUB, SizeText(r.Length).c_str(), r.FileSystem.c_str())
                             : r.Kind == ChangeKind::EraseDisk ? Fmt(IDS_CONF_ERASE_SUB, scheme)
                             : r.Kind == ChangeKind::InitializeDisk ? Fmt(IDS_CONF_INIT_SUB, scheme)
                             : Fmt(IDS_CONF_FORMAT_SUB, r.FileSystem.c_str());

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
            if (mount)
            {
                std::wstring paths;
                for (const std::wstring &l : p.Paths)
                    paths += (paths.empty() ? L"" : L"; ") + l;
                SetDlgItemTextW(dlg, IDC_CLOST, Fmt(unmount ? IDS_CONF_PATHS_UNMOUNT : IDS_CONF_PATHS_MOUNT, paths.c_str()).c_str());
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
                 request.Kind == ChangeKind::EraseDisk;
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

static void FillFs(HWND combo)
{
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"NTFS");
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"FAT32");
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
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
                SendMessageW(scheme, CB_SETCURSEL, 0, 0);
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
                    SendMessageW(fs, CB_ADDSTRING, 0, (LPARAM)L"NTFS");
                    SendMessageW(fs, CB_ADDSTRING, 0, (LPARAM)L"FAT32");
                    SendMessageW(fs, CB_ADDSTRING, 0, (LPARAM)Res(IDS_FS_NONE).c_str());
                    SendMessageW(fs, CB_SETCURSEL, 0, 0);
                }
                SendDlgItemMessageW(dlg, IDC_LABEL, EM_LIMITTEXT, 32, 0);
                return TRUE;
            }
            FillFs(GetDlgItem(dlg, IDC_FS));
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
                    LRESULT fs = SendDlgItemMessageW(dlg, IDC_FS, CB_GETCURSEL, 0, 0);
                    r->FileSystem = fs == 0 ? L"NTFS" : fs == 1 ? L"FAT32" : L"";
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
    if (request.Kind == ChangeKind::DeletePartition || request.Kind == ChangeKind::UnmountVolume ||
        request.Kind == ChangeKind::MountVolume || request.Kind == ChangeKind::UnmountAll ||
        request.Kind == ChangeKind::MountAll)
        return true;    /* nothing to choose: straight to the confirmation */
    UINT id = request.Kind == ChangeKind::CreateVolume ? IDD_NEWVOL
            : (request.Kind == ChangeKind::EraseDisk || request.Kind == ChangeKind::InitializeDisk) ? IDD_ERASE : IDD_FORMAT;
    return DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(id), owner, ChangeDlgProc, (LPARAM)&request) == IDOK;
}
