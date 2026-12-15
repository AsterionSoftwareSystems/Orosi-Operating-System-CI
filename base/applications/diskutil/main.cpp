/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Main window, background refresh and device change handling
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <objbase.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <dbt.h>
#include <shellapi.h>

#define DU_MAIN_CLASS   L"OrosiDiskUtility"
#define IDT_COALESCE    1

HINSTANCE g_hinst;
HWND g_main;
AppModel g_model;

orostor::broker::Client g_broker;

static orostor::Watcher s_watcher;
static HANDLE s_brokerProcess;
static volatile LONG s_brokerStarting;
static volatile LONG s_busy;
static volatile LONG s_again;

struct Result
{
    orostor::Snapshot Snap;
    std::vector<orostor::Health> Health;
};

static DWORD WINAPI RefreshThread(LPVOID param)
{
    HWND hwnd = (HWND)param;

    do
    {
        InterlockedExchange(&s_again, 0);
        Result *r = new Result;
        orostor::Enumerate(r->Snap);
        r->Health.resize(r->Snap.Disks.size());
        for (size_t i = 0; i < r->Snap.Disks.size(); i++)
        {
            orostor::QueryHealth(r->Snap.Disks[i], r->Health[i]);
            /* what needs an administrator handle comes from the broker when it runs */
            if (g_broker.Connected() && r->Health[i].Smart.State == orostor::Avail::AccessDenied)
            {
                orostor::Field<orostor::AtaSmart> smart;
                HRESULT hr = g_broker.QuerySmart(r->Snap.Disks[i], smart);
                if (SUCCEEDED(hr))
                    r->Health[i].Smart = smart;
                else if (hr == HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE) || hr == HRESULT_FROM_WIN32(ERROR_PIPE_NOT_CONNECTED) ||
                         hr == HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED))
                    g_broker.Close();
            }
        }
        if (!PostMessageW(hwnd, WM_DU_MODEL, 0, (LPARAM)r))
            delete r;
    } while (InterlockedCompareExchange(&s_again, 0, 1) == 1);
    InterlockedExchange(&s_busy, 0);
    return 0;
}

static void StartRefresh(HWND hwnd)
{
    if (InterlockedCompareExchange(&s_busy, 1, 0) != 0)
    {
        InterlockedExchange(&s_again, 1);   /* the running pass picks it up */
        return;
    }
    HANDLE h = CreateThread(NULL, 0, RefreshThread, hwnd, 0, NULL);
    if (h)
        CloseHandle(h);
    else
        InterlockedExchange(&s_busy, 0);
}

/* ---- label / drive-letter changes ---- */

enum OpKind { OpLabel, OpLetter, OpRemoveLetter, OpChange, OpVerify };

struct Op
{
    OpKind Kind;
    orostor::VolumeTarget Target;
    std::wstring Label;
    wchar_t NewLetter = 0;
    wchar_t OldLetter = 0;
    HWND Hwnd = NULL;
    orostor::ChangeRequest Change;
    std::wstring Name;      /* volume name for the First Aid report */
};

struct VerifyJob
{
    std::wstring Name;
    orostor::VerifyResult Result;
};

static Op *s_pending;       /* waits for the broker to connect */
static bool s_elevating;    /* an elevated copy is starting; this window closes once it is up */
static bool s_closePending; /* it is up, but an operation is still running here */
static LONG s_opsRunning;

static HRESULT DoLabel(const Op &o)
{
    return g_model.Elevated ? orostor::SetLabel(o.Target, o.Label) : g_broker.SetLabel(o.Target, o.Label);
}

static HRESULT DoAssign(const Op &o, wchar_t letter)
{
    return g_model.Elevated ? orostor::AssignLetter(o.Target, letter) : g_broker.AssignLetter(o.Target, letter);
}

static HRESULT DoRemove(const Op &o, wchar_t letter)
{
    return g_model.Elevated ? orostor::RemoveLetter(o.Target, letter) : g_broker.RemoveLetter(o.Target, letter);
}

static DWORD WINAPI OpThread(LPVOID param)
{
    Op *o = (Op *)param;
    if (o->Kind == OpVerify)
    {
        VerifyJob *job = new VerifyJob;
        job->Name = o->Name;
        HRESULT vhr = g_model.Elevated ? orostor::VerifyVolume(o->Target, job->Result)
                                       : g_broker.Verify(o->Target, job->Result);
        InterlockedDecrement(&s_opsRunning);
        if (!PostMessageW(o->Hwnd, WM_DU_VERIFYDONE, (WPARAM)vhr, (LPARAM)job))
            delete job;
        delete o;
        return 0;
    }
    HRESULT hr = S_OK;
    UINT done = IDS_DONE_LETTER;

    switch (o->Kind)
    {
        case OpLabel:
            hr = DoLabel(*o);
            done = IDS_DONE_LABEL;
            break;
        case OpRemoveLetter:
            hr = DoRemove(*o, o->OldLetter);
            break;
        case OpChange:
            /* elevated: confirmed in process already; otherwise the broker confirms in its window */
            hr = g_model.Elevated ? orostor::ExecuteChange(o->Change) : g_broker.Change(o->Change);
            done = o->Change.Kind == orostor::ChangeKind::DeletePartition ? IDS_DONE_DELETE
                 : o->Change.Kind == orostor::ChangeKind::CreateVolume ? IDS_DONE_CREATE
                 : o->Change.Kind == orostor::ChangeKind::EraseDisk ? IDS_DONE_ERASE
                 : o->Change.Kind == orostor::ChangeKind::InitializeDisk ? IDS_DONE_INIT
                 : o->Change.Kind == orostor::ChangeKind::UnmountVolume ? IDS_DONE_UNMOUNT
                 : o->Change.Kind == orostor::ChangeKind::MountVolume ? IDS_DONE_MOUNT
                 : o->Change.Kind == orostor::ChangeKind::UnmountAll ? IDS_DONE_UNMOUNTALL
                 : o->Change.Kind == orostor::ChangeKind::MountAll ? IDS_DONE_MOUNTALL
                 : o->Change.Kind == orostor::ChangeKind::EjectDisk ? IDS_DONE_EJECT
                 : (o->Change.Kind == orostor::ChangeKind::AddPath || o->Change.Kind == orostor::ChangeKind::RemovePath ||
                    o->Change.Kind == orostor::ChangeKind::ChangePath) ? IDS_DONE_PATHS : IDS_DONE_FORMAT;
            break;
        case OpVerify:
            break;      /* handled above */
        case OpLetter:
            /* one verb: validated before the old letter goes, rolled back inside if needed */
            if (o->OldLetter)
                hr = g_model.Elevated ? orostor::ChangeLetter(o->Target, o->OldLetter, o->NewLetter)
                                      : g_broker.ChangeLetter(o->Target, o->OldLetter, o->NewLetter);
            else
                hr = DoAssign(*o, o->NewLetter);
            if (hr == ORO_E_LETTER_LOST)
                done = IDS_ERR_LOSTLETTER;
            break;
    }
    InterlockedDecrement(&s_opsRunning);
    PostMessageW(o->Hwnd, WM_DU_OPDONE, (WPARAM)hr, MAKELPARAM(done, o->OldLetter));
    delete o;
    return 0;
}

