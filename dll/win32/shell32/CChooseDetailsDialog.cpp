/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Choose Details dialog (the columns a folder view shows, their order and width)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <uxtheme.h>
#include <reactos/colorscheme.h>
#include "CChooseDetailsDialog.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

struct CHOOSEDETAILS_STATE
{
    CHOOSEDETAILS_ENTRY *Entries;
    UINT Count;
    HWND List;
    BOOL Loading;
    BOOL Dark;
    HBRUSH BackBrush;
    HBRUSH FieldBrush;
    HIMAGELIST RowHeight; // a 1 px wide small image list that sets the 25 px rows Windows 11 uses
};

#define CHOOSEDETAILS_ROW_PX 25

/* Dark application windows (AppsUseLightTheme = 0): the dialog opts in like a Windows program, with the
 * immersive dark frame, the style's dark control classes and dark dialog surfaces */
#define CHOOSEDETAILS_DARK_BACK  RGB(32, 32, 32)
#define CHOOSEDETAILS_DARK_FIELD RGB(43, 43, 43)
#define CHOOSEDETAILS_DARK_TEXT  RGB(255, 255, 255)

static BOOL CALLBACK DarkenChild(HWND hwnd, LPARAM lParam)
{
    WCHAR cls[32];

    if (!GetClassNameW(hwnd, cls, _countof(cls)))
        return TRUE;
    if (!lstrcmpiW(cls, WC_LISTVIEWW))
    {
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
        ListView_SetBkColor(hwnd, CHOOSEDETAILS_DARK_FIELD);
        ListView_SetTextBkColor(hwnd, CHOOSEDETAILS_DARK_FIELD);
        ListView_SetTextColor(hwnd, CHOOSEDETAILS_DARK_TEXT);
    }
    else if (!lstrcmpiW(cls, WC_EDITW))
        SetWindowTheme(hwnd, L"DarkMode_CFD", NULL);
    else if (!lstrcmpiW(cls, WC_BUTTONW) || !lstrcmpiW(cls, WC_SCROLLBARW))
        SetWindowTheme(hwnd, L"DarkMode_Explorer", NULL);
    return TRUE;
}

static void ApplyDark(HWND hwnd, CHOOSEDETAILS_STATE *State)
{
    if (!ShellAppsUseDarkMode())
        return;
    State->Dark = TRUE;
    State->BackBrush = CreateSolidBrush(CHOOSEDETAILS_DARK_BACK);
    State->FieldBrush = CreateSolidBrush(CHOOSEDETAILS_DARK_FIELD);
    SetPropW(hwnd, L"ReactOS.Dwm.ImmersiveDarkMode", (HANDLE)1);
    EnumChildWindows(hwnd, DarkenChild, 0);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static CHOOSEDETAILS_ENTRY *EntryAt(const CHOOSEDETAILS_STATE *State, int Item)
{
    LVITEMW lvi = { LVIF_PARAM };
    lvi.iItem = Item;
    if (Item < 0 || !ListView_GetItem(State->List, &lvi) || lvi.lParam >= State->Count)
        return NULL;
    return &State->Entries[lvi.lParam];
}

static void InsertEntry(const CHOOSEDETAILS_STATE *State, int Item, UINT Index)
{
    LVITEMW lvi = { LVIF_TEXT | LVIF_PARAM };
    lvi.iItem = Item;
    lvi.pszText = State->Entries[Index].Name;
    lvi.lParam = Index;
    Item = ListView_InsertItem(State->List, &lvi);
    ListView_SetCheckState(State->List, Item, State->Entries[Index].Shown);
}

static int CALLBACK CompareNames(LPARAM a, LPARAM b, LPARAM Data)
{
    const CHOOSEDETAILS_STATE *State = (const CHOOSEDETAILS_STATE *)Data;
    return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, State->Entries[a].Name, -1,
                          State->Entries[b].Name, -1) - CSTR_EQUAL;
}

