/*
 * PROJECT:     Orosi Color Management
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: device profile associations, installed profiles and WCS defaults
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <math.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winspool.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <icm.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

#define MAKE_SIG(a, b, c, d) (((DWORD)(a) << 24) | ((DWORD)(b) << 16) | ((DWORD)(c) << 8) | (DWORD)(d))
#define SIG_DESC    MAKE_SIG('d', 'e', 's', 'c')
#define SIG_MLUC    MAKE_SIG('m', 'l', 'u', 'c')
#define SIG_TEXT    MAKE_SIG('t', 'e', 'x', 't')
#define SIG_DMDD    MAKE_SIG('d', 'm', 'd', 'd')
#define SIG_DMND    MAKE_SIG('d', 'm', 'n', 'd')
#define SIG_VCGT    MAKE_SIG('v', 'c', 'g', 't')

/* shell32 icon ids */
#define IDI_SHELL_PRINTER   17
#define IDI_SHELL_DISPLAY   250

/* lParam of the rows of the associated list */
#define ROW_HEADER  0
#define ROW_PROFILE 1

static HINSTANCE g_hApplet;
static BOOL g_bSystem;          /* Opened through Change system defaults: edits the machine-wide settings */
static BOOL g_bProfilesChanged; /* Profiles installed or removed since the Devices page last filled */

/* A display monitor or a printer */
typedef struct _COLORDEVICE
{
    WCHAR szName[192];
    WCHAR szId[MAX_PATH];   /* What mscms keys the device by */
    WCHAR szAdapter[32];    /* \\.\DISPLAYn, displays only */
    DWORD Class;
    UINT Number;            /* Display number, as Identify monitors shows it */
} COLORDEVICE;

static COLORDEVICE g_Devices[32];
static UINT g_cDevices;
static HICON g_hDisplayIcon, g_hPrinterIcon;

static int
MessageRes(HWND hwnd, UINT idText, UINT uType)
{
    WCHAR szText[512], szTitle[128];

    LoadStringW(g_hApplet, idText, szText, _countof(szText));
    LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
    return MessageBoxW(hwnd, szText, szTitle, uType);
}

static DWORD
ReadBE32(const BYTE *p)
{
    return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3];
}

static WORD
ReadBE16(const BYTE *p)
{
    return (WORD)((p[0] << 8) | p[1]);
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

static HPROFILE
OpenProfileFile(PCWSTR pszFile)
{
    WCHAR szPath[MAX_PATH];
    PROFILE Profile = { PROFILE_FILENAME };

    if (!ProfilePath(pszFile, szPath, _countof(szPath)))
        return NULL;
    Profile.pProfileData = szPath;
    Profile.cbDataSize = (DWORD)(wcslen(szPath) + 1) * sizeof(WCHAR);
    return OpenColorProfileW(&Profile, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING);
}

/* A tag's data, allocated on the process heap */
static BYTE *
ReadTag(HPROFILE hProfile, TAGTYPE Tag, DWORD *pcb)
{
    BOOL bRef;
    BYTE *pData;

    *pcb = 0;
    GetColorProfileElement(hProfile, Tag, 0, pcb, NULL, &bRef);
    if (*pcb < 12 || *pcb > 0x400000)
        return NULL;
    pData = HeapAlloc(GetProcessHeap(), 0, *pcb);
    if (pData && !GetColorProfileElement(hProfile, Tag, 0, pcb, pData, &bRef))
    {
        HeapFree(GetProcessHeap(), 0, pData);
        pData = NULL;
    }
    return pData;
}

/* The text of a desc, mluc or text tag, in the user's language when the profile has it */
static BOOL
ReadTextTag(HPROFILE hProfile, TAGTYPE Tag, PWSTR psz, DWORD cch)
{
    DWORD cb, Type;
    BYTE *pData = ReadTag(hProfile, Tag, &cb);

    psz[0] = UNICODE_NULL;
    if (!pData)
        return FALSE;

    Type = ReadBE32(pData);
    if (Type == SIG_DESC || Type == SIG_TEXT)
    {
        DWORD Offset = Type == SIG_DESC ? 12 : 8;
        DWORD Count = Type == SIG_DESC ? ReadBE32(pData + 8) : cb - 8;
        DWORD i;

        /* cb is at least 12, so the subtraction cannot wrap */
        if (Count > cb - Offset)
            Count = cb - Offset;
        for (i = 0; i < Count && i < cch - 1 && pData[Offset + i]; i++)
            psz[i] = (WCHAR)pData[Offset + i];
        psz[i] = UNICODE_NULL;
    }
    else if (Type == SIG_MLUC && cb >= 16)
    {
        DWORD cRecords = ReadBE32(pData + 8), cbRecord = ReadBE32(pData + 12), iBest = 0;
        WCHAR szLang[3] = L"";

        GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SISO639LANGNAME, szLang, _countof(szLang));
        if (cbRecord < 12 || cbRecord > cb - 16)
            cRecords = 0;
        else if (cRecords > (cb - 16) / cbRecord)
            cRecords = (cb - 16) / cbRecord;
        for (DWORD i = 0; i < cRecords; i++)
        {
            const BYTE *pRec = pData + 16 + i * cbRecord;

            if (pRec[0] == szLang[0] && pRec[1] == szLang[1])
            {
                iBest = i;
                break;
            }
            if (pRec[0] == 'e' && pRec[1] == 'n')
                iBest = i;
        }
        if (iBest < cRecords)
        {
            const BYTE *pRec = pData + 16 + iBest * cbRecord;
            DWORD Len = ReadBE32(pRec + 4), Offset = ReadBE32(pRec + 8), i;

            if (Offset <= cb && Len <= cb - Offset)
            {
                for (i = 0; i < Len / 2 && i < cch - 1; i++)
                    psz[i] = ReadBE16(pData + Offset + 2 * i);
                psz[i] = UNICODE_NULL;
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, pData);
    return psz[0] != UNICODE_NULL;
}

/* The name a profile shows: its description, or the file name without the extension */
static VOID
ProfileName(PCWSTR pszFile, PWSTR psz, DWORD cch)
{
    HPROFILE hProfile = OpenProfileFile(pszFile);
    PWSTR pDot;

    if (hProfile)
    {
        BOOL bOk = ReadTextTag(hProfile, SIG_DESC, psz, cch);

        CloseColorProfile(hProfile);
        if (bOk)
            return;
    }
    StringCchCopyW(psz, cch, pszFile);
    pDot = wcsrchr(psz, L'.');
    if (pDot)
        *pDot = UNICODE_NULL;
}

/* The installed ICC profiles, or those associated with a device in a scope; free with HeapFree */
static PWSTR
EnumProfiles(const COLORDEVICE *pDevice, WCS_PROFILE_MANAGEMENT_SCOPE Scope)
{
    ENUMTYPEW Enum = { sizeof(Enum), ENUM_TYPE_VERSION, 0 };
    DWORD cb = 0, Count = 0;
    PWSTR pBuf;

    if (pDevice)
    {
        Enum.dwFields = ET_DEVICENAME;
        Enum.pDeviceName = pDevice->szId;
        if (!WcsEnumColorProfilesSize(Scope, &Enum, &cb))
            return NULL;
    }
    else
    {
        EnumColorProfilesW(NULL, &Enum, NULL, &cb, &Count);
    }
    if (!cb)
        return NULL;
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + 2 * sizeof(WCHAR));
    if (!pBuf)
        return NULL;
    if (pDevice ? !WcsEnumColorProfiles(Scope, &Enum, (PBYTE)pBuf, cb, &Count)
                : !EnumColorProfilesW(NULL, &Enum, (PBYTE)pBuf, &cb, &Count))
    {
        HeapFree(GetProcessHeap(), 0, pBuf);
        return NULL;
    }
    return pBuf;
}

/* ---- Devices ------------------------------------------------------------- */

static UINT
EnumDevices(COLORDEVICE *pDevices, UINT cMax)
{
    DISPLAY_DEVICEW Adapter, Monitor;
    UINT cDevices = 0, Number = 0;
    PRINTER_INFO_4W *pPrinters;
    DWORD cb = 0, cPrinters = 0;
    WCHAR szFormat[64];

    LoadStringW(g_hApplet, IDS_DEVICE_DISPLAY, szFormat, _countof(szFormat));
    for (DWORD i = 0; cDevices < cMax; i++)
    {
        Adapter.cb = sizeof(Adapter);
        if (!EnumDisplayDevicesW(NULL, i, &Adapter, 0))
            break;
        if (!(Adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        for (DWORD j = 0; cDevices < cMax; j++)
        {
            COLORDEVICE *pDevice = &pDevices[cDevices];

            Monitor.cb = sizeof(Monitor);
            if (!EnumDisplayDevicesW(Adapter.DeviceName, j, &Monitor, 0))
                break;
            if (!(Monitor.StateFlags & DISPLAY_DEVICE_ACTIVE))
                continue;
            pDevice->Number = ++Number;
            pDevice->Class = CLASS_MONITOR;
            StringCchPrintfW(pDevice->szName, _countof(pDevice->szName), szFormat,
                             Number, Monitor.DeviceString, Adapter.DeviceString);
            /* The id gdi32 GetICMProfileW looks the default up by */
            StringCchCopyW(pDevice->szId, _countof(pDevice->szId),
                           Monitor.DeviceID[0] ? Monitor.DeviceID : Monitor.DeviceName);
            StringCchCopyW(pDevice->szAdapter, _countof(pDevice->szAdapter), Adapter.DeviceName);
            cDevices++;
        }
    }

    LoadStringW(g_hApplet, IDS_DEVICE_PRINTER, szFormat, _countof(szFormat));
    EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 4, NULL, 0, &cb, &cPrinters);
    if (cb && (pPrinters = HeapAlloc(GetProcessHeap(), 0, cb)))
    {
        if (EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS, NULL, 4, (PBYTE)pPrinters, cb, &cb, &cPrinters))
        {
            for (DWORD i = 0; i < cPrinters && cDevices < cMax; i++)
            {
                COLORDEVICE *pDevice = &pDevices[cDevices++];

                pDevice->Number = 0;
                pDevice->Class = CLASS_PRINTER;
                pDevice->szAdapter[0] = UNICODE_NULL;
                StringCchPrintfW(pDevice->szName, _countof(pDevice->szName), szFormat, pPrinters[i].pPrinterName);
                StringCchCopyW(pDevice->szId, _countof(pDevice->szId), pPrinters[i].pPrinterName);
            }
        }
        HeapFree(GetProcessHeap(), 0, pPrinters);
    }
    return cDevices;
}

static COLORDEVICE *
CurrentDevice(HWND hDlg)
{
    int iDevice = (int)SendDlgItemMessageW(hDlg, IDC_DEVICE, CB_GETCURSEL, 0, 0);

    return (iDevice >= 0 && (UINT)iDevice < g_cDevices) ? &g_Devices[iDevice] : NULL;
}

static BOOL
UsesOwnSettings(const COLORDEVICE *pDevice)
{
    BOOL bPerUser = FALSE;

    return pDevice && WcsGetUsePerUserProfiles(pDevice->szId, pDevice->Class, &bPerUser) && bPerUser;
}

/* The scope whose associations the device uses for this user */
static WCS_PROFILE_MANAGEMENT_SCOPE
DeviceScope(const COLORDEVICE *pDevice)
{
    if (!g_bSystem && UsesOwnSettings(pDevice))
        return WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER;
    return WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE;
}

static BOOL
CanEdit(const COLORDEVICE *pDevice)
{
    return pDevice && (g_bSystem || UsesOwnSettings(pDevice));
}

static BOOL
GetDeviceDefault(const COLORDEVICE *pDevice, WCS_PROFILE_MANAGEMENT_SCOPE Scope, PWSTR psz, DWORD cch)
{
    psz[0] = UNICODE_NULL;
    return WcsGetDefaultColorProfile(Scope, pDevice->szId, CPT_ICC, CPST_NONE, 0, cch * sizeof(WCHAR), psz) &&
           psz[0];
}

static int
AddListRow(HWND hList, int iItem, LPARAM lParam, PCWSTR pszName, PCWSTR pszFile)
{
    LVITEMW lvi = { LVIF_TEXT | LVIF_PARAM, iItem };

    lvi.pszText = (PWSTR)pszName;
    lvi.lParam = lParam;
    iItem = ListView_InsertItem(hList, &lvi);
    if (iItem >= 0 && pszFile)
        ListView_SetItemText(hList, iItem, 1, (PWSTR)pszFile);
    return iItem;
}

static LPARAM
RowParam(HWND hList, int iItem)
{
    LVITEMW lvi = { LVIF_PARAM, iItem };

    return ListView_GetItem(hList, &lvi) ? lvi.lParam : ROW_HEADER;
}

/* The selected profile row of the associated list, or -1 */
static int
SelectedProfileRow(HWND hDlg, PWSTR pszFile, DWORD cch)
{
    HWND hList = GetDlgItem(hDlg, IDC_ASSOCIATED);
    int iSel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);

    if (iSel < 0 || RowParam(hList, iSel) != ROW_PROFILE)
        return -1;
    if (pszFile)
        ListView_GetItemText(hList, iSel, 1, pszFile, cch);
    return iSel;
}

