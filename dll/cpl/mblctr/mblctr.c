/*
 * PROJECT:     Orosi Mobility Center
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Control Panel item: brightness, volume, battery, orientation, external display,
 *              sync and presentation settings as a grid of tiles
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include <commctrl.h>
#include <shellapi.h>
#include <objbase.h>
#include <powrprof.h>
#include <cpl.h>
#include <strsafe.h>

#include "resource.h"
#include "mblctr.h"

#define TIMER_REFRESH   1

/* shell32 icon ids */
#define IDI_SHELL_HELP          24
#define IDI_SHELL_COMPUTER_SYNC 179

/* Tile grid, in dialog units */
#define GRID_COLUMNS    4
#define TILE_CX         108
#define TILE_CY         86
#define GRID_MARGIN     3

#define PRESENTATION_KEY L"Software\\Orosi\\MobilityCenter"

static HINSTANCE g_hApplet;

/* The built-in plans; powrprof names them in English, so they take our names */
static const GUID g_PlanBalanced = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };
static const GUID g_PlanHigh = { 0x8c5e7fda, 0xe8bf, 0x4a96, { 0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c } };
static const GUID g_PlanSaver = { 0xa1841308, 0x3541, 0x4fab, { 0xbc, 0x81, 0xf7, 0x15, 0x56, 0xf2, 0x0b, 0x4a } };
static GUID g_Plans[16];
static UINT g_cPlans;

typedef enum _TILE_ID
{
    TILE_BRIGHTNESS,
    TILE_VOLUME,
    TILE_BATTERY,
    TILE_ORIENTATION,
    TILE_EXTERNAL,
    TILE_SYNC,
    TILE_PRESENTATION,
    TILE_COUNT
} TILE_ID;

typedef struct _TILE
{
    UINT idCaption;
    UINT idControl;     /* The control in the middle of the tile */
    BOOL bVisible;
    BOOL bGrey;         /* Icon and status drawn disabled */
    RECT rc;
    HICON hIcon;
    BOOL bOwnIcon;
    WCHAR szStatus[160];
} TILE;

static TILE g_Tiles[TILE_COUNT] =
{
    { IDS_CAP_BRIGHTNESS,   IDC_BRIGHTNESS },
    { IDS_CAP_VOLUME,       IDC_VOLUME },
    { IDS_CAP_BATTERY,      IDC_PLAN },
    { IDS_CAP_ORIENTATION,  IDC_ROTATE },
    { IDS_CAP_EXTERNAL,     IDC_CONNECT },
    { IDS_CAP_SYNC,         IDC_SYNC },
    { IDS_CAP_PRESENTATION, IDC_PRESENT },
};

static BYTE g_BrightnessLevels[256];
static UINT g_cBrightnessLevels;
static HBRUSH g_hTopBrush, g_hWhiteBrush;

static COLORREF
TileTopColor(VOID)
{
    return RGB(238, 243, 250);
}

/* The wash halfway down, where the mute box sits */
static COLORREF
MuteBackColor(VOID)
{
    COLORREF Top = TileTopColor();

    return RGB((GetRValue(Top) + 255) / 2, (GetGValue(Top) + 255) / 2, (GetBValue(Top) + 255) / 2);
}

static VOID
SetTileIcon(TILE_ID Id, HICON hIcon, BOOL bOwn)
{
    TILE *pTile = &g_Tiles[Id];

    if (pTile->hIcon && pTile->bOwnIcon)
        DestroyIcon(pTile->hIcon);
    pTile->hIcon = hIcon;
    pTile->bOwnIcon = bOwn;
}

static HICON
LoadTileIcon(HINSTANCE hInst, UINT id)
{
    return LoadImageW(hInst, MAKEINTRESOURCEW(id), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                      GetSystemMetrics(SM_CYICON), 0);
}

static VOID
SetStatus(HWND hDlg, TILE_ID Id, PCWSTR pszText)
{
    TILE *pTile = &g_Tiles[Id];

    if (wcscmp(pTile->szStatus, pszText))
    {
        StringCchCopyW(pTile->szStatus, _countof(pTile->szStatus), pszText);
        InvalidateRect(hDlg, &pTile->rc, FALSE);
    }
}

static VOID
SetStatusRes(HWND hDlg, TILE_ID Id, UINT idText)
{
    WCHAR szText[160];

    LoadStringW(g_hApplet, idText, szText, _countof(szText));
    SetStatus(hDlg, Id, szText);
}

/* Full captions of the tile buttons (IDC_ROTATE..IDC_PRESENT), shortened to fit on screen */
static WCHAR g_szButtonText[IDC_PRESENT - IDC_ROTATE + 1][96];

