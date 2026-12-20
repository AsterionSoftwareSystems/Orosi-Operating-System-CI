/*
 * PROJECT:     Orosi AutoPlay settings
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: choose what happens when each type of media or device is inserted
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
#include <shellapi.h>
#include <shlwapi.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"

/* The values autoplay.dll reads when media arrives */
#define AUTOPLAY_KEY        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\AutoplayHandlers"
#define CHOSEN_KEY          AUTOPLAY_KEY L"\\UserChosenExecuteHandlers"
#define DEFAULT_KEY         AUTOPLAY_KEY L"\\EventHandlersDefaultSelection"
#define EVENTS_KEY          AUTOPLAY_KEY L"\\EventHandlers"
#define HANDLERS_KEY        AUTOPLAY_KEY L"\\Handlers"

#define HANDLER_PROMPT      L"MSPromptEachTime"
#define HANDLER_OPENFOLDER  L"MSOpenFolder"
#define HANDLER_NOACTION    L"MSTakeNoAction"

#define FRAME_CLASS         L"OrosiAutoPlayCplFrame"
#define PAGE_CLASS          L"OrosiAutoPlayCplPage"

typedef enum _AP_KIND
{
    AP_SECTION,     /* heading with a rule */
    AP_ROW,         /* icon, label and a choice */
    AP_MEDIA,       /* like AP_ROW, indented, governed by the per-media check box */
    AP_PERMEDIA     /* the per-media check box */
} AP_KIND;

#define AP_FOLDER   0x1     /* "Open folder" applies to this event */

typedef struct _AP_ROWDEF
{
    AP_KIND Kind;
    UINT idsText;
    PCWSTR pszEvent;
    int iStockIcon;
    UINT fFlags;
} AP_ROWDEF;

/* Event names as Windows stores them under UserChosenExecuteHandlers */
static const AP_ROWDEF g_Rows[] =
{
    { AP_SECTION,  IDS_SEC_REMOVABLE,   NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_REMOVABLE,   L"StorageOnArrival", SIID_DRIVEREMOVE, AP_FOLDER },
    { AP_PERMEDIA, IDS_PERMEDIA,        NULL, 0, 0 },
    { AP_MEDIA,    IDS_ROW_PICTURES,    L"ShowPicturesOnArrival", SIID_IMAGEFILES, AP_FOLDER },
    { AP_MEDIA,    IDS_ROW_VIDEOS,      L"PlayVideoFilesOnArrival", SIID_VIDEOFILES, AP_FOLDER },
    { AP_MEDIA,    IDS_ROW_MUSIC,       L"PlayMusicFilesOnArrival", SIID_AUDIOFILES, AP_FOLDER },
    { AP_MEDIA,    IDS_ROW_MIXED,       L"MixedContentOnArrival", SIID_MIXEDFILES, AP_FOLDER },
    { AP_SECTION,  IDS_SEC_CAMERA,      NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_MEMORYCARD,  L"CameraAlternate\\ShowPicturesOnArrival", SIID_MEDIACOMPACTFLASH, AP_FOLDER },
    { AP_SECTION,  IDS_SEC_DVD,         NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_DVDMOVIE,    L"PlayDVDMovieOnArrival", SIID_MEDIAMOVIEDVD, 0 },
    { AP_ROW,      IDS_ROW_DVDENHANCED, L"PlayEnhancedDVDOnArrival", SIID_MEDIAENHANCEDDVD, 0 },
    { AP_ROW,      IDS_ROW_DVDBLANK,    L"HandleDVDBurningOnArrival", SIID_MEDIADVDR, 0 },
    { AP_ROW,      IDS_ROW_DVDAUDIO,    L"PlayDVDAudioOnArrival", SIID_MEDIAAUDIODVD, 0 },
    { AP_SECTION,  IDS_SEC_BLURAY,      NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_BDMOVIE,     L"PlayBluRayOnArrival", SIID_MEDIABLUERAY, 0 },
    { AP_ROW,      IDS_ROW_BDBLANK,     L"HandleBDBurningOnArrival", SIID_MEDIABLANKCD, 0 },
    { AP_SECTION,  IDS_SEC_CD,          NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_CDAUDIO,     L"PlayCDAudioOnArrival", SIID_MEDIACDAUDIO, 0 },
    { AP_ROW,      IDS_ROW_CDENHANCED,  L"PlayEnhancedCDOnArrival", SIID_MEDIAENHANCEDCD, 0 },
    { AP_ROW,      IDS_ROW_CDBLANK,     L"HandleCDBurningOnArrival", SIID_MEDIABLANKCD, 0 },
    { AP_ROW,      IDS_ROW_VCD,         L"PlayVideoCDMovieOnArrival", SIID_MEDIAVCD, 0 },
    { AP_ROW,      IDS_ROW_SVCD,        L"PlaySuperVideoCDMovieOnArrival", SIID_MEDIASVCD, 0 },
    { AP_SECTION,  IDS_SEC_SOFTWARE,    NULL, 0, 0 },
    { AP_ROW,      IDS_ROW_SOFTWARE,    L"AutorunINFLegacyArrival", SIID_SOFTWARE, AP_FOLDER },
};