static VOID
UpdateDeviceButtons(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    BOOL bEdit = CanEdit(pDevice);
    WCHAR szFile[MAX_PATH], szDefault[MAX_PATH];
    BOOL bRow = SelectedProfileRow(hDlg, szFile, _countof(szFile)) >= 0;
    BOOL bManual = pDevice && (pDevice->Class != CLASS_MONITOR ||
                               SendDlgItemMessageW(hDlg, IDC_SELECTION, CB_GETCURSEL, 0, 0) == 1);
    BOOL bIsDefault = bRow && GetDeviceDefault(pDevice, DeviceScope(pDevice), szDefault, _countof(szDefault)) &&
                      !_wcsicmp(szDefault, szFile);

    EnableWindow(GetDlgItem(hDlg, IDC_DEV_ADD), bEdit);
    EnableWindow(GetDlgItem(hDlg, IDC_DEV_REMOVE), bEdit && bRow);
    EnableWindow(GetDlgItem(hDlg, IDC_SET_DEFAULT), bEdit && bRow && bManual && !bIsDefault);
    EnableWindow(GetDlgItem(hDlg, IDC_SELECTION), bEdit && pDevice->Class == CLASS_MONITOR);
    EnableWindow(GetDlgItem(hDlg, IDC_PROFILES_MENU), !g_bSystem && bEdit);
}

static VOID
FillAssociated(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_ASSOCIATED);
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szText[MAX_PATH + 32], szDefault[MAX_PATH], szSuffix[32];
    PWSTR pList = NULL;
    int iItem = 0;

    ListView_DeleteAllItems(hList);
    if (!pDevice)
        return;

    GetDeviceDefault(pDevice, DeviceScope(pDevice), szDefault, _countof(szDefault));
    LoadStringW(g_hApplet, IDS_DEFAULT_SUFFIX, szSuffix, _countof(szSuffix));
    pList = EnumProfiles(pDevice, DeviceScope(pDevice));
    if (!pList || !*pList)
    {
        if (pList)
            HeapFree(GetProcessHeap(), 0, pList);
        return;
    }

    /* Classic associations serve both the ICC and the advanced color pipelines */
    for (UINT idGroup = IDS_GROUP_ICC; idGroup <= IDS_GROUP_WCS; idGroup++)
    {
        LoadStringW(g_hApplet, idGroup, szText, _countof(szText));
        iItem = AddListRow(hList, iItem, ROW_HEADER, szText, NULL) + 1;
        for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
        {
            ProfileName(p, szText, MAX_PATH);
            if (!_wcsicmp(p, szDefault))
                StringCchCatW(szText, _countof(szText), szSuffix);
            iItem = AddListRow(hList, iItem, ROW_PROFILE, szText, p) + 1;
        }
    }
    if (pList)
        HeapFree(GetProcessHeap(), 0, pList);
}

static VOID
UpdateDevice(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    HWND hSel = GetDlgItem(hDlg, IDC_SELECTION);
    WCHAR szDefault[MAX_PATH];

    SendDlgItemMessageW(hDlg, IDC_DEVICE_ICON, STM_SETICON,
                        (WPARAM)(pDevice && pDevice->Class == CLASS_PRINTER ? g_hPrinterIcon : g_hDisplayIcon), 0);
    CheckDlgButton(hDlg, IDC_PER_USER, UsesOwnSettings(pDevice) ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hDlg, IDC_PER_USER), pDevice != NULL);

    /* A default the user picked means manual selection; none lets the system choose */
    SendMessageW(hSel, CB_SETCURSEL,
                 pDevice && pDevice->Class == CLASS_MONITOR &&
                 GetDeviceDefault(pDevice, DeviceScope(pDevice), szDefault, _countof(szDefault)) ? 1 : 0, 0);

    FillAssociated(hDlg);
    UpdateDeviceButtons(hDlg);
}