static VOID
FitButtonText(HWND hDlg, UINT idButton)
{
    HWND hBtn = GetDlgItem(hDlg, idButton);
    PCWSTR pszFull = g_szButtonText[idButton - IDC_ROTATE];
    WCHAR szFit[_countof(g_szButtonText[0])];
    int cch = lstrlenW(pszFull), cxMax;
    HFONT hOldFont;
    SIZE size;
    RECT rc;
    HDC hdc;

    GetClientRect(hBtn, &rc);
    cxMax = rc.right - 6 * GetSystemMetrics(SM_CXEDGE);
    StringCchCopyW(szFit, _countof(szFit), pszFull);
    hdc = GetDC(hBtn);
    hOldFont = SelectObject(hdc, (HFONT)SendMessageW(hBtn, WM_GETFONT, 0, 0));
    while (cxMax > 0 && cch > 1 && GetTextExtentPoint32W(hdc, szFit, lstrlenW(szFit), &size) && size.cx > cxMax)
    {
        cch--;
        while (cch > 1 && pszFull[cch - 1] == L' ')
            cch--;
        StringCchCopyNW(szFit, _countof(szFit), pszFull, cch);
        StringCchCatW(szFit, _countof(szFit), L"\x2026");
    }
    SelectObject(hdc, hOldFont);
    ReleaseDC(hBtn, hdc);
    SetWindowTextW(hBtn, szFit);
}

static VOID
SetButtonRes(HWND hDlg, UINT idButton, UINT idText)
{
    LoadStringW(g_hApplet, idText, g_szButtonText[idButton - IDC_ROTATE], _countof(g_szButtonText[0]));
    FitButtonText(hDlg, idButton);
}

/* ---- Brightness ---------------------------------------------------------- */

/* The panel backlight, through the LCD device of the video port */
static HANDLE
OpenBacklight(VOID)
{
    return CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                       OPEN_EXISTING, 0, NULL);
}

static VOID
InitBrightness(HWND hDlg)
{
    HANDLE hLcd = OpenBacklight();
    HWND hSlider = GetDlgItem(hDlg, IDC_BRIGHTNESS);
    DISPLAY_BRIGHTNESS Current;
    DWORD cb = 0;

    g_cBrightnessLevels = 0;
    if (hLcd != INVALID_HANDLE_VALUE)
    {
        if (DeviceIoControl(hLcd, IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS, NULL, 0, g_BrightnessLevels,
                            sizeof(g_BrightnessLevels), &cb, NULL) && cb >= 2)
        {
            g_cBrightnessLevels = cb;
        }
        if (g_cBrightnessLevels &&
            DeviceIoControl(hLcd, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, NULL, 0, &Current, sizeof(Current), &cb, NULL))
        {
            SYSTEM_POWER_STATUS Status;
            BYTE Level = (GetSystemPowerStatus(&Status) && Status.ACLineStatus == 0) ? Current.ucDCBrightness
                                                                                     : Current.ucACBrightness;
            UINT iPos = 0;

            for (UINT i = 0; i < g_cBrightnessLevels; i++)
            {
                if (g_BrightnessLevels[i] <= Level)
                    iPos = i;
            }
            SendMessageW(hSlider, TBM_SETRANGE, TRUE, MAKELPARAM(0, g_cBrightnessLevels - 1));
            SendMessageW(hSlider, TBM_SETPOS, TRUE, iPos);
        }
        else
        {
            g_cBrightnessLevels = 0;
        }
        CloseHandle(hLcd);
    }
    /* Without a backlight the tile stays, greyed, as on a desktop with Windows */
    EnableWindow(hSlider, g_cBrightnessLevels != 0);
    g_Tiles[TILE_BRIGHTNESS].bGrey = g_cBrightnessLevels == 0;
    SetStatusRes(hDlg, TILE_BRIGHTNESS, IDS_BRIGHTNESS_STATUS);
}

static VOID
SetBrightness(HWND hDlg)
{
    UINT iPos = (UINT)SendDlgItemMessageW(hDlg, IDC_BRIGHTNESS, TBM_GETPOS, 0, 0);
    HANDLE hLcd;
    DISPLAY_BRIGHTNESS Brightness;
    DWORD cb;

    SYSTEM_POWER_STATUS Status;
    BOOL bOnBattery = GetSystemPowerStatus(&Status) && Status.ACLineStatus == 0;

    if (iPos >= g_cBrightnessLevels || (hLcd = OpenBacklight()) == INVALID_HANDLE_VALUE)
        return;
    /* Only the active power source's level changes; the other one is kept */
    if (!DeviceIoControl(hLcd, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, NULL, 0, &Brightness, sizeof(Brightness), &cb, NULL))
    {
        CloseHandle(hLcd);
        return;
    }
    Brightness.ucDisplayPolicy = DISPLAYPOLICY_BOTH;
    if (bOnBattery)
        Brightness.ucDCBrightness = g_BrightnessLevels[iPos];
    else
        Brightness.ucACBrightness = g_BrightnessLevels[iPos];
    DeviceIoControl(hLcd, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS, &Brightness, sizeof(Brightness), NULL, 0, &cb, NULL);
    CloseHandle(hLcd);
}

