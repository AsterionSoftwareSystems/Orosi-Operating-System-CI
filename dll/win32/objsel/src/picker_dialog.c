/*
 * PROJECT:     Orosi object picker (objsel.dll)
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Select Users or Groups: the dialog, Object Types, Locations, Advanced search, Name Not Found
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Layout and behaviour measured on Windows 11 26100 (local computer scope). Clean-room.
 */
#include "picker.h"
#include "resource.h"
#include <commctrl.h>
#include <windowsx.h>
#include <strsafe.h>

extern HINSTANCE PickModule;

typedef struct _PICK_STATE
{
    const PICK_OPTIONS *Options;
    ULONG Allowed, Types;      /* object types allowed by the caller / currently selected */
    PICK_LIST Selected;        /* accounts resolved so far, in the order of the edit text */
    HWND Dialog;
    HIMAGELIST Icons;
} PICK_STATE;

static void LoadString_(UINT id, PWSTR out, SIZE_T cch)
{
    if (!LoadStringW(PickModule, id, out, (int)cch)) *out = 0;
}

/* "Users", "Users or Built-in security principals", "Users, Groups, or Built-in security principals". */
static void TypeText(ULONG types, PWSTR out, SIZE_T cch)
{
    static const struct { ULONG Type; UINT Id; } order[] =
    {
        { PICK_TYPE_USERS, IDS_PICK_TYPE_USERS }, { PICK_TYPE_GROUPS, IDS_PICK_TYPE_GROUPS },
        { PICK_TYPE_COMPUTERS, IDS_PICK_TYPE_COMPUTERS }, { PICK_TYPE_BUILTIN, IDS_PICK_TYPE_BUILTIN },
    };
    WCHAR part[64], orw[16];
    ULONG i, count = 0, k = 0;
    *out = 0;
    for (i = 0; i < ARRAYSIZE(order); i++) if (types & order[i].Type) count++;
    LoadString_(IDS_PICK_OR, orw, ARRAYSIZE(orw));
    for (i = 0; i < ARRAYSIZE(order); i++)
    {
        if (!(types & order[i].Type)) continue;
        LoadString_(order[i].Id, part, ARRAYSIZE(part));
        if (k)
        {
            if (count == 2) { StringCchCatW(out, cch, L" "); StringCchCatW(out, cch, orw); StringCchCatW(out, cch, L" "); }
            else { StringCchCatW(out, cch, L", "); if (k == count - 1) { StringCchCatW(out, cch, orw); StringCchCatW(out, cch, L" "); } }
        }
        StringCchCatW(out, cch, part);
        k++;
    }
}

static void TitleText(ULONG types, PWSTR out, SIZE_T cch)
{
    UINT id;
    ULONG principal = types & (PICK_TYPE_USERS | PICK_TYPE_GROUPS | PICK_TYPE_COMPUTERS);
    if (principal == PICK_TYPE_USERS || principal == 0) id = IDS_PICK_TITLE_USERS;
    else if (principal == PICK_TYPE_GROUPS) id = IDS_PICK_TITLE_GROUPS;
    else if (principal == (PICK_TYPE_USERS | PICK_TYPE_GROUPS)) id = IDS_PICK_TITLE_USERS_GROUPS;
    else if (principal == PICK_TYPE_COMPUTERS) id = IDS_PICK_TITLE_COMPUTERS;
    else id = IDS_PICK_TITLE_ALL;
    LoadString_(id, out, cch);
}

static int IconIndexOf(SID_NAME_USE use)
{
    switch (use)
    {
    case SidTypeUser: return 0;
    case SidTypeGroup: case SidTypeAlias: return 1;
    case SidTypeComputer: return 3;
    case SidTypeWellKnownGroup: return 2;
    default: return 4;
    }
}

static HIMAGELIST MakeIcons(HWND h)
{
    int cx = GetSystemMetrics(SM_CXSMICON);
    HIMAGELIST il = ImageList_Create(cx, cx, ILC_COLOR32 | ILC_MASK, 6, 0);
    UINT ids[] = { IDI_PICK_USER, IDI_PICK_GROUP, IDI_PICK_BUILTIN, IDI_PICK_COMPUTER, IDI_PICK_OTHER };
    ULONG i;
    if (!il) return NULL;
    for (i = 0; i < ARRAYSIZE(ids); i++)
    {
        HICON icon = (HICON)LoadImageW(PickModule, MAKEINTRESOURCEW(ids[i]), IMAGE_ICON, cx, cx, LR_DEFAULTCOLOR);
        ImageList_AddIcon(il, icon);
        if (icon) DestroyIcon(icon);
    }
    (void)h;
    return il;
}