static void RunOp(Op *o)
{
    /* no new operation while the elevated copy takes over */
    if (s_elevating || s_closePending)
    {
        PostMessageW(o->Hwnd, WM_DU_OPDONE, (WPARAM)HRESULT_FROM_WIN32(ERROR_BUSY), 0);
        delete o;
        return;
    }
    InterlockedIncrement(&s_opsRunning);
    HANDLE t = CreateThread(NULL, 0, OpThread, o, 0, NULL);
    if (t)
        CloseHandle(t);
    else
    {
        InterlockedDecrement(&s_opsRunning);
        PostMessageW(o->Hwnd, WM_DU_OPDONE, (WPARAM)HRESULT_FROM_WIN32(GetLastError()), 0);
        delete o;
    }
}

static INT_PTR CALLBACK ValueDlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_INITDIALOG:
        {
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            std::wstring *value = (std::wstring *)lp;
            HWND ctl = GetDlgItem(dlg, IDC_VALUE);
            WCHAR cls[16] = L"";
            GetClassNameW(ctl, cls, ARRAYSIZE(cls));
            if (lstrcmpiW(cls, L"ComboBox") == 0)
            {
                /* free letters D..Z (A, B and C are left alone, as on Win11) */
                DWORD used = GetLogicalDrives();
                for (wchar_t c = L'D'; c <= L'Z'; c++)
                {
                    if (used & (1u << (c - L'A')))
                        continue;
                    WCHAR item[3] = { c, L':', 0 };
                    SendMessageW(ctl, CB_ADDSTRING, 0, (LPARAM)item);
                }
                SendMessageW(ctl, CB_SETCURSEL, 0, 0);
            }
            else
            {
                SendMessageW(ctl, EM_LIMITTEXT, 32, 0);
                SetWindowTextW(ctl, value->c_str());
                SendMessageW(ctl, EM_SETSEL, 0, -1);
            }
            return TRUE;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK)
            {
                std::wstring *value = (std::wstring *)GetWindowLongPtrW(dlg, DWLP_USER);
                WCHAR text[64] = L"";
                GetDlgItemTextW(dlg, IDC_VALUE, text, ARRAYSIZE(text));
                *value = text;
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

/* label, letter and delete items of the selected volume: the More button and the volume menu */
static bool SelLabelable()
{
    const orostor::Snapshot &snap = g_model.Snap;
    int di = g_model.Sel.Disk, pi = g_model.Sel.Part;
    if (g_model.Sel.Kind != SelKind::Part || di < 0 || di >= (int)snap.Disks.size() || pi < 0 ||
        pi >= (int)snap.Disks[di].Parts.size())
        return false;
    int vi = snap.Disks[di].Parts[pi].Volume;
    return vi >= 0 && vi < (int)snap.Volumes.size() && snap.Volumes[vi].Mounted.Ok() && snap.Volumes[vi].Mounted.Value;
}

static void AppendVolumeEdits(HMENU menu, bool prot)
{
    AppendMenuW(menu, MF_STRING | (SelLabelable() ? 0 : MF_GRAYED), IDM_LABEL, Res(IDS_MENU_LABEL).c_str());
    /* the diskmgmt dialog: letters and mount folders, through the broker window */
    AppendMenuW(menu, MF_STRING | (prot ? MF_GRAYED : 0), IDM_PATHS, Res(IDS_MENU_PATHS).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (prot ? MF_GRAYED : 0), IDM_DELETE, Res(IDS_MENU_DELETE).c_str());
}

static void RunVolumeEdit(HWND hwnd, UINT cmd, const orostor::VolumeTarget &target, const std::wstring &letter);
static void StartPaths(HWND hwnd);

static void ShowMoreMenu(HWND hwnd, int x, int y)
{
    orostor::VolumeTarget target;
    std::wstring letter;
    bool prot = false;
    if (!g_model.SelTarget(target, letter, prot))
        return;

    HMENU menu = CreatePopupMenu();
    AppendVolumeEdits(menu, prot);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, x, y, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd)
        RunVolumeEdit(hwnd, cmd, target, letter);
}

static void RunVolumeEdit(HWND hwnd, UINT cmd, const orostor::VolumeTarget &target, const std::wstring &letter)
{
    if (cmd == IDM_DELETE)
    {
        PostMessageW(hwnd, WM_COMMAND, IDM_DELETE, 0);
        return;
    }
    if (cmd == IDM_PATHS)
    {
        StartPaths(hwnd);
        return;
    }
    if (cmd != IDM_LABEL)
        return;

    Op *o = new Op;
    o->Target = target;
    o->Hwnd = hwnd;
    o->OldLetter = letter.empty() ? 0 : letter[0];
    std::wstring value;
    if (cmd == IDM_LABEL)
    {
        o->Kind = OpLabel;
        for (const orostor::Volume &v : g_model.Snap.Volumes)
            if (v.GuidPath == target.GuidPath)
                value = v.Label;
        if (DialogBoxParamW(g_hinst, MAKEINTRESOURCEW(IDD_LABEL), hwnd, ValueDlgProc, (LPARAM)&value) != IDOK)
        {
            delete o;
            return;
        }
        o->Label = value;
    }

    if (g_model.Elevated || g_broker.Connected())
    {
        RunOp(o);
        return;
    }
    /* needs the broker: start it, run the operation once it is connected */
    delete s_pending;
    s_pending = o;
    g_model.Note = Res(IDS_WAIT_BROKER);
    ViewsRefresh();
    PostMessageW(hwnd, WM_COMMAND, IDC_BROKER, 0);
}

