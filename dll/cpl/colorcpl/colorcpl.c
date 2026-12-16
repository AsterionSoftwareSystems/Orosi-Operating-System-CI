/*
 * PROJECT:     Orosi Color Management
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: default color profile per display and the installed profiles
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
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

/* One display monitor: what the user sees and the id WCS keys the default by */
typedef struct _COLORDEVICE
{
    WCHAR szName[128];
    WCHAR szId[128];
} COLORDEVICE;

static COLORDEVICE g_Devices[16];
static UINT g_cDevices;
static BOOL g_bProfilesChanged;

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

/* ---- Devices ------------------------------------------------------------- */

/* Fills pDevices with the displays and returns how many there are */
static UINT
EnumDevices(COLORDEVICE *pDevices, UINT cMax)
{
    DISPLAY_DEVICEW Adapter, Monitor;
    UINT cDevices = 0;

    for (DWORD i = 0; cDevices < cMax; i++)
    {
        Adapter.cb = sizeof(Adapter);
        if (!EnumDisplayDevicesW(NULL, i, &Adapter, 0))
            break;
        if (!(Adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        for (DWORD j = 0; cDevices < cMax; j++)
        {
            Monitor.cb = sizeof(Monitor);
            if (!EnumDisplayDevicesW(Adapter.DeviceName, j, &Monitor, 0))
                break;
            StringCchPrintfW(pDevices[cDevices].szName, _countof(pDevices[0].szName), L"%u. %s - %s",
                             cDevices + 1, Monitor.DeviceString, Adapter.DeviceString);
            /* The id gdi32 GetICMProfileW looks the default up by */
            StringCchCopyW(pDevices[cDevices].szId, _countof(pDevices[0].szId),
                           Monitor.DeviceID[0] ? Monitor.DeviceID : Monitor.DeviceName);
            cDevices++;
        }
    }
    return cDevices;
}

static VOID
FindDevices(VOID)
{
    g_cDevices = EnumDevices(g_Devices, _countof(g_Devices));
}

static VOID
FillDefaultCombo(HWND hDlg)
{
    HWND hDevice = GetDlgItem(hDlg, IDC_DEVICE);
    HWND hCombo = GetDlgItem(hDlg, IDC_DEFAULT);
    int iDevice = (int)SendMessageW(hDevice, CB_GETCURSEL, 0, 0);
    WCHAR szText[MAX_PATH], szCurrent[MAX_PATH] = L"";
    DWORD Count;
    PWSTR pList;
    int iSel = 0;

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    LoadStringW(g_hApplet, IDS_NONE, szText, _countof(szText));
    SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szText);

    if (iDevice >= 0 && (UINT)iDevice < g_cDevices)
    {
        WcsGetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, g_Devices[iDevice].szId,
                                  CPT_ICC, CPST_NONE, 0, sizeof(szCurrent), szCurrent);
    }

    pList = EnumProfiles(&Count);
    for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
    {
        int iItem = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)p);
        if (iItem >= 0 && !_wcsicmp(p, szCurrent))
            iSel = iItem;
    }
    if (pList)
        HeapFree(GetProcessHeap(), 0, pList);

    /* A default that is no longer installed still shows, so it can be cleared */
    if (szCurrent[0] && iSel == 0)
        iSel = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szCurrent);
    SendMessageW(hCombo, CB_SETCURSEL, iSel, 0);
    EnableWindow(hCombo, iDevice >= 0);
}