static void UpdateButtons(HWND hwnd, CHOOSEDETAILS_STATE *State)
{
    int item = ListView_GetNextItem(State->List, -1, LVNI_SELECTED);
    const CHOOSEDETAILS_ENTRY *entry = EntryAt(State, item);
    int count = ListView_GetItemCount(State->List);
    BOOL column = entry && CHOOSEDETAILS_CAN_SHOW(entry);
    BOOL shown = entry && ListView_GetCheckState(State->List, item);
    const CHOOSEDETAILS_ENTRY *above = item > 0 ? EntryAt(State, item - 1) : NULL;
    WCHAR text[16];

    // The Name column leads the view: nothing moves above it and it does not move down
    EnableWindow(GetDlgItem(hwnd, IDC_CHOOSEDETAILS_MOVEUP), entry && item > 0 && !(above && above->FolderColumn == 0));
    EnableWindow(GetDlgItem(hwnd, IDC_CHOOSEDETAILS_MOVEDOWN), entry && item < count - 1 && entry->FolderColumn != 0);
    EnableWindow(GetDlgItem(hwnd, IDC_CHOOSEDETAILS_SHOW), column && !shown);
    // The Name column always stays
    EnableWindow(GetDlgItem(hwnd, IDC_CHOOSEDETAILS_HIDE), column && shown && entry->FolderColumn != 0);
    EnableWindow(GetDlgItem(hwnd, IDC_CHOOSEDETAILS_WIDTH), column && shown);
    State->Loading = TRUE;
    wsprintfW(text, L"%u", entry && shown ? entry->Width : 0);
    SetDlgItemTextW(hwnd, IDC_CHOOSEDETAILS_WIDTH, text);
    State->Loading = FALSE;
}