static std::wstring OpError(HRESULT hr)
{
    if (hr == ORO_E_CHANGED)
        return Res(IDS_ERR_CHANGED);
    if (hr == ORO_E_NOT_MOUNTED)
        return Res(IDS_ERR_NOTMOUNTED);
    if (hr == ORO_E_MOUNTED)
        return Res(IDS_ERR_MOUNTED);
    if (hr == ORO_E_FOLDER)
        return Res(IDS_ERR_FOLDER);
    if (hr == ORO_E_HAS_LETTER)
        return Res(IDS_ERR_HASLETTER);
    if (hr == ORO_E_PARTIAL_RESTORE)
        return Res(IDS_ERR_PARTIALRESTORE);
    if (hr == ORO_E_VETOED)
        return Res(IDS_ERR_VETOED);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED))
        return Res(IDS_ERR_LETTERTAKEN);
    if (hr == HRESULT_FROM_WIN32(ERROR_LABEL_TOO_LONG))
        return Res(IDS_ERR_LABELLONG);
    if (hr == ORO_E_ERASE_UNINITIALIZED)
        return Res(IDS_ERR_UNINIT);
    if (hr == ORO_E_PARTIAL_ERASE)
        return Res(IDS_ERR_PARTIALERASE);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED))
        return Res(IDS_ERR_INITIALIZED);
    if (hr == ORO_E_PARTIAL_LETTER)
        return Res(IDS_ERR_PARTIALLETTER);
    if (hr == ORO_E_PARTIAL_MOUNTS)
        return Res(IDS_ERR_PARTIALMOUNTS);
    if (hr == ORO_E_VOLUME_PENDING)
        return Res(IDS_ERR_PENDING);
    if (hr == ORO_E_IN_USE || hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION))
        return Res(IDS_ERR_INUSE);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return Res(IDS_CANCELLED);
    if (hr == ORO_E_NOT_CONFIRMED)
        return Res(IDS_ERR_NOTCONFIRMED);
    if (hr == ORO_E_PROTECTED)
        return Res(IDS_ERR_PROTECTED);
    if (hr == HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST))
        return Res(IDS_ERR_CHANGED);
    WCHAR *msg = NULL;
    std::wstring text;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, (DWORD)hr, 0, (LPWSTR)&msg, 0, NULL) && msg)
    {
        text = msg;
        LocalFree(msg);
        while (!text.empty() && (text[text.size() - 1] == L'\n' || text[text.size() - 1] == L'\r' ||
                                 text[text.size() - 1] == L'.'))
            text.erase(text.size() - 1);
    }
    else
    {
        WCHAR code[16];
        StringCchPrintfW(code, ARRAYSIZE(code), L"0x%08lX", (ULONG)hr);
        text = code;
    }
    return Fmt(IDS_ERR_OP, text.c_str());
}

/* First Aid verify: read-only, no confirmation; through the broker when unelevated */
static void StartVerify(HWND hwnd)
{
    Op *o = new Op;
    std::wstring letter;
    bool prot;
    o->Kind = OpVerify;
    o->Hwnd = hwnd;
    if (!g_model.SelTarget(o->Target, letter, prot))
    {
        delete o;
        return;
    }
    o->Name = g_model.Header().Title;
    g_model.Note = Fmt(IDS_FA_RUNNING, o->Name.c_str());
    ViewsRefresh();
    if (g_model.Elevated || g_broker.Connected())
    {
        RunOp(o);
        return;
    }
    delete s_pending;
    s_pending = o;
    g_model.Note = Res(IDS_WAIT_BROKER);
    ViewsRefresh();
    PostMessageW(hwnd, WM_COMMAND, IDC_BROKER, 0);
}

static void SubmitChange(HWND hwnd, Op *o);

/* Destructive change: dialog for the options, then the confirmation window (in process when
   elevated, else the broker's own), then the change on a worker */
static void StartChange(HWND hwnd, orostor::ChangeKind kind)
{
    Op *o = new Op;
    o->Kind = OpChange;
    o->Hwnd = hwnd;
    if (!g_model.SelChange(kind, o->Change) || !AskChange(hwnd, o->Change))
    {
        delete o;
        return;
    }
    SubmitChange(hwnd, o);
}

/* Change Drive Letter and Paths: the dialog picks add / change / remove, then the same path */
static void StartPaths(HWND hwnd)
{
    orostor::VolumeTarget t;
    std::wstring letter;
    bool prot = false;
    if (!g_model.SelTarget(t, letter, prot))
        return;
    std::vector<std::wstring> paths;
    for (const orostor::Volume &v : g_model.Snap.Volumes)
        if (v.GuidPath == t.GuidPath)
            paths = v.MountPoints;
    Op *o = new Op;
    o->Kind = OpChange;
    o->Hwnd = hwnd;
    if (!g_model.SelChange(orostor::ChangeKind::AddPath, o->Change) || !AskPaths(hwnd, paths, o->Change))
    {
        delete o;
        return;
    }
    SubmitChange(hwnd, o);
}

static void SubmitChange(HWND hwnd, Op *o)
{
    if (g_model.Elevated)
    {
        orostor::Proposal p;
        HRESULT hr = orostor::ProposeChange(o->Change, p);
        if (FAILED(hr) || !ShowConfirm(hwnd, o->Change, p))
        {
            PostMessageW(hwnd, WM_DU_OPDONE, (WPARAM)(FAILED(hr) ? hr : HRESULT_FROM_WIN32(ERROR_CANCELLED)), 0);
            delete o;
            return;
        }
        RunOp(o);
        return;
    }
    if (g_broker.Connected())
    {
        /* the broker window may come to the front; it never takes it on its own */
        if (s_brokerProcess)
            AllowSetForegroundWindow(GetProcessId(s_brokerProcess));
        RunOp(o);
        return;
    }
    delete s_pending;
    s_pending = o;
    g_model.Note = Res(IDS_WAIT_BROKER);
    ViewsRefresh();
    PostMessageW(hwnd, WM_COMMAND, IDC_BROKER, 0);
}

/* ---- right-click / Shift+F10 menus on disks and partitions ---- */

#define IDM_VERIFYBASE  600    /* + index into the disk menu's First Aid volume list */
#define IDM_VERIFYMAX   48