/* ---- Volume -------------------------------------------------------------- */

static VOID
ShowVolume(HWND hDlg)
{
    float Level = 0.0f;
    BOOL bMute = FALSE;
    BOOL bLevel = Volume_GetLevel(&Level);
    BOOL bHasMute = Volume_GetMute(&bMute);

    /* Without an output device the controls stay off */
    EnableWindow(GetDlgItem(hDlg, IDC_VOLUME), bLevel);
    EnableWindow(GetDlgItem(hDlg, IDC_MUTE), bHasMute);
    if (bLevel)
        SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETPOS, TRUE, (LPARAM)(Level * 100.0f + 0.5f));
    CheckDlgButton(hDlg, IDC_MUTE, bMute ? BST_CHECKED : BST_UNCHECKED);
    g_Tiles[TILE_VOLUME].bGrey = !bLevel;
    SetTileIcon(TILE_VOLUME, LoadTileIcon(g_hApplet, bMute ? IDI_MUTED : IDI_SPEAKER), TRUE);
    InvalidateRect(hDlg, &g_Tiles[TILE_VOLUME].rc, FALSE);
}

/* ---- Battery and plan ---------------------------------------------------- */

static BOOL
HasBattery(VOID)
{
    SYSTEM_POWER_STATUS Status;

    return GetSystemPowerStatus(&Status) && !(Status.BatteryFlag & 128) && Status.BatteryFlag != 255;
}

static VOID
ShowBattery(HWND hDlg)
{
    SYSTEM_POWER_STATUS Status;
    WCHAR szFormat[128], szText[160];
    UINT idText, idIcon, Percent;

    /* 255 is an unknown charge: the last status stays rather than a wrong one */
    if (!GetSystemPowerStatus(&Status) || Status.BatteryLifePercent > 100)
        return;
    Percent = Status.BatteryLifePercent;
    if (Status.BatteryFlag & 8)
        idText = IDS_BATTERY_CHARGING;
    else if (Status.ACLineStatus == 1)
        idText = Percent >= 100 ? IDS_BATTERY_FULL : IDS_BATTERY_PLUGGED;
    else
        idText = IDS_BATTERY_DISCHARGING;
    LoadStringW(g_hApplet, idText, szFormat, _countof(szFormat));
    StringCchPrintfW(szText, _countof(szText), szFormat, Percent);
    SetStatus(hDlg, TILE_BATTERY, szText);

    if (Status.BatteryFlag & 8)
        idIcon = IDI_BAT_CHARGING;
    else if (Percent >= 90)
        idIcon = IDI_BAT_FULL;
    else if (Percent >= 60)
        idIcon = IDI_BAT_HIGH;
    else if (Percent >= 30)
        idIcon = IDI_BAT_HALF;
    else if (Percent >= 10)
        idIcon = IDI_BAT_LOW;
    else
        idIcon = IDI_BAT_CRITICAL;
    SetTileIcon(TILE_BATTERY, LoadTileIcon(g_hApplet, idIcon), TRUE);
    InvalidateRect(hDlg, &g_Tiles[TILE_BATTERY].rc, FALSE);
}

static VOID
FillPlans(HWND hDlg)
{
    HWND hCombo = GetDlgItem(hDlg, IDC_PLAN);
    GUID *pActive = NULL;

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    g_cPlans = 0;
    PowerGetActiveScheme(NULL, &pActive);
    for (ULONG i = 0; g_cPlans < _countof(g_Plans); i++)
    {
        DWORD cb = sizeof(GUID);
        WCHAR szName[128];
        DWORD cbName = sizeof(szName);
        int iItem;

        if (PowerEnumerate(NULL, NULL, NULL, ACCESS_SCHEME, i, (UCHAR *)&g_Plans[g_cPlans], &cb) != ERROR_SUCCESS)
            break;
        if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanBalanced))
            LoadStringW(g_hApplet, IDS_PLAN_BALANCED, szName, _countof(szName));
        else if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanHigh))
            LoadStringW(g_hApplet, IDS_PLAN_HIGH, szName, _countof(szName));
        else if (IsEqualGUID(&g_Plans[g_cPlans], &g_PlanSaver))
            LoadStringW(g_hApplet, IDS_PLAN_SAVER, szName, _countof(szName));
        else if (PowerReadFriendlyName(NULL, &g_Plans[g_cPlans], NULL, NULL, (UCHAR *)szName, &cbName) != ERROR_SUCCESS)
            continue;     /* a plan of the user keeps the name it was given */
        iItem = (int)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szName);
        if (iItem < 0)
            continue;
        SendMessageW(hCombo, CB_SETITEMDATA, iItem, g_cPlans);
        if (pActive && IsEqualGUID(pActive, &g_Plans[g_cPlans]))
            SendMessageW(hCombo, CB_SETCURSEL, iItem, 0);
        g_cPlans++;
    }
    if (pActive)
        LocalFree(pActive);
    EnableWindow(hCombo, g_cPlans > 0);
}

