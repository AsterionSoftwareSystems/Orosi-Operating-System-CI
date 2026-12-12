/*
 * PROJECT:     Orosi System Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     System Protection and Remote property pages
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Only what works today is offered: Orosi has no restore points and no volume snapshot provider, so
 * the page says so; the one real way back is rolling back the last Orosi update. The Remote page shows
 * the console RDP server's settings, read-only, when the image carries it.
 */

#include "precomp.h"
#include <commctrl.h>
#include <wchar.h>

/* TRUE when the process token is elevated, or when the system has no split token at all */
static BOOL
SysdmIsElevated(VOID)
{
    HANDLE hToken;
    TOKEN_ELEVATION Elevation;
    DWORD cbSize = 0;
    BOOL bElevated = TRUE;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
    {
        if (GetTokenInformation(hToken, TokenElevation, &Elevation, sizeof(Elevation), &cbSize))
            bElevated = (Elevation.TokenIsElevated != 0);
        CloseHandle(hToken);
    }
    return bElevated;
}

static VOID
AddColumn(HWND hList, INT iColumn, UINT idText, INT cx)
{
    LVCOLUMNW lvc;
    WCHAR szText[64];

    if (!LoadStringW(hApplet, idText, szText, _countof(szText)))
        szText[0] = UNICODE_NULL;
    ZeroMemory(&lvc, sizeof(lvc));
    lvc.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    lvc.pszText = szText;
    lvc.cx = cx;
    lvc.iSubItem = iColumn;
    ListView_InsertColumn(hList, iColumn, &lvc);
}

static VOID
FillDriveList(HWND hList)
{
    WCHAR szSystem[MAX_PATH], szLocal[64], szSystemTag[64], szNotAvailable[64];
    DWORD dwDrives = GetLogicalDrives();
    RECT rc;
    INT iItem = 0, cx;
    WCHAR chDrive;

    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
    GetClientRect(hList, &rc);
    cx = (rc.right - rc.left) - GetSystemMetrics(SM_CXVSCROLL);
    AddColumn(hList, 0, IDS_PROT_COL_DRIVES, cx * 3 / 5);
    AddColumn(hList, 1, IDS_PROT_COL_PROTECTION, cx - cx * 3 / 5);

    if (!GetSystemWindowsDirectoryW(szSystem, _countof(szSystem)))
        szSystem[0] = UNICODE_NULL;
    if (!LoadStringW(hApplet, IDS_PROT_LOCAL_DISK, szLocal, _countof(szLocal)))
        szLocal[0] = UNICODE_NULL;
    if (!LoadStringW(hApplet, IDS_PROT_SYSTEM_TAG, szSystemTag, _countof(szSystemTag)))
        szSystemTag[0] = UNICODE_NULL;
    if (!LoadStringW(hApplet, IDS_PROT_NOT_AVAILABLE, szNotAvailable, _countof(szNotAvailable)))
        szNotAvailable[0] = UNICODE_NULL;

    for (chDrive = L'A'; chDrive <= L'Z'; chDrive++)
    {
        WCHAR szRoot[4] = { chDrive, L':', L'\\', UNICODE_NULL };
        WCHAR szLabel[MAX_PATH + 1], szName[MAX_PATH + 96];
        LVITEMW lvi;

        if (!(dwDrives & (1u << (chDrive - L'A'))) || GetDriveTypeW(szRoot) != DRIVE_FIXED)
            continue;
        if (!GetVolumeInformationW(szRoot, szLabel, _countof(szLabel), NULL, NULL, NULL, NULL, 0) ||
            szLabel[0] == UNICODE_NULL)
        {
            StringCchCopyW(szLabel, _countof(szLabel), szLocal);
        }
        StringCchPrintfW(szName, _countof(szName), L"%s (%c:)%s", szLabel, chDrive,
                         (towupper(szSystem[0]) == chDrive) ? szSystemTag : L"");

        ZeroMemory(&lvi, sizeof(lvi));
        lvi.mask = LVIF_TEXT;
        lvi.iItem = iItem;
        lvi.pszText = szName;
        iItem = ListView_InsertItem(hList, &lvi);
        if (iItem < 0)
            break;
        ListView_SetItemText(hList, iItem, 1, szNotAvailable);
        iItem++;
    }
}