/* Starting to use own settings begins from a copy of the system ones */
static VOID
SetOwnSettings(HWND hDlg, BOOL bOwn)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szPath[MAX_PATH], szDefault[MAX_PATH];
    PWSTR pUser, pSystem;

    if (!pDevice)
        return;
    if (bOwn)
    {
        pUser = EnumProfiles(pDevice, WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER);
        if (!pUser || !*pUser)
        {
            pSystem = EnumProfiles(pDevice, WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE);
            for (PWSTR p = pSystem; p && *p; p += wcslen(p) + 1)
            {
                if (ProfilePath(p, szPath, _countof(szPath)))
                    WcsAssociateColorProfileWithDevice(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, szPath, pDevice->szId);
            }
            if (pSystem)
                HeapFree(GetProcessHeap(), 0, pSystem);
            if (GetDeviceDefault(pDevice, WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE, szDefault, _countof(szDefault)))
                WcsSetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, pDevice->szId,
                                          CPT_ICC, CPST_NONE, 0, szDefault);
        }
        if (pUser)
            HeapFree(GetProcessHeap(), 0, pUser);
    }
    if (!WcsSetUsePerUserProfiles(pDevice->szId, pDevice->Class, bOwn))
        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
    UpdateDevice(hDlg);
}

static VOID
SetDeviceDefault(HWND hDlg, PCWSTR pszFile)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);

    if (pDevice && !WcsSetDefaultColorProfile(DeviceScope(pDevice), pDevice->szId, CPT_ICC, CPST_NONE, 0, pszFile))
        MessageRes(hDlg, IDS_ERR_DEFAULT, MB_OK | MB_ICONERROR);
}

static VOID
OnSelectionChange(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szDefault[MAX_PATH];

    if (!pDevice)
        return;
    if (SendDlgItemMessageW(hDlg, IDC_SELECTION, CB_GETCURSEL, 0, 0) == 0)
    {
        SetDeviceDefault(hDlg, NULL);
    }
    else if (!GetDeviceDefault(pDevice, DeviceScope(pDevice), szDefault, _countof(szDefault)))
    {
        /* Manual keeps a default, so the choice survives a restart */
        PWSTR pList = EnumProfiles(pDevice, DeviceScope(pDevice));

        if (pList && *pList)
            SetDeviceDefault(hDlg, pList);
        if (pList)
            HeapFree(GetProcessHeap(), 0, pList);
    }
    FillAssociated(hDlg);
    UpdateDeviceButtons(hDlg);
}

static VOID
RemoveAssociation(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szFile[MAX_PATH], szPath[MAX_PATH], szDefault[MAX_PATH];

    if (!pDevice || SelectedProfileRow(hDlg, szFile, _countof(szFile)) < 0)
        return;
    /* The default goes only once the association is gone, so a refused change leaves both */
    if (!ProfilePath(szFile, szPath, _countof(szPath)) ||
        !WcsDisassociateColorProfileFromDevice(DeviceScope(pDevice), szPath, pDevice->szId))
    {
        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
    }
    else if (GetDeviceDefault(pDevice, DeviceScope(pDevice), szDefault, _countof(szDefault)) &&
             !_wcsicmp(szDefault, szFile))
    {
        SetDeviceDefault(hDlg, NULL);
    }
    UpdateDevice(hDlg);
}

static VOID
ResetToSystem(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szPath[MAX_PATH];
    PWSTR pUser;

    if (!pDevice || g_bSystem)
        return;
    pUser = EnumProfiles(pDevice, WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER);
    for (PWSTR p = pUser; p && *p; p += wcslen(p) + 1)
    {
        if (ProfilePath(p, szPath, _countof(szPath)))
            WcsDisassociateColorProfileFromDevice(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, szPath, pDevice->szId);
    }
    if (pUser)
        HeapFree(GetProcessHeap(), 0, pUser);
    WcsSetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER, pDevice->szId, CPT_ICC, CPST_NONE, 0, NULL);
    WcsSetUsePerUserProfiles(pDevice->szId, pDevice->Class, FALSE);
    UpdateDevice(hDlg);
}

/* ---- Associate dialog ---------------------------------------------------- */

static BOOL
SameFileContents(PCWSTR pszA, PCWSTR pszB)
{
    HANDLE hA = CreateFileW(pszA, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE hB = CreateFileW(pszB, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    BOOL bSame = FALSE;
    LARGE_INTEGER SizeA, SizeB;

    if (hA != INVALID_HANDLE_VALUE && hB != INVALID_HANDLE_VALUE &&
        GetFileSizeEx(hA, &SizeA) && GetFileSizeEx(hB, &SizeB) && SizeA.QuadPart == SizeB.QuadPart)
    {
        BYTE BufA[4096], BufB[4096];
        DWORD cbA, cbB;

        /* Equal only when both files reach their end together without a failed read */
        for (;;)
        {
            if (!ReadFile(hA, BufA, sizeof(BufA), &cbA, NULL) || !ReadFile(hB, BufB, sizeof(BufB), &cbB, NULL) ||
                cbA != cbB || memcmp(BufA, BufB, cbA))
                break;
            if (!cbA)
            {
                bSame = TRUE;
                break;
            }
        }
    }
    if (hA != INVALID_HANDLE_VALUE)
        CloseHandle(hA);
    if (hB != INVALID_HANDLE_VALUE)
        CloseHandle(hB);
    return bSame;
}

static BOOL
InstallFromFile(HWND hDlg, PWSTR pszFile, DWORD cch)
{
    WCHAR szPath[MAX_PATH] = L"", szFilter[128], szTitle[64];
    OPENFILENAMEW ofn = { sizeof(ofn) };
    PCWSTR pName;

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
    ofn.lpstrFile = szPath;
    ofn.nMaxFile = _countof(szPath);
    ofn.lpstrTitle = szTitle;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn))
        return FALSE;

    pName = wcsrchr(szPath, L'\\');
    pName = pName ? pName + 1 : szPath;
    g_bProfilesChanged = TRUE;
    if (!InstallColorProfileW(NULL, szPath))
    {
        WCHAR szInstalled[MAX_PATH];

        /* The same file already installed is fine for an association; another file of that name is not */
        if (!ProfilePath(pName, szInstalled, _countof(szInstalled)) || !SameFileContents(szPath, szInstalled))
        {
            MessageRes(hDlg, IDS_ERR_ADD, MB_OK | MB_ICONERROR);
            return FALSE;
        }
    }
    StringCchCopyW(pszFile, cch, pName);
    return TRUE;
}

static VOID
InitProfileColumns(HWND hList, const UINT *pidCols, const int *pPercent, int cCols)
{
    RECT rc;
    int cx;

    GetClientRect(hList, &rc);
    cx = rc.right - GetSystemMetrics(SM_CXVSCROLL);
    ListView_SetExtendedListViewStyle(hList, LVS_EX_FULLROWSELECT);
    for (int i = 0; i < cCols; i++)
    {
        LVCOLUMNW lvc = { LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM };
        WCHAR szText[64];

        LoadStringW(g_hApplet, pidCols[i], szText, _countof(szText));
        lvc.pszText = szText;
        lvc.cx = cx * pPercent[i] / 100;
        lvc.iSubItem = i;
        ListView_InsertColumn(hList, i, &lvc);
    }
}