static void CopyText(HWND hwnd, const std::wstring &s)
{
    if (!OpenClipboard(hwnd))
        return;
    EmptyClipboard();
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(WCHAR));
    if (g)
    {
        void *p = GlobalLock(g);
        if (p)
        {
            CopyMemory(p, s.c_str(), (s.size() + 1) * sizeof(WCHAR));
            GlobalUnlock(g);
        }
        if (!p || !SetClipboardData(CF_UNICODETEXT, g))
            GlobalFree(g);
    }
    CloseClipboard();
}

static bool ActEnabled(const std::vector<ActionVM> &acts, Cmd id)
{
    for (const ActionVM &a : acts)
        if (a.Id == id)
            return a.Enabled;
    return false;
}

static bool ActPresent(const std::vector<ActionVM> &acts, Cmd id)
{
    for (const ActionVM &a : acts)
        if (a.Id == id)
            return true;
    return false;
}

static bool Verifiable(const orostor::Volume &v)
{
    return v.Mounted.Ok() && v.Mounted.Value &&
           (_wcsicmp(v.FileSystem.c_str(), L"NTFS") == 0 || _wcsicmp(v.FileSystem.c_str(), L"FAT32") == 0 ||
            _wcsicmp(v.FileSystem.c_str(), L"FAT") == 0);
}

static void SelectPart(int disk, int part)
{
    Selection sel;
    sel.Kind = SelKind::Part;
    sel.Disk = disk;
    sel.Part = part;
    g_model.Select(sel);
    ViewsRefresh();
}

/* The menu for the current selection (the views select what was right-clicked first). Items
   mirror the toolbar's enabled state; what this build cannot do is shown greyed. */
static void ShowContextMenu(HWND hwnd, int x, int y)
{
    const orostor::Snapshot &snap = g_model.Snap;
    int di = g_model.Sel.Disk;
    if (di < 0 || di >= (int)snap.Disks.size() || g_model.Sel.Kind == SelKind::None)
        return;
    const orostor::Disk &d = snap.Disks[di];
    if (g_model.Sel.Kind == SelKind::Part && (g_model.Sel.Part < 0 || g_model.Sel.Part >= (int)d.Parts.size()))
        return;
    std::vector<ActionVM> acts = g_model.Actions();
    HMENU menu = CreatePopupMenu();
    auto item = [&](UINT id, bool on, const std::wstring &text)
    {
        AppendMenuW(menu, MF_STRING | (on ? 0 : MF_GRAYED), id, text.c_str());
    };
    auto sep = [&]() { AppendMenuW(menu, MF_SEPARATOR, 0, NULL); };
    std::vector<ULONGLONG> verifyParts;     /* offsets: a refresh may arrive while the menu is open */
    std::wstring instance = d.Id.InstanceId;
    ULONG number = d.Id.Number;
    bool optical = d.IsOptical;
    orostor::VolumeTarget target;
    std::wstring letter;
    bool prot = false;

    if (g_model.Sel.Kind == SelKind::Disk)
    {
        item(IDM_INFO, true, Res(IDS_MENU_INFO));
        /* First Aid checks volumes: the disk menu lists the ones it can verify */
        HMENU fa = CreatePopupMenu();
        for (size_t i = 0; i < d.Parts.size() && verifyParts.size() < IDM_VERIFYMAX; i++)
        {
            const orostor::Partition &p = d.Parts[i];
            if (p.Volume < 0 || p.Volume >= (int)snap.Volumes.size())
                continue;
            AppendMenuW(fa, MF_STRING | (Verifiable(snap.Volumes[p.Volume]) ? 0 : MF_GRAYED),
                        IDM_VERIFYBASE + (UINT)verifyParts.size(), g_model.PartLabel(di, i).c_str());
            verifyParts.push_back(p.Offset);
        }
        AppendMenuW(menu, MF_POPUP | (verifyParts.empty() ? MF_GRAYED : 0), (UINT_PTR)fa, Res(IDS_MENU_FIRSTAID).c_str());
        sep();
        item(IDM_MOUNTALL, g_model.CanMountAll(false), Res(IDS_MENU_MOUNTALL));
        item(IDM_UNMOUNTALL, g_model.CanMountAll(true), Res(IDS_MENU_UNMOUNTALL));
        sep();
        item(IDM_INITIALIZE, ActEnabled(acts, CmdInitialize), Res(IDS_MENU_INITIALIZE));
        item(IDM_ERASE, ActEnabled(acts, CmdErase), Res(IDS_MENU_ERASE));
        item(IDM_NEWPART, g_model.LargestFree() >= 0 && !d.SuperFloppy, Res(IDS_MENU_NEWPART));
        item(IDM_EJECT, ActEnabled(acts, CmdEject), Res(IDS_MENU_EJECT));
        sep();
        item(IDM_IMAGE, false, Res(IDS_MENU_IMAGE));
        item(IDM_ONLINE, false, Res(IDS_MENU_ONLINE));
        sep();
        item(IDM_COPYPATH, true, Res(IDS_MENU_COPYPATH));
        item(IDM_COPYNUMBER, true, Fmt(IDS_MENU_COPYNUMBER, d.Id.Number));
    }
    else if (d.Parts[g_model.Sel.Part].Kind == orostor::PartKind::Free)
    {
        item(IDM_NEWPART, ActEnabled(acts, CmdPartition), Res(IDS_MENU_NEWPART));
    }
    else
    {
        const orostor::Partition &p = d.Parts[g_model.Sel.Part];
        bool vol = g_model.SelTarget(target, letter, prot);
        item(IDM_INFO, true, Res(IDS_MENU_INFO));
        if (ActPresent(acts, CmdUnmount))
            item(IDM_UNMOUNT, ActEnabled(acts, CmdUnmount), Res(IDS_MENU_UNMOUNT));
        else
            item(IDM_MOUNT, ActEnabled(acts, CmdMount), Res(IDS_MENU_MOUNT));
        item(IDM_FIRSTAIDVOL, ActEnabled(acts, CmdFirstAid), Res(IDS_MENU_FIRSTAIDVOL));
        item(IDM_FORMAT, ActEnabled(acts, CmdFormat), Res(IDS_MENU_FORMAT));
        sep();
        if (vol && ActEnabled(acts, CmdMore))
            AppendVolumeEdits(menu, prot);
        else
            item(IDM_DELETE, !orostor::PartIsProtected(snap, p) && p.Kind != orostor::PartKind::LdmData &&
                             p.Kind != orostor::PartKind::LdmMetadata, Res(IDS_MENU_DELETE));
        sep();
        item(IDM_COPYVOLPATH, vol, Res(IDS_MENU_COPYVOLPATH));
    }
    sep();
    item(IDM_REFRESH, true, Res(IDS_MENU_REFRESH));

    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, x, y, 0, hwnd, NULL);
    DestroyMenu(menu);      /* and the First Aid submenu with it */
    switch (cmd)
    {
        case 0:
            return;
        case IDM_INFO:          ViewsShowDetails(); return;
        case IDM_MOUNT:         StartChange(hwnd, orostor::ChangeKind::MountVolume); return;
        case IDM_UNMOUNT:       StartChange(hwnd, orostor::ChangeKind::UnmountVolume); return;
        case IDM_MOUNTALL:      StartChange(hwnd, orostor::ChangeKind::MountAll); return;
        case IDM_UNMOUNTALL:    StartChange(hwnd, orostor::ChangeKind::UnmountAll); return;
        case IDM_FIRSTAIDVOL:   StartVerify(hwnd); return;
        case IDM_FORMAT:        StartChange(hwnd, orostor::ChangeKind::FormatVolume); return;
        case IDM_INITIALIZE:    StartChange(hwnd, orostor::ChangeKind::InitializeDisk); return;
        case IDM_ERASE:         StartChange(hwnd, orostor::ChangeKind::EraseDisk); return;
        case IDM_REFRESH:       StartRefresh(hwnd); return;
        case IDM_DELETE:        StartChange(hwnd, orostor::ChangeKind::DeletePartition); return;
        case IDM_NEWPART:
            if (g_model.Sel.Kind == SelKind::Disk)
            {
                int free = g_model.LargestFree();
                if (free < 0)
                    return;
                SelectPart(g_model.Sel.Disk, free);
            }
            StartChange(hwnd, orostor::ChangeKind::CreateVolume);
            return;
        case IDM_COPYPATH:
        {
            WCHAR path[32];
            StringCchPrintfW(path, ARRAYSIZE(path), optical ? L"\\\\.\\CdRom%lu" : L"\\\\.\\PhysicalDrive%lu", number);
            CopyText(hwnd, path);
            return;
        }
        case IDM_COPYNUMBER:
        {
            WCHAR num[16];
            StringCchPrintfW(num, ARRAYSIZE(num), L"%lu", number);
            CopyText(hwnd, num);
            return;
        }
        case IDM_COPYVOLPATH:
            CopyText(hwnd, target.GuidPath);
            return;
        case IDM_EJECT:         StartChange(hwnd, orostor::ChangeKind::EjectDisk); return;
        case IDM_LABEL:
        case IDM_PATHS:
            RunVolumeEdit(hwnd, cmd, target, letter);
            return;
    }
    if (cmd >= IDM_VERIFYBASE && cmd < IDM_VERIFYBASE + verifyParts.size())
    {
        ULONGLONG offset = verifyParts[cmd - IDM_VERIFYBASE];
        for (size_t i = 0; i < g_model.Snap.Disks.size(); i++)
        {
            const orostor::Disk &now = g_model.Snap.Disks[i];
            if (now.Id.InstanceId != instance)
                continue;
            for (size_t k = 0; k < now.Parts.size(); k++)
                if (now.Parts[k].Offset == offset && now.Parts[k].Kind != orostor::PartKind::Free)
                {
                    SelectPart((int)i, (int)k);
                    StartVerify(hwnd);
                    return;
                }
        }
    }
}