/* ---- Object Types ---- */
typedef struct _TYPES_MODEL { PICK_STATE *State; ULONG Result; } TYPES_MODEL;

static INT_PTR CALLBACK TypesProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    TYPES_MODEL *m = (TYPES_MODEL *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        static const struct { ULONG Type; UINT Id; int Icon; } rows[] =
        {
            { 0, IDS_PICK_TYPE_OTHER, 4 }, { PICK_TYPE_BUILTIN, IDS_PICK_TYPE_BUILTIN, 2 },
            { PICK_TYPE_COMPUTERS, IDS_PICK_TYPE_COMPUTERS, 3 }, { PICK_TYPE_GROUPS, IDS_PICK_TYPE_GROUPS, 1 },
            { PICK_TYPE_USERS, IDS_PICK_TYPE_USERS, 0 },
        };
        HWND lv = GetDlgItem(h, IDC_PICK_TYPES_LIST);
        LVCOLUMNW col = { LVCF_WIDTH };
        ULONG i; int n = 0;
        m = (TYPES_MODEL *)l;
        SetWindowLongPtrW(h, DWLP_USER, l);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        ListView_SetImageList(lv, m->State->Icons, LVSIL_SMALL);
        col.cx = 400;
        ListView_InsertColumn(lv, 0, &col);
        for (i = 0; i < ARRAYSIZE(rows); i++)
        {
            WCHAR text[64];
            LVITEMW it = { LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM };
            if (rows[i].Type && !(m->State->Allowed & rows[i].Type)) continue;
            LoadString_(rows[i].Id, text, ARRAYSIZE(text));
            it.iItem = n; it.pszText = text; it.iImage = rows[i].Icon; it.lParam = rows[i].Type;
            ListView_InsertItem(lv, &it);
            ListView_SetCheckState(lv, n, rows[i].Type ? (m->State->Types & rows[i].Type) != 0 : TRUE);
            n++;
        }
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK)
        {
            HWND lv = GetDlgItem(h, IDC_PICK_TYPES_LIST);
            int i, n = ListView_GetItemCount(lv);
            ULONG types = 0;
            for (i = 0; i < n; i++)
            {
                LVITEMW it = { LVIF_PARAM }; it.iItem = i;
                ListView_GetItem(lv, &it);
                if (it.lParam && ListView_GetCheckState(lv, i)) types |= (ULONG)it.lParam;
            }
            if (!types)
            {
                WCHAR text[256];
                LoadString_(IDS_PICK_NO_TYPES, text, ARRAYSIZE(text));
                MessageBoxW(h, text, L"", MB_ICONWARNING);
                return TRUE;
            }
            m->Result = types;
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

/* ---- Locations: the target computer only (no directory) ---- */
static INT_PTR CALLBACK LocationsProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_INITDIALOG)
    {
        PICK_STATE *s = (PICK_STATE *)l;
        HWND tree = GetDlgItem(h, IDC_PICK_LOC_TREE);
        TVINSERTSTRUCTW ins = { 0 };
        ins.hParent = TVI_ROOT; ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
        ins.item.pszText = s->Options->Target; ins.item.iImage = ins.item.iSelectedImage = 3;
        TreeView_SetImageList(tree, s->Icons, TVSIL_NORMAL);
        TreeView_SelectItem(tree, TreeView_InsertItem(tree, &ins));
        return TRUE;
    }
    if (msg == WM_COMMAND && (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL)) { EndDialog(h, LOWORD(w)); return TRUE; }
    return FALSE;
}

/* ---- Name Not Found ---- */
typedef struct _NF_MODEL { PCWSTR Name; ULONG Types; BOOL Remove; WCHAR Corrected[256]; } NF_MODEL;