static INT_PTR CALLBACK
AssociateDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static PWSTR s_pszResult;
    HWND hList = GetDlgItem(hDlg, IDC_ASSOC_LIST);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            static const UINT Cols[] = { IDS_COL_NAME, IDS_COL_FILE };
            static const int Percent[] = { 60, 40 };
            WCHAR szName[MAX_PATH];
            PWSTR pList = EnumProfiles(NULL, WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE);
            int iItem = 0;

            s_pszResult = (PWSTR)lParam;
            InitProfileColumns(hList, Cols, Percent, _countof(Cols));
            for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
            {
                ProfileName(p, szName, _countof(szName));
                iItem = AddListRow(hList, iItem, ROW_PROFILE, szName, p) + 1;
            }
            if (pList)
                HeapFree(GetProcessHeap(), 0, pList);
            EnableWindow(GetDlgItem(hDlg, IDOK), FALSE);
            return TRUE;
        }

        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->idFrom == IDC_ASSOC_LIST)
            {
                if (((LPNMHDR)lParam)->code == LVN_ITEMCHANGED)
                    EnableWindow(GetDlgItem(hDlg, IDOK), ListView_GetNextItem(hList, -1, LVNI_SELECTED) >= 0);
                else if (((LPNMHDR)lParam)->code == NM_DBLCLK && ListView_GetNextItem(hList, -1, LVNI_SELECTED) >= 0)
                    PostMessageW(hDlg, WM_COMMAND, IDOK, 0);
            }
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_ASSOC_BROWSE:
                    if (InstallFromFile(hDlg, s_pszResult, MAX_PATH))
                        EndDialog(hDlg, IDOK);
                    return TRUE;

                case IDOK:
                {
                    int iSel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);

                    if (iSel < 0)
                        return TRUE;
                    ListView_GetItemText(hList, iSel, 1, s_pszResult, MAX_PATH);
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
AddAssociation(HWND hDlg)
{
    COLORDEVICE *pDevice = CurrentDevice(hDlg);
    WCHAR szFile[MAX_PATH] = L"", szPath[MAX_PATH];

    if (!pDevice ||
        DialogBoxParamW(g_hApplet, MAKEINTRESOURCEW(IDD_ASSOCIATE), hDlg, AssociateDlgProc, (LPARAM)szFile) != IDOK ||
        !szFile[0])
    {
        return;
    }
    if (!ProfilePath(szFile, szPath, _countof(szPath)) ||
        !WcsAssociateColorProfileWithDevice(DeviceScope(pDevice), szPath, pDevice->szId))
    {
        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
    }
    UpdateDevice(hDlg);
}

/* ---- Identify monitors --------------------------------------------------- */

#define IDENTIFY_CLASS L"OrosiColorCplIdentify"

static LRESULT CALLBACK
IdentifyWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_CREATE:
            SetTimer(hwnd, 1, 3000, NULL);
            return 0;

        case WM_TIMER:
        case WM_LBUTTONDOWN:
            DestroyWindow(hwnd);
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            WCHAR szNumber[8];
            HFONT hFont, hOld;

            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, GetSysColorBrush(COLOR_HIGHLIGHT));
            hFont = CreateFontW(-(rc.bottom * 3 / 4), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            hOld = SelectObject(hdc, hFont);
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_HIGHLIGHTTEXT));
            StringCchPrintfW(szNumber, _countof(szNumber), L"%u", (UINT)GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            DrawTextW(hdc, szNumber, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, hOld);
            DeleteObject(hFont);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL CALLBACK
IdentifyMonitorProc(HMONITOR hMonitor, [[maybe_unused]] HDC hdc, [[maybe_unused]] LPRECT prc, LPARAM lParam)
{
    MONITORINFOEXW mi;
    HWND hOwner = (HWND)lParam;

    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMonitor, (MONITORINFO *)&mi))
        return TRUE;
    for (UINT i = 0; i < g_cDevices; i++)
    {
        const COLORDEVICE *pDevice = &g_Devices[i];
        int cy = (mi.rcMonitor.bottom - mi.rcMonitor.top) / 4;
        HWND hwnd;

        if (pDevice->Class != CLASS_MONITOR || _wcsicmp(pDevice->szAdapter, mi.szDevice))
            continue;
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, IDENTIFY_CLASS, NULL, WS_POPUP | WS_BORDER,
                               mi.rcMonitor.left + 2 * cy / 5, mi.rcMonitor.bottom - cy - 2 * cy / 5, cy, cy,
                               hOwner, NULL, g_hApplet, NULL);
        if (hwnd)
        {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, pDevice->Number);
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        }
        break;
    }
    return TRUE;
}

static VOID
IdentifyMonitors(HWND hDlg)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = IdentifyWndProc;
    wc.hInstance = g_hApplet;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = IDENTIFY_CLASS;
    RegisterClassW(&wc);
    EnumDisplayMonitors(NULL, NULL, IdentifyMonitorProc, (LPARAM)GetParent(hDlg));
}

/* The group rows draw as a caption with a rule, like the shell's list groups */
static LRESULT
DrawAssociatedRow(LPNMLVCUSTOMDRAW pcd)
{
    switch (pcd->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;

        case CDDS_ITEMPREPAINT:
        {
            HWND hList = pcd->nmcd.hdr.hwndFrom;
            HDC hdc = pcd->nmcd.hdc;
            RECT rc, rcText;
            SIZE size;
            WCHAR szText[128];
            HPEN hPen, hOldPen;
            int y;

            if (pcd->nmcd.lItemlParam != ROW_HEADER)
                return CDRF_DODEFAULT;
            ListView_GetItemRect(hList, (int)pcd->nmcd.dwItemSpec, &rc, LVIR_BOUNDS);
            ListView_GetItemText(hList, (int)pcd->nmcd.dwItemSpec, 0, szText, _countof(szText));
            FillRect(hdc, &rc, GetSysColorBrush(COLOR_WINDOW));
            rcText = rc;
            rcText.left += 6;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_HOTLIGHT));
            DrawTextW(hdc, szText, -1, &rcText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            GetTextExtentPoint32W(hdc, szText, (int)wcslen(szText), &size);
            y = (rc.top + rc.bottom) / 2;
            hPen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_HOTLIGHT));
            hOldPen = SelectObject(hdc, hPen);
            MoveToEx(hdc, rcText.left + size.cx + 4, y, NULL);
            LineTo(hdc, rc.right - 8, y);
            SelectObject(hdc, hOldPen);
            DeleteObject(hPen);
            return CDRF_SKIPDEFAULT;
        }
    }
    return CDRF_DODEFAULT;
}

static VOID
ShowProfilesMenu(HWND hDlg)
{
    HMENU hMenu = LoadMenuW(g_hApplet, MAKEINTRESOURCEW(IDM_PROFILES));
    RECT rc;

    if (!hMenu)
        return;
    GetWindowRect(GetDlgItem(hDlg, IDC_PROFILES_MENU), &rc);
    if (TrackPopupMenu(GetSubMenu(hMenu, 0), TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_RETURNCMD, rc.right, rc.bottom, 0,
                       hDlg, NULL) == IDM_RESET)
    {
        ResetToSystem(hDlg);
    }
    DestroyMenu(hMenu);
}