/* ---- Screen orientation -------------------------------------------------- */

static BOOL
OrientationMode(DWORD Orientation, DEVMODEW *pdm)
{
    DWORD Current;

    ZeroMemory(pdm, sizeof(*pdm));
    pdm->dmSize = sizeof(*pdm);
    if (!EnumDisplaySettingsExW(NULL, ENUM_CURRENT_SETTINGS, pdm, 0))
        return FALSE;
    Current = (pdm->dmFields & DM_DISPLAYORIENTATION) ? pdm->dmDisplayOrientation : DMDO_DEFAULT;
    if ((Current & 1) != (Orientation & 1))
    {
        DWORD cx = pdm->dmPelsWidth;

        pdm->dmPelsWidth = pdm->dmPelsHeight;
        pdm->dmPelsHeight = cx;
    }
    pdm->dmDisplayOrientation = Orientation;
    pdm->dmFields = DM_DISPLAYORIENTATION | DM_PELSWIDTH | DM_PELSHEIGHT;
    return TRUE;
}

static DWORD
CurrentOrientation(VOID)
{
    DEVMODEW dm = { 0 };

    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsExW(NULL, ENUM_CURRENT_SETTINGS, &dm, 0) || !(dm.dmFields & DM_DISPLAYORIENTATION))
        return DMDO_DEFAULT;
    return dm.dmDisplayOrientation & 3;
}

static VOID
ShowOrientation(HWND hDlg)
{
    static const UINT Names[] = { IDS_LANDSCAPE, IDS_PORTRAIT, IDS_LANDSCAPE_FLIPPED, IDS_PORTRAIT_FLIPPED };
    DWORD Next = (CurrentOrientation() + 1) & 3;
    DEVMODEW dm;
    BOOL bCan = OrientationMode(Next, &dm) &&
                ChangeDisplaySettingsExW(NULL, &dm, NULL, CDS_TEST, NULL) == DISP_CHANGE_SUCCESSFUL;

    SetStatusRes(hDlg, TILE_ORIENTATION, Names[CurrentOrientation()]);
    /* A driver that cannot rotate keeps the tile, without the button */
    EnableWindow(GetDlgItem(hDlg, IDC_ROTATE), bCan);
}

static VOID
RotateScreen(HWND hDlg)
{
    DEVMODEW dm;

    if (OrientationMode((CurrentOrientation() + 1) & 3, &dm))
        ChangeDisplaySettingsExW(NULL, &dm, NULL, CDS_UPDATEREGISTRY, NULL);
    ShowOrientation(hDlg);
}

/* ---- External display, sync and presentation ----------------------------- */

static VOID
ShowExternal(HWND hDlg)
{
    BOOL bExternal = GetSystemMetrics(SM_CMONITORS) > 1;

    g_Tiles[TILE_EXTERNAL].bGrey = !bExternal;
    SetStatusRes(hDlg, TILE_EXTERNAL, bExternal ? IDS_EXTERNAL : IDS_NO_EXTERNAL);
    InvalidateRect(hDlg, &g_Tiles[TILE_EXTERNAL].rc, FALSE);
}

static VOID
ConnectDisplay(HWND hDlg)
{
    /* The projection switcher when there is one; display settings otherwise */
    if ((INT_PTR)ShellExecuteW(hDlg, NULL, L"DisplaySwitch.exe", NULL, NULL, SW_SHOWNORMAL) <= 32)
        ShellExecuteW(hDlg, NULL, L"control.exe", L"desk.cpl", NULL, SW_SHOWNORMAL);
}

static VOID
OpenSyncSettings(HWND hDlg)
{
    if ((INT_PTR)ShellExecuteW(hDlg, NULL, L"mobsync.exe", NULL, NULL, SW_SHOWNORMAL) <= 32)
    {
        WCHAR szText[256], szTitle[128];

        LoadStringW(g_hApplet, IDS_NO_SYNC_CENTER, szText, _countof(szText));
        LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
        MessageBoxW(hDlg, szText, szTitle, MB_OK | MB_ICONINFORMATION);
    }
}

static BOOL
ReadPresentation(PCWSTR pszValue, DWORD *pValue)
{
    DWORD cb = sizeof(*pValue), Type;
    HKEY hKey;
    LONG err;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, PRESENTATION_KEY, 0, KEY_QUERY_VALUE, &hKey))
        return FALSE;
    err = RegQueryValueExW(hKey, pszValue, NULL, &Type, (BYTE *)pValue, &cb);
    RegCloseKey(hKey);
    return !err && Type == REG_DWORD;
}