#define ROW_COUNT   ((int)_countof(g_Rows))

typedef struct _AP_ROWUI
{
    HWND hwndIcon;
    HWND hwndText;
    HWND hwndCombo;
    HICON hIcon;
    int yDesign;            /* top of the row in the unscrolled page */
} AP_ROWUI;

typedef HRESULT (WINAPI *PFNSHGETSTOCKICONINFO)(SHSTOCKICONID, UINT, SHSTOCKICONINFO *);

static HINSTANCE g_hApplet;
static HWND g_hwndFrame, g_hwndPage, g_hwndHeading, g_hwndUseAutoPlay, g_hwndReset, g_hwndSave, g_hwndCancel;
static HFONT g_hFont, g_hFontHeading;
static AP_ROWUI g_Ui[ROW_COUNT];
static int g_iDpi = 96, g_yScroll, g_cyContent;
static BOOL g_bDone;

static int
Sc(int x)
{
    return MulDiv(x, g_iDpi, 96);
}

static VOID
LoadText(UINT ids, PWSTR psz, UINT cch)
{
    if (!LoadStringW(g_hApplet, ids, psz, cch))
        psz[0] = UNICODE_NULL;
}

/* ---- Registry --------------------------------------------------------- */

static BOOL
ReadEnabled(VOID)
{
    DWORD dwDisabled = 0, dwType = 0, cb = sizeof(dwDisabled);
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, AUTOPLAY_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return TRUE;
    if (RegQueryValueExW(hKey, L"DisableAutoplay", NULL, &dwType, (LPBYTE)&dwDisabled, &cb) != ERROR_SUCCESS ||
        dwType != REG_DWORD)
    {
        dwDisabled = 0;
    }
    RegCloseKey(hKey);
    return !dwDisabled;
}

static BOOL
ReadChoice(PCWSTR pszEvent, PWSTR pszChoice, DWORD cchChoice)
{
    DWORD cb = (cchChoice - 1) * sizeof(WCHAR), dwType = 0;
    BOOL bFound = FALSE;
    HKEY hKey;

    pszChoice[0] = UNICODE_NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(hKey, pszEvent, NULL, &dwType, (LPBYTE)pszChoice, &cb) == ERROR_SUCCESS &&
            dwType == REG_SZ)
        {
            pszChoice[cb / sizeof(WCHAR)] = UNICODE_NULL;
            bFound = pszChoice[0] != UNICODE_NULL;
        }
        RegCloseKey(hKey);
    }
    if (!bFound)
        pszChoice[0] = UNICODE_NULL;
    return bFound;
}

/* An empty handler removes the choice: the event then falls back to its default */
static BOOL
WriteChoice(HKEY hChosen, HKEY hDefault, PCWSTR pszEvent, PCWSTR pszHandler)
{
    LSTATUS Status;

    if (!pszHandler || !pszHandler[0])
    {
        Status = RegDeleteValueW(hChosen, pszEvent);
        RegDeleteValueW(hDefault, pszEvent);
        return Status == ERROR_SUCCESS || Status == ERROR_FILE_NOT_FOUND;
    }

    Status = RegSetValueExW(hChosen, pszEvent, 0, REG_SZ, (const BYTE *)pszHandler,
                            (DWORD)(wcslen(pszHandler) + 1) * sizeof(WCHAR));
    RegSetValueExW(hDefault, pszEvent, 0, REG_SZ, (const BYTE *)pszHandler,
                   (DWORD)(wcslen(pszHandler) + 1) * sizeof(WCHAR));
    return Status == ERROR_SUCCESS;
}

/* ---- Choices ---------------------------------------------------------- */

static int
AddChoice(HWND hwndCombo, PCWSTR pszText, PCWSTR pszHandler)
{
    PWSTR pszCopy = NULL;
    int iItem;

    if (pszHandler)
    {
        SIZE_T cch = wcslen(pszHandler) + 1;

        pszCopy = (PWSTR)HeapAlloc(GetProcessHeap(), 0, cch * sizeof(WCHAR));
        if (!pszCopy)
            return CB_ERR;
        StringCchCopyW(pszCopy, cch, pszHandler);
    }
    iItem = (int)SendMessageW(hwndCombo, CB_ADDSTRING, 0, (LPARAM)pszText);
    if (iItem < 0)
    {
        if (pszCopy)
            HeapFree(GetProcessHeap(), 0, pszCopy);
        return CB_ERR;
    }
    SendMessageW(hwndCombo, CB_SETITEMDATA, iItem, (LPARAM)pszCopy);
    return iItem;
}

static VOID
FreeChoices(HWND hwndCombo)
{
    int cItems = (int)SendMessageW(hwndCombo, CB_GETCOUNT, 0, 0);

    for (int i = 0; i < cItems; i++)
    {
        PWSTR psz = (PWSTR)SendMessageW(hwndCombo, CB_GETITEMDATA, i, 0);

        if (psz && psz != (PWSTR)CB_ERR)
            HeapFree(GetProcessHeap(), 0, psz);
    }
    SendMessageW(hwndCombo, CB_RESETCONTENT, 0, 0);
}