static INT_PTR CALLBACK
DevicesPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            static const UINT Cols[] = { IDS_COL_NAME, IDS_COL_FILE };
            static const int Percent[] = { 65, 35 };
            HWND hDevice = GetDlgItem(hDlg, IDC_DEVICE);
            HWND hSel = GetDlgItem(hDlg, IDC_SELECTION);
            WCHAR szText[128];
            BOOL bDisplay = FALSE;

            InitProfileColumns(GetDlgItem(hDlg, IDC_ASSOCIATED), Cols, Percent, _countof(Cols));
            LoadStringW(g_hApplet, IDS_SEL_AUTOMATIC, szText, _countof(szText));
            SendMessageW(hSel, CB_ADDSTRING, 0, (LPARAM)szText);
            LoadStringW(g_hApplet, IDS_SEL_MANUAL, szText, _countof(szText));
            SendMessageW(hSel, CB_ADDSTRING, 0, (LPARAM)szText);

            g_cDevices = EnumDevices(g_Devices, _countof(g_Devices));
            for (UINT i = 0; i < g_cDevices; i++)
            {
                SendMessageW(hDevice, CB_ADDSTRING, 0, (LPARAM)g_Devices[i].szName);
                bDisplay |= g_Devices[i].Class == CLASS_MONITOR;
            }
            if (!g_cDevices)
            {
                LoadStringW(g_hApplet, IDS_NODEVICE, szText, _countof(szText));
                SendMessageW(hDevice, CB_ADDSTRING, 0, (LPARAM)szText);
                EnableWindow(hDevice, FALSE);
            }
            SendMessageW(hDevice, CB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(hDlg, IDC_IDENTIFY), bDisplay);
            /* The system settings are what this window edits; there is nothing to opt into */
            if (g_bSystem)
                ShowWindow(GetDlgItem(hDlg, IDC_PER_USER), SW_HIDE);
            UpdateDevice(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_DEVICE:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        UpdateDevice(hDlg);
                    break;
                case IDC_SELECTION:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                        OnSelectionChange(hDlg);
                    break;
                case IDC_PER_USER:
                    SetOwnSettings(hDlg, IsDlgButtonChecked(hDlg, IDC_PER_USER) == BST_CHECKED);
                    break;
                case IDC_IDENTIFY:
                    IdentifyMonitors(hDlg);
                    break;
                case IDC_DEV_ADD:
                    AddAssociation(hDlg);
                    break;
                case IDC_DEV_REMOVE:
                    RemoveAssociation(hDlg);
                    break;
                case IDC_SET_DEFAULT:
                {
                    WCHAR szFile[MAX_PATH];

                    if (SelectedProfileRow(hDlg, szFile, _countof(szFile)) >= 0)
                    {
                        SetDeviceDefault(hDlg, szFile);
                        UpdateDevice(hDlg);
                    }
                    break;
                }
                case IDC_PROFILES_MENU:
                    ShowProfilesMenu(hDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
        {
            LPNMHDR pnm = (LPNMHDR)lParam;

            if (pnm->idFrom == IDC_ASSOCIATED)
            {
                if (pnm->code == NM_CUSTOMDRAW)
                {
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, DrawAssociatedRow((LPNMLVCUSTOMDRAW)lParam));
                    return TRUE;
                }
                if (pnm->code == LVN_ITEMCHANGING)
                {
                    LPNMLISTVIEW plv = (LPNMLISTVIEW)lParam;

                    /* The group captions are not rows to pick */
                    if ((plv->uChanged & LVIF_STATE) && (plv->uNewState & LVIS_SELECTED) &&
                        RowParam(pnm->hwndFrom, plv->iItem) == ROW_HEADER)
                    {
                        SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, TRUE);
                        return TRUE;
                    }
                }
                else if (pnm->code == LVN_ITEMCHANGED)
                {
                    UpdateDeviceButtons(hDlg);
                }
            }
            else if (pnm->idFrom == IDC_INFO_LINK && (pnm->code == NM_CLICK || pnm->code == NM_RETURN))
            {
                MessageRes(hDlg, IDS_INFO, MB_OK | MB_ICONINFORMATION);
            }
            else if (pnm->code == PSN_SETACTIVE && g_bProfilesChanged)
            {
                /* Profile names may have changed on the other page */
                g_bProfilesChanged = FALSE;
                FillAssociated(hDlg);
                UpdateDeviceButtons(hDlg);
            }
            break;
        }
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
    /* 'RGB ', 'XYZ ' and 'Win ' read better without the padding */
    for (int i = 3; i > 0 && psz[i] == L' '; i--)
        psz[i] = UNICODE_NULL;
    if (!Value)
        psz[0] = UNICODE_NULL;
}

static VOID
ShowDescription(HWND hDlg, PCWSTR pszFile)
{
    static const UINT Ids[] =
    {
        IDC_DESC_CREATED, IDC_DESC_SPACE, IDC_DESC_MODEL, IDC_DESC_PCS, IDC_DESC_CMM, IDC_DESC_VERSION,
        IDC_DESC_PUBLISHER
    };
    HPROFILE hProfile = pszFile ? OpenProfileFile(pszFile) : NULL;
    PROFILEHEADER Header;
    WCHAR szText[MAX_PATH];

    for (UINT i = 0; i < _countof(Ids); i++)
        SetDlgItemTextW(hDlg, Ids[i], L"");
    if (!hProfile)
        return;

    if (GetColorProfileHeader(hProfile, &Header))
    {
        /* Each DWORD of the date holds two big-endian WORDs: year|month, day|hour */
        SYSTEMTIME st = { 0 };

        st.wYear = HIWORD(Header.phDateTime[0]);
        st.wMonth = LOWORD(Header.phDateTime[0]);
        st.wDay = HIWORD(Header.phDateTime[1]);
        if (st.wYear && st.wMonth >= 1 && st.wMonth <= 12 && st.wDay >= 1 && st.wDay <= 31 &&
            GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, szText, _countof(szText)))
        {
            SetDlgItemTextW(hDlg, IDC_DESC_CREATED, szText);
        }
        FourCC(Header.phDataColorSpace, szText);
        SetDlgItemTextW(hDlg, IDC_DESC_SPACE, szText);
        FourCC(Header.phConnectionSpace, szText);
        SetDlgItemTextW(hDlg, IDC_DESC_PCS, szText);
        FourCC(Header.phCMMType, szText);
        SetDlgItemTextW(hDlg, IDC_DESC_CMM, szText);
        StringCchPrintfW(szText, _countof(szText), L"%u.%u.%u", Header.phVersion >> 24,
                         (Header.phVersion >> 20) & 0xF, (Header.phVersion >> 16) & 0xF);
        SetDlgItemTextW(hDlg, IDC_DESC_VERSION, szText);
    }
    if (ReadTextTag(hProfile, SIG_DMDD, szText, _countof(szText)))
        SetDlgItemTextW(hDlg, IDC_DESC_MODEL, szText);
    if (ReadTextTag(hProfile, SIG_DMND, szText, _countof(szText)))
        SetDlgItemTextW(hDlg, IDC_DESC_PUBLISHER, szText);
    CloseColorProfile(hProfile);
}

/* WCS profiles are XML, so mscms enumerates only the ICC ones; list each kind under its header */
static int
AddWcsProfiles(HWND hList, int iItem, PCWSTR pszSpec, UINT idGroup)
{
    WCHAR szPath[MAX_PATH], szText[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE hFind;

    if (!ProfilePath(pszSpec, szPath, _countof(szPath)))
        return iItem;
    hFind = FindFirstFileW(szPath, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return iItem;
    LoadStringW(g_hApplet, idGroup, szText, _countof(szText));
    iItem = AddListRow(hList, iItem, ROW_HEADER, szText, NULL) + 1;
    do
    {
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        ProfileName(Data.cFileName, szText, _countof(szText));
        iItem = AddListRow(hList, iItem, ROW_PROFILE, szText, Data.cFileName);
        if (iItem < 0)
            break;
        iItem++;
    } while (FindNextFileW(hFind, &Data));
    FindClose(hFind);
    return iItem;
}

static VOID
FillProfileList(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    PWSTR pList = EnumProfiles(NULL, WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE);
    int iItem = 0;

    ListView_DeleteAllItems(hList);
    if (pList && *pList)
    {
        WCHAR szText[64];

        LoadStringW(g_hApplet, IDS_GROUP_ICC, szText, _countof(szText));
        iItem = AddListRow(hList, iItem, ROW_HEADER, szText, NULL) + 1;
    }
    for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
    {
        WCHAR szName[MAX_PATH], szClass[64] = L"";
        HPROFILE hProfile = OpenProfileFile(p);
        PROFILEHEADER Header;

        ProfileName(p, szName, _countof(szName));
        if (hProfile)
        {
            if (GetColorProfileHeader(hProfile, &Header))
                LoadStringW(g_hApplet, ClassString(Header.phClass), szClass, _countof(szClass));
            CloseColorProfile(hProfile);
        }
        iItem = AddListRow(hList, iItem, ROW_PROFILE, szName, p);
        if (iItem < 0)
            break;
        ListView_SetItemText(hList, iItem, 2, szClass);
        iItem++;
    }
    if (pList)
        HeapFree(GetProcessHeap(), 0, pList);
    iItem = AddWcsProfiles(hList, iItem, L"*.cdmp", IDS_WCS_DEVICE);
    iItem = AddWcsProfiles(hList, iItem, L"*.camp", IDS_WCS_VIEWING);
    AddWcsProfiles(hList, iItem, L"*.gmmp", IDS_WCS_GAMUT);
    EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), FALSE);
    ShowDescription(hDlg, NULL);
}

static BOOL WcsDefaultInUse(PCWSTR pszFile);

