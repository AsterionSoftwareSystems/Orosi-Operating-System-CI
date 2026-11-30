/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared declarations: view model, theme and views
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <strsafe.h>

#include <orostor.h>
#include <orobroker.h>

#include <string>
#include <vector>

#include "resource.h"

/* ---- View model (no HWND, no GDI: a LAML view binds to the same objects later) ---- */

enum class SelKind { None, Disk, Part };

struct Selection
{
    SelKind Kind = SelKind::None;
    int Disk = -1;
    int Part = -1;      /* index into Disk::Parts */
};

enum class RowKind { Group, Disk, Part };

enum IconId { IconDisk, IconDiskPlain, IconOptical, IconUsb, IconVirtual, IconCount };

struct SideRow
{
    RowKind Kind;
    std::wstring Title, Sub, Badge;
    int Disk = -1, Part = -1;
    int Icon = IconDisk;
    int Color = -1;         /* partition palette slot for the dot */
    bool Expanded = false;
    bool Expandable = false;
};

enum class PillKind { Ok, Warn, Bad, Unknown };

struct HeaderVM
{
    int Icon = IconDisk;
    std::wstring Title, Sub;
    PillKind Pill = PillKind::Unknown;
    std::wstring PillText;
};

struct SegmentVM
{
    int Part = -1;
    ULONGLONG Length = 0;
    int Color = -1;         /* -1: free (hatched) */
    double Used = -1;       /* fraction of the region in use, -1 unknown */
    bool Selected = false;
    std::wstring Letter, Label, Sub;
};

struct DetailRow
{
    std::wstring Label, Value;
    bool Muted = false;     /* not available / not applicable */
    bool Mono = false;
};

struct Section
{
    std::wstring Title;
    std::vector<DetailRow> Rows;
};

enum Cmd { CmdInfo, CmdMount, CmdUnmount, CmdPartition, CmdErase, CmdFormat, CmdResize, CmdFirstAid,
           CmdCreateImage, CmdRestore, CmdEject, CmdMore, CmdInitialize, CmdElevate, CmdCount };

struct ActionVM
{
    Cmd Id;
    std::wstring Label;
    bool Enabled = false;
    std::wstring Reason;    /* why it is disabled, shown as a tooltip */
    bool GroupBreak = false;
};

class AppModel
{
public:
    orostor::Snapshot Snap;
    std::vector<orostor::Health> Health;    /* one per disk */
    Selection Sel;
    std::vector<bool> Collapsed;            /* per disk */
    bool Elevated = false;
    bool BrokerConnected = false;
    std::wstring Note;                      /* one-line status note (e.g. broker failure) */
    std::wstring Hint;                      /* why the highlighted menu item is greyed */
    SYSTEMTIME Updated = {};

    void Replace(orostor::Snapshot &snap, std::vector<orostor::Health> &health);   /* takes the contents */
    std::vector<SideRow> Sidebar() const;
    HeaderVM Header() const;
    std::wstring MapTitle() const;
    std::vector<SegmentVM> Map() const;
    bool ShowSpace(ULONGLONG &used, ULONGLONG &total) const;
    std::vector<Section> Details() const;
    std::vector<ActionVM> Actions() const;
    std::wstring Status() const;
    void Select(const Selection &sel);
    /* the selected volume as a change target; false when the selection is not a volume */
    bool SelTarget(orostor::VolumeTarget &target, std::wstring &letter, bool &isProtected) const;
    /* the selection as a destructive change request (kind chosen by the caller) */
    bool SelChange(orostor::ChangeKind kind, orostor::ChangeRequest &request) const;
    /* disk menu helpers for the selected disk */
    std::wstring PartLabel(int disk, size_t part) const;    /* title and letter, as in the sidebar */
    bool CanMountAll(bool unmount) const;
    int LargestFree() const;                                /* index of the largest usable free region, -1 */

private:
    const orostor::Disk *SelDisk() const;
    const orostor::Partition *SelPart() const;
    const orostor::Volume *SelVolume() const;
    std::wstring PartTitle(const orostor::Disk &d, const orostor::Partition &p) const;
    void RememberSelection();
    std::wstring WantInstance;              /* the selection the user made, kept across refreshes */
    ULONGLONG WantOffset = 0;
    SelKind WantKind = SelKind::None;
};