/* A failed or cancelled elevation says so (a blank-password Run As used to close silently). With
   an action waiting, it is a message box; otherwise the status bar. */
static std::wstring ElevationFailure(HWND hwnd, HRESULT hr, bool loud)
{
    std::wstring text;
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        text = Res(IDS_ELEV_CANCELLED);
    else if (hr == HRESULT_FROM_WIN32(ERROR_ACCOUNT_RESTRICTION) || hr == HRESULT_FROM_WIN32(ERROR_LOGON_FAILURE))
        text = Res(IDS_ELEV_BLANK);
    else
    {
        WCHAR *msg = NULL;
        std::wstring why;
        if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           NULL, (DWORD)hr, 0, (LPWSTR)&msg, 0, NULL) && msg)
        {
            why = msg;
            LocalFree(msg);
        }
        text = Fmt(IDS_ELEV_FAILED, (UINT)hr, why.c_str());
    }
    if (loud)
        MessageBoxW(hwnd, text.c_str(), Res(IDS_APPTITLE).c_str(), MB_OK | MB_ICONWARNING);
    return text;
}

/* "Requires elevation": relaunch as administrator on the same selection, then close */
static ULONG s_selDisk = (ULONG)-1;
static ULONGLONG s_selOffset = (ULONGLONG)-1;

/* The elevated copy is up once its message loop idles (its window exists). It may run as another
   user, so a named event of ours would not reach it. WAIT_FAILED or a timeout keeps this window. */
struct ElevWait
{
    HWND Hwnd;
    HANDLE Process;
};
static DWORD WINAPI ElevWaitThread(LPVOID param)
{
    ElevWait *w = (ElevWait *)param;
    DWORD idle = WaitForInputIdle(w->Process, 20000), code = 0;
    bool alive = GetExitCodeProcess(w->Process, &code) && code == STILL_ACTIVE;
    DWORD result = idle == 0 && alive ? ERROR_SUCCESS : alive ? ERROR_TIMEOUT : ERROR_PROCESS_ABORTED;
    CloseHandle(w->Process);
    PostMessageW(w->Hwnd, WM_DU_ELEVATED, (WPARAM)result, 0);
    delete w;
    return 0;
}