/* TRUE when ICM\RegisteredProfiles of this hive names the file (camp, riac, rip, rirc, ris) */
static BOOL
RegisteredProfileInUse(HKEY hRoot, PCWSTR pszFile)
{
    WCHAR szName[64], szData[MAX_PATH];
    DWORD cchName, cbData, Type;
    LONG Status;
    BOOL bFound = FALSE;
    HKEY hKey;

    if (RegOpenKeyExW(hRoot, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ICM\\RegisteredProfiles", 0,
                      KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    for (DWORD i = 0; !bFound; i++)
    {
        cchName = _countof(szName);
        cbData = sizeof(szData) - sizeof(WCHAR);
        Status = RegEnumValueW(hKey, i, szName, &cchName, NULL, &Type, (PBYTE)szData, &cbData);
        if (Status == ERROR_MORE_DATA)
            continue;
        if (Status != ERROR_SUCCESS)
            break;
        szData[cbData / sizeof(WCHAR)] = UNICODE_NULL;
        bFound = Type == REG_SZ && !_wcsicmp(szData, pszFile);
    }
    RegCloseKey(hKey);
    return bFound;
}

/* IDS_REMOVE_DEFAULT when the file is a system color default, in this user's settings or the system's;
   else IDS_REMOVE_CONFIRM. A device association needs no refusal: removal drops it */
static UINT
RemoveConfirmText(PCWSTR pszFile)
{
    if (RegisteredProfileInUse(HKEY_LOCAL_MACHINE, pszFile) ||
        RegisteredProfileInUse(HKEY_CURRENT_USER, pszFile) || WcsDefaultInUse(pszFile))
        return IDS_REMOVE_DEFAULT;
    return IDS_REMOVE_CONFIRM;
}

/* Drop the file from every device's associations and defaults, in both scopes */
static VOID
DisassociateFromDevices(PCWSTR pszFile, PCWSTR pszPath)
{
    static const WCS_PROFILE_MANAGEMENT_SCOPE Scopes[] =
    {
        WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE, WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER
    };

    for (UINT i = 0; i < g_cDevices; i++)
    {
        for (UINT s = 0; s < _countof(Scopes); s++)
        {
            WCHAR szDefault[MAX_PATH];
            PWSTR pList = EnumProfiles(&g_Devices[i], Scopes[s]);

            for (PWSTR p = pList; p && *p; p += wcslen(p) + 1)
            {
                if (!_wcsicmp(p, pszFile))
                {
                    WcsDisassociateColorProfileFromDevice(Scopes[s], pszPath, g_Devices[i].szId);
                    break;
                }
            }
            if (pList)
                HeapFree(GetProcessHeap(), 0, pList);
            if (GetDeviceDefault(&g_Devices[i], Scopes[s], szDefault, _countof(szDefault)) &&
                !_wcsicmp(szDefault, pszFile))
            {
                WcsSetDefaultColorProfile(Scopes[s], g_Devices[i].szId, CPT_ICC, CPST_NONE, 0, NULL);
            }
        }
    }
}

/* Whether this process may delete the file, asked before any association is dropped */
static BOOL
CanDeleteFile(PCWSTR pszPath)
{
    HANDLE hFile = CreateFileW(pszPath, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                               OPEN_EXISTING, 0, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(hFile);
    return TRUE;
}

static VOID
RemoveProfile(HWND hDlg)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    int iSel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
    WCHAR szFile[MAX_PATH], szPath[MAX_PATH];

    if (iSel < 0 || RowParam(hList, iSel) != ROW_PROFILE)
        return;
    ListView_GetItemText(hList, iSel, 1, szFile, _countof(szFile));
    if (!*szFile)
        return;
    if (MessageRes(hDlg, RemoveConfirmText(szFile), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    /* A refused delete must leave the associations as they were */
    if (!ProfilePath(szFile, szPath, _countof(szPath)) || !CanDeleteFile(szPath))
    {
        MessageRes(hDlg, IDS_ERR_REMOVE, MB_OK | MB_ICONERROR);
        return;
    }
    DisassociateFromDevices(szFile, szPath);
    if (!UninstallColorProfileW(NULL, szPath, TRUE))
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
            static const UINT Cols[] = { IDS_COL_NAME, IDS_COL_FILE, IDS_COL_CLASS };
            static const int Percent[] = { 50, 26, 24 };

            InitProfileColumns(GetDlgItem(hDlg, IDC_LIST), Cols, Percent, _countof(Cols));
            FillProfileList(hDlg);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ADD)
            {
                WCHAR szFile[MAX_PATH];

                if (InstallFromFile(hDlg, szFile, _countof(szFile)))
                    FillProfileList(hDlg);
            }
            else if (LOWORD(wParam) == IDC_REMOVE)
            {
                RemoveProfile(hDlg);
            }
            break;

        case WM_NOTIFY:
        {
            LPNMHDR pnm = (LPNMHDR)lParam;

            if (pnm->idFrom != IDC_LIST)
                break;
            if (pnm->code == NM_CUSTOMDRAW)
            {
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, DrawAssociatedRow((LPNMLVCUSTOMDRAW)lParam));
                return TRUE;
            }
            if (pnm->code == LVN_ITEMCHANGING)
            {
                LPNMLISTVIEW plv = (LPNMLISTVIEW)lParam;

                /* The group captions are not rows to pick */
                if ((plv->uChanged & LVIF_STATE) && (plv->uNewState & LVIS_SELECTED) &&
                    RowParam(pnm->hwndFrom, plv->iItem) == ROW_HEADER)
                {
                    SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, TRUE);
                    return TRUE;
                }
            }
            else if (pnm->code == LVN_ITEMCHANGED)
            {
                HWND hList = pnm->hwndFrom;
                int iSel = ListView_GetNextItem(hList, -1, LVNI_SELECTED);
                BOOL bRow = iSel >= 0 && RowParam(hList, iSel) == ROW_PROFILE;
                WCHAR szFile[MAX_PATH] = L"";

                if (bRow)
                    ListView_GetItemText(hList, iSel, 1, szFile, _countof(szFile));
                EnableWindow(GetDlgItem(hDlg, IDC_REMOVE), bRow && *szFile);
                ShowDescription(hDlg, *szFile ? szFile : NULL);
            }
            break;
        }
    }
    return FALSE;
}

/* ---- Advanced ------------------------------------------------------------ */

/* One of the WCS default combos: the system default first, then the installed files */
typedef struct _WCSDEFAULT
{
    UINT idCombo;
    COLORPROFILETYPE Type;
    COLORPROFILESUBTYPE Subtype;
    UINT idBuiltIn;
    PCWSTR pszExt;
} WCSDEFAULT;

static const WCSDEFAULT g_WcsDefaults[] =
{
    { IDC_WCS_DEVICE,        CPT_DMP,  CPST_RGB_WORKING_SPACE,     IDS_DMP_SRGB,      L".cdmp" },
    { IDC_WCS_VIEWING,       CPT_CAMP, CPST_NONE,                  IDS_CAMP_SRGB,     L".camp" },
    { IDC_INTENT_PERCEPTUAL, CPT_GMMP, CPST_PERCEPTUAL,            IDS_GMMP_PHOTO,    L".gmmp" },
    { IDC_INTENT_RELATIVE,   CPT_GMMP, CPST_RELATIVE_COLORIMETRIC, IDS_GMMP_PROOFING, L".gmmp" },
    { IDC_INTENT_ABSOLUTE,   CPT_GMMP, CPST_ABSOLUTE_COLORIMETRIC, IDS_GMMP_PAPER,    L".gmmp" },
    { IDC_INTENT_SATURATION, CPT_GMMP, CPST_SATURATION,            IDS_GMMP_GRAPHICS, L".gmmp" },
};

/* TRUE when an Advanced page default, the system's or this user's, is this file */
static BOOL
WcsDefaultInUse(PCWSTR pszFile)
{
    static const WCS_PROFILE_MANAGEMENT_SCOPE Scopes[] =
    {
        WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE, WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER
    };

    for (UINT i = 0; i < _countof(g_WcsDefaults); i++)
    {
        for (UINT s = 0; s < _countof(Scopes); s++)
        {
            WCHAR szCurrent[MAX_PATH] = L"";

            if (WcsGetDefaultColorProfile(Scopes[s], NULL, g_WcsDefaults[i].Type, g_WcsDefaults[i].Subtype, 0,
                                          sizeof(szCurrent), szCurrent) &&
                !_wcsicmp(szCurrent, pszFile))
            {
                return TRUE;
            }
        }
    }
    return FALSE;
}