static INT_PTR CALLBACK NotFoundProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    NF_MODEL *m = (NF_MODEL *)GetWindowLongPtrW(h, DWLP_USER);
    if (msg == WM_INITDIALOG)
    {
        WCHAR fmt[512], text[1024], types[128];
        m = (NF_MODEL *)l;
        SetWindowLongPtrW(h, DWLP_USER, l);
        LoadString_(IDS_PICK_NOT_FOUND, fmt, ARRAYSIZE(fmt));
        TypeText(m->Types, types, ARRAYSIZE(types));
        StringCchPrintfW(text, ARRAYSIZE(text), fmt, types, m->Name);
        SetDlgItemTextW(h, IDC_PICK_NF_TEXT, text);
        SetDlgItemTextW(h, IDC_PICK_NF_NAME, m->Name);
        CheckRadioButton(h, IDC_PICK_NF_CORRECT, IDC_PICK_NF_REMOVE, IDC_PICK_NF_CORRECT);
        return TRUE;
    }
    if (msg != WM_COMMAND || !m) return FALSE;
    if (LOWORD(w) == IDC_PICK_NF_CORRECT || LOWORD(w) == IDC_PICK_NF_REMOVE)
        EnableWindow(GetDlgItem(h, IDC_PICK_NF_NAME), IsDlgButtonChecked(h, IDC_PICK_NF_CORRECT) == BST_CHECKED);
    if (LOWORD(w) == IDOK)
    {
        m->Remove = IsDlgButtonChecked(h, IDC_PICK_NF_REMOVE) == BST_CHECKED;
        GetDlgItemTextW(h, IDC_PICK_NF_NAME, m->Corrected, ARRAYSIZE(m->Corrected));
        EndDialog(h, IDOK); return TRUE;
    }
    if (LOWORD(w) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
    return FALSE;
}

/* ---- Advanced: Common Queries + Find Now ---- */
typedef struct _ADV_MODEL { PICK_STATE *State; PICK_LIST Results; PICK_LIST Chosen; } ADV_MODEL;

static void AdvFill(HWND h, ADV_MODEL *m)
{
    HWND lv = GetDlgItem(h, IDC_PICK_ADV_RESULTS);
    ULONG i;
    ListView_DeleteAllItems(lv);
    for (i = 0; i < m->Results.Count; i++)
    {
        PICK_ACCOUNT *a = &m->Results.Items[i];
        LVITEMW it = { LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM };
        it.iItem = (int)i; it.pszText = a->Name; it.iImage = IconIndexOf(a->Use); it.lParam = (LPARAM)i;
        ListView_InsertItem(lv, &it);
        /* In Folder: the computer for its own accounts, blank for built-in principals (as Windows shows) */
        ListView_SetItemText(lv, (int)i, 1, a->Use == SidTypeWellKnownGroup ? (PWSTR)L"" : a->Domain);
    }
}

static void AdvFind(HWND h, ADV_MODEL *m)
{
    WCHAR name[256], desc[256];
    BOOL exact = ComboBox_GetCurSel(GetDlgItem(h, IDC_PICK_ADV_NAME_OP)) == 1;
    BOOL descExact = ComboBox_GetCurSel(GetDlgItem(h, IDC_PICK_ADV_DESC_OP)) == 1;
    BOOL disabledOnly = IsDlgButtonChecked(h, IDC_PICK_ADV_DISABLED) == BST_CHECKED;
    PICK_LIST all = { 0 };
    ULONG i;
    GetDlgItemTextW(h, IDC_PICK_ADV_NAME, name, ARRAYSIZE(name));
    GetDlgItemTextW(h, IDC_PICK_ADV_DESC, desc, ARRAYSIZE(desc));
    PickListFree(&m->Results);
    if (!PickEnumerate(m->State->Options, m->State->Types, name, exact, &all)) { PickListFree(&all); return; }
    for (i = 0; i < all.Count; i++)
    {
        PICK_ACCOUNT *a = &all.Items[i];
        BOOL keep = TRUE;
        if (*desc)
            keep = descExact ? _wcsicmp(a->Description, desc) == 0 : _wcsnicmp(a->Description, desc, wcslen(desc)) == 0;
        if (keep && disabledOnly) keep = a->Disabled;
        if (keep) PickListAdd(&m->Results, a->Name, a->Domain, a->Description, a->Sid, a->Use, a->Disabled);
    }
    PickListFree(&all);
    AdvFill(h, m);
}