/* The display name of a registered handler: its Action, which may be an indirect string */
static BOOL
GetHandlerAction(PCWSTR pszHandler, PWSTR pszText, UINT cchText)
{
    WCHAR szKey[256], szAction[MAX_PATH];
    DWORD cb = sizeof(szAction) - sizeof(WCHAR), dwType = 0;
    BOOL bOk = FALSE;
    HKEY hKey;

    if (FAILED(StringCchPrintfW(szKey, _countof(szKey), L"%s\\%s", HANDLERS_KEY, pszHandler)))
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(hKey, L"Action", NULL, &dwType, (LPBYTE)szAction, &cb) == ERROR_SUCCESS &&
        (dwType == REG_SZ || dwType == REG_EXPAND_SZ))
    {
        szAction[cb / sizeof(WCHAR)] = UNICODE_NULL;
        if (szAction[0] == L'@')
            bOk = SUCCEEDED(SHLoadIndirectString(szAction, pszText, cchText, NULL));
        else
            bOk = SUCCEEDED(StringCchCopyW(pszText, cchText, szAction));
    }
    RegCloseKey(hKey);
    return bOk && pszText[0];
}

/* Handlers registered for the event, then the built-in choices */
static VOID
FillChoices(HWND hwndCombo, const AP_ROWDEF *pRow)
{
    WCHAR szText[MAX_PATH], szChoice[128], szKey[256], szHandler[128];
    HKEY hKey;
    int iSel = 0;

    FreeChoices(hwndCombo);

    LoadText(IDS_CHOOSEDEFAULT, szText, _countof(szText));
    AddChoice(hwndCombo, szText, NULL);

    if (SUCCEEDED(StringCchPrintfW(szKey, _countof(szKey), L"%s\\%s", EVENTS_KEY, pRow->pszEvent)) &&
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        for (DWORD i = 0; ; i++)
        {
            DWORD cch = _countof(szHandler);
            LSTATUS Status = RegEnumValueW(hKey, i, szHandler, &cch, NULL, NULL, NULL, NULL);

            if (Status == ERROR_MORE_DATA)
                continue;
            if (Status != ERROR_SUCCESS)
                break;
            if (GetHandlerAction(szHandler, szText, _countof(szText)))
                AddChoice(hwndCombo, szText, szHandler);
        }
        RegCloseKey(hKey);
    }

    if (pRow->fFlags & AP_FOLDER)
    {
        LoadText(IDS_OPENFOLDER, szText, _countof(szText));
        AddChoice(hwndCombo, szText, HANDLER_OPENFOLDER);
    }
    LoadText(IDS_NOACTION, szText, _countof(szText));
    AddChoice(hwndCombo, szText, HANDLER_NOACTION);
    LoadText(IDS_PROMPT, szText, _countof(szText));
    AddChoice(hwndCombo, szText, HANDLER_PROMPT);

    if (ReadChoice(pRow->pszEvent, szChoice, _countof(szChoice)))
    {
        int cItems = (int)SendMessageW(hwndCombo, CB_GETCOUNT, 0, 0);

        for (int i = 1; i < cItems; i++)
        {
            PCWSTR psz = (PCWSTR)SendMessageW(hwndCombo, CB_GETITEMDATA, i, 0);

            if (psz && psz != (PCWSTR)CB_ERR && !_wcsicmp(psz, szChoice))
            {
                iSel = i;
                break;
            }
        }
        /* Saving must not drop a choice made elsewhere: it stays selectable as it is */
        if (!iSel)
        {
            int iItem = AddChoice(hwndCombo, szChoice, szChoice);

            if (iItem > 0)
                iSel = iItem;
        }
    }
    SendMessageW(hwndCombo, CB_SETCURSEL, iSel, 0);
}

static PCWSTR
SelectedHandler(HWND hwndCombo)
{
    int iSel = (int)SendMessageW(hwndCombo, CB_GETCURSEL, 0, 0);
    PCWSTR psz;

    if (iSel <= 0)
        return NULL;
    psz = (PCWSTR)SendMessageW(hwndCombo, CB_GETITEMDATA, iSel, 0);
    return (psz == (PCWSTR)CB_ERR) ? NULL : psz;
}

static VOID
EnableChoices(VOID)
{
    BOOL bOn = IsDlgButtonChecked(g_hwndPage, IDC_USEAUTOPLAY) == BST_CHECKED;
    BOOL bPerMedia = IsDlgButtonChecked(g_hwndPage, IDC_PERMEDIA) == BST_CHECKED;

    for (int i = 0; i < ROW_COUNT; i++)
    {
        switch (g_Rows[i].Kind)
        {
            case AP_ROW:
                EnableWindow(g_Ui[i].hwndCombo, bOn);
                break;
            case AP_MEDIA:
                EnableWindow(g_Ui[i].hwndCombo, bOn && bPerMedia);
                break;
            case AP_PERMEDIA:
                EnableWindow(g_Ui[i].hwndText, bOn);
                break;
            default:
                break;
        }
    }
}