static INT_PTR CALLBACK
DevicesPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HWND hDevice = GetDlgItem(hDlg, IDC_DEVICE);

            FindDevices();
            for (UINT i = 0; i < g_cDevices; i++)
                SendMessageW(hDevice, CB_ADDSTRING, 0, (LPARAM)g_Devices[i].szName);
            if (g_cDevices)
            {
                SendMessageW(hDevice, CB_SETCURSEL, 0, 0);
            }
            else
            {
                WCHAR szText[128];

                LoadStringW(g_hApplet, IDS_NODEVICE, szText, _countof(szText));
                SendMessageW(hDevice, CB_ADDSTRING, 0, (LPARAM)szText);
                SendMessageW(hDevice, CB_SETCURSEL, 0, 0);
                EnableWindow(hDevice, FALSE);
            }
            FillDefaultCombo(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_DEVICE && HIWORD(wParam) == CBN_SELCHANGE)
                FillDefaultCombo(hDlg);
            else if (LOWORD(wParam) == IDC_DEFAULT && HIWORD(wParam) == CBN_SELCHANGE)
                PropSheet_Changed(GetParent(hDlg), hDlg);
            break;

        case WM_NOTIFY:
            switch (((LPNMHDR)lParam)->code)
            {
                case PSN_SETACTIVE:
                    /* Profiles added or removed on the other page */
                    if (g_bProfilesChanged)
                    {
                        g_bProfilesChanged = FALSE;
                        FillDefaultCombo(hDlg);
                    }
                    break;

                case PSN_APPLY:
                {
                    int iDevice = (int)SendDlgItemMessageW(hDlg, IDC_DEVICE, CB_GETCURSEL, 0, 0);
                    int iSel = (int)SendDlgItemMessageW(hDlg, IDC_DEFAULT, CB_GETCURSEL, 0, 0);
                    WCHAR szProfile[MAX_PATH];

                    if (iDevice >= 0 && (UINT)iDevice < g_cDevices && iSel >= 0)
                    {
                        szProfile[0] = UNICODE_NULL;
                        if (iSel > 0)
                            SendDlgItemMessageW(hDlg, IDC_DEFAULT, CB_GETLBTEXT, iSel, (LPARAM)szProfile);
                        if (!WcsSetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER,
                                                       g_Devices[iDevice].szId, CPT_ICC, CPST_NONE, 0,
                                                       iSel > 0 ? szProfile : NULL))
                        {
                            MessageRes(hDlg, IDS_ERR_DEFAULT, MB_OK | MB_ICONERROR);
                        }
                    }
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                    return TRUE;
                }
            }
            break;
    }
    return FALSE;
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

/* WCS profiles are XML, so mscms enumerates only the ICC ones; list these by extension */
static int
AddWcsProfiles(HWND hList, int iItem, PCWSTR pszSpec, UINT idClass)
{
    WCHAR szPath[MAX_PATH], szText[64];
    WIN32_FIND_DATAW Data;
    HANDLE hFind;

    if (!ProfilePath(pszSpec, szPath, _countof(szPath)))
        return iItem;
    hFind = FindFirstFileW(szPath, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return iItem;
    LoadStringW(g_hApplet, idClass, szText, _countof(szText));
    do
    {
        LVITEMW lvi = { LVIF_TEXT, iItem, 0, 0, 0, Data.cFileName };

        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        if (ListView_InsertItem(hList, &lvi) < 0)
            break;
        ListView_SetItemText(hList, iItem, 1, szText);
        iItem++;
    } while (FindNextFileW(hFind, &Data));
    FindClose(hFind);
    return iItem;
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
    iItem = AddWcsProfiles(hList, iItem, L"*.cdmp", IDS_WCS_DEVICE);
    iItem = AddWcsProfiles(hList, iItem, L"*.camp", IDS_WCS_VIEWING);
    AddWcsProfiles(hList, iItem, L"*.gmmp", IDS_WCS_GAMUT);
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
    g_bProfilesChanged = TRUE;
    FillProfileList(hDlg);
}

/* TRUE when some display has this profile as its default */
static BOOL
ProfileInUse(PCWSTR pszFile)
{
    /* A list of its own: the Devices page keeps using g_Devices meanwhile */
    COLORDEVICE Devices[16];
    UINT cDevices = EnumDevices(Devices, _countof(Devices));

    for (UINT i = 0; i < cDevices; i++)
    {
        WCHAR szCurrent[MAX_PATH] = L"";

        if (WcsGetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, Devices[i].szId,
                                      CPT_ICC, CPST_NONE, 0, sizeof(szCurrent), szCurrent) &&
            !_wcsicmp(szCurrent, pszFile))
        {
            return TRUE;
        }
    }
    return FALSE;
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
    if (ProfileInUse(szFile))
    {
        MessageRes(hDlg, IDS_IN_USE, MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (MessageRes(hDlg, IDS_REMOVE_CONFIRM, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    if (!ProfilePath(szFile, szPath, _countof(szPath)) || !UninstallColorProfileW(NULL, szPath, TRUE))
        MessageRes(hDlg, IDS_ERR_REMOVE, MB_OK | MB_ICONERROR);
    g_bProfilesChanged = TRUE;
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
    PROPSHEETPAGEW psp[2];
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];

    ZeroMemory(psp, sizeof(psp));
    psp[0].dwSize = sizeof(psp[0]);
    psp[0].hInstance = g_hApplet;
    psp[0].pszTemplate = MAKEINTRESOURCEW(IDD_DEVICES);
    psp[0].pfnDlgProc = DevicesPageProc;
    psp[1] = psp[0];
    psp[1].pszTemplate = MAKEINTRESOURCEW(IDD_PROFILES);
    psp[1].pfnDlgProc = ProfilesPageProc;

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