static INT_PTR CALLBACK AdvancedProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    ADV_MODEL *m = (ADV_MODEL *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        WCHAR text[256];
        HWND lv = GetDlgItem(h, IDC_PICK_ADV_RESULTS), tab = GetDlgItem(h, IDC_PICK_ADV_TAB);
        TCITEMW ti = { TCIF_TEXT };
        LVCOLUMNW col = { LVCF_TEXT | LVCF_WIDTH };
        int i;
        m = (ADV_MODEL *)l;
        SetWindowLongPtrW(h, DWLP_USER, l);
        TitleText(m->State->Types, text, ARRAYSIZE(text));
        {
            WCHAR fmt[128], title[256];
            LoadString_(IDS_PICK_ADV_TITLE, fmt, ARRAYSIZE(fmt));
            StringCchPrintfW(title, ARRAYSIZE(title), fmt, text);
            SetWindowTextW(h, title);
        }
        TypeText(m->State->Types, text, ARRAYSIZE(text));
        SetDlgItemTextW(h, IDC_PICK_ADV_TYPE, text);
        SetDlgItemTextW(h, IDC_PICK_ADV_LOCATION, m->State->Options->Target);
        ti.pszText = (PWSTR)L"Common Queries";
        TabCtrl_InsertItem(tab, 0, &ti);
        for (i = 0; i < 2; i++)
        {
            HWND cb = GetDlgItem(h, i ? IDC_PICK_ADV_DESC_OP : IDC_PICK_ADV_NAME_OP);
            LoadString_(IDS_PICK_STARTS_WITH, text, ARRAYSIZE(text)); ComboBox_AddString(cb, text);
            LoadString_(IDS_PICK_IS_EXACTLY, text, ARRAYSIZE(text)); ComboBox_AddString(cb, text);
            ComboBox_SetCurSel(cb, 0);
        }
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT);
        ListView_SetImageList(lv, m->State->Icons, LVSIL_SMALL);
        LoadString_(IDS_PICK_COL_NAME, text, ARRAYSIZE(text)); col.pszText = text; col.cx = 150; ListView_InsertColumn(lv, 0, &col);
        LoadString_(IDS_PICK_COL_FOLDER, text, ARRAYSIZE(text)); col.pszText = text; col.cx = 150; ListView_InsertColumn(lv, 1, &col);
        {
            HICON icon = (HICON)LoadImageW(PickModule, MAKEINTRESOURCEW(IDI_PICK_SEARCH), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);
            if (icon) SendDlgItemMessageW(h, IDC_PICK_ADV_ICON, STM_SETICON, (WPARAM)icon, 0);
        }
        EnableWindow(GetDlgItem(h, IDC_PICK_ADV_STOP), FALSE);
        EnableWindow(GetDlgItem(h, IDC_PICK_ADV_COLUMNS), FALSE);
        EnableWindow(GetDlgItem(h, IDC_PICK_ADV_NONEXP), FALSE);
        EnableWindow(GetDlgItem(h, IDC_PICK_ADV_DAYS), FALSE);
        EnableWindow(GetDlgItem(h, IDOK), FALSE);
        if (!m->State->Options->MultiSelect)
            SetWindowLongPtrW(lv, GWL_STYLE, GetWindowLongPtrW(lv, GWL_STYLE) | LVS_SINGLESEL);
        return TRUE;
    }
    case WM_NOTIFY:
    {
        NMHDR *n = (NMHDR *)l;
        if (n->idFrom == IDC_PICK_ADV_RESULTS && n->code == LVN_ITEMCHANGED)
            EnableWindow(GetDlgItem(h, IDOK), ListView_GetSelectedCount(n->hwndFrom) > 0);
        if (n->idFrom == IDC_PICK_ADV_RESULTS && n->code == NM_DBLCLK && ListView_GetSelectedCount(n->hwndFrom))
            SendMessageW(h, WM_COMMAND, IDOK, 0);
        return FALSE;
    }
    case WM_COMMAND:
        if (!m) return FALSE;
        switch (LOWORD(w))
        {
        case IDC_PICK_ADV_FIND: AdvFind(h, m); return TRUE;
        case IDC_PICK_ADV_TYPES:
        {
            TYPES_MODEL tm = { m->State, 0 };
            if (DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_TYPES), h, TypesProc, (LPARAM)&tm) == IDOK)
            {
                WCHAR text[256];
                m->State->Types = tm.Result;
                TypeText(tm.Result, text, ARRAYSIZE(text));
                SetDlgItemTextW(h, IDC_PICK_ADV_TYPE, text);
            }
            return TRUE;
        }
        case IDC_PICK_ADV_LOC: DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_LOCATIONS), h, LocationsProc, (LPARAM)m->State); return TRUE;
        case IDOK:
        {
            HWND lv = GetDlgItem(h, IDC_PICK_ADV_RESULTS);
            int i = -1;
            while ((i = ListView_GetNextItem(lv, i, LVNI_SELECTED)) >= 0)
            {
                LVITEMW it = { LVIF_PARAM }; it.iItem = i;
                ListView_GetItem(lv, &it);
                if ((ULONG)it.lParam < m->Results.Count)
                {
                    PICK_ACCOUNT *a = &m->Results.Items[it.lParam];
                    if (!PickListContainsSid(&m->Chosen, a->Sid))
                        PickListAdd(&m->Chosen, a->Name, a->Domain, a->Description, a->Sid, a->Use, a->Disabled);
                }
            }
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(h, IDCANCEL); return TRUE;
        }
        break;
    case WM_DESTROY: if (m) PickListFree(&m->Results); break;
    }
    return FALSE;
}