static VOID
WritePresentation(PCWSTR pszValue, DWORD Value)
{
    HKEY hKey;

    if (!RegCreateKeyExW(HKEY_CURRENT_USER, PRESENTATION_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &hKey, NULL))
    {
        RegSetValueExW(hKey, pszValue, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
        RegCloseKey(hKey);
    }
}

static BOOL
IsPresenting(VOID)
{
    DWORD Value = 0;

    return ReadPresentation(L"Presenting", &Value) && Value;
}

static VOID
ShowPresentation(HWND hDlg)
{
    BOOL bOn = IsPresenting();

    SetStatusRes(hDlg, TILE_PRESENTATION, bOn ? IDS_PRESENTING : IDS_NOT_PRESENTING);
    SetButtonRes(hDlg, IDC_PRESENT, bOn ? IDS_TURN_OFF : IDS_TURN_ON);
}

/* Presenting keeps the screen saver off; turning it off brings back what the user had */
static VOID
TogglePresentation(HWND hDlg)
{
    BOOL bOn = !IsPresenting();

    if (bOn)
    {
        BOOL bActive = FALSE;

        SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, &bActive, 0);
        WritePresentation(L"SavedScreenSaveActive", bActive);
        SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, FALSE, NULL, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    }
    else
    {
        DWORD Saved = TRUE;

        ReadPresentation(L"SavedScreenSaveActive", &Saved);
        SystemParametersInfoW(SPI_SETSCREENSAVEACTIVE, Saved != 0, NULL, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    }
    WritePresentation(L"Presenting", bOn);
    ShowPresentation(hDlg);
}

/* ---- Layout and drawing -------------------------------------------------- */

static HWND
CreateTileControl(HWND hDlg, PCWSTR pszClass, DWORD Style, UINT id, UINT idText)
{
    WCHAR szText[96] = L"";
    HWND hwnd;

    if (idText)
        LoadStringW(g_hApplet, idText, szText, _countof(szText));
    if (id >= IDC_ROTATE && id <= IDC_PRESENT)
        StringCchCopyW(g_szButtonText[id - IDC_ROTATE], _countof(g_szButtonText[0]), szText);
    hwnd = CreateWindowExW(0, pszClass, szText, WS_CHILD | WS_VISIBLE | WS_TABSTOP | Style, 0, 0, 0, 0, hDlg,
                           (HMENU)(UINT_PTR)id, g_hApplet, NULL);
    SendMessageW(hwnd, WM_SETFONT, SendMessageW(hDlg, WM_GETFONT, 0, 0), FALSE);
    return hwnd;
}

static VOID
LayoutTiles(HWND hDlg)
{
    RECT rcUnit = { GRID_MARGIN, 14, TILE_CX, TILE_CY }, rcWnd, rcClient;
    int cxTile, cyTile, cxMargin, cyButton, cxIcon = GetSystemMetrics(SM_CXICON), cyIcon = GetSystemMetrics(SM_CYICON);
    int iCell = 0, cRows, cxHelp = GetSystemMetrics(SM_CXSMICON);
    HWND hHelp = GetDlgItem(hDlg, IDC_HELPICON);

    MapDialogRect(hDlg, &rcUnit);
    cxMargin = rcUnit.left;
    cyButton = rcUnit.top;
    cxTile = rcUnit.right;
    cyTile = rcUnit.bottom;

    for (int i = 0; i < TILE_COUNT; i++)
    {
        TILE *pTile = &g_Tiles[i];
        HWND hCtl = GetDlgItem(hDlg, pTile->idControl);
        int x, y, cxCtl, yCtl;

        ShowWindow(hCtl, pTile->bVisible ? SW_SHOW : SW_HIDE);
        if (i == TILE_VOLUME)
            ShowWindow(GetDlgItem(hDlg, IDC_MUTE), pTile->bVisible ? SW_SHOW : SW_HIDE);
        if (!pTile->bVisible)
        {
            SetRectEmpty(&pTile->rc);
            continue;
        }
        x = cxMargin + (iCell % GRID_COLUMNS) * (cxTile + 1);
        y = cxMargin + (iCell / GRID_COLUMNS) * (cyTile + 1);
        SetRect(&pTile->rc, x, y, x + cxTile, y + cyTile);
        iCell++;

        cxCtl = cxTile - 2 * (cxMargin * 3);
        yCtl = y + cyTile * 47 / 100;
        SetWindowPos(hCtl, NULL, x + cxMargin * 3, yCtl, cxCtl,
                     i == TILE_BATTERY ? cyButton * 8 : cyButton, SWP_NOZORDER);
        if (pTile->idControl >= IDC_ROTATE && pTile->idControl <= IDC_PRESENT)
            FitButtonText(hDlg, pTile->idControl);
        if (i == TILE_VOLUME)
        {
            SetWindowPos(GetDlgItem(hDlg, IDC_MUTE), NULL, x + 2 * cxMargin + cxIcon + 2 * cxMargin,
                         y + 2 * cxMargin + cyIcon / 2 - cyButton / 2, cxTile - cxIcon - 6 * cxMargin, cyButton,
                         SWP_NOZORDER);
        }
    }

    /* The window fits the grid, with the help icon below it at the right */
    cRows = (iCell + GRID_COLUMNS - 1) / GRID_COLUMNS;
    SetRect(&rcClient, 0, 0, 2 * cxMargin + GRID_COLUMNS * (cxTile + 1) - 1,
            2 * cxMargin + cRows * (cyTile + 1) - 1 + cxHelp + cxMargin);
    AdjustWindowRectEx(&rcClient, GetWindowLongW(hDlg, GWL_STYLE), FALSE, GetWindowLongW(hDlg, GWL_EXSTYLE));
    GetWindowRect(hDlg, &rcWnd);
    /* Resized about its centre, so DS_CENTER still holds */
    SetWindowPos(hDlg, NULL,
                 (rcWnd.left + rcWnd.right - (rcClient.right - rcClient.left)) / 2,
                 (rcWnd.top + rcWnd.bottom - (rcClient.bottom - rcClient.top)) / 2,
                 rcClient.right - rcClient.left, rcClient.bottom - rcClient.top, SWP_NOZORDER | SWP_NOACTIVATE);
    GetClientRect(hDlg, &rcClient);
    SetWindowPos(hHelp, NULL, rcClient.right - cxMargin - cxHelp, rcClient.bottom - cxMargin / 2 - cxHelp, cxHelp,
                 cxHelp, SWP_NOZORDER);
}

static VOID
PaintTile(HDC hdc, HWND hDlg, const TILE *pTile)
{
    RECT rc = pTile->rc, rcText;
    int cyTop = (rc.bottom - rc.top) * 45 / 100, cxIcon = GetSystemMetrics(SM_CXICON), cyIcon = GetSystemMetrics(SM_CYICON);
    COLORREF Top = TileTopColor();
    RECT rcUnit = { GRID_MARGIN, 0, 0, 0 };
    int Pad, ySep;
    HPEN hPen, hOldPen;
    WCHAR szCaption[96];

    MapDialogRect(hDlg, &rcUnit);
    Pad = rcUnit.left * 2;

    /* A light wash at the top fading to white, as the shell's tiles */
    for (int y = 0; y < cyTop; y++)
    {
        RECT rcLine = { rc.left, rc.top + y, rc.right, rc.top + y + 1 };
        int t = y * 256 / cyTop;
        HBRUSH hBrush = CreateSolidBrush(RGB(GetRValue(Top) + ((255 - GetRValue(Top)) * t >> 8),
                                             GetGValue(Top) + ((255 - GetGValue(Top)) * t >> 8),
                                             GetBValue(Top) + ((255 - GetBValue(Top)) * t >> 8)));

        FillRect(hdc, &rcLine, hBrush);
        DeleteObject(hBrush);
    }
    rcText = rc;
    rcText.top += cyTop;
    FillRect(hdc, &rcText, g_hWhiteBrush);

    if (pTile->hIcon)
    {
        DrawState(hdc, NULL, NULL, (LPARAM)pTile->hIcon, 0, rc.left + Pad, rc.top + Pad, cxIcon, cyIcon,
                  DST_ICON | (pTile->bGrey ? DSS_DISABLED : DSS_NORMAL));
    }

    SetBkMode(hdc, TRANSPARENT);
    if (pTile->szStatus[0])
    {
        SetRect(&rcText, rc.left + 2 * Pad + cxIcon, rc.top + Pad, rc.right - Pad, rc.top + cyTop + Pad);
        SetTextColor(hdc, pTile->bGrey ? GetSysColor(COLOR_GRAYTEXT) : RGB(80, 80, 80));
        DrawTextW(hdc, pTile->szStatus, -1, &rcText, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    ySep = rc.top + (rc.bottom - rc.top) * 74 / 100;
    hPen = CreatePen(PS_SOLID, 1, RGB(224, 224, 224));
    hOldPen = SelectObject(hdc, hPen);
    MoveToEx(hdc, rc.left + Pad, ySep, NULL);
    LineTo(hdc, rc.right - Pad, ySep);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    LoadStringW(g_hApplet, pTile->idCaption, szCaption, _countof(szCaption));
    SetRect(&rcText, rc.left + Pad / 2, ySep, rc.right - Pad / 2, rc.bottom);
    SetTextColor(hdc, GetSysColor(COLOR_WINDOWTEXT));
    DrawTextW(hdc, szCaption, -1, &rcText, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static VOID
PaintGrid(HWND hDlg)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hDlg, &ps);
    HFONT hOldFont = SelectObject(hdc, (HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0));
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(217, 217, 217)), hOldPen;
    RECT rcClient;

    GetClientRect(hDlg, &rcClient);
    FillRect(hdc, &rcClient, g_hWhiteBrush);
    hOldPen = SelectObject(hdc, hPen);
    for (int i = 0; i < TILE_COUNT; i++)
    {
        const TILE *pTile = &g_Tiles[i];

        if (!pTile->bVisible)
            continue;
        PaintTile(hdc, hDlg, pTile);
        SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, pTile->rc.left - 1, pTile->rc.top - 1, pTile->rc.right + 1, pTile->rc.bottom + 1);
    }
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);
    SelectObject(hdc, hOldFont);
    EndPaint(hDlg, &ps);
}

