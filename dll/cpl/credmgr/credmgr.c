/*
 * PROJECT:     Orosi Credential Manager
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: list, add, edit and remove saved Windows and generic credentials
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <wincred.h>
#include <commctrl.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

static HINSTANCE g_hApplet;

/* What the edit dialog works on */
typedef struct _CREDEDIT
{
    DWORD Type;                         /* CRED_TYPE_DOMAIN_PASSWORD or CRED_TYPE_GENERIC */
    BOOL bExisting;                     /* editing a stored credential: the address is fixed */
    WCHAR szTarget[CRED_MAX_GENERIC_TARGET_NAME_LENGTH + 1];
    WCHAR szUser[CRED_MAX_USERNAME_LENGTH + 1];
    DWORD Persist;
} CREDEDIT, *PCREDEDIT;

static int
MessageRes(HWND hwnd, UINT idText, UINT idTitle, UINT uType)
{
    WCHAR szText[256], szTitle[128];

    LoadStringW(g_hApplet, idText, szText, _countof(szText));
    LoadStringW(g_hApplet, idTitle, szTitle, _countof(szTitle));
    return MessageBoxW(hwnd, szText, szTitle, uType);
}

static VOID
SetItemRes(HWND hList, int iItem, int iSub, UINT idStr)
{
    WCHAR szText[64];

    if (LoadStringW(g_hApplet, idStr, szText, _countof(szText)))
        ListView_SetItemText(hList, iItem, iSub, szText);
}

static UINT
TypeString(DWORD Type)
{
    switch (Type)
    {
        case CRED_TYPE_DOMAIN_PASSWORD:     return IDS_TYPE_WINDOWS;
        case CRED_TYPE_GENERIC:             return IDS_TYPE_GENERIC;
        case CRED_TYPE_DOMAIN_CERTIFICATE:  return IDS_TYPE_CERTIFICATE;
        default:                            return IDS_TYPE_OTHER;
    }
}

static UINT
PersistString(DWORD Persist)
{
    switch (Persist)
    {
        case CRED_PERSIST_SESSION:          return IDS_PERSIST_SESSION;
        case CRED_PERSIST_ENTERPRISE:       return IDS_PERSIST_ENTERPRISE;
        default:                            return IDS_PERSIST_LOCAL;
    }
}

/* The list keeps the credential type in lParam; the address is column 0 */
static VOID
FillList(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    PCREDENTIALW *pCreds = NULL;
    DWORD Count = 0;

    ListView_DeleteAllItems(hList);
    if (CredEnumerateW(NULL, 0, &Count, &pCreds))
    {
        for (DWORD i = 0; i < Count; i++)
        {
            LVITEMW lvi = { 0 };
            int iItem;

            lvi.mask = LVIF_TEXT | LVIF_PARAM;
            lvi.iItem = (int)i;
            lvi.pszText = pCreds[i]->TargetName;
            lvi.lParam = pCreds[i]->Type;
            iItem = ListView_InsertItem(hList, &lvi);
            if (iItem < 0)
                continue;
            ListView_SetItemText(hList, iItem, 1, pCreds[i]->UserName ? pCreds[i]->UserName : L"");
            SetItemRes(hList, iItem, 2, TypeString(pCreds[i]->Type));
            SetItemRes(hList, iItem, 3, PersistString(pCreds[i]->Persist));
        }
        CredFree(pCreds);
    }

    /* An empty store says so in place of a blank table */
    ShowWindow(hList, ListView_GetItemCount(hList) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hDlg, IDC_EMPTY), ListView_GetItemCount(hList) ? SW_HIDE : SW_SHOW);
    SendMessageW(hDlg, WM_COMMAND, MAKEWPARAM(IDC_LIST, LBN_SELCHANGE), 0);
}

static int
SelectedItem(HWND hDlg)
{
    return ListView_GetNextItem(GetDlgItem(hDlg, IDC_LIST), -1, LVNI_SELECTED);
}

static VOID
UpdateButtons(HWND hDlg)
{
    int iSel = SelectedItem(hDlg);
    BOOL bEditable = FALSE;

    if (iSel >= 0)
    {
        LVITEMW lvi = { LVIF_PARAM, iSel };

        ListView_GetItem(GetDlgItem(hDlg, IDC_LIST), &lvi);
        bEditable = lvi.lParam == CRED_TYPE_DOMAIN_PASSWORD || lvi.lParam == CRED_TYPE_GENERIC;
    }
    /* Edit and Remove act on the two types the credential store writes */
    EnableWindow(GetDlgItem(hDlg, IDC_EDIT), bEditable);
    EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), bEditable);
}