static void Elevate(HWND hwnd)
{
    if (g_model.Elevated || s_elevating)
        return;
    WCHAR self[MAX_PATH * 2], params[64];
    if (!GetModuleFileNameW(NULL, self, ARRAYSIZE(self)))
        return;
    const orostor::Snapshot &snap = g_model.Snap;
    params[0] = 0;
    if (g_model.Sel.Disk >= 0 && g_model.Sel.Disk < (int)snap.Disks.size() && !snap.Disks[g_model.Sel.Disk].IsOptical)
    {
        const orostor::Disk &d = snap.Disks[g_model.Sel.Disk];
        if (g_model.Sel.Kind == SelKind::Part && g_model.Sel.Part >= 0 && g_model.Sel.Part < (int)d.Parts.size())
            StringCchPrintfW(params, ARRAYSIZE(params), L"/select %lu:%I64u", d.Id.Number, d.Parts[g_model.Sel.Part].Offset);
        else
            StringCchPrintfW(params, ARRAYSIZE(params), L"/select %lu", d.Id.Number);
    }
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = self;
    sei.lpParameters = params;
    sei.nShow = SW_SHOWNORMAL;
    /* close only when an elevated copy really started: the Orosi Run As dialog returns success
       with no process when it is cancelled or the logon fails */
    SetLastError(ERROR_SUCCESS);
    BOOL ok = ShellExecuteExW(&sei);
    DWORD err = GetLastError();
    if (ok && sei.hProcess)
    {
        /* wait for the elevated window off the UI thread (a cold start can take seconds) */
        ElevWait *w = new ElevWait{ hwnd, sei.hProcess };
        HANDLE t = CreateThread(NULL, 0, ElevWaitThread, w, 0, NULL);
        if (t)
        {
            CloseHandle(t);
            s_elevating = true;
            g_model.Note = Res(IDS_ELEV_WAITING);
            ViewsRefresh();
            return;
        }
        err = GetLastError();
        CloseHandle(sei.hProcess);
        delete w;
        ok = FALSE;
    }
    g_model.Note = ElevationFailure(hwnd, HRESULT_FROM_WIN32(ok || !err ? ERROR_CANCELLED : err), true);
    ViewsRefresh();
}

/* a greyed menu item says why in the status bar (menus have no tooltips) */
static std::wstring MenuReason(UINT id)
{
    Cmd c = CmdCount;
    if (id >= IDC_ACTION && id < IDC_ACTION + CmdCount)
        c = (Cmd)(id - IDC_ACTION);
    switch (id)
    {
        case IDM_MOUNT: c = CmdMount; break;
        case IDM_UNMOUNT: c = CmdUnmount; break;
        case IDM_FIRSTAIDVOL: c = CmdFirstAid; break;
        case IDM_FORMAT: c = CmdFormat; break;
        case IDM_INITIALIZE: c = CmdInitialize; break;
        case IDM_ERASE: c = CmdErase; break;
        case IDM_EJECT: c = CmdEject; break;
        case IDM_IMAGE: return Res(IDS_WHY_IMAGES);
        case IDM_ONLINE: return Res(IDS_WHY_ONLINE);
        case IDM_MOUNTALL:
        case IDM_UNMOUNTALL: return Res(IDS_WHY_MOUNTALL);
        case IDM_NEWPART: return Res(IDS_WHY_NOFREE);
        case IDM_LABEL: return Res(IDS_WHY_NOVOLUME);
        case IDM_PATHS:
        case IDM_DELETE: return Res(IDS_WHY_PROTECTED);
    }
    if (c != CmdCount)
        for (const ActionVM &a : g_model.Actions())
            if (a.Id == c)
                return a.Reason;
    return std::wstring();
}

struct BrokerStart
{
    HWND Hwnd;
    std::wstring Name;
    HANDLE Process;
};

static DWORD WINAPI BrokerConnectThread(LPVOID param)
{
    BrokerStart *b = (BrokerStart *)param;
    HRESULT hr = g_broker.Connect(b->Name.c_str(), b->Process, 30000);
    DWORD pid = 0;
    if (SUCCEEDED(hr))
        hr = g_broker.Hello(pid);
    if (SUCCEEDED(hr) && pid != GetProcessId(b->Process))
        hr = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
    if (FAILED(hr))
        g_broker.Close();
    PostMessageW(b->Hwnd, WM_DU_BROKER, (WPARAM)hr, 0);
    delete b;
    return 0;
}

/* Starts "diskutil.exe /broker <name> <our pid>" through consent */
static void StartBroker(HWND hwnd)
{
    if (g_model.Elevated || g_broker.Connected() || InterlockedCompareExchange(&s_brokerStarting, 1, 0) != 0)
        return;
    std::wstring name = orostor::broker::NewPipeName();
    WCHAR self[MAX_PATH * 2], params[96];
    HRESULT hr = S_OK;

    if (name.empty() || !GetModuleFileNameW(NULL, self, ARRAYSIZE(self)))
        hr = E_FAIL;
    else
    {
        StringCchPrintfW(params, ARRAYSIZE(params), L"/broker %s %lu", name.c_str(), GetCurrentProcessId());
        SHELLEXECUTEINFOW sei = { sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        sei.hwnd = hwnd;
        sei.lpVerb = L"runas";
        sei.lpFile = self;
        sei.lpParameters = params;
        sei.nShow = SW_HIDE;
        SetLastError(ERROR_SUCCESS);    /* no stale code when Run As fails without one */
        if (!ShellExecuteExW(&sei) || !sei.hProcess)
            hr = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_CANCELLED);
        else
        {
            if (s_brokerProcess)
                CloseHandle(s_brokerProcess);
            s_brokerProcess = sei.hProcess;
            BrokerStart *b = new BrokerStart{ hwnd, name, sei.hProcess };
            HANDLE t = CreateThread(NULL, 0, BrokerConnectThread, b, 0, NULL);
            if (t)
            {
                CloseHandle(t);
                return;
            }
            delete b;
            hr = HRESULT_FROM_WIN32(GetLastError());
        }
    }
    PostMessageW(hwnd, WM_DU_BROKER, (WPARAM)hr, 0);
}

static void CALLBACK OnDeviceChange(void *context)
{
    PostMessageW((HWND)context, WM_DU_CHANGED, 0, 0);
}

static bool IsElevated()
{
    HANDLE token;
    TOKEN_ELEVATION e = {};
    DWORD size;
    bool r = false;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size))
            r = e.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return r;
}

static int WindowDpi(HWND hwnd)
{
    typedef UINT (WINAPI *PGETDPI)(HWND);
    static PGETDPI get = (PGETDPI)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    if (get && hwnd)
        return (int)get(hwnd);
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return dpi;
}