static VOID
LoadChoices(VOID)
{
    BOOL bPerMedia = FALSE;

    CheckDlgButton(g_hwndPage, IDC_USEAUTOPLAY, ReadEnabled() ? BST_CHECKED : BST_UNCHECKED);
    for (int i = 0; i < ROW_COUNT; i++)
    {
        if (g_Rows[i].Kind != AP_ROW && g_Rows[i].Kind != AP_MEDIA)
            continue;
        FillChoices(g_Ui[i].hwndCombo, &g_Rows[i]);
        /* The per-media choices are in use when any of them is set */
        if (g_Rows[i].Kind == AP_MEDIA && SendMessageW(g_Ui[i].hwndCombo, CB_GETCURSEL, 0, 0) > 0)
            bPerMedia = TRUE;
    }
    CheckDlgButton(g_hwndPage, IDC_PERMEDIA, bPerMedia ? BST_CHECKED : BST_UNCHECKED);
    EnableChoices();
}

static VOID
ResetChoices(VOID)
{
    CheckDlgButton(g_hwndPage, IDC_USEAUTOPLAY, BST_CHECKED);
    CheckDlgButton(g_hwndPage, IDC_PERMEDIA, BST_UNCHECKED);
    for (int i = 0; i < ROW_COUNT; i++)
    {
        if (g_Ui[i].hwndCombo)
            SendMessageW(g_Ui[i].hwndCombo, CB_SETCURSEL, 0, 0);
    }
    EnableChoices();
}

static BOOL
SaveChoices(VOID)
{
    DWORD dwDisabled = (IsDlgButtonChecked(g_hwndPage, IDC_USEAUTOPLAY) == BST_CHECKED) ? 0 : 1;
    BOOL bPerMedia = IsDlgButtonChecked(g_hwndPage, IDC_PERMEDIA) == BST_CHECKED;
    HKEY hKey, hChosen, hDefault;
    BOOL bOk = FALSE;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, AUTOPLAY_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        bOk = RegSetValueExW(hKey, L"DisableAutoplay", 0, REG_DWORD, (const BYTE *)&dwDisabled,
                             sizeof(dwDisabled)) == ERROR_SUCCESS;
        RegCloseKey(hKey);
    }
    if (!bOk)
        return FALSE;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, CHOSEN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hChosen, NULL) != ERROR_SUCCESS)
        return FALSE;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, DEFAULT_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hDefault, NULL) != ERROR_SUCCESS)
    {
        RegCloseKey(hChosen);
        return FALSE;
    }

    for (int i = 0; i < ROW_COUNT; i++)
    {
        PCWSTR pszHandler;

        if (g_Rows[i].Kind == AP_ROW)
            pszHandler = SelectedHandler(g_Ui[i].hwndCombo);
        else if (g_Rows[i].Kind == AP_MEDIA)
            pszHandler = bPerMedia ? SelectedHandler(g_Ui[i].hwndCombo) : NULL;
        else
            continue;
        bOk &= WriteChoice(hChosen, hDefault, g_Rows[i].pszEvent, pszHandler);
    }
    RegCloseKey(hDefault);
    RegCloseKey(hChosen);
    return bOk;
}

/* ---- Layout ----------------------------------------------------------- */

#define MARGIN_X        60
#define ICON_X          (MARGIN_X + 16)
#define TEXT_X          (MARGIN_X + 46)
#define MEDIA_INDENT    76
#define COMBO_X         (MARGIN_X + 288)
#define COMBO_W         350
#define ROW_H           42
#define SECTION_H       48
#define BAND_H          56

static HWND
CreateChild(PCWSTR pszClass, PCWSTR pszText, DWORD dwStyle, UINT id)
{
    HWND hwnd = CreateWindowExW(0, pszClass, pszText, WS_CHILD | WS_VISIBLE | dwStyle, 0, 0, 10, 10,
                                g_hwndPage, (HMENU)(UINT_PTR)id, g_hApplet, NULL);

    if (hwnd)
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_hFont, FALSE);
    return hwnd;
}

static HWND
CreateTextChild(UINT ids, PCWSTR pszClass, DWORD dwStyle, UINT id)
{
    WCHAR szText[160];

    LoadText(ids, szText, _countof(szText));
    return CreateChild(pszClass, szText, dwStyle, id);
}

