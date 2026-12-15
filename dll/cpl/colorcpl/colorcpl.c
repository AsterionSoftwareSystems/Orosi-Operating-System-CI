/*
 * PROJECT:     Orosi Color Management
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: the color profiles installed on this computer
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <commctrl.h>
#include <commdlg.h>
#include <icm.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

static HINSTANCE g_hApplet;


static int
MessageRes(HWND hwnd, UINT idText, UINT uType)
{
    WCHAR szText[256], szTitle[128];

    LoadStringW(g_hApplet, idText, szText, _countof(szText));
    LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
    return MessageBoxW(hwnd, szText, szTitle, uType);
}

/* The installed profiles, as the MULTI_SZ of file names mscms returns; free with HeapFree */
static PWSTR
EnumProfiles(DWORD *pCount)
{
    ENUMTYPEW Enum = { sizeof(Enum), ENUM_TYPE_VERSION, 0 };
    DWORD cb = 0;
    PWSTR pBuf;

    *pCount = 0;
    EnumColorProfilesW(NULL, &Enum, NULL, &cb, pCount);
    if (!cb)
        return NULL;
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + 2 * sizeof(WCHAR));
    if (pBuf && !EnumColorProfilesW(NULL, &Enum, (PBYTE)pBuf, &cb, pCount))
    {
        HeapFree(GetProcessHeap(), 0, pBuf);
        pBuf = NULL;
        *pCount = 0;
    }
    return pBuf;
}

static BOOL
ProfilePath(PCWSTR pszFile, PWSTR pszPath, DWORD cchPath)
{
    DWORD cb = cchPath * sizeof(WCHAR);

    if (!GetColorDirectoryW(NULL, pszPath, &cb))
        return FALSE;
    return SUCCEEDED(StringCchCatW(pszPath, cchPath, L"\\")) &&
           SUCCEEDED(StringCchCatW(pszPath, cchPath, pszFile));
}

/* ---- All profiles -------------------------------------------------------- */

static UINT
ClassString(DWORD Class)
{
    switch (Class)
    {
        case CLASS_MONITOR:     return IDS_CLASS_MONITOR;
        case CLASS_PRINTER:     return IDS_CLASS_PRINTER;
        case CLASS_SCANNER:     return IDS_CLASS_SCANNER;
        case CLASS_COLORSPACE:  return IDS_CLASS_COLORSPACE;
        case CLASS_LINK:        return IDS_CLASS_LINK;
        case CLASS_ABSTRACT:    return IDS_CLASS_ABSTRACT;
        case CLASS_NAMED:       return IDS_CLASS_NAMED;
        default:                return IDS_CLASS_OTHER;
    }
}

static VOID
FourCC(DWORD Value, PWSTR psz)
{
    for (int i = 0; i < 4; i++)
    {
        WCHAR c = (WCHAR)((Value >> (24 - 8 * i)) & 0xFF);
        psz[i] = (c >= L' ' && c < 0x7F) ? c : L'?';
    }
    psz[4] = UNICODE_NULL;
    /* 'RGB ' and 'GRAY' read better without the padding */
    for (int i = 3; i > 0 && psz[i] == L' '; i--)
        psz[i] = UNICODE_NULL;
}

static VOID
FillProfileList(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    DWORD Count;
    PWSTR pList = EnumProfiles(&Count);
    int iItem = 0;

    ListView_DeleteAllItems(hList);
    for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
    {
        LVITEMW lvi = { LVIF_TEXT, iItem };
        WCHAR szPath[MAX_PATH], szText[64];
        PROFILE Profile = { PROFILE_FILENAME };
        PROFILEHEADER Header;
        HPROFILE hProfile;

        lvi.pszText = p;
        iItem = ListView_InsertItem(hList, &lvi);
        if (iItem < 0)
            break;

        if (ProfilePath(p, szPath, _countof(szPath)))
        {
            Profile.pProfileData = szPath;
            Profile.cbDataSize = (DWORD)(wcslen(szPath) + 1) * sizeof(WCHAR);
            hProfile = OpenColorProfileW(&Profile, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING);
            if (hProfile)
            {
                if (GetColorProfileHeader(hProfile, &Header))
                {
                    LoadStringW(g_hApplet, ClassString(Header.phClass), szText, _countof(szText));
                    ListView_SetItemText(hList, iItem, 1, szText);
                    FourCC(Header.phDataColorSpace, szText);
                    ListView_SetItemText(hList, iItem, 2, szText);
                }
                CloseColorProfile(hProfile);
            }
        }
        iItem++;
    }
    if (pList)
        HeapFree(GetProcessHeap(), 0, pList);
    EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), FALSE);
}