static INT_PTR CALLBACK
EditDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PCREDEDIT pEdit = (PCREDEDIT)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            WCHAR szTitle[128];

            pEdit = (PCREDEDIT)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)pEdit);

            LoadStringW(g_hApplet,
                        pEdit->bExisting ? IDS_EDIT_TITLE :
                        (pEdit->Type == CRED_TYPE_GENERIC ? IDS_ADD_GENERIC : IDS_ADD_WINDOWS),
                        szTitle, _countof(szTitle));
            SetWindowTextW(hDlg, szTitle);

            SendDlgItemMessageW(hDlg, IDC_TARGET, EM_LIMITTEXT, _countof(pEdit->szTarget) - 1, 0);
            SendDlgItemMessageW(hDlg, IDC_USER, EM_LIMITTEXT, _countof(pEdit->szUser) - 1, 0);
            SendDlgItemMessageW(hDlg, IDC_PASSWORD, EM_LIMITTEXT, CRED_MAX_CREDENTIAL_BLOB_SIZE / sizeof(WCHAR), 0);
            SetDlgItemTextW(hDlg, IDC_TARGET, pEdit->szTarget);
            SetDlgItemTextW(hDlg, IDC_USER, pEdit->szUser);
            SendDlgItemMessageW(hDlg, IDC_TARGET, EM_SETREADONLY, pEdit->bExisting, 0);
            ShowWindow(GetDlgItem(hDlg, IDC_KEEPHINT), pEdit->bExisting ? SW_SHOW : SW_HIDE);
            SetFocus(GetDlgItem(hDlg, pEdit->bExisting ? IDC_USER : IDC_TARGET));
            return FALSE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDOK:
                {
                    CREDENTIALW Cred = { 0 };
                    WCHAR szPassword[CRED_MAX_CREDENTIAL_BLOB_SIZE / sizeof(WCHAR) + 1];
                    DWORD Flags = 0;
                    int cchPassword;
                    BOOL bOk;

                    GetDlgItemTextW(hDlg, IDC_TARGET, pEdit->szTarget, _countof(pEdit->szTarget));
                    GetDlgItemTextW(hDlg, IDC_USER, pEdit->szUser, _countof(pEdit->szUser));
                    cchPassword = GetDlgItemTextW(hDlg, IDC_PASSWORD, szPassword, _countof(szPassword));

                    if (!pEdit->szTarget[0] || !pEdit->szUser[0] || (!pEdit->bExisting && cchPassword == 0))
                    {
                        MessageRes(hDlg, IDS_ERR_NEEDED, IDS_CPLNAME, MB_OK | MB_ICONWARNING);
                        return TRUE;
                    }

                    PCREDENTIALW pStored = NULL;
                    PCREDENTIALW pCred = &Cred;
                    LPBYTE pOldBlob = NULL;
                    DWORD cbOldBlob = 0;

                    /* Editing starts from the stored credential, so what the page does not
                       show (comment, alias, attributes, flags) stays as its program wrote it */
                    if (pEdit->bExisting)
                    {
                        if (!CredReadW(pEdit->szTarget, pEdit->Type, 0, &pStored))
                        {
                            SecureZeroMemory(szPassword, sizeof(szPassword));
                            MessageRes(hDlg, IDS_ERR_SAVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
                            return TRUE;
                        }
                        pCred = pStored;
                        /* The stored password is wiped before its buffer is freed */
                        pOldBlob = pStored->CredentialBlob;
                        cbOldBlob = pStored->CredentialBlobSize;
                    }
                    else
                    {
                        Cred.Type = pEdit->Type;
                        Cred.TargetName = pEdit->szTarget;
                        Cred.Persist = pEdit->Persist;
                    }
                    pCred->UserName = pEdit->szUser;
                    if (cchPassword > 0)
                    {
                        pCred->CredentialBlob = (LPBYTE)szPassword;
                        pCred->CredentialBlobSize = (DWORD)cchPassword * sizeof(WCHAR);
                    }
                    else
                    {
                        /* Editing without a new password keeps the stored one */
                        Flags = CRED_PRESERVE_CREDENTIAL_BLOB;
                        pCred->CredentialBlob = NULL;
                        pCred->CredentialBlobSize = 0;
                    }

                    bOk = CredWriteW(pCred, Flags);
                    SecureZeroMemory(szPassword, sizeof(szPassword));
                    if (pOldBlob && cbOldBlob)
                        SecureZeroMemory(pOldBlob, cbOldBlob);
                    if (pStored)
                        CredFree(pStored);
                    if (!bOk)
                    {
                        MessageRes(hDlg, IDS_ERR_SAVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
                        return TRUE;
                    }
                    EndDialog(hDlg, IDOK);
                    return TRUE;
                }

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

static VOID
EditCredential(HWND hDlg, DWORD Type, int iItem)
{
    CREDEDIT Edit = { 0 };

    Edit.Type = Type;
    Edit.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (iItem >= 0)
    {
        HWND hList = GetDlgItem(hDlg, IDC_LIST);
        PCREDENTIALW pCred;

        ListView_GetItemText(hList, iItem, 0, Edit.szTarget, _countof(Edit.szTarget));
        if (!CredReadW(Edit.szTarget, Type, 0, &pCred))
        {
            FillList(hDlg);
            return;
        }
        if (pCred->UserName)
            StringCchCopyW(Edit.szUser, _countof(Edit.szUser), pCred->UserName);
        Edit.Persist = pCred->Persist;
        Edit.bExisting = TRUE;
        CredFree(pCred);
    }

    if (DialogBoxParamW(g_hApplet, MAKEINTRESOURCEW(IDD_EDIT), hDlg, EditDlgProc, (LPARAM)&Edit) == IDOK)
        FillList(hDlg);
}

static VOID
RemoveCredential(HWND hDlg, int iItem)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    WCHAR szTarget[CRED_MAX_GENERIC_TARGET_NAME_LENGTH + 1];
    LVITEMW lvi = { LVIF_PARAM, iItem };

    ListView_GetItem(hList, &lvi);
    ListView_GetItemText(hList, iItem, 0, szTarget, _countof(szTarget));
    if (MessageRes(hDlg, IDS_REMOVE_CONFIRM, IDS_REMOVE_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (!CredDeleteW(szTarget, (DWORD)lvi.lParam, 0))
        MessageRes(hDlg, IDS_ERR_REMOVE, IDS_CPLNAME, MB_OK | MB_ICONERROR);
    FillList(hDlg);
}

static VOID
InitList(HWND hDlg)
{
    static const struct { UINT idText; int cx; } Columns[] =
    {
        { IDS_COL_ADDRESS, 150 }, { IDS_COL_USER, 110 }, { IDS_COL_TYPE, 80 }, { IDS_COL_PERSIST, 90 }
    };
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    WCHAR szText[64];

    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    for (int i = 0; i < (int)_countof(Columns); i++)
    {
        LVCOLUMNW lvc = { 0 };

        LoadStringW(g_hApplet, Columns[i].idText, szText, _countof(szText));
        lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        lvc.pszText = szText;
        lvc.cx = Columns[i].cx;
        lvc.iSubItem = i;
        ListView_InsertColumn(hList, i, &lvc);
    }
}

static INT_PTR CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static HFONT s_hTitleFont;

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));
            HFONT hFont = (HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0);
            LOGFONTW lf;

            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            if (hFont && GetObjectW(hFont, sizeof(lf), &lf))
            {
                lf.lfHeight = lf.lfHeight * 3 / 2;
                lf.lfWeight = FW_SEMIBOLD;
                s_hTitleFont = CreateFontIndirectW(&lf);
                if (s_hTitleFont)
                    SendDlgItemMessageW(hDlg, IDC_TITLE, WM_SETFONT, (WPARAM)s_hTitleFont, FALSE);
            }
            InitList(hDlg);
            FillList(hDlg);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPNMHDR pnm = (LPNMHDR)lParam;

            if (pnm->idFrom != IDC_LIST)
                break;
            if (pnm->code == LVN_ITEMCHANGED)
                UpdateButtons(hDlg);
            else if (pnm->code == NM_DBLCLK && IsWindowEnabled(GetDlgItem(hDlg, IDC_EDIT)))
                SendMessageW(hDlg, WM_COMMAND, IDC_EDIT, 0);
            else if (pnm->code == LVN_KEYDOWN && ((LPNMLVKEYDOWN)lParam)->wVKey == VK_DELETE &&
                     IsWindowEnabled(GetDlgItem(hDlg, IDC_REMOVE)))
                SendMessageW(hDlg, WM_COMMAND, IDC_REMOVE, 0);
            break;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_LIST:
                    UpdateButtons(hDlg);
                    return TRUE;

                case IDC_ADD_WINDOWS:
                    EditCredential(hDlg, CRED_TYPE_DOMAIN_PASSWORD, -1);
                    return TRUE;

                case IDC_ADD_GENERIC:
                    EditCredential(hDlg, CRED_TYPE_GENERIC, -1);
                    return TRUE;

                case IDC_EDIT:
                case IDC_REMOVE:
                {
                    int iSel = SelectedItem(hDlg);
                    LVITEMW lvi = { LVIF_PARAM, iSel };

                    if (iSel < 0)
                        return TRUE;
                    ListView_GetItem(GetDlgItem(hDlg, IDC_LIST), &lvi);
                    if (LOWORD(wParam) == IDC_EDIT)
                        EditCredential(hDlg, (DWORD)lvi.lParam, iSel);
                    else
                        RemoveCredential(hDlg, iSel);
                    return TRUE;
                }

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            if (s_hTitleFont)
            {
                DeleteObject(s_hTitleFont);
                s_hTitleFont = NULL;
            }
            break;
    }
    return FALSE;
}

LONG CALLBACK
CPlApplet(HWND hwndCPl, UINT uMsg, [[maybe_unused]] LPARAM lParam1, LPARAM lParam2)
{
    switch (uMsg)
    {
        case CPL_INIT:
            return TRUE;

        case CPL_GETCOUNT:
            return 1;

        case CPL_INQUIRE:
        {
            CPLINFO *pInfo = (CPLINFO *)lParam2;

            pInfo->lData = 0;
            pInfo->idIcon = IDI_CPLICON;
            pInfo->idName = IDS_CPLNAME;
            pInfo->idInfo = IDS_CPLDESCRIPTION;
            break;
        }

        case CPL_DBLCLK:
            DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_MAIN), hwndCPl, MainDlgProc);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