static VOID
CreatePageControls(VOID)
{
    PFNSHGETSTOCKICONINFO pfnStockIcon;
    HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");

    if (!hShell32)
        hShell32 = LoadLibraryW(L"shell32.dll");
    pfnStockIcon = hShell32 ? (PFNSHGETSTOCKICONINFO)GetProcAddress(hShell32, "SHGetStockIconInfo") : NULL;

    g_hwndHeading = CreateTextChild(IDS_HEADING, WC_STATICW, SS_LEFT | SS_NOPREFIX, (UINT)-1);
    if (g_hwndHeading)
        SendMessageW(g_hwndHeading, WM_SETFONT, (WPARAM)g_hFontHeading, FALSE);
    g_hwndUseAutoPlay = CreateTextChild(IDS_USEAUTOPLAY, WC_BUTTONW, BS_AUTOCHECKBOX | BS_NOTIFY | WS_TABSTOP | WS_GROUP,
                                        IDC_USEAUTOPLAY);

    for (int i = 0; i < ROW_COUNT; i++)
    {
        const AP_ROWDEF *pRow = &g_Rows[i];

        switch (pRow->Kind)
        {
            case AP_SECTION:
                g_Ui[i].hwndText = CreateTextChild(pRow->idsText, WC_STATICW, SS_LEFT | SS_NOPREFIX, (UINT)-1);
                break;

            case AP_PERMEDIA:
                g_Ui[i].hwndText = CreateTextChild(pRow->idsText, WC_BUTTONW,
                                                   BS_AUTOCHECKBOX | BS_NOTIFY | WS_TABSTOP | WS_GROUP, IDC_PERMEDIA);
                break;

            case AP_ROW:
            case AP_MEDIA:
                g_Ui[i].hwndIcon = CreateChild(WC_STATICW, NULL, SS_ICON | SS_REALSIZEIMAGE | SS_CENTERIMAGE, (UINT)-1);
                if (pfnStockIcon && g_Ui[i].hwndIcon)
                {
                    SHSTOCKICONINFO sii = { sizeof(sii) };

                    if (SUCCEEDED(pfnStockIcon((SHSTOCKICONID)pRow->iStockIcon, SHGSI_ICON | SHGSI_SMALLICON, &sii)))
                    {
                        g_Ui[i].hIcon = sii.hIcon;
                        SendMessageW(g_Ui[i].hwndIcon, STM_SETIMAGE, IMAGE_ICON, (LPARAM)sii.hIcon);
                    }
                }
                g_Ui[i].hwndText = CreateTextChild(pRow->idsText, WC_STATICW, SS_LEFT | SS_NOPREFIX, (UINT)-1);
                g_Ui[i].hwndCombo = CreateChild(WC_COMBOBOXW, NULL,
                                                CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP,
                                                IDC_COMBO_FIRST + i);
                break;
        }
    }

    g_hwndReset = CreateTextChild(IDS_RESET, WC_BUTTONW, BS_PUSHBUTTON | BS_NOTIFY | WS_TABSTOP | WS_GROUP, IDC_RESET);
}

/* Places the page controls; y values are design positions shifted by the scroll offset */
static VOID
LayoutPage(VOID)
{
    RECT rc;
    HDC hdc;
    HGDIOBJ hOld;
    SIZE size;
    WCHAR szText[160] = L"";
    int y = Sc(28), cxPage, cyCombo = Sc(30), cyText;

    /* CreateWindowEx sends WM_SIZE before the page and its controls exist */
    if (!g_hwndPage || !g_hwndHeading || !g_hwndReset)
        return;
    SetRectEmpty(&rc);
    GetClientRect(g_hwndPage, &rc);
    cxPage = rc.right;

    hdc = GetDC(g_hwndPage);
    hOld = SelectObject(hdc, g_hFont);
    GetTextExtentPoint32W(hdc, L"Ag", 2, &size);
    cyText = size.cy;
    SelectObject(hdc, hOld);
    ReleaseDC(g_hwndPage, hdc);
    for (int i = 0; i < ROW_COUNT; i++)
    {
        if (g_Rows[i].Kind == AP_ROW && g_Ui[i].hwndCombo)
        {
            cyCombo = (int)SendMessageW(g_Ui[i].hwndCombo, CB_GETITEMHEIGHT, (WPARAM)-1, 0) + Sc(8);
            break;
        }
    }

    hdc = GetDC(g_hwndPage);
    hOld = SelectObject(hdc, g_hFontHeading);
    GetWindowTextW(g_hwndHeading, szText, _countof(szText));
    GetTextExtentPoint32W(hdc, szText, (int)wcslen(szText), &size);
    SelectObject(hdc, hOld);
    ReleaseDC(g_hwndPage, hdc);
    MoveWindow(g_hwndHeading, Sc(MARGIN_X), y - g_yScroll, max(cxPage - Sc(MARGIN_X) * 2, size.cx), size.cy, FALSE);
    y += size.cy + Sc(18);

    MoveWindow(g_hwndUseAutoPlay, Sc(MARGIN_X), y - g_yScroll, cxPage - Sc(MARGIN_X) * 2, cyText + Sc(6), FALSE);
    y += cyText + Sc(22);

    for (int i = 0; i < ROW_COUNT; i++)
    {
        const AP_ROWDEF *pRow = &g_Rows[i];
        int xIndent = (pRow->Kind == AP_MEDIA) ? Sc(MEDIA_INDENT) : 0;

        g_Ui[i].yDesign = y;
        switch (pRow->Kind)
        {
            case AP_SECTION:
                if (i > 0)
                    y += Sc(14);
                g_Ui[i].yDesign = y;
                hdc = GetDC(g_hwndPage);
                hOld = SelectObject(hdc, g_hFont);
                GetWindowTextW(g_Ui[i].hwndText, szText, _countof(szText));
                GetTextExtentPoint32W(hdc, szText, (int)wcslen(szText), &size);
                SelectObject(hdc, hOld);
                ReleaseDC(g_hwndPage, hdc);
                MoveWindow(g_Ui[i].hwndText, Sc(MARGIN_X), y - g_yScroll, size.cx, cyText, FALSE);
                y += Sc(SECTION_H) - Sc(10);
                break;

            case AP_PERMEDIA:
                MoveWindow(g_Ui[i].hwndText, Sc(ICON_X), y - g_yScroll, cxPage - Sc(ICON_X) - Sc(MARGIN_X), cyText + Sc(6), FALSE);
                y += cyText + Sc(22);
                break;

            case AP_ROW:
            case AP_MEDIA:
                MoveWindow(g_Ui[i].hwndIcon, Sc(ICON_X) + xIndent, y - g_yScroll + (cyCombo - Sc(16)) / 2,
                           Sc(16), Sc(16), FALSE);
                MoveWindow(g_Ui[i].hwndText, Sc(TEXT_X) + xIndent, y - g_yScroll + (cyCombo - cyText) / 2,
                           Sc(COMBO_X) - Sc(TEXT_X) - xIndent - Sc(8), cyText, FALSE);
                MoveWindow(g_Ui[i].hwndCombo, Sc(COMBO_X), y - g_yScroll, Sc(COMBO_W), Sc(300), FALSE);
                y += Sc(ROW_H);
                break;
        }
    }

    y += Sc(8);
    GetWindowTextW(g_hwndReset, szText, _countof(szText));
    hdc = GetDC(g_hwndPage);
    hOld = SelectObject(hdc, g_hFont);
    GetTextExtentPoint32W(hdc, szText, (int)wcslen(szText), &size);
    SelectObject(hdc, hOld);
    ReleaseDC(g_hwndPage, hdc);
    MoveWindow(g_hwndReset, Sc(MARGIN_X), y - g_yScroll, size.cx + Sc(48), cyText + Sc(16), FALSE);
    y += cyText + Sc(16) + Sc(24);

    g_cyContent = y;
    InvalidateRect(g_hwndPage, NULL, TRUE);
}