static void MoveSelected(HWND hwnd, CHOOSEDETAILS_STATE *State, int delta)
{
    int item = ListView_GetNextItem(State->List, -1, LVNI_SELECTED);
    int other = item + delta;
    const CHOOSEDETAILS_ENTRY *a = EntryAt(State, item), *b = EntryAt(State, other);
    if (!a || !b)
        return;
    UINT ia = (UINT)(a - State->Entries), ib = (UINT)(b - State->Entries);
    BOOL shownA = ListView_GetCheckState(State->List, item), shownB = ListView_GetCheckState(State->List, other);
    State->Loading = TRUE;
    // Swap the two rows: text, index and check state
    LVITEMW lvi = { LVIF_TEXT | LVIF_PARAM };
    lvi.iItem = item; lvi.pszText = State->Entries[ib].Name; lvi.lParam = ib;
    ListView_SetItem(State->List, &lvi);
    lvi.iItem = other; lvi.pszText = State->Entries[ia].Name; lvi.lParam = ia;
    ListView_SetItem(State->List, &lvi);
    ListView_SetCheckState(State->List, item, shownB);
    ListView_SetCheckState(State->List, other, shownA);
    State->Loading = FALSE;
    ListView_SetItemState(State->List, other, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(State->List, other, FALSE);
    UpdateButtons(hwnd, State);
}

static void SetSelectedShown(HWND hwnd, CHOOSEDETAILS_STATE *State, BOOL Shown)
{
    int item = ListView_GetNextItem(State->List, -1, LVNI_SELECTED);
    const CHOOSEDETAILS_ENTRY *entry = EntryAt(State, item);
    if (!entry || !CHOOSEDETAILS_CAN_SHOW(entry) || (!Shown && entry->FolderColumn == 0))
        return;
    ListView_SetCheckState(State->List, item, Shown);
    UpdateButtons(hwnd, State);
}

static void ReadBack(CHOOSEDETAILS_STATE *State)
{
    UINT count = (UINT)ListView_GetItemCount(State->List);
    CHOOSEDETAILS_ENTRY *ordered = (CHOOSEDETAILS_ENTRY *)LocalAlloc(LPTR, sizeof(*ordered) * State->Count);
    if (!ordered)
        return;
    UINT n = 0;
    for (UINT i = 0; i < count && n < State->Count; i++)
    {
        const CHOOSEDETAILS_ENTRY *entry = EntryAt(State, (int)i);
        if (!entry)
            continue;
        ordered[n] = *entry;
        ordered[n].Shown = CHOOSEDETAILS_CAN_SHOW(entry) && ListView_GetCheckState(State->List, i);
        if (ordered[n].FolderColumn == 0)
            ordered[n].Shown = TRUE;
        n++;
    }
    memcpy(State->Entries, ordered, sizeof(*ordered) * n);
    LocalFree(ordered);
}

static INT_PTR CALLBACK ChooseDetailsDlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CHOOSEDETAILS_STATE *State = (CHOOSEDETAILS_STATE *)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            State = (CHOOSEDETAILS_STATE *)lParam;
            SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)State);
            State->List = GetDlgItem(hwnd, IDC_CHOOSEDETAILS_LIST);
            ListView_SetExtendedListViewStyle(State->List, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
            {
                HDC hdc = GetDC(hwnd);
                int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSY) : 96;
                if (hdc) ReleaseDC(hwnd, hdc);
                State->RowHeight = ImageList_Create(1, MulDiv(CHOOSEDETAILS_ROW_PX, dpi, 96), ILC_COLOR32, 1, 0);
                if (State->RowHeight)
                    ListView_SetImageList(State->List, State->RowHeight, LVSIL_SMALL);
            }
            RECT rc;
            GetClientRect(State->List, &rc);
            LVCOLUMNW col = { LVCF_WIDTH };
            col.cx = rc.right - GetSystemMetrics(SM_CXVSCROLL) - 2;
            ListView_InsertColumn(State->List, 0, &col);

            State->Loading = TRUE;
            // The shown columns first, in the view's order, then everything else by name
            UINT shown = 0;
            for (UINT i = 0; i < State->Count; i++)
                if (State->Entries[i].Shown)
                    InsertEntry(State, (int)shown++, i);
            for (UINT i = 0; i < State->Count; i++)
                if (!State->Entries[i].Shown)
                    InsertEntry(State, 0x7fffffff, i);
            if (ListView_GetItemCount(State->List) > (int)shown)
            {
                // Sort only the tail: temporarily hold the shown rows by sorting everything with
                // the shown rows pinned first (their lParam order is their row order).
                ListView_SortItems(State->List, CompareNames, (LPARAM)State);
                // CompareNames ignores Shown, so put the shown rows back on top in view order
                for (UINT i = 0, row = 0; i < State->Count; i++)
                {
                    if (!State->Entries[i].Shown)
                        continue;
                    LVFINDINFOW find = { LVFI_PARAM };
                    find.lParam = i;
                    int at = ListView_FindItem(State->List, -1, &find);
                    if (at > (int)row)
                    {
                        ListView_DeleteItem(State->List, at);
                        InsertEntry(State, (int)row, i);
                    }
                    row++;
                }
            }
            State->Loading = FALSE;
            if (ListView_GetItemCount(State->List))
                ListView_SetItemState(State->List, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ApplyDark(hwnd, State);
            UpdateButtons(hwnd, State);
            return TRUE;
        }

        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (State && State->Dark)
            {
                SetTextColor((HDC)wParam, CHOOSEDETAILS_DARK_TEXT);
                SetBkColor((HDC)wParam, CHOOSEDETAILS_DARK_BACK);
                return (INT_PTR)State->BackBrush;
            }
            break;

        case WM_CTLCOLOREDIT:
            if (State && State->Dark)
            {
                SetTextColor((HDC)wParam, CHOOSEDETAILS_DARK_TEXT);
                SetBkColor((HDC)wParam, CHOOSEDETAILS_DARK_FIELD);
                return (INT_PTR)State->FieldBrush;
            }
            break;

        case WM_NCDESTROY:
            if (State)
            {
                if (State->BackBrush) DeleteObject(State->BackBrush);
                if (State->FieldBrush) DeleteObject(State->FieldBrush);
                State->BackBrush = State->FieldBrush = NULL;
                if (State->RowHeight) ImageList_Destroy(State->RowHeight);
                State->RowHeight = NULL;
            }
            break;

        case WM_NOTIFY:
        {
            NMHDR *hdr = (NMHDR *)lParam;
            if (!State || hdr->hwndFrom != State->List)
                break;
            if (hdr->code == LVN_ITEMCHANGING && !State->Loading)
            {
                NMLISTVIEW *nm = (NMLISTVIEW *)lParam;
                if ((nm->uChanged & LVIF_STATE) && ((nm->uOldState ^ nm->uNewState) & LVIS_STATEIMAGEMASK))
                {
                    const CHOOSEDETAILS_ENTRY *entry = EntryAt(State, nm->iItem);
                    BOOL check = (nm->uNewState & LVIS_STATEIMAGEMASK) == INDEXTOSTATEIMAGEMASK(2);
                    // Details the view cannot show stay unchecked, Name stays checked
                    if (entry && (!CHOOSEDETAILS_CAN_SHOW(entry) || (!check && entry->FolderColumn == 0)))
                    {
                        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, TRUE);
                        return TRUE;
                    }
                }
            }
            else if (hdr->code == LVN_ITEMCHANGED && !State->Loading)
            {
                UpdateButtons(hwnd, State);
            }
            else if (hdr->code == NM_CUSTOMDRAW)
            {
                NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lParam;
                LRESULT result = CDRF_DODEFAULT;
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT)
                    result = CDRF_NOTIFYITEMDRAW;
                else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
                {
                    const CHOOSEDETAILS_ENTRY *entry = EntryAt(State, (int)cd->nmcd.dwItemSpec);
                    if (entry && !CHOOSEDETAILS_CAN_SHOW(entry))
                        cd->clrText = State->Dark ? RGB(150, 150, 150) : GetSysColor(COLOR_GRAYTEXT);
                }
                SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, result);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
            if (!State)
                break;
            switch (LOWORD(wParam))
            {
                case IDC_CHOOSEDETAILS_MOVEUP:
                    MoveSelected(hwnd, State, -1);
                    return TRUE;
                case IDC_CHOOSEDETAILS_MOVEDOWN:
                    MoveSelected(hwnd, State, 1);
                    return TRUE;
                case IDC_CHOOSEDETAILS_SHOW:
                    SetSelectedShown(hwnd, State, TRUE);
                    return TRUE;
                case IDC_CHOOSEDETAILS_HIDE:
                    SetSelectedShown(hwnd, State, FALSE);
                    return TRUE;
                case IDC_CHOOSEDETAILS_WIDTH:
                    if (HIWORD(wParam) == EN_CHANGE && !State->Loading)
                    {
                        int item = ListView_GetNextItem(State->List, -1, LVNI_SELECTED);
                        CHOOSEDETAILS_ENTRY *entry = EntryAt(State, item);
                        if (entry)
                        {
                            BOOL ok = FALSE;
                            UINT width = GetDlgItemInt(hwnd, IDC_CHOOSEDETAILS_WIDTH, &ok, FALSE);
                            if (ok)
                                entry->Width = min(width, 10000u);
                        }
                    }
                    return TRUE;
                case IDOK:
                    ReadBack(State);
                    EndDialog(hwnd, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(hwnd, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

HRESULT SHELL_ChooseDetailsDialog(HWND hwndOwner, CHOOSEDETAILS_ENTRY *Entries, UINT Count)
{
    CHOOSEDETAILS_STATE state = { Entries, Count, NULL, FALSE, FALSE, NULL, NULL, NULL };
    INT_PTR result = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_CHOOSE_DETAILS), hwndOwner,
                                     ChooseDetailsDlgProc, (LPARAM)&state);
    if (result == IDOK)
        return S_OK;
    if (result == IDCANCEL)
        return S_FALSE;
    ERR("Choose Details dialog failed, error %lu\n", GetLastError());
    return E_FAIL;
}