/* Rendering intents in the order the combo lists them */
static const struct { DWORD Intent; UINT idName; } g_Intents[] =
{
    { INTENT_PERCEPTUAL,            IDS_INTENT_PERCEPTUAL },
    { INTENT_RELATIVE_COLORIMETRIC, IDS_INTENT_RELATIVE },
    { INTENT_ABSOLUTE_COLORIMETRIC, IDS_INTENT_ABSOLUTE },
    { INTENT_SATURATION,            IDS_INTENT_SATURATION },
};

static WCS_PROFILE_MANAGEMENT_SCOPE
SettingsScope(VOID)
{
    return g_bSystem ? WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE : WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER;
}

static VOID
StripExtension(PWSTR psz)
{
    PWSTR pDot = wcsrchr(psz, L'.');

    if (pDot)
        *pDot = UNICODE_NULL;
}

static VOID
AddSystemDefaultItem(HWND hCombo, PCWSTR pszWhat)
{
    WCHAR szFormat[64], szText[MAX_PATH + 64];

    LoadStringW(g_hApplet, IDS_SYSTEM_DEFAULT, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, pszWhat);
    SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szText);
}

static VOID
FillWcsCombo(HWND hDlg, const WCSDEFAULT *pDef)
{
    HWND hCombo = GetDlgItem(hDlg, pDef->idCombo);
    WCHAR szSystem[MAX_PATH] = L"", szCurrent[MAX_PATH] = L"", szGlob[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE hFind;
    int iSel = 0;

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);

    /* What "system default" stands for: the machine's own choice for a user, the built-in otherwise */
    if (g_bSystem ||
        !WcsGetDefaultColorProfile(WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE, NULL, pDef->Type, pDef->Subtype, 0,
                                   sizeof(szSystem), szSystem) || !szSystem[0])
    {
        LoadStringW(g_hApplet, pDef->idBuiltIn, szSystem, _countof(szSystem));
    }
    else
    {
        StripExtension(szSystem);
    }
    AddSystemDefaultItem(hCombo, szSystem);

    WcsGetDefaultColorProfile(SettingsScope(), NULL, pDef->Type, pDef->Subtype, 0, sizeof(szCurrent), szCurrent);
    if (ProfilePath(L"*", szGlob, _countof(szGlob)) &&
        SUCCEEDED(StringCchCatW(szGlob, _countof(szGlob), pDef->pszExt)) &&
        (hFind = FindFirstFileW(szGlob, &fd)) != INVALID_HANDLE_VALUE)
    {
        do
        {
            WCHAR szStem[MAX_PATH];
            int iItem;

            StringCchCopyW(szStem, _countof(szStem), fd.cFileName);
            StripExtension(szStem);
            iItem = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szStem);
            if (iItem >= 0 && !_wcsicmp(fd.cFileName, szCurrent))
                iSel = iItem;
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    SendMessageW(hCombo, CB_SETCURSEL, iSel, 0);
}

static VOID
SaveWcsCombo(HWND hDlg, const WCSDEFAULT *pDef)
{
    HWND hCombo = GetDlgItem(hDlg, pDef->idCombo);
    int iSel = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
    WCHAR szFile[MAX_PATH] = L"";

    if (iSel > 0)
    {
        SendMessageW(hCombo, CB_GETLBTEXT, iSel, (LPARAM)szFile);
        StringCchCatW(szFile, _countof(szFile), pDef->pszExt);
    }
    if (!WcsSetDefaultColorProfile(SettingsScope(), NULL, pDef->Type, pDef->Subtype, 0, iSel > 0 ? szFile : NULL))
        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
}

static VOID
FillIntentCombo(HWND hDlg)
{
    HWND hCombo = GetDlgItem(hDlg, IDC_INTENT_DEFAULT);
    DWORD SystemIntent = INTENT_PERCEPTUAL, Current = INTENT_PERCEPTUAL;
    WCHAR szText[64];
    int iSel = 0;

    if (!g_bSystem)
        WcsGetDefaultRenderingIntent(WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE, &SystemIntent);
    szText[0] = UNICODE_NULL;
    for (UINT i = 0; i < _countof(g_Intents); i++)
    {
        if (g_Intents[i].Intent == SystemIntent)
            LoadStringW(g_hApplet, g_Intents[i].idName, szText, _countof(szText));
    }
    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    AddSystemDefaultItem(hCombo, szText);

    /* A choice equal to the one it would inherit shows as the default */
    WcsGetDefaultRenderingIntent(SettingsScope(), &Current);
    for (UINT i = 0; i < _countof(g_Intents); i++)
    {
        LoadStringW(g_hApplet, g_Intents[i].idName, szText, _countof(szText));
        SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szText);
        if (g_Intents[i].Intent == Current && Current != SystemIntent)
            iSel = i + 1;
    }
    SendMessageW(hCombo, CB_SETCURSEL, iSel, 0);
}

static VOID
SaveIntentCombo(HWND hDlg)
{
    int iSel = (int)SendDlgItemMessageW(hDlg, IDC_INTENT_DEFAULT, CB_GETCURSEL, 0, 0);

    if (iSel < 0 || iSel > (int)_countof(g_Intents))
        return;
    if (!WcsSetDefaultRenderingIntent(SettingsScope(), iSel ? g_Intents[iSel - 1].Intent : (DWORD)-1))
        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
}

/* Applies the vcgt calibration curve of the display's default profile; no profile means a linear ramp */
static VOID
LoadCalibration(const COLORDEVICE *pDevice)
{
    WORD Ramp[3][256];
    WCHAR szProfile[MAX_PATH];
    HPROFILE hProfile = NULL;
    BYTE *pData = NULL;
    DWORD cb = 0;
    HDC hdc;

    for (int i = 0; i < 256; i++)
        Ramp[0][i] = Ramp[1][i] = Ramp[2][i] = (WORD)(i * 257);

    if (GetDeviceDefault(pDevice, DeviceScope(pDevice), szProfile, _countof(szProfile)) &&
        (hProfile = OpenProfileFile(szProfile)) &&
        (pData = ReadTag(hProfile, SIG_VCGT, &cb)) && cb >= 18 && ReadBE32(pData + 8) == 0)
    {
        WORD cChannels = ReadBE16(pData + 12), cEntries = ReadBE16(pData + 14), cbEntry = ReadBE16(pData + 16);

        if ((cChannels == 1 || cChannels == 3) && cEntries >= 2 && (cbEntry == 1 || cbEntry == 2) &&
            18 + (DWORD)cChannels * cEntries * cbEntry <= cb)
        {
            for (int c = 0; c < 3; c++)
            {
                const BYTE *pTable = pData + 18 + (cChannels == 3 ? c : 0) * cEntries * cbEntry;

                for (int i = 0; i < 256; i++)
                {
                    DWORD Index = (DWORD)i * (cEntries - 1) / 255;

                    Ramp[c][i] = cbEntry == 2 ? ReadBE16(pTable + 2 * Index) : (WORD)(pTable[Index] * 257);
                }
            }
        }
    }
    else if (pData && cb >= 48 && ReadBE32(pData + 8) == 1)
    {
        /* Formula: gamma, minimum and maximum per channel, as s15Fixed16 */
        for (int c = 0; c < 3; c++)
        {
            double Gamma = (LONG)ReadBE32(pData + 12 + 12 * c) / 65536.0;
            double Min = (LONG)ReadBE32(pData + 16 + 12 * c) / 65536.0;
            double Max = (LONG)ReadBE32(pData + 20 + 12 * c) / 65536.0;

            for (int i = 0; i < 256 && Gamma > 0; i++)
            {
                double v = Min + (Max - Min) * pow(i / 255.0, Gamma);

                Ramp[c][i] = (WORD)(v <= 0 ? 0 : v >= 1 ? 65535 : v * 65535 + 0.5);
            }
        }
    }
    if (pData)
        HeapFree(GetProcessHeap(), 0, pData);
    if (hProfile)
        CloseColorProfile(hProfile);

    hdc = CreateDCW(L"DISPLAY", pDevice->szAdapter, NULL, NULL);
    if (hdc)
    {
        SetDeviceGammaRamp(hdc, Ramp);
        DeleteDC(hdc);
    }
}