static VOID
UpdateScroll(VOID)
{
    SCROLLINFO si = { sizeof(si) };
    RECT rc;
    int yMax;

    if (!g_hwndPage)
        return;
    SetRectEmpty(&rc);
    GetClientRect(g_hwndPage, &rc);
    yMax = max(0, g_cyContent - rc.bottom);
    if (g_yScroll > yMax)
        g_yScroll = yMax;

    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = g_cyContent - 1;
    si.nPage = rc.bottom;
    si.nPos = g_yScroll;
    SetScrollInfo(g_hwndPage, SB_VERT, &si, TRUE);
}

static VOID
ScrollTo(int yNew)
{
    RECT rc;
    int yMax, dy;

    GetClientRect(g_hwndPage, &rc);
    yMax = max(0, g_cyContent - rc.bottom);
    yNew = max(0, min(yNew, yMax));
    dy = g_yScroll - yNew;
    if (!dy)
        return;
    g_yScroll = yNew;
    ScrollWindowEx(g_hwndPage, 0, dy, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    SetScrollPos(g_hwndPage, SB_VERT, g_yScroll, TRUE);
    UpdateWindow(g_hwndPage);
}

/* Keyboard focus must not land on a control scrolled out of view */
static VOID
EnsureVisible(HWND hwndCtl)
{
    RECT rcPage, rcCtl;

    if (!hwndCtl || GetParent(hwndCtl) != g_hwndPage)
        return;
    GetClientRect(g_hwndPage, &rcPage);
    GetWindowRect(hwndCtl, &rcCtl);
    MapWindowPoints(NULL, g_hwndPage, (LPPOINT)&rcCtl, 2);
    if (rcCtl.top < Sc(8))
        ScrollTo(g_yScroll + rcCtl.top - Sc(8));
    else if (rcCtl.top + Sc(32) > rcPage.bottom)
        ScrollTo(g_yScroll + rcCtl.top + Sc(32) - rcPage.bottom + Sc(8));
}

/* ---- Windows ---------------------------------------------------------- */

static BOOL
IsHighContrast(VOID)
{
    HIGHCONTRASTW hc = { sizeof(hc) };

    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

static LRESULT CALLBACK
PageWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_SIZE:
            LayoutPage();
            UpdateScroll();
            LayoutPage();
            return 0;

        case WM_VSCROLL:
        {
            SCROLLINFO si = { sizeof(si), SIF_ALL };
            int yNew = g_yScroll;

            GetScrollInfo(hwnd, SB_VERT, &si);
            switch (LOWORD(wParam))
            {
                case SB_LINEUP:         yNew -= Sc(ROW_H); break;
                case SB_LINEDOWN:       yNew += Sc(ROW_H); break;
                case SB_PAGEUP:         yNew -= (int)si.nPage; break;
                case SB_PAGEDOWN:       yNew += (int)si.nPage; break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:  yNew = si.nTrackPos; break;
                case SB_TOP:            yNew = 0; break;
                case SB_BOTTOM:         yNew = g_cyContent; break;
            }
            ScrollTo(yNew);
            return 0;
        }

        case WM_MOUSEWHEEL:
            ScrollTo(g_yScroll - MulDiv(GET_WHEEL_DELTA_WPARAM(wParam), Sc(ROW_H) * 3, WHEEL_DELTA));
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            HPEN hPen = CreatePen(PS_SOLID, 1, GetSysColor(COLOR_3DLIGHT));
            HGDIOBJ hOld = SelectObject(hdc, hPen);

            GetClientRect(hwnd, &rc);
            /* The rule after each section heading */
            for (int i = 0; i < ROW_COUNT; i++)
            {
                RECT rcText;
                int yLine;

                if (g_Rows[i].Kind != AP_SECTION || !g_Ui[i].hwndText)
                    continue;
                GetWindowRect(g_Ui[i].hwndText, &rcText);
                MapWindowPoints(NULL, hwnd, (LPPOINT)&rcText, 2);
                yLine = (rcText.top + rcText.bottom) / 2 + 1;
                MoveToEx(hdc, rcText.right + Sc(4), yLine, NULL);
                LineTo(hdc, rc.right - Sc(MARGIN_X) / 2, yLine);
            }
            SelectObject(hdc, hOld);
            DeleteObject(hPen);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        {
            HDC hdc = (HDC)wParam;

            SetBkColor(hdc, GetSysColor(COLOR_WINDOW));
            if ((HWND)lParam == g_hwndHeading && !IsHighContrast())
                SetTextColor(hdc, RGB(0x1E, 0x39, 0x91));
            else
                SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }

        case WM_COMMAND:
        {
            UINT id = LOWORD(wParam), code = HIWORD(wParam);

            if (code == CBN_SETFOCUS || code == BN_SETFOCUS)
            {
                EnsureVisible((HWND)lParam);
                return 0;
            }
            if (id == IDC_USEAUTOPLAY || id == IDC_PERMEDIA)
            {
                if (code == BN_CLICKED)
                    EnableChoices();
                return 0;
            }
            if (id == IDC_RESET && code == BN_CLICKED)
            {
                ResetChoices();
                return 0;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static VOID
LayoutFrame(VOID)
{
    RECT rc;
    int cxButton = Sc(110), cyButton = Sc(28), yButton;

    if (!g_hwndFrame || !g_hwndPage || !g_hwndSave || !g_hwndCancel)
        return;
    SetRectEmpty(&rc);
    GetClientRect(g_hwndFrame, &rc);
    yButton = rc.bottom - Sc(BAND_H) + (Sc(BAND_H) - cyButton) / 2;
    MoveWindow(g_hwndPage, 0, 0, rc.right, max(0, rc.bottom - Sc(BAND_H)), TRUE);
    MoveWindow(g_hwndCancel, rc.right - Sc(48) - cxButton, yButton, cxButton, cyButton, TRUE);
    MoveWindow(g_hwndSave, rc.right - Sc(48) - cxButton * 2 - Sc(10), yButton, cxButton, cyButton, TRUE);
}

static LRESULT CALLBACK
FrameWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_SIZE:
            LayoutFrame();
            return 0;

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *pmmi = (MINMAXINFO *)lParam;

            pmmi->ptMinTrackSize.x = Sc(COMBO_X + COMBO_W + MARGIN_X);
            pmmi->ptMinTrackSize.y = Sc(320);
            return 0;
        }

        case DM_GETDEFID:
            return MAKELRESULT(IDC_SAVE, DC_HASDEFID);

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SAVE:
                    if (!SaveChoices())
                    {
                        WCHAR szText[128], szTitle[64];

                        LoadText(IDS_ERR_SAVE, szText, _countof(szText));
                        LoadText(IDS_CPLNAME, szTitle, _countof(szTitle));
                        MessageBoxW(hwnd, szText, szTitle, MB_OK | MB_ICONERROR);
                        /* Stay open so the choices are not lost */
                        return 0;
                    }
                    DestroyWindow(hwnd);
                    return 0;

                case IDC_CANCEL:
                    DestroyWindow(hwnd);
                    return 0;
            }
            break;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            for (int i = 0; i < ROW_COUNT; i++)
            {
                if (g_Ui[i].hwndCombo)
                    FreeChoices(g_Ui[i].hwndCombo);
            }
            g_bDone = TRUE;
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL
CreateFonts(VOID)
{
    NONCLIENTMETRICSW ncm = { sizeof(ncm) };
    LOGFONTW lf;

    if (!SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
        return FALSE;
    lf = ncm.lfMessageFont;
    g_hFont = CreateFontIndirectW(&lf);
    lf.lfHeight = lf.lfHeight * 3 / 2;
    g_hFontHeading = CreateFontIndirectW(&lf);
    return g_hFont && g_hFontHeading;
}

static VOID
ShowAutoPlay(HWND hwndParent)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    WCHAR szTitle[64], szText[64];
    HDC hdc;
    MSG msg;
    BOOL bQuit = FALSE;
    WPARAM QuitCode = 0;

    /* Opened again while it is open: bring the open page forward */
    if (g_hwndFrame)
    {
        SetForegroundWindow(g_hwndFrame);
        return;
    }
    ZeroMemory(g_Ui, sizeof(g_Ui));
    g_yScroll = 0;
    g_bDone = FALSE;

    hdc = GetDC(NULL);
    g_iDpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);
    if (g_iDpi <= 0)
        g_iDpi = 96;

    if (!CreateFonts())
        goto Cleanup;

    wc.lpfnWndProc = FrameWndProc;
    wc.hInstance = g_hApplet;
    wc.hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));
    wc.hIconSm = (HICON)LoadImageW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON), IMAGE_ICON,
                                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wc.hCursor = LoadCursorW(NULL, (PCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_3DFACE + 1);
    wc.lpszClassName = FRAME_CLASS;
    RegisterClassExW(&wc);

    wc.lpfnWndProc = PageWndProc;
    wc.hIcon = NULL;
    wc.hIconSm = NULL;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = PAGE_CLASS;
    RegisterClassExW(&wc);

    LoadText(IDS_CPLNAME, szTitle, _countof(szTitle));
    g_hwndFrame = CreateWindowExW(WS_EX_CONTROLPARENT, FRAME_CLASS, szTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, CW_USEDEFAULT, Sc(900), Sc(680), hwndParent, NULL, g_hApplet, NULL);
    if (!g_hwndFrame)
        goto Cleanup;

    /* Fit the frame in the work area of its monitor (the page scrolls), so Save and Cancel
       stay on screen on small displays */
    {
        MONITORINFO mi = { sizeof(mi) };
        RECT rcFrame;

        GetWindowRect(g_hwndFrame, &rcFrame);
        if (GetMonitorInfoW(MonitorFromWindow(g_hwndFrame, MONITOR_DEFAULTTONEAREST), &mi))
        {
            LONG cxWork = mi.rcWork.right - mi.rcWork.left, cyWork = mi.rcWork.bottom - mi.rcWork.top;
            LONG cx = min(rcFrame.right - rcFrame.left, cxWork), cy = min(rcFrame.bottom - rcFrame.top, cyWork);

            SetWindowPos(g_hwndFrame, NULL, mi.rcWork.left + (cxWork - cx) / 2, mi.rcWork.top + (cyWork - cy) / 2,
                         cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    g_hwndPage =CreateWindowExW(WS_EX_CONTROLPARENT, PAGE_CLASS, NULL, WS_CHILD | WS_VISIBLE | WS_VSCROLL |
                                 WS_CLIPCHILDREN, 0, 0, 10, 10, g_hwndFrame, NULL, g_hApplet, NULL);
    if (!g_hwndPage)
    {
        DestroyWindow(g_hwndFrame);
        goto Cleanup;
    }
    CreatePageControls();

    LoadText(IDS_SAVE, szText, _countof(szText));
    g_hwndSave = CreateWindowExW(0, WC_BUTTONW, szText, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_DEFPUSHBUTTON,
                                 0, 0, 10, 10, g_hwndFrame, (HMENU)IDC_SAVE, g_hApplet, NULL);
    LoadText(IDS_CANCEL, szText, _countof(szText));
    g_hwndCancel = CreateWindowExW(0, WC_BUTTONW, szText, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   0, 0, 10, 10, g_hwndFrame, (HMENU)IDC_CANCEL, g_hApplet, NULL);
    SendMessageW(g_hwndSave, WM_SETFONT, (WPARAM)g_hFont, FALSE);
    SendMessageW(g_hwndCancel, WM_SETFONT, (WPARAM)g_hFont, FALSE);

    LoadChoices();
    LayoutFrame();
    ShowWindow(g_hwndFrame, SW_SHOWNORMAL);
    SetFocus(g_hwndUseAutoPlay);

    while (!g_bDone)
    {
        BOOL bRet = GetMessageW(&msg, NULL, 0, 0);

        if (bRet <= 0)
        {
            /* The host is quitting: close the page, then hand the quit back */
            bQuit = bRet == 0;
            QuitCode = msg.wParam;
            if (IsWindow(g_hwndFrame))
                DestroyWindow(g_hwndFrame);
            break;
        }
        if (!IsDialogMessageW(g_hwndFrame, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

Cleanup:
    for (int i = 0; i < ROW_COUNT; i++)
    {
        if (g_Ui[i].hIcon)
            DestroyIcon(g_Ui[i].hIcon);
    }
    ZeroMemory(g_Ui, sizeof(g_Ui));
    if (g_hFontHeading)
        DeleteObject(g_hFontHeading);
    if (g_hFont)
        DeleteObject(g_hFont);
    g_hFont = g_hFontHeading = NULL;
    g_hwndFrame = g_hwndPage = g_hwndHeading = g_hwndUseAutoPlay = g_hwndReset = NULL;
    g_hwndSave = g_hwndCancel = NULL;
    UnregisterClassW(PAGE_CLASS, g_hApplet);
    UnregisterClassW(FRAME_CLASS, g_hApplet);
    if (bQuit)
        PostQuitMessage((int)QuitCode);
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
            ShowAutoPlay(hwndCPl);
            break;
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