/* The controls sit on the tile: the mute box on the wash, the rest on white */
static HBRUSH
ControlBrush(HDC hdc, HWND hCtl)
{
    BOOL bTop = GetDlgCtrlID(hCtl) == IDC_MUTE;

    SetBkMode(hdc, TRANSPARENT);
    SetBkColor(hdc, bTop ? MuteBackColor() : RGB(255, 255, 255));
    return bTop ? g_hTopBrush : g_hWhiteBrush;
}

/* ---- Window -------------------------------------------------------------- */

static VOID
InitTiles(HWND hDlg)
{
    HMODULE hShell32 = GetModuleHandleW(L"shell32.dll");
    WCHAR szTitle[128];

    CreateTileControl(hDlg, TRACKBAR_CLASSW, TBS_HORZ | TBS_NOTICKS | TBS_BOTH, IDC_BRIGHTNESS, 0);
    CreateTileControl(hDlg, TRACKBAR_CLASSW, TBS_HORZ | TBS_NOTICKS | TBS_BOTH, IDC_VOLUME, 0);
    CreateTileControl(hDlg, WC_BUTTONW, BS_AUTOCHECKBOX, IDC_MUTE, IDS_MUTE);
    CreateTileControl(hDlg, WC_COMBOBOXW, CBS_DROPDOWNLIST | WS_VSCROLL, IDC_PLAN, 0);
    CreateTileControl(hDlg, WC_BUTTONW, BS_PUSHBUTTON, IDC_ROTATE, IDS_ROTATE);
    CreateTileControl(hDlg, WC_BUTTONW, BS_PUSHBUTTON, IDC_CONNECT, IDS_CONNECT);
    CreateTileControl(hDlg, WC_BUTTONW, BS_PUSHBUTTON | BS_NOTIFY, IDC_SYNC, IDS_SYNC_SETTINGS);
    CreateTileControl(hDlg, WC_BUTTONW, BS_PUSHBUTTON, IDC_PRESENT, IDS_TURN_ON);
    SendMessageW(CreateTileControl(hDlg, WC_STATICW, SS_ICON | SS_NOTIFY | SS_REALSIZECONTROL, IDC_HELPICON, 0),
                 STM_SETICON, (WPARAM)LoadImageW(hShell32, MAKEINTRESOURCEW(IDI_SHELL_HELP), IMAGE_ICON,
                                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0), 0);

    for (int i = 0; i < TILE_COUNT; i++)
        g_Tiles[i].bVisible = TRUE;
    /* No battery, no battery tile: the power plan lives in Power Options there */
    g_Tiles[TILE_BATTERY].bVisible = HasBattery();

    SetTileIcon(TILE_BRIGHTNESS, LoadTileIcon(g_hApplet, IDI_BRIGHTNESS), TRUE);
    SetTileIcon(TILE_ORIENTATION, LoadTileIcon(g_hApplet, IDI_ORIENTATION), TRUE);
    SetTileIcon(TILE_EXTERNAL, LoadTileIcon(g_hApplet, IDI_EXTERNAL), TRUE);
    SetTileIcon(TILE_SYNC, LoadTileIcon(hShell32, IDI_SHELL_COMPUTER_SYNC), TRUE);
    SetTileIcon(TILE_PRESENTATION, LoadTileIcon(g_hApplet, IDI_PRESENTATION), TRUE);

    SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_SETPAGESIZE, 0, 10);

    InitBrightness(hDlg);
    Volume_Open();
    ShowVolume(hDlg);
    if (g_Tiles[TILE_BATTERY].bVisible)
    {
        ShowBattery(hDlg);
        FillPlans(hDlg);
    }
    ShowOrientation(hDlg);
    ShowExternal(hDlg);
    SetStatusRes(hDlg, TILE_SYNC, IDS_NO_SYNC);
    ShowPresentation(hDlg);

    LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
    SetWindowTextW(hDlg, szTitle);
    LayoutTiles(hDlg);
}