int PartColor(const orostor::Disk &d, size_t index);
std::wstring Res(UINT id);
std::wstring Fmt(UINT id, ...);
std::wstring SizeText(ULONGLONG bytes);
std::wstring BytesText(ULONGLONG bytes);
std::wstring GuidText(const GUID &g);
std::wstring Unavailable(orostor::Avail state, const wchar_t *contract);

/* ---- Theme ---- */

struct Theme
{
    bool Dark;
    COLORREF Win, Side, Card, Card2, Line, Text, Sub, Faint, Accent, Accent2, Cyan, Sel, Ok, Warn, Bad,
             Hatch, Hover, Dis;
    COLORREF Part[8];
    HFONT Body, BodySemi, Small, SmallSemi, Group, Title, Mono;
    int Dpi;
};

extern Theme g_theme;
extern HINSTANCE g_hinst;
extern AppModel g_model;

int Sc(int px);
void ThemeLoad(bool dark, int dpi);
bool ThemeSystemDark();
void ThemeFree();

/* ---- Drawing helpers (GDI+ shapes, GDI text) ---- */

void FillRound(HDC dc, const RECT &r, int radius, COLORREF fill);
void FrameRound(HDC dc, const RECT &r, int radius, COLORREF line, float width);
void FillHatch(HDC dc, const RECT &r, int radius, COLORREF line);
void DrawGlyph(HDC dc, Cmd glyph, const RECT &r, COLORREF color);
void DrawShield(HDC dc, const RECT &r);
void DrawText1(HDC dc, const std::wstring &s, RECT r, HFONT f, COLORREF c, UINT flags);
int TextWidth(HDC dc, const std::wstring &s, HFONT f);
HICON DeviceIcon(int icon, int size);
COLORREF Mix(COLORREF a, COLORREF b, int pctB);

/* ---- Destructive changes ---- */

bool ShowConfirm(HWND owner, const orostor::ChangeRequest &request, const orostor::Proposal &proposal);
bool BrokerConfirm(const orostor::ChangeRequest &request, const orostor::Proposal &proposal, void *context);
bool AskChange(HWND owner, orostor::ChangeRequest &request);
/* Change Drive Letter and Paths: fills request (AddPath / RemovePath / ChangePath) */
bool AskPaths(HWND owner, const std::vector<std::wstring> &paths, orostor::ChangeRequest &request);
void ShowFirstAid(HWND owner, const std::wstring &volumeName, HRESULT hr, const orostor::VerifyResult &r);
std::wstring JournalAppend(const std::wstring &title, const std::vector<std::wstring> &body);

/* ---- Views ---- */

#define WM_DU_MODEL     (WM_APP + 1)    /* lParam: Result* from the worker */
#define WM_DU_CHANGED   (WM_APP + 2)    /* a device interface arrived or left */
#define WM_DU_BROKER    (WM_APP + 3)    /* wParam: HRESULT of the broker connect */
#define IDC_ACTION      500             /* + Cmd: a toolbar action */
#define WM_DU_VERIFYDONE (WM_APP + 5)   /* wParam: HRESULT, lParam: VerifyJob* */
#define WM_DU_OPDONE    (WM_APP + 4)    /* wParam: HRESULT, lParam: string id on success */
#define WM_DU_ELEVATED  (WM_APP + 6)    /* wParam: ERROR_SUCCESS when the elevated copy's window is up */

extern orostor::broker::Client g_broker;

HWND SidebarCreate(HWND parent);
HWND ToolbarCreate(HWND parent);
HWND ContentCreate(HWND parent);
void ViewsRefresh();
void ViewsRetheme();
void ViewsShowDetails();    /* Info: scroll the details into view */
extern HWND g_main, g_sidebar, g_toolbar, g_content;