static void ApplyTheme(HWND hwnd)
{
    BOOL dark = ThemeSystemDark();
    ThemeLoad(dark != FALSE, WindowDpi(hwnd));
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

static int SideWidth(int client)
{
    int side = client * 30 / 100;
    if (side > Sc(276))
        side = Sc(276);
    if (side < Sc(190))
        side = Sc(190);
    return side;
}

static void Layout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int side = SideWidth(rc.right), tb = Sc(62), status = Sc(28);
    SetWindowPos(g_sidebar, NULL, 0, 0, side, rc.bottom, SWP_NOZORDER);
    SetWindowPos(g_toolbar, NULL, side, 0, rc.right - side, tb, SWP_NOZORDER);
    SetWindowPos(g_content, NULL, side, tb, rc.right - side, rc.bottom - tb - status, SWP_NOZORDER);
}

static void PaintStatus(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    RECT bar = { SideWidth(rc.right), rc.bottom - Sc(28), rc.right, rc.bottom };
    SetDCBrushColor(dc, g_theme.Win);
    FillRect(dc, &bar, (HBRUSH)GetStockObject(DC_BRUSH));
    RECT line = { bar.left, bar.top, bar.right, bar.top + 1 };
    SetDCBrushColor(dc, g_theme.Line);
    FillRect(dc, &line, (HBRUSH)GetStockObject(DC_BRUSH));
    RECT text = { bar.left + Sc(18), bar.top, bar.right - Sc(18), bar.bottom };
    DrawText1(dc, g_model.Status(), text, g_theme.Small, g_theme.Faint, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
        case WM_CREATE:
            g_main = hwnd;
            ApplyTheme(hwnd);
            SidebarCreate(hwnd);
            ToolbarCreate(hwnd);
            ContentCreate(hwnd);
            ViewsRetheme();
            if (FAILED(s_watcher.Start(OnDeviceChange, hwnd)))
            {
                /* WM_DEVICECHANGE below still refreshes; the watcher only adds volume arrivals */
            }
            StartRefresh(hwnd);
            return 0;
        case WM_SIZE:
            Layout(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        case WM_GETMINMAXINFO:
            /* small enough for 1024x768 at 150% (683x512 logical): the toolbar overflows instead */
            ((MINMAXINFO *)lp)->ptMinTrackSize.x = Sc(560);
            ((MINMAXINFO *)lp)->ptMinTrackSize.y = Sc(400);
            return 0;
        case WM_PAINT:
            PaintStatus(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SETFOCUS:
            SetFocus(g_sidebar);
            return 0;
        case WM_DU_MODEL:
        {
            Result *r = (Result *)lp;
            g_model.Replace(r->Snap, r->Health);
            delete r;
            if (s_selDisk != (ULONG)-1)
            {
                /* relaunched elevated: back on the selection the user had */
                for (size_t i = 0; i < g_model.Snap.Disks.size(); i++)
                {
                    const orostor::Disk &d = g_model.Snap.Disks[i];
                    if (d.IsOptical || d.Id.Number != s_selDisk)
                        continue;
                    Selection sel;
                    sel.Kind = SelKind::Disk;
                    sel.Disk = (int)i;
                    for (size_t k = 0; k < d.Parts.size(); k++)
                        if (d.Parts[k].Offset == s_selOffset)
                        {
                            sel.Kind = SelKind::Part;
                            sel.Part = (int)k;
                        }
                    g_model.Select(sel);
                }
                s_selDisk = (ULONG)-1;
            }
            ViewsRefresh();
            return 0;
        }
        case WM_DU_BROKER:
        {
            HRESULT hr = (HRESULT)wp;
            InterlockedExchange(&s_brokerStarting, 0);
            g_model.BrokerConnected = SUCCEEDED(hr);
            g_model.Note = SUCCEEDED(hr) ? std::wstring() : ElevationFailure(hwnd, hr, s_pending != NULL);
            if (s_pending)
            {
                Op *o = s_pending;
                s_pending = NULL;
                if (SUCCEEDED(hr))
                {
                    if (o->Kind == OpChange && s_brokerProcess)
                        AllowSetForegroundWindow(GetProcessId(s_brokerProcess));
                    RunOp(o);
                }
                else
                    delete o;
            }
            ViewsRefresh();
            if (SUCCEEDED(hr))
                StartRefresh(hwnd);
            return 0;
        }
        case WM_DU_VERIFYDONE:
        {
            VerifyJob *job = (VerifyJob *)lp;
            g_model.Note = Res(IDS_FA_DONE);
            ViewsRefresh();
            ShowFirstAid(hwnd, job->Name, (HRESULT)wp, job->Result);
            delete job;
            if (s_closePending && !s_opsRunning)
            {
                DestroyWindow(hwnd);
                return 0;
            }
            StartRefresh(hwnd);
            return 0;
        }
        case WM_DU_OPDONE:
        {
            HRESULT hr = (HRESULT)wp;
            UINT id = LOWORD(lp);
            WCHAR old[3] = { (WCHAR)HIWORD(lp), L':', 0 };
            if (id == IDS_ERR_LOSTLETTER)
                g_model.Note = Fmt(id, old);
            else
                g_model.Note = SUCCEEDED(hr) ? Res(id) : OpError(hr);
            ViewsRefresh();
            /* eject, erase and initialize outcomes are what the user waits for: say them where
               they cannot be missed, since the status bar can be hidden; so is any failure */
            if (id == IDS_DONE_EJECT || id == IDS_DONE_ERASE || id == IDS_DONE_INIT ||
                (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)))
                MessageBoxW(hwnd, g_model.Note.c_str(), Res(IDS_APPTITLE).c_str(),
                            MB_OK | (SUCCEEDED(hr) ? MB_ICONINFORMATION : MB_ICONWARNING));
            if (s_closePending && !s_opsRunning)
            {
                DestroyWindow(hwnd);
                return 0;
            }
            StartRefresh(hwnd);
            return 0;
        }
        case WM_DU_CHANGED:
            SetTimer(hwnd, IDT_COALESCE, 600, NULL);
            return 0;
        case WM_DU_ELEVATED:
            s_elevating = false;
            if (wp == ERROR_SUCCESS)
            {
                /* an operation already running here finishes and reports first */
                if (s_opsRunning)
                    s_closePending = true;
                else
                    DestroyWindow(hwnd);
                return 0;
            }
            g_model.Note = ElevationFailure(hwnd, HRESULT_FROM_WIN32((DWORD)wp), true);
            ViewsRefresh();
            return 0;
        case WM_MENUSELECT:
        {
            UINT flags = HIWORD(wp);
            std::wstring hint;
            if (lp && flags != 0xFFFF && !(flags & MF_POPUP) && (flags & (MF_GRAYED | MF_DISABLED)))
                hint = MenuReason(LOWORD(wp));
            if (hint != g_model.Hint)
            {
                g_model.Hint = hint;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE)
                SetTimer(hwnd, IDT_COALESCE, 600, NULL);
            return TRUE;
        case WM_TIMER:
            if (wp == IDT_COALESCE)
            {
                KillTimer(hwnd, IDT_COALESCE);
                StartRefresh(hwnd);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDC_REFRESH)
                StartRefresh(hwnd);
            else if (LOWORD(wp) == IDM_DELETE)
                StartChange(hwnd, orostor::ChangeKind::DeletePartition);
            else if (LOWORD(wp) == IDC_ACTION + CmdPartition)
            {
                /* on a disk: a new volume in its largest free region */
                if (g_model.Sel.Kind == SelKind::Disk && g_model.LargestFree() >= 0)
                    SelectPart(g_model.Sel.Disk, g_model.LargestFree());
                StartChange(hwnd, orostor::ChangeKind::CreateVolume);
            }
            else if (LOWORD(wp) == IDC_ACTION + CmdInfo)
                ViewsShowDetails();
            else if (LOWORD(wp) == IDC_ACTION + CmdMore)
                ShowMoreMenu(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            else if (LOWORD(wp) == IDC_ACTION + CmdEject)
                StartChange(hwnd, orostor::ChangeKind::EjectDisk);
            else if (LOWORD(wp) == IDC_ACTION + CmdElevate)
                Elevate(hwnd);
            else if (LOWORD(wp) == IDC_ACTION + CmdErase)
                StartChange(hwnd, orostor::ChangeKind::EraseDisk);
            else if (LOWORD(wp) == IDC_ACTION + CmdInitialize)
                StartChange(hwnd, orostor::ChangeKind::InitializeDisk);
            else if (LOWORD(wp) == IDC_ACTION + CmdFirstAid)
                StartVerify(hwnd);
            else if (LOWORD(wp) == IDC_ACTION + CmdFormat)
                StartChange(hwnd, orostor::ChangeKind::FormatVolume);
            else if (LOWORD(wp) == IDC_ACTION + CmdMount)
                StartChange(hwnd, orostor::ChangeKind::MountVolume);
            else if (LOWORD(wp) == IDC_ACTION + CmdUnmount)
                StartChange(hwnd, orostor::ChangeKind::UnmountVolume);
            else if (LOWORD(wp) == IDC_MORE)
                ShowMoreMenu(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            else if (LOWORD(wp) == IDC_CTXMENU)
                ShowContextMenu(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            else if (LOWORD(wp) == IDC_BROKER)
                StartBroker(hwnd);
            else if (LOWORD(wp) == IDC_FIND)
                SetFocus(GetDlgItem(g_sidebar, IDC_FIND));
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0)
            {
                ApplyTheme(hwnd);
                ViewsRetheme();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case 0x02E0: /* WM_DPICHANGED */
        {
            const RECT *r = (const RECT *)lp;
            ThemeLoad(g_theme.Dark, HIWORD(wp));
            SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            ViewsRetheme();
            return 0;
        }
        case WM_DESTROY:
            s_watcher.Stop();
            g_broker.Close();       /* the broker exits when its client or this process goes */
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE prev, LPWSTR cmd, int show)
{
    UNREFERENCED_PARAMETER(prev);
    g_hinst = hinst;

    /* elevated helper role: "/broker <pipe name> <caller pid>", no window */
    if (cmd && wcsncmp(cmd, L"/broker ", 8) == 0)
    {
        WCHAR name[64] = L"";
        const WCHAR *p = cmd + 8, *sp = wcschr(p, L' ');
        if (!sp || sp - p >= (ptrdiff_t)ARRAYSIZE(name))
            return 2;
        StringCchCopyNW(name, ARRAYSIZE(name), p, sp - p);
        DWORD pid = wcstoul(sp + 1, NULL, 10);
        /* the confirmation window needs the theme and GDI+ in this process too */
        INITCOMMONCONTROLSEX bicc = { sizeof(bicc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
        InitCommonControlsEx(&bicc);
        ULONG_PTR bgdiplus;
        Gdiplus::GdiplusStartupInput bgsi;
        Gdiplus::GdiplusStartup(&bgdiplus, &bgsi, NULL);
        HDC bdc = GetDC(NULL);
        ThemeLoad(ThemeSystemDark(), GetDeviceCaps(bdc, LOGPIXELSX));
        ReleaseDC(NULL, bdc);
        int rc = orostor::broker::RunServer(name, pid, orostor::broker::IdleTimeoutMs, true, BrokerConfirm, NULL);
        ThemeFree();
        Gdiplus::GdiplusShutdown(bgdiplus);
        return rc;
    }

    if (cmd && wcsncmp(cmd, L"/select ", 8) == 0)
    {
        WCHAR *end = NULL;
        s_selDisk = wcstoul(cmd + 8, &end, 10);
        if (end && *end == L':')
            s_selOffset = _wcstoui64(end + 1, NULL, 10);
    }

    typedef BOOL (WINAPI *PSETCTX)(HANDLE);
    PSETCTX setCtx = (PSETCTX)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!setCtx || !setCtx((HANDLE)-4 /* PER_MONITOR_AWARE_V2 */))
        SetProcessDPIAware();

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    ULONG_PTR gdiplus;
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&gdiplus, &gsi, NULL);

    g_model.Elevated = IsElevated();
    if (g_model.Elevated)
        orostor::SweepTempLetters();    /* letters a crashed check left behind */

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = MainProc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(IDI_MAIN));
    wc.hIconSm = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(IDI_MAIN), IMAGE_ICON, 16, 16, LR_SHARED);
    wc.lpszClassName = DU_MAIN_CLASS;
    RegisterClassExW(&wc);

    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    HWND hwnd = CreateWindowExW(0, DU_MAIN_CLASS, Res(IDS_APPTITLE).c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1280, dpi, 96), MulDiv(800, dpi, 96),
                                NULL, NULL, hinst, NULL);
    if (!hwnd)
        return 1;
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    HACCEL accel = LoadAcceleratorsW(hinst, MAKEINTRESOURCEW(IDA_MAIN));
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (!TranslateAcceleratorW(hwnd, accel, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    ThemeFree();
    Gdiplus::GdiplusShutdown(gdiplus);
    return (int)msg.wParam;
}