/* ---- Main dialog ---- */
static void ShowNames(PICK_STATE *s)
{
    WCHAR text[4096] = L"";
    ULONG i;
    for (i = 0; i < s->Selected.Count; i++)
    {
        PICK_ACCOUNT *a = &s->Selected.Items[i];
        if (i) StringCchCatW(text, ARRAYSIZE(text), L"; ");
        if (*a->Domain && a->Use != SidTypeWellKnownGroup) { StringCchCatW(text, ARRAYSIZE(text), a->Domain); StringCchCatW(text, ARRAYSIZE(text), L"\\"); }
        StringCchCatW(text, ARRAYSIZE(text), a->Name);
    }
    SetDlgItemTextW(s->Dialog, IDC_PICK_NAMES, text);
    EnableWindow(GetDlgItem(s->Dialog, IDOK), s->Selected.Count > 0);
}

/* Resolve the typed names; returns FALSE when the user cancelled a Name Not Found prompt. */
static BOOL CheckNames(PICK_STATE *s)
{
    WCHAR text[4096];
    PWSTR p, next;
    PICK_LIST resolved = { 0 };
    GetDlgItemTextW(s->Dialog, IDC_PICK_NAMES, text, ARRAYSIZE(text));
    for (p = text; p && *p; p = next)
    {
        PICK_ACCOUNT a;
        WCHAR typed[256];
        next = wcschr(p, L';');
        if (next) *next++ = 0;
        StringCchCopyW(typed, ARRAYSIZE(typed), p);
        for (;;)
        {
            PWSTR t = typed; SIZE_T n;
            while (*t == L' ') t++;
            n = wcslen(t); while (n && t[n - 1] == L' ') t[--n] = 0;
            if (!n) break;
            if (PickResolveName(s->Options, s->Types, t, &a))
            {
                if (!PickListContainsSid(&resolved, a.Sid))
                    PickListAdd(&resolved, a.Name, a.Domain, a.Description, a.Sid, a.Use, a.Disabled);
                HeapFree(GetProcessHeap(), 0, a.Name); HeapFree(GetProcessHeap(), 0, a.Domain); HeapFree(GetProcessHeap(), 0, a.Description); HeapFree(GetProcessHeap(), 0, a.Sid);
                break;
            }
            {
                NF_MODEL nf = { t, s->Types, FALSE, L"" };
                if (DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_NOTFOUND), s->Dialog, NotFoundProc, (LPARAM)&nf) != IDOK)
                { PickListFree(&resolved); return FALSE; }
                if (nf.Remove) break;
                StringCchCopyW(typed, ARRAYSIZE(typed), nf.Corrected);
            }
        }
    }
    PickListFree(&s->Selected);
    s->Selected = resolved;
    ShowNames(s);
    return TRUE;
}