static INT_PTR CALLBACK
MainDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadIconW(g_hApplet, MAKEINTRESOURCEW(IDI_CPLICON));

            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcon);
            SendMessageW(hDlg, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
            g_hTopBrush = CreateSolidBrush(MuteBackColor());
            g_hWhiteBrush = CreateSolidBrush(RGB(255, 255, 255));
            InitTiles(hDlg);
            SetTimer(hDlg, TIMER_REFRESH, 5000, NULL);
            return TRUE;
        }

        case WM_PAINT:
            PaintGrid(hDlg);
            return TRUE;

        case WM_ERASEBKGND:
            SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, TRUE);
            return TRUE;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            return (INT_PTR)ControlBrush((HDC)wParam, (HWND)lParam);

        case WM_HSCROLL:
            if ((HWND)lParam == GetDlgItem(hDlg, IDC_VOLUME))
                Volume_SetLevel((float)SendDlgItemMessageW(hDlg, IDC_VOLUME, TBM_GETPOS, 0, 0) / 100.0f);
            else if ((HWND)lParam == GetDlgItem(hDlg, IDC_BRIGHTNESS))
                SetBrightness(hDlg);
            break;

        case WM_TIMER:
            if (wParam == TIMER_REFRESH)
            {
                if (g_Tiles[TILE_BATTERY].bVisible)
                    ShowBattery(hDlg);
                /* Another program may have moved the volume meanwhile */
                if (GetFocus() != GetDlgItem(hDlg, IDC_VOLUME))
                    ShowVolume(hDlg);
                ShowExternal(hDlg);
                ShowPresentation(hDlg);
            }
            break;

        case WM_POWERBROADCAST:
            if (g_Tiles[TILE_BATTERY].bVisible)
                ShowBattery(hDlg);
            break;

        case WM_DISPLAYCHANGE:
            ShowOrientation(hDlg);
            ShowExternal(hDlg);
            break;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_MUTE:
                    Volume_SetMute(IsDlgButtonChecked(hDlg, IDC_MUTE) == BST_CHECKED);
                    ShowVolume(hDlg);
                    return TRUE;

                case IDC_PLAN:
                    if (HIWORD(wParam) == CBN_SELCHANGE)
                    {
                        int iSel = (int)SendDlgItemMessageW(hDlg, IDC_PLAN, CB_GETCURSEL, 0, 0);
                        LRESULT iPlan = SendDlgItemMessageW(hDlg, IDC_PLAN, CB_GETITEMDATA, iSel, 0);

                        if (iSel >= 0 && iPlan >= 0 && (UINT)iPlan < g_cPlans)
                            PowerSetActiveScheme(NULL, &g_Plans[iPlan]);
                        FillPlans(hDlg);
                    }
                    return TRUE;

                case IDC_ROTATE:
                    RotateScreen(hDlg);
                    return TRUE;

                case IDC_CONNECT:
                    ConnectDisplay(hDlg);
                    return TRUE;

                case IDC_SYNC:
                    if (HIWORD(wParam) == BN_CLICKED)
                        OpenSyncSettings(hDlg);
                    return TRUE;

                case IDC_PRESENT:
                    TogglePresentation(hDlg);
                    return TRUE;

                case IDC_HELPICON:
                    if (HIWORD(wParam) == STN_CLICKED)
                    {
                        WCHAR szText[512], szTitle[128];

                        LoadStringW(g_hApplet, IDS_HELP, szText, _countof(szText));
                        LoadStringW(g_hApplet, IDS_CPLNAME, szTitle, _countof(szTitle));
                        MessageBoxW(hDlg, szText, szTitle, MB_OK | MB_ICONINFORMATION);
                    }
                    return TRUE;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            KillTimer(hDlg, TIMER_REFRESH);
            Volume_Close();
            for (int i = 0; i < TILE_COUNT; i++)
                SetTileIcon((TILE_ID)i, NULL, FALSE);
            DestroyIcon((HICON)SendDlgItemMessageW(hDlg, IDC_HELPICON, STM_GETICON, 0, 0));
            DeleteObject(g_hTopBrush);
            DeleteObject(g_hWhiteBrush);
            g_hTopBrush = g_hWhiteBrush = NULL;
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
        {
            HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

            DialogBoxW(g_hApplet, MAKEINTRESOURCEW(IDD_MAIN), hwndCPl, MainDlgProc);
            if (SUCCEEDED(hrInit))
                CoUninitialize();
            break;
        }
    }
    return 0;
}

BOOL WINAPI
DllMain(HINSTANCE hinstDLL, DWORD dwReason, [[maybe_unused]] LPVOID lpvReserved)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };

        g_hApplet = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
        InitCommonControlsEx(&icc);
    }
    return TRUE;
}