static VOID
AddProfile(HWND hDlg)
{
    WCHAR szFile[MAX_PATH] = L"", szFilter[128], szTitle[64];
    OPENFILENAMEW ofn = { sizeof(ofn) };

    /* "ICC profiles|*.icm;*.icc|" with | for the NULs */
    LoadStringW(g_hApplet, IDS_FILTER, szFilter, _countof(szFilter) - 1);
    szFilter[wcslen(szFilter) + 1] = UNICODE_NULL;
    for (PWSTR p = szFilter; *p; p++)
    {
        if (*p == L'|')
            *p = UNICODE_NULL;
    }
    LoadStringW(g_hApplet, IDS_ADD_TITLE, szTitle, _countof(szTitle));

    ofn.hwndOwner = hDlg;
    ofn.lpstrFilter = szFilter;
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = _countof(szFile);
    ofn.lpstrTitle = szTitle;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn))
        return;

    if (!InstallColorProfileW(NULL, szFile))
        MessageRes(hDlg, IDS_ERR_ADD, MB_OK | MB_ICONERROR);
    FillProfileList(hDlg);
}

static VOID
RemoveProfile(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    int iSel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    WCHAR szFile[MAX_PATH], szPath[MAX_PATH];

    if (iSel < 0)
        return;
    ListView_GetItemText(hList, iSel, 0, szFile, _countof(szFile));
    if (MessageRes(hDlg, IDS_REMOVE_CONFIRM, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (!ProfilePath(szFile, szPath, _countof(szPath)) || !UninstallColorProfileW(NULL, szPath, TRUE))
        MessageRes(hDlg, IDS_ERR_REMOVE, MB_OK | MB_ICONERROR);
    FillProfileList(hDlg);
}

static INT_PTR CALLBACK
ProfilesPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            static const struct { UINT idText; int cx; } Columns[] =
            {
                { IDS_COL_NAME, 170 }, { IDS_COL_CLASS, 110 }, { IDS_COL_SPACE, 70 }
            };
            HWND hList = GetDlgItem(hDlg, IDC_LIST);
            WCHAR szText[MAX_PATH];
            DWORD cb = sizeof(szText);

            ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
            for (int i = 0; i < (int)_countof(Columns); i++)
            {
                LVCOLUMNW lvc = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };

                LoadStringW(g_hApplet, Columns[i].idText, szText, _countof(szText));
                lvc.pszText = szText;
                lvc.cx = Columns[i].cx;
                lvc.iSubItem = i;
                ListView_InsertColumn(hList, i, &lvc);
            }
            if (GetColorDirectoryW(NULL, szText, &cb))
                SetDlgItemTextW(hDlg, IDC_FOLDER, szText);
            FillProfileList(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ADD)
                AddProfile(hDlg);
            else if (LOWORD(wParam) == IDC_REMOVE)
                RemoveProfile(hDlg);
            break;

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->idFrom == IDC_LIST && ((LPNMHDR)lParam)->code == LVN_ITEMCHANGED)
            {
                EnableWindow(GetDlgItem(hDlg, IDC_REMOVE),
                             ListView_GetNextItem(GetDlgItem(hDlg, IDC_LIST), -1, LVNI_SELECTED) >= 0);
            }
            break;
    }
    return FALSE;
}

static VOID
ShowColorManagement(HWND hwndParent)
{
    PROPSHEETPAGEW psp[1];
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];

    ZeroMemory(psp, sizeof(psp));
    psp[0].dwSize = sizeof(psp[0]);
    psp[0].hInstance = g_hApplet;
    psp[0].pszTemplate = MAKEINTRESOURCEW(IDD_PROFILES);
    psp[0].pfnDlgProc = ProfilesPageProc;

    LoadStringW(g_hApplet, IDS_CPLNAME, szCaption, _countof(szCaption));

    ZeroMemory(&psh, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID | PSH_NOAPPLYNOW;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hApplet;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPLICON);
    psh.pszCaption = szCaption;
    psh.nPages = _countof(psp);
    psh.ppsp = psp;

    PropertySheetW(&psh);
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
            ShowColorManagement(hwndCPl);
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