static INT_PTR CALLBACK MainProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    PICK_STATE *s = (PICK_STATE *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        WCHAR text[256];
        s = (PICK_STATE *)l;
        s->Dialog = h;
        SetWindowLongPtrW(h, DWLP_USER, l);
        s->Icons = MakeIcons(h);
        TitleText(s->Allowed, text, ARRAYSIZE(text));
        SetWindowTextW(h, text);
        TypeText(s->Types, text, ARRAYSIZE(text));
        SetDlgItemTextW(h, IDC_PICK_TYPE, text);
        SetDlgItemTextW(h, IDC_PICK_LOCATION, s->Options->Target);
        EnableWindow(GetDlgItem(h, IDOK), FALSE);
        EnableWindow(GetDlgItem(h, IDC_PICK_CHECK), FALSE);
        /* the keyboard starts in the names box, as on Windows: type a name, Enter */
        SetFocus(GetDlgItem(h, IDC_PICK_NAMES));
        return FALSE;
    }
    case WM_NOTIFY:
    {
        NMHDR *n = (NMHDR *)l;
        if (n->idFrom == IDC_PICK_NAMES_LABEL && (n->code == NM_CLICK || n->code == NM_RETURN))
        {
            WCHAR text[1024];
            LoadString_(IDS_PICK_EXAMPLES, text, ARRAYSIZE(text));
            MessageBoxW(h, text, L"", MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        return FALSE;
    }
    case WM_COMMAND:
        if (!s) return FALSE;
        switch (LOWORD(w))
        {
        case IDC_PICK_NAMES:
            if (HIWORD(w) == EN_CHANGE)
            {
                BOOL any = GetWindowTextLengthW(GetDlgItem(h, IDC_PICK_NAMES)) > 0;
                EnableWindow(GetDlgItem(h, IDC_PICK_CHECK), any);
                EnableWindow(GetDlgItem(h, IDOK), any);
                PickListFree(&s->Selected); /* edited text: resolved again on Check Names / OK */
            }
            return TRUE;
        case IDC_PICK_TYPES_BUTTON:
        {
            TYPES_MODEL tm = { s, 0 };
            if (DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_TYPES), h, TypesProc, (LPARAM)&tm) == IDOK)
            {
                WCHAR text[256];
                s->Types = tm.Result;
                TypeText(s->Types, text, ARRAYSIZE(text));
                SetDlgItemTextW(h, IDC_PICK_TYPE, text);
            }
            return TRUE;
        }
        case IDC_PICK_LOC_BUTTON: DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_LOCATIONS), h, LocationsProc, (LPARAM)s); return TRUE;
        case IDC_PICK_CHECK: CheckNames(s); return TRUE;
        case IDC_PICK_ADVANCED:
        {
            ADV_MODEL am = { s, { 0 }, { 0 } };
            if (DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_ADVANCED), h, AdvancedProc, (LPARAM)&am) == IDOK)
            {
                ULONG i;
                if (!s->Options->MultiSelect) PickListFree(&s->Selected);
                for (i = 0; i < am.Chosen.Count; i++)
                {
                    PICK_ACCOUNT *a = &am.Chosen.Items[i];
                    if (!PickListContainsSid(&s->Selected, a->Sid))
                        PickListAdd(&s->Selected, a->Name, a->Domain, a->Description, a->Sid, a->Use, a->Disabled);
                }
                ShowNames(s);
            }
            else
            {
                WCHAR text[256];
                TypeText(s->Types, text, ARRAYSIZE(text));
                SetDlgItemTextW(h, IDC_PICK_TYPE, text);
            }
            PickListFree(&am.Chosen);
            return TRUE;
        }
        case IDOK:
            if (!s->Selected.Count && !CheckNames(s)) return TRUE;
            if (!s->Selected.Count) return TRUE;
            if (!s->Options->MultiSelect && s->Selected.Count > 1)
            {
                WCHAR text[256];
                LoadString_(IDS_PICK_ONE_ONLY, text, ARRAYSIZE(text));
                MessageBoxW(h, text, L"", MB_ICONWARNING);
                return TRUE;
            }
            EndDialog(h, IDOK);
            return TRUE;
        case IDCANCEL: EndDialog(h, IDCANCEL); return TRUE;
        }
        break;
    case WM_DESTROY:
        if (s && s->Icons) { ImageList_Destroy(s->Icons); s->Icons = NULL; }
        break;
    }
    return FALSE;
}

HRESULT PickRunDialog(HWND parent, const PICK_OPTIONS *options, PPICK_LIST selected)
{
    PICK_STATE s = { 0 };
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_TAB_CLASSES | ICC_LINK_CLASS };
    INT_PTR r;
    InitCommonControlsEx(&icc);
    s.Options = options;
    s.Allowed = PickAllowedTypes(options);
    s.Types = PickDefaultTypes(options, s.Allowed);
    r = DialogBoxParamW(PickModule, MAKEINTRESOURCEW(IDD_PICK_MAIN), parent, MainProc, (LPARAM)&s);
    if (r == IDOK && s.Selected.Count)
    {
        *selected = s.Selected;
        return S_OK;
    }
    PickListFree(&s.Selected);
    return r == -1 ? HRESULT_FROM_WIN32(GetLastError()) : S_FALSE;
}