static VOID
ReloadCalibrations(VOID)
{
    BOOL bEnabled = TRUE;
    COLORDEVICE Devices[_countof(g_Devices)];
    UINT cDevices;

    WcsGetCalibrationManagementState(&bEnabled);
    if (!bEnabled)
        return;
    cDevices = EnumDevices(Devices, _countof(Devices));
    for (UINT i = 0; i < cDevices; i++)
    {
        if (Devices[i].Class == CLASS_MONITOR)
            LoadCalibration(&Devices[i]);
    }
}

static VOID FillAdvanced(HWND hDlg);

static VOID
ChangeSystemDefaults(HWND hDlg)
{
    WCHAR szModule[MAX_PATH], szParams[MAX_PATH + 32];
    SHELLEXECUTEINFOW sei = { sizeof(sei) };

    GetModuleFileNameW(g_hApplet, szModule, _countof(szModule));
    StringCchPrintfW(szParams, _countof(szParams), L"\"%s\",ShowSystemDefaults", szModule);
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hDlg;
    sei.lpVerb = L"runas";
    sei.lpFile = L"rundll32.exe";
    sei.lpParameters = szParams;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess)
        return;

    /* What "system default" stands for may change there; the pages refill once it closes */
    EnableWindow(GetParent(hDlg), FALSE);
    while (MsgWaitForMultipleObjects(1, &sei.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
    {
        MSG msg;
        BOOL bQuit = FALSE;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                /* Leave the quit for the loop that owns it */
                PostQuitMessage((int)msg.wParam);
                bQuit = TRUE;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (bQuit)
            break;
    }
    CloseHandle(sei.hProcess);
    EnableWindow(GetParent(hDlg), TRUE);
    SetForegroundWindow(GetParent(hDlg));
    FillAdvanced(hDlg);
    g_bProfilesChanged = TRUE;
}

static VOID
CalibrateDisplay(HWND hDlg)
{
    if ((INT_PTR)ShellExecuteW(hDlg, NULL, L"dccw.exe", NULL, NULL, SW_SHOWNORMAL) <= 32)
        MessageRes(hDlg, IDS_NO_DCCW, MB_OK | MB_ICONINFORMATION);
}

static VOID
FillAdvanced(HWND hDlg)
{
    BOOL bCalibration = TRUE;

    for (UINT i = 0; i < _countof(g_WcsDefaults); i++)
        FillWcsCombo(hDlg, &g_WcsDefaults[i]);
    FillIntentCombo(hDlg);
    WcsGetCalibrationManagementState(&bCalibration);
    CheckDlgButton(hDlg, IDC_USE_CALIBRATION, bCalibration ? BST_CHECKED : BST_UNCHECKED);
}

static INT_PTR CALLBACK
AdvancedPageProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            Button_SetElevationRequiredState(GetDlgItem(hDlg, IDC_CALIBRATE), TRUE);
            Button_SetElevationRequiredState(GetDlgItem(hDlg, IDC_SYSTEM_DEFAULTS), TRUE);
            if (g_bSystem)
            {
                /* This window is the system defaults: the calibration switch is the machine's */
                EnableWindow(GetDlgItem(hDlg, IDC_USE_CALIBRATION), TRUE);
                ShowWindow(GetDlgItem(hDlg, IDC_PER_USER_NOTE), SW_HIDE);
                ShowWindow(GetDlgItem(hDlg, IDC_SYSTEM_DEFAULTS), SW_HIDE);
            }
            FillAdvanced(hDlg);
            return TRUE;

        case WM_COMMAND:
            if (HIWORD(wParam) == CBN_SELCHANGE)
            {
                if (LOWORD(wParam) == IDC_INTENT_DEFAULT)
                {
                    SaveIntentCombo(hDlg);
                    break;
                }
                for (UINT i = 0; i < _countof(g_WcsDefaults); i++)
                {
                    if (g_WcsDefaults[i].idCombo == LOWORD(wParam))
                        SaveWcsCombo(hDlg, &g_WcsDefaults[i]);
                }
                break;
            }
            switch (LOWORD(wParam))
            {
                case IDC_CALIBRATE:
                    CalibrateDisplay(hDlg);
                    break;
                case IDC_RELOAD:
                    ReloadCalibrations();
                    break;
                case IDC_USE_CALIBRATION:
                    if (!WcsSetCalibrationManagementState(IsDlgButtonChecked(hDlg, IDC_USE_CALIBRATION) == BST_CHECKED))
                        MessageRes(hDlg, IDS_ERR_SAVE, MB_OK | MB_ICONERROR);
                    break;
                case IDC_SYSTEM_DEFAULTS:
                    ChangeSystemDefaults(hDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
            /* The system defaults window may have changed what "system default" means */
            if (((LPNMHDR)lParam)->code == PSN_SETACTIVE)
                FillAdvanced(hDlg);
            break;
    }
    return FALSE;
}

/* ---- Sheet --------------------------------------------------------------- */

/* Changes apply as they are made, so the sheet has a single Close button */
static int CALLBACK
SheetCallback(HWND hwndDlg, UINT uMsg, [[maybe_unused]] LPARAM lParam)
{
    if (uMsg == PSCB_INITIALIZED)
    {
        WCHAR szClose[32];

        ShowWindow(GetDlgItem(hwndDlg, IDOK), SW_HIDE);
        LoadStringW(g_hApplet, IDS_CLOSE, szClose, _countof(szClose));
        SetDlgItemTextW(hwndDlg, IDCANCEL, szClose);
    }
    return 0;
}

static VOID
ShowColorManagement(HWND hwndParent)
{
    static const struct { UINT idTemplate; DLGPROC pfn; } Pages[] =
    {
        { IDD_DEVICES, DevicesPageProc }, { IDD_PROFILES, ProfilesPageProc }, { IDD_ADVANCED, AdvancedPageProc }
    };
    PROPSHEETPAGEW psp[_countof(Pages)];
    PROPSHEETHEADERW psh;
    WCHAR szCaption[128];
    HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");
    int cxIcon = GetSystemMetrics(SM_CXICON), cyIcon = GetSystemMetrics(SM_CYICON);

    g_hDisplayIcon = LoadImageW(hShell32, MAKEINTRESOURCEW(IDI_SHELL_DISPLAY), IMAGE_ICON, cxIcon, cyIcon, 0);
    g_hPrinterIcon = LoadImageW(hShell32, MAKEINTRESOURCEW(IDI_SHELL_PRINTER), IMAGE_ICON, cxIcon, cyIcon, 0);

    ZeroMemory(psp, sizeof(psp));
    for (UINT i = 0; i < _countof(Pages); i++)
    {
        psp[i].dwSize = sizeof(psp[i]);
        psp[i].hInstance = g_hApplet;
        psp[i].pszTemplate = MAKEINTRESOURCEW(Pages[i].idTemplate);
        psp[i].pfnDlgProc = Pages[i].pfn;
    }

    LoadStringW(g_hApplet, g_bSystem ? IDS_SYSTEM_CAPTION : IDS_CPLNAME, szCaption, _countof(szCaption));

    ZeroMemory(&psh, sizeof(psh));
    psh.dwSize = sizeof(psh);
    psh.dwFlags = PSH_PROPSHEETPAGE | PSH_USEICONID | PSH_NOAPPLYNOW | PSH_NOCONTEXTHELP | PSH_USECALLBACK;
    psh.hwndParent = hwndParent;
    psh.hInstance = g_hApplet;
    psh.pszIcon = MAKEINTRESOURCEW(IDI_CPLICON);
    psh.pszCaption = szCaption;
    psh.nPages = _countof(psp);
    psh.ppsp = psp;
    psh.pfnCallback = SheetCallback;

    PropertySheetW(&psh);

    if (g_hDisplayIcon)
        DestroyIcon(g_hDisplayIcon);
    if (g_hPrinterIcon)
        DestroyIcon(g_hPrinterIcon);
    g_hDisplayIcon = g_hPrinterIcon = NULL;
}

/* rundll32 colorcpl.cpl,ShowSystemDefaults, run elevated by Change system defaults */
VOID CALLBACK
ShowSystemDefaults(HWND hwnd, [[maybe_unused]] HINSTANCE hInst, [[maybe_unused]] LPSTR pszCmdLine,
                   [[maybe_unused]] int nCmdShow)
{
    g_bSystem = TRUE;
    ShowColorManagement(hwnd);
    g_bSystem = FALSE;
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
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_LINK_CLASS };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