static VOID
StartRevertUpdate(HWND hwndDlg)
{
    SHELLEXECUTEINFOW sei;

    if (SysdmIsElevated())
    {
        DialogBoxW(hApplet, MAKEINTRESOURCEW(IDD_REVERTUPDATE), hwndDlg, RevertUpdateDlgProc);
        return;
    }

    /* the Windows model: the elevated part runs in its own elevated process */
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC;
    sei.hwnd = hwndDlg;
    sei.lpVerb = L"runas";
    sei.lpFile = L"rundll32.exe";
    sei.lpParameters = L"shell32.dll,Control_RunDLL sysdm.cpl,,-3";
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

INT_PTR CALLBACK
ProtectionPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(lParam);

    switch (uMsg)
    {
        case WM_INITDIALOG:
            FillDriveList(GetDlgItem(hwndDlg, IDC_PROT_DRIVES));
            if (!SysdmIsElevated())
                Button_SetElevationRequiredState(GetDlgItem(hwndDlg, IDC_PROT_REVERT), TRUE);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_PROT_REVERT && HIWORD(wParam) == BN_CLICKED)
                StartRevertUpdate(hwndDlg);
            break;
    }

    return FALSE;
}

/* ---- Remote ------------------------------------------------------------- */

static const UINT RemoteDetailControls[] =
{
    IDC_REMOTE_DESC, IDC_REMOTE_STATE_LABEL, IDC_REMOTE_STATE, IDC_REMOTE_BIND_LABEL, IDC_REMOTE_BIND,
    IDC_REMOTE_ALLOW_LABEL, IDC_REMOTE_ALLOW, IDC_REMOTE_NOTE
};

static VOID
SetIniValue(HWND hwndDlg, UINT idControl, LPCWSTR pszIni, LPCWSTR pszKey)
{
    WCHAR szValue[128];

    GetPrivateProfileStringW(L"server", pszKey, L"", szValue, _countof(szValue), pszIni);
    SetDlgItemTextW(hwndDlg, idControl, szValue[0] ? szValue : L"-");
}

static VOID
InitRemotePage(HWND hwndDlg)
{
    WCHAR szDir[MAX_PATH], szExe[MAX_PATH], szIni[MAX_PATH], szState[64];
    BOOL bPresent = FALSE;
    SIZE_T i;

    if (GetSystemDirectoryW(szDir, _countof(szDir)) &&
        SUCCEEDED(StringCchPrintfW(szExe, _countof(szExe), L"%s\\rdpserver\\rdpserver.exe", szDir)) &&
        SUCCEEDED(StringCchPrintfW(szIni, _countof(szIni), L"%s\\rdpserver\\rdpserver.ini", szDir)))
    {
        DWORD dwAttr = GetFileAttributesW(szExe);
        bPresent = (dwAttr != INVALID_FILE_ATTRIBUTES && !(dwAttr & FILE_ATTRIBUTE_DIRECTORY));
    }

    for (i = 0; i < _countof(RemoteDetailControls); i++)
        ShowWindow(GetDlgItem(hwndDlg, RemoteDetailControls[i]), bPresent ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwndDlg, IDC_REMOTE_NA), bPresent ? SW_HIDE : SW_SHOW);
    if (!bPresent)
        return;

    /* the server exits at once unless its configuration sets enabled=1 */
    if (!LoadStringW(hApplet,
                     GetPrivateProfileIntW(L"server", L"enabled", 0, szIni) == 1 ? IDS_REMOTE_ON : IDS_REMOTE_OFF,
                     szState, _countof(szState)))
    {
        szState[0] = UNICODE_NULL;
    }
    SetDlgItemTextW(hwndDlg, IDC_REMOTE_STATE, szState);
    SetIniValue(hwndDlg, IDC_REMOTE_BIND, szIni, L"bind");
    SetIniValue(hwndDlg, IDC_REMOTE_ALLOW, szIni, L"allow");
}

INT_PTR CALLBACK
RemotePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    UNREFERENCED_PARAMETER(wParam);
    UNREFERENCED_PARAMETER(lParam);

    if (uMsg == WM_INITDIALOG)
    {
        InitRemotePage(hwndDlg);
        return TRUE;
    }

    return FALSE;
}
