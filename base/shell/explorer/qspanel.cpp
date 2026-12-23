/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Quick settings panel (network, Bluetooth, brightness, volume, battery, settings)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

/* The STL first: ATL then sees _NEW and skips its own placement new */
#include <new>
#include <string>
#include <vector>
/* libc++ has placement new but no _NEW guard; without it atlcoll.h defines a second one */
#ifndef _NEW
#define _NEW
#endif
/* The STL headers drop the windef.h min/max macros that precomp.h and this file use */
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#include "precomp.h"
#include <limits.h>
#include <windowsx.h>
#include <commctrl.h>
#include <oleacc.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include "qspanel.h"

namespace QuickSettings
{

/* Layout in effective pixels, measured on Windows 11 24H2 at 150 % */
constexpr int PanelWidth = 370;
constexpr int PadX = 24;
constexpr int PadTop = 22;
constexpr int TileW = 96;
constexpr int TileH = 48;
constexpr int TileGapX = 12;
constexpr int TileRowPitch = 98;
constexpr int TileLabelH = 36;
constexpr int PagerX = 346;
constexpr int SliderFirst = 36;
constexpr int SliderPitch = 53;
constexpr int SliderLeft = 57;
constexpr int SliderRight = 299;
constexpr int FooterGap = 35;
constexpr int FooterH = 47;
constexpr int SubTitleH = 56;
constexpr int DeviceRowH = 44;
constexpr int NetRowH = 48;
constexpr int EditId = 101;

constexpr UINT_PTR TimerLoad = 0x61;
constexpr UINT_PTR TimerRefresh = 0x62;
constexpr UINT_PTR TimerTheme = 0x63;
constexpr UINT_PTR TimerRescan = 0x64;
constexpr UINT_PTR TimerConnect = 0x65;
constexpr UINT ConnectTimeoutMs = 30000;
constexpr UINT RefreshMs = 4000;

static const struct
{
    UINT Id;
    LPCWSTR English;
}
FallbackStrings[] =
{
    { IDS_QS_WIFI, L"Wi-Fi" },
    { IDS_QS_ETHERNET, L"Ethernet" },
    { IDS_QS_BLUETOOTH, L"Bluetooth" },
    { IDS_QS_BRIGHTNESS, L"Brightness" },
    { IDS_QS_VOLUME, L"Volume" },
    { IDS_QS_MUTE, L"Mute" },
    { IDS_QS_OUTPUT, L"Select a sound output" },
    { IDS_QS_SETTINGS, L"All settings" },
    { IDS_QS_BATTERY, L"Battery %u%%" },
    { IDS_QS_BATTERY_CHARGING, L"Battery %u%%, charging" },
    { IDS_QS_BACK, L"Back" },
    { IDS_QS_NEXTPAGE, L"Next page" },
    { IDS_QS_MORE_WIFI, L"Show available networks" },
    { IDS_QS_MORE_BLUETOOTH, L"Manage Bluetooth devices" },
    { IDS_QS_NOOUTPUT, L"No sound output devices" },
    { IDS_QS_OUTPUT_TITLE, L"Sound output" },
    { IDS_QS_NOT_CONNECTED, L"Not connected" },
    { IDS_QS_CONNECT, L"Connect" },
    { IDS_QS_DISCONNECT, L"Disconnect" },
    { IDS_QS_SECURED, L"Secured" },
    { IDS_QS_OPEN, L"Open" },
    { IDS_QS_CONNECTED, L"Connected" },
    { IDS_QS_CONNECTED_SECURED, L"Connected, secured" },
    { IDS_QS_CONNECTING, L"Connecting..." },
    { IDS_QS_CANT_CONNECT, L"Can't connect to this network" },
    { IDS_QS_ENTER_KEY, L"Enter the network security key" },
    { IDS_QS_NEXT, L"Next" },
    { IDS_QS_CANCEL, L"Cancel" },
    { IDS_QS_AUTO, L"Connect automatically" },
    { IDS_QS_MORE_WIFI_SETTINGS, L"More Wi-Fi settings" },
    { IDS_QS_ENTERPRISE, L"Enterprise networks are not supported here" },
    { IDS_QS_NO_NETWORKS, L"No Wi-Fi networks found" },
    { IDS_QS_WIFI_OFF, L"Wi-Fi is turned off" },
    { IDS_QS_PROFILE_FAILED, L"Can't save the network profile" },
    { IDS_QS_DISCONNECTING, L"Disconnecting..." },
    { IDS_QS_ACCESSIBILITY, L"Accessibility" },
};

LPCWSTR
String(UINT nId, LPWSTR pszBuf, int cchBuf)
{
    if (LoadStringW(GetModuleHandleW(NULL), nId, pszBuf, cchBuf) > 0)
        return pszBuf;
    pszBuf[0] = UNICODE_NULL;
    for (const auto &Entry : FallbackStrings)
    {
        if (Entry.Id == nId)
        {
            StringCchCopyW(pszBuf, cchBuf, Entry.English);
            break;
        }
    }
    return pszBuf;
}

static Panel *g_pPanel = nullptr;
static ULONGLONG g_DismissTick = 0;
static ULONGLONG g_QsIconPressTick = 0;

Panel *
FromWindow(HWND hwnd)
{
    return (g_pPanel && hwnd && g_pPanel->m_hWnd == hwnd) ? g_pPanel : nullptr;
}

Panel::Panel() :
    m_hwndOwner(NULL), m_hFont(NULL), m_hFontLabel(NULL), m_bFrameStarted(FALSE), m_bLoaded(FALSE),
    m_Page(Page::Main), m_iTilePage(0), m_cTiles(0), m_cItems(0),
    m_nVolume(0), m_bMute(FALSE), m_bHasVolume(FALSE), m_cDevices(0),
    m_cNetworks(0), m_iNetFirst(0), m_bNetValid(FALSE), m_bScanning(FALSE), m_bPassMode(FALSE),
    m_bAutoConnect(TRUE), m_hwndEdit(NULL), m_hbrEdit(NULL),
    m_nBrightness(-1), m_bBattery(FALSE),
    m_iHot(-1), m_iPressed(-1), m_iFocus(0), m_bFocusVisible(FALSE), m_iDrag(-1), m_bTracking(FALSE),
    m_bEdit(FALSE), m_iDragTile(-1), m_bTileDragging(FALSE), m_iDropBefore(-1), m_cHidden(0)
{
    LoadTileLayout();
    ZeroMemory(&m_Pal, sizeof(m_Pal));
    ZeroMemory(&m_rcAnchor, sizeof(m_rcAnchor));
    ZeroMemory(&m_size, sizeof(m_size));
    ZeroMemory(m_Tiles, sizeof(m_Tiles));
    ZeroMemory(m_Items, sizeof(m_Items));
    ZeroMemory(&m_rcDivider, sizeof(m_rcDivider));
    ZeroMemory(&m_rcFooter, sizeof(m_rcFooter));
    ZeroMemory(&m_rcBrightIcon, sizeof(m_rcBrightIcon));
    ZeroMemory(&m_rcTitle, sizeof(m_rcTitle));
    ZeroMemory(&m_Net, sizeof(m_Net));
    ZeroMemory(&m_Radios, sizeof(m_Radios));
    ZeroMemory(m_Devices, sizeof(m_Devices));
    ZeroMemory(m_Networks, sizeof(m_Networks));
    m_szSelected[0] = m_szConnecting[0] = m_szPending[0] = UNICODE_NULL;
    ZeroMemory(&m_sps, sizeof(m_sps));
    m_nVolume = (int)InterlockedCompareExchange(&g_TfyAudioPercent, 0, 0);
    m_bMute = InterlockedCompareExchange(&g_TfyAudioMute, 0, 0) != 0;
}

Panel::~Panel()
{
}

VOID
Panel::Open(HWND hwndOwner, const RECT *prcAnchor)
{
    POINT pt;

    StartMenu2_GetFlyoutPalette(&m_Pal);
    m_hwndOwner = hwndOwner;
    m_rcAnchor = *prcAnchor;
    m_hFont = TfyCreateFont(12, FW_NORMAL);
    m_hFontLabel = TfyCreateFont(12, FW_NORMAL);
    m_bFrameStarted = ShellFrame::Startup();
    if (!TfyBrightnessQuery(&m_nBrightness))
        m_nBrightness = -1;
    TfyQsNetSummary(&m_Net, FALSE);
    Refresh(FALSE);
    TfyW11Position(hwndOwner, prcAnchor, m_size, FALSE, &pt);
    BeginFlyoutOpen(m_hWnd, pt.x, pt.y, m_size.cx, m_size.cy, m_Pal.PanelBg);
    SetTimer(TimerLoad, TFY_ANIM_OPEN_MS + TFY_ANIM_INTERVAL, NULL);
    ::InvalidateRect(m_hwndOwner, NULL, FALSE);
    RECT rcPanel = { pt.x, pt.y, pt.x + m_size.cx, pt.y + m_size.cy };
    TrayMediaCard_Open(m_hWnd, &rcPanel);
    NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPSTART, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
}

VOID
Panel::FadeOut()
{
    if (!BeginFlyoutClose(m_hWnd))
        return;
    TrayMediaCard_Close();
    NotifyWinEvent(EVENT_SYSTEM_MENUPOPUPEND, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
    g_DismissTick = m_AnimT0;
    if (::IsWindow(m_hwndOwner))
        ::InvalidateRect(m_hwndOwner, NULL, FALSE);
}

void
Panel::OnFinalMessage(HWND hWnd)
{
    if (g_pPanel == this)
        g_pPanel = nullptr;
    delete this;
}

VOID
Panel::LoadAudio()
{
    float fLevel = 0.0f;
    BOOL bMute = FALSE;

    m_pVolume.Release();
    m_pDevice.Release();
    m_bHasVolume = FALSE;
    if (!m_pEnum &&
        FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARG(IMMDeviceEnumerator, &m_pEnum))))
    {
        return;
    }
    if (SUCCEEDED(m_pEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &m_pDevice)) &&
        SUCCEEDED(m_pDevice->Activate(IID_IAudioEndpointVolume, CLSCTX_INPROC_SERVER, NULL, (void **)&m_pVolume)) &&
        SUCCEEDED(m_pVolume->GetMasterVolumeLevelScalar(&fLevel)))
    {
        m_pVolume->GetMute(&bMute);
        m_nVolume = (int)(fLevel * 100.0f + 0.5f);
        m_bMute = bMute;
        m_bHasVolume = TRUE;
        InterlockedExchange(&g_TfyAudioPercent, m_nVolume);
        InterlockedExchange(&g_TfyAudioMute, m_bMute);
    }
}

VOID
Panel::LoadDevices()
{
    CAtlArray<TFYAUDIODEV> Devices;

    m_cDevices = 0;
    if (!m_pEnum)
        return;
    TfyEnumRenderDevices(m_pEnum, Devices);
    for (size_t i = 0; i < Devices.GetCount() && m_cDevices < MaxDevices; i++)
        m_Devices[m_cDevices++] = Devices[i];
}

VOID
Panel::Refresh(BOOL bQueryNetwork)
{
    if (bQueryNetwork)
        TfyQsNetSummary(&m_Net, TRUE);
    TfyQueryBluetoothRadios(&m_Radios);
    m_bBattery = GetSystemPowerStatus(&m_sps) && m_sps.BatteryFlag != 128 && m_sps.BatteryFlag != 255;
    BuildTiles();
    Layout();
}


static const struct
{
    TileKind Kind;
    LPCWSTR pszName;
} g_TileKinds[] =
{
    { TileKind::Network, L"Network" },
    { TileKind::Bluetooth, L"Bluetooth" },
    { TileKind::Airplane, L"Airplane" },
    { TileKind::EnergySaver, L"EnergySaver" },
    { TileKind::Accessibility, L"Accessibility" },
};

static BOOL
TileKindFromName(LPCWSTR pszName, TileKind *pKind)
{
    for (UINT i = 0; i < _countof(g_TileKinds); i++)
        if (!lstrcmpiW(g_TileKinds[i].pszName, pszName))
        {
            *pKind = g_TileKinds[i].Kind;
            return TRUE;
        }
    return FALSE;
}

static LPCWSTR
TileKindName(TileKind Kind)
{
    for (UINT i = 0; i < _countof(g_TileKinds); i++)
        if (g_TileKinds[i].Kind == Kind)
            return g_TileKinds[i].pszName;
    return NULL;
}

static LPCWSTR
KindGlyph(TileKind Kind)
{
    switch (Kind)
    {
        case TileKind::Network: return L"wifi_1_20_regular";
        case TileKind::Bluetooth: return L"bluetooth_20_regular";
        case TileKind::Airplane: return L"airplane_20_regular";
        case TileKind::EnergySaver: return L"battery_saver_20_regular";
        default: return L"accessibility_20_regular";
    }
}

static BOOL
KindAvailable(TileKind Kind, const TFYQSNET *pNet, const TFYDEVICES *pRadios, BOOL bBattery)
{
    switch (Kind)
    {
        case TileKind::Network: return pNet->bHasWlan || pNet->bWiredActive;
        case TileKind::Bluetooth: return pRadios->cDevices != 0;
        case TileKind::Airplane: return pNet->bHasWlan || pRadios->cDevices;
        case TileKind::EnergySaver: return bBattery;
        default: return TRUE;
    }
}

static UINT
KindLabelId(TileKind Kind)
{
    switch (Kind)
    {
        case TileKind::Network: return IDS_QS_WIFI;
        case TileKind::Bluetooth: return IDS_QS_BLUETOOTH;
        case TileKind::Airplane: return IDS_QS_AIRPLANE;
        case TileKind::EnergySaver: return IDS_QS_ENERGYSAVER;
        default: return IDS_QS_ACCESSIBILITY;
    }
}

/* Per-user tile layout: ordered kind names, and the kinds the user unpinned */
static const WCHAR szTileLayoutKey[] = L"Software\\Orosi\\QuickSettings";

static UINT
ReadKindList(LPCWSTR pszValue, WCHAR names[][24], UINT cMax)
{
    WCHAR szBuf[16 * 24 + 2];
    HKEY hKey;
    DWORD cb = sizeof(szBuf) - 2 * sizeof(WCHAR), type = 0;
    UINT c = 0;
    LPCWSTR p;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, szTileLayoutKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return 0;
    if (RegQueryValueExW(hKey, pszValue, NULL, &type, (BYTE *)szBuf, &cb) != ERROR_SUCCESS ||
        (type != REG_MULTI_SZ && type != REG_SZ))
    {
        RegCloseKey(hKey);
        return 0;
    }
    RegCloseKey(hKey);
    szBuf[cb / sizeof(WCHAR)] = 0;
    szBuf[cb / sizeof(WCHAR) + 1] = 0;
    for (p = szBuf; *p && c < cMax; p += lstrlenW(p) + 1)
    {
        UINT i;
        for (i = 0; i < c; i++)
            if (!lstrcmpW(names[i], p))
                break;
        if (i == c)
            StringCchCopyW(names[c++], 24, p);
    }
    return c;
}

static VOID
WriteKindList(LPCWSTR pszValue, WCHAR names[][24], UINT cNames)
{
    WCHAR szBuf[16 * 24];
    LPWSTR p = szBuf;
    UINT i;
    HKEY hKey;

    for (i = 0; i < cNames; i++)
    {
        StringCchCopyW(p, 24, names[i]);
        p += lstrlenW(p) + 1;
    }
    *p = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, szTileLayoutKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(hKey, pszValue, 0, REG_MULTI_SZ, (BYTE *)szBuf, (DWORD)((p - szBuf + 1) * sizeof(WCHAR)));
        RegCloseKey(hKey);
    }
}

static BOOL
KindInList(TileKind Kind, WCHAR names[][24], UINT cNames)
{
    LPCWSTR pszName = TileKindName(Kind);
    UINT i;

    if (!pszName)
        return FALSE;
    for (i = 0; i < cNames; i++)
        if (!lstrcmpW(names[i], pszName))
            return TRUE;
    return FALSE;
}

VOID
Panel::LoadTileLayout()
{
    m_cHidden = ReadKindList(L"TileHidden", m_szHidden, _countof(m_szHidden));
}

VOID
Panel::SaveTileLayout()
{
    WCHAR order[16][24], saved[16][24], hidden[16][24];
    UINT cOrder = 0, cSaved, cHidden = 0, i, k;

    for (i = 0; i < m_cTiles; i++)
    {
        LPCWSTR pszName = TileKindName(m_Tiles[i].Kind);
        if (pszName)
            StringCchCopyW(order[cOrder++], 24, pszName);
    }
    cSaved = ReadKindList(L"TileOrder", saved, _countof(saved));
    for (k = 0; k < cSaved && cOrder < _countof(order); k++)
    {
        UINT n;
        for (n = 0; n < cOrder; n++)
            if (!lstrcmpW(order[n], saved[k]))
                break;
        if (n == cOrder)
            StringCchCopyW(order[cOrder++], 24, saved[k]);
    }
    for (i = 0; i < m_cHidden; i++)
        StringCchCopyW(hidden[cHidden++], 24, m_szHidden[i]);
    WriteKindList(L"TileOrder", order, cOrder);
    WriteKindList(L"TileHidden", hidden, cHidden);
}

VOID
Panel::SetEdit(BOOL bOn)
{
    m_bEdit = bOn;
    Layout();
    Resize();
}

VOID
Panel::UnpinTile(UINT iTile)
{
    LPCWSTR pszName = TileKindName(m_Tiles[iTile].Kind);

    if (pszName && m_cHidden < _countof(m_szHidden))
    {
        StringCchCopyW(m_szHidden[m_cHidden++], 24, pszName);
        SaveTileLayout();
    }
    m_iDragTile = -1;
    m_bTileDragging = FALSE;
    BuildTiles();
    Layout();
    Resize();
}

VOID
Panel::MoveTile(UINT iTile, UINT iBefore)
{
    Tile tile;
    UINT i;

    if (iTile >= m_cTiles || iBefore > m_cTiles)
        return;
    tile = m_Tiles[iTile];
    if (iTile < iBefore)
        iBefore--;
    if (iBefore == iTile)
        return;
    for (i = iTile; i + 1 < m_cTiles; i++)
        m_Tiles[i] = m_Tiles[i + 1];
    for (i = m_cTiles - 1; i > iBefore; i--)
        m_Tiles[i] = m_Tiles[i - 1];
    m_Tiles[iBefore] = tile;
    SaveTileLayout();
    m_iDragTile = -1;
    m_bTileDragging = FALSE;
    BuildTiles();
    Layout();
    Resize();
}

VOID
Panel::AddHiddenTile(TileKind Kind)
{
    UINT i;

    for (i = 0; i < m_cHidden; i++)
    {
        TileKind kind;
        if (TileKindFromName(m_szHidden[i], &kind) && kind == Kind)
        {
            MoveMemory(m_szHidden[i], m_szHidden[i + 1], (m_cHidden - i - 1) * sizeof(m_szHidden[0]));
            m_cHidden--;
            SaveTileLayout();
            BuildTiles();
            return;
        }
    }
}

VOID
Panel::BuildTiles()
{
    WCHAR szBuf[64];
    Tile *pTile;

    m_cTiles = 0;
    ZeroMemory(m_Tiles, sizeof(m_Tiles));
    if ((m_Net.bHasWlan || m_Net.bWiredActive) &&
        !KindInList(TileKind::Network, m_szHidden, m_cHidden))
    {
        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::Network;
        pTile->bEnabled = TRUE;
        if (m_Net.bHasWlan)
        {
            /* Wi-Fi radio switch on the left, the network list behind the chevron */
            pTile->bSplit = TRUE;
            pTile->bOn = m_Net.bWifiOn;
            if (m_Net.bWifiConnected)
            {
                pTile->pszGlyph = L"wifi_1_20_regular";
                StringCchCopyW(pTile->szLabel, _countof(pTile->szLabel), m_Net.szWifi);
            }
            else if (m_Net.bWiredActive)
            {
                pTile->pszGlyph = L"plug_connected_20_regular";
                StringCchCopyW(pTile->szLabel, _countof(pTile->szLabel), m_Net.szWired);
            }
            else
            {
                pTile->pszGlyph = m_Net.bWifiOn ? L"wifi_1_20_regular" : L"wifi_off_20_regular";
                StringCchCopyW(pTile->szLabel, _countof(pTile->szLabel), String(IDS_QS_WIFI, szBuf, _countof(szBuf)));
            }
        }
        else
        {
            /* Wired only: the tile shows the active connection and opens the network list */
            pTile->bOn = TRUE;
            pTile->pszGlyph = L"plug_connected_20_regular";
            StringCchCopyW(pTile->szLabel, _countof(pTile->szLabel), m_Net.szWired);
        }
    }
    if (m_Radios.cDevices && !KindInList(TileKind::Bluetooth, m_szHidden, m_cHidden))
    {
        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::Bluetooth;
        pTile->bSplit = TRUE;
        pTile->bEnabled = TRUE;
        pTile->bOn = TfyDevicesOn(&m_Radios);
        pTile->pszGlyph = L"bluetooth_20_regular";
        String(IDS_QS_BLUETOOTH, pTile->szLabel, _countof(pTile->szLabel));
    }
    /* Shown on every PC as in 24H2; opens Settings > Accessibility until the in-panel page exists */
    if (!KindInList(TileKind::Accessibility, m_szHidden, m_cHidden))
    {
        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::Accessibility;
        pTile->bEnabled = TRUE;
        pTile->pszGlyph = L"accessibility_20_regular";
        String(IDS_QS_ACCESSIBILITY, pTile->szLabel, _countof(pTile->szLabel));
    }
    if ((m_Net.bHasWlan || m_Radios.cDevices) &&
        !KindInList(TileKind::Airplane, m_szHidden, m_cHidden))
    {
        /* Airplane mode reads the real radio states: on when every radio is off */
        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::Airplane;
        pTile->bEnabled = TRUE;
        pTile->bOn = (!m_Net.bHasWlan || !m_Net.bWifiOn) &&
                     (!m_Radios.cDevices || !TfyDevicesOn(&m_Radios));
        pTile->pszGlyph = L"airplane_20_regular";
        String(IDS_QS_AIRPLANE, pTile->szLabel, _countof(pTile->szLabel));
    }
    if (m_bBattery && !KindInList(TileKind::EnergySaver, m_szHidden, m_cHidden))
    {
        /* Energy saver switches to the power-saving scheme; on when that scheme is active */
        static const GUID g_PowerSaver = { 0xA1841308, 0x3541, 0x4FAB, { 0xBC, 0x81, 0xF7, 0x15, 0x56, 0xF2, 0x0B, 0x4A } };
        const GUID *pScheme = TfyQsActiveScheme();

        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::EnergySaver;
        pTile->bEnabled = pScheme != NULL;
        pTile->bOn = pScheme && IsEqualGUID(*pScheme, g_PowerSaver);
        pTile->pszGlyph = L"battery_saver_20_regular";
        String(IDS_QS_ENERGYSAVER, pTile->szLabel, _countof(pTile->szLabel));
    }
    /* Apply the user's saved order: emit tiles in saved order first, then the rest */
    {
        WCHAR order[16][24];
        UINT cOrder = ReadKindList(L"TileOrder", order, _countof(order));

        if (cOrder && m_cTiles > 1)
        {
            Tile tiles[MaxTiles];
            BOOL used[MaxTiles] = { 0 };
            UINT cNew = 0, i, k;
            TileKind kind;

            memcpy(tiles, m_Tiles, sizeof(tiles));
            for (i = 0; i < cOrder && cNew < MaxTiles; i++)
            {
                if (!TileKindFromName(order[i], &kind))
                    continue;
                for (k = 0; k < m_cTiles; k++)
                    if (!used[k] && tiles[k].Kind == kind)
                    {
                        m_Tiles[cNew++] = tiles[k];
                        used[k] = TRUE;
                        break;
                    }
            }
            for (k = 0; k < m_cTiles && cNew < MaxTiles; k++)
                if (!used[k])
                    m_Tiles[cNew++] = tiles[k];
            m_cTiles = cNew;
        }
    }
    if (m_iTilePage * TilesPerPage >= max(m_cTiles, 1u))
        m_iTilePage = 0;
}

VOID
Panel::AddItem(ItemKind Kind, int Index, int left, int top, int right, int bottom)
{
    Item *pItem;

    if (m_cItems >= MaxItems)
        return;
    pItem = &m_Items[m_cItems++];
    pItem->Kind = Kind;
    pItem->Index = Index;
    SetRect(&pItem->rc, left, top, right, bottom);
}

int
Panel::FindItem(ItemKind Kind, int Index) const
{
    for (UINT i = 0; i < m_cItems; i++)
    {
        if (m_Items[i].Kind == Kind && m_Items[i].Index == Index)
            return (int)i;
    }
    return -1;
}

VOID
Panel::Layout()
{
    ItemKind FocusKind = ItemKind::TileToggle;
    int FocusIndex = 0;

    if (m_iFocus >= 0 && (UINT)m_iFocus < m_cItems)
    {
        FocusKind = m_Items[m_iFocus].Kind;
        FocusIndex = m_Items[m_iFocus].Index;
    }
    m_cItems = 0;
    if (m_Page == Page::Audio)
        LayoutAudio();
    else if (m_Page == Page::Wifi)
        LayoutWifi();
    else if (m_Page == Page::Add)
        LayoutAdd();
    else
        LayoutMain();
    m_iFocus = FindItem(FocusKind, FocusIndex);
    if (m_iFocus < 0)
        m_iFocus = 0;
}

VOID
Panel::LayoutMain()
{
    UINT cPages = (m_cTiles + TilesPerPage - 1) / TilesPerPage;
    UINT iFirst = m_iTilePage * TilesPerPage;
    UINT cShown = min(m_cTiles - min(iFirst, m_cTiles), TilesPerPage);
    int rows = max(1, (int)((cShown + 2) / 3));
    int y, cy;

    m_size.cx = Sc(PanelWidth);
    for (UINT k = 0; k < cShown; k++)
    {
        const Tile &tile = m_Tiles[iFirst + k];
        int x = Sc(PadX) + (int)(k % 3) * Sc(TileW + TileGapX);
        int top = Sc(PadTop) + (int)(k / 3) * Sc(TileRowPitch);

        if (tile.bSplit)
        {
            AddItem(ItemKind::TileToggle, (int)(iFirst + k), x, top, x + Sc(TileW / 2), top + Sc(TileH));
            AddItem(ItemKind::TileMore, (int)(iFirst + k), x + Sc(TileW / 2), top, x + Sc(TileW), top + Sc(TileH));
        }
        else
        {
            AddItem(ItemKind::TileToggle, (int)(iFirst + k), x, top, x + Sc(TileW), top + Sc(TileH));
        }
    }
    if (cPages > 1)
    {
        int cyGrid = Sc(PadTop) + Sc(TileRowPitch) - Sc(TileLabelH);
        AddItem(ItemKind::PageDots, 0, Sc(PagerX - 12), cyGrid - Sc(30), Sc(PagerX + 12), cyGrid + Sc(30));
    }

    y = Sc(PadTop) + rows * Sc(TileRowPitch) - Sc(6);
    SetRect(&m_rcDivider, 0, y, m_size.cx, y + 1);
    cy = y + Sc(SliderFirst);
    if (m_nBrightness >= 0)
    {
        SetRect(&m_rcBrightIcon, Sc(16), cy - Sc(16), Sc(46), cy + Sc(16));
        AddItem(ItemKind::BrightnessSlider, 0, Sc(SliderLeft), cy - Sc(2), Sc(SliderRight), cy + Sc(2));
        cy += Sc(SliderPitch);
    }
    if (m_bHasVolume || !m_bLoaded)
    {
        AddItem(ItemKind::VolumeMute, 0, Sc(14), cy - Sc(16), Sc(48), cy + Sc(16));
        AddItem(ItemKind::VolumeSlider, 0, Sc(SliderLeft), cy - Sc(2), Sc(SliderRight), cy + Sc(2));
        AddItem(ItemKind::VolumeOutput, 0, Sc(306), cy - Sc(16), Sc(354), cy + Sc(16));
    }
    else
    {
        cy -= Sc(SliderPitch);
    }

    /* Without any slider the footer follows the tiles directly */
    y = (m_nBrightness >= 0 || m_bHasVolume || !m_bLoaded) ? cy + Sc(FooterGap) : m_rcDivider.top;
    SetRect(&m_rcFooter, 0, y, m_size.cx, y + Sc(FooterH));
    if (m_bBattery)
        AddItem(ItemKind::Battery, 0, Sc(14), y + Sc(8), Sc(104), y + Sc(FooterH - 8));
    if (m_bEdit)
    {
        /* 24H2 edit mode: Done and + Add take the bottom row */
        AddItem(ItemKind::AddButton, 0, Sc(12), y + Sc(8), Sc(120), y + Sc(FooterH - 8));
        AddItem(ItemKind::DoneButton, 0, m_size.cx - Sc(90), y + Sc(8), m_size.cx - Sc(12), y + Sc(FooterH - 8));
    }
    else
    {
        AddItem(ItemKind::Settings, 0, m_size.cx - Sc(59), y + Sc(8), m_size.cx - Sc(27), y + Sc(FooterH - 8));
        AddItem(ItemKind::EditButton, 0, m_size.cx - Sc(99), y + Sc(8), m_size.cx - Sc(67), y + Sc(FooterH - 8));
    }
    m_size.cy = m_rcFooter.bottom;
}

VOID
Panel::LayoutAdd()
{
    int y = Sc(SubTitleH);
    UINT i;

    m_size.cx = Sc(PanelWidth);
    AddItem(ItemKind::Back, 0, Sc(12), Sc(12), Sc(44), Sc(44));
    SetRect(&m_rcTitle, Sc(52), Sc(12), m_size.cx - Sc(16), Sc(44));
    for (i = 0; i < m_cHidden; i++)
    {
        TileKind kind;
        if (TileKindFromName(m_szHidden[i], &kind) &&
            KindAvailable(kind, &m_Net, &m_Radios, m_bBattery))
        {
            AddItem(ItemKind::AddTileRow, (int)kind, Sc(12), y, m_size.cx - Sc(12), y + Sc(DeviceRowH - 4));
            y += Sc(DeviceRowH);
        }
    }
    y += Sc(12);
    SetRect(&m_rcDivider, 0, y - Sc(6), m_size.cx, y - Sc(5));
    SetRect(&m_rcFooter, 0, y, m_size.cx, y + Sc(FooterH));
    m_size.cy = m_rcFooter.bottom;
}

VOID
Panel::LayoutAudio()
{
    int y;

    m_size.cx = Sc(PanelWidth);
    AddItem(ItemKind::Back, 0, Sc(12), Sc(12), Sc(44), Sc(44));
    SetRect(&m_rcTitle, Sc(52), Sc(12), m_size.cx - Sc(16), Sc(44));
    y = Sc(SubTitleH);
    for (UINT i = 0; i < m_cDevices; i++)
    {
        AddItem(ItemKind::OutputDevice, (int)i, Sc(12), y, m_size.cx - Sc(12), y + Sc(DeviceRowH - 4));
        y += Sc(DeviceRowH);
    }
    if (!m_cDevices)
        y += Sc(DeviceRowH);
    y += Sc(12);
    SetRect(&m_rcDivider, 0, y - Sc(6), m_size.cx, y - Sc(5));
    SetRect(&m_rcFooter, 0, y, m_size.cx, y + Sc(FooterH));
    if (m_bBattery)
        AddItem(ItemKind::Battery, 0, Sc(14), y + Sc(8), Sc(104), y + Sc(FooterH - 8));
    AddItem(ItemKind::Settings, 0, m_size.cx - Sc(59), y + Sc(8), m_size.cx - Sc(27), y + Sc(FooterH - 8));
    m_size.cy = m_rcFooter.bottom;
}

VOID
Panel::Resize()
{
    POINT pt;

    TfyW11Position(m_hwndOwner, &m_rcAnchor, m_size, FALSE, &pt);
    m_ptFinal = pt;
    SetWindowPos(NULL, pt.x, pt.y, m_size.cx, m_size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(NULL, FALSE);
}

VOID
Panel::ShowPage(Page NewPage)
{
    Page OldPage = m_Page;

    if (m_Page == Page::Wifi && NewPage != Page::Wifi)
    {
        /* Failures belong to what the user did on this page; leaving it forgets them */
        HidePassword();
        m_Wlan.Unload();
        m_Failures.ClearAll();
        m_szConnecting[0] = m_szSelected[0] = UNICODE_NULL;
        KillTimer(TimerRescan);
        KillTimer(TimerConnect);
    }
    else if (NewPage == Page::Wifi && m_Page != Page::Wifi)
    {
        m_Wlan.Load(m_hWnd, TRUE);
        m_iNetFirst = 0;
        LoadNetworks();
        m_bScanning = TfyQsQueueWlanRefresh(m_hWnd, TRUE);
    }
    m_Page = NewPage;
    m_iHot = -1;
    m_iFocus = 0;
    if (NewPage == Page::Audio)
        LoadDevices();
    Layout();
    if (NewPage == Page::Audio)
    {
        for (UINT i = 0; i < m_cItems; i++)
        {
            if (m_Items[i].Kind == ItemKind::OutputDevice && m_Devices[m_Items[i].Index].bDefault)
                m_iFocus = (int)i;
        }
    }
    else if (NewPage == Page::Wifi)
    {
        m_iFocus = max(0, FindItem(ItemKind::WifiNetwork, (int)m_iNetFirst));
    }
    else
    {
        m_iFocus = max(0, OldPage == Page::Wifi ? FindItem(ItemKind::TileMore, 0) : FindItem(ItemKind::VolumeOutput));
    }
    Resize();
    NotifyWinEvent(EVENT_OBJECT_REORDER, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
    NotifyFocus();
}

int
Panel::HitTest(POINT pt) const
{
    for (UINT i = 0; i < m_cItems; i++)
    {
        RECT rc = m_Items[i].rc;

        if (m_Items[i].Kind == ItemKind::BrightnessSlider || m_Items[i].Kind == ItemKind::VolumeSlider)
            InflateRect(&rc, Sc(10), Sc(14));
        if (PtInRect(&rc, pt))
            return (int)i;
    }
    return -1;
}

VOID
Panel::ToggleTile(UINT iTile)
{
    Tile &tile = m_Tiles[iTile];

    if (!tile.bEnabled)
        return;
    switch (tile.Kind)
    {
        case TileKind::Network:
            if (!m_Net.bHasWlan)
            {
                MoreTile(iTile);
                return;
            }
            m_Net.bWifiOn = !m_Net.bWifiOn;
            TfyQsWlanSetRadio(m_Net.bWifiOn);
            break;
        case TileKind::Bluetooth:
            if (!TfyToggleDevices(m_hWnd, &m_Radios, !tile.bOn))
                return;
            break;
        case TileKind::Airplane:
        {
            /* On when every radio is off; toggling restores or kills them all */
            BOOL bAirplane = (!m_Net.bHasWlan || !m_Net.bWifiOn) &&
                             (!m_Radios.cDevices || !TfyDevicesOn(&m_Radios));
            if (m_Net.bHasWlan)
            {
                m_Net.bWifiOn = bAirplane;
                TfyQsWlanSetRadio(m_Net.bWifiOn);
            }
            if (m_Radios.cDevices && !TfyToggleDevices(m_hWnd, &m_Radios, bAirplane))
                return;
            break;
        }
        case TileKind::EnergySaver:
        {
            /* On: the power-saving scheme is active; off: restore the scheme saved at turn-on */
            static const GUID g_PowerSaver = { 0xA1841308, 0x3541, 0x4FAB, { 0xBC, 0x81, 0xF7, 0x15, 0x56, 0xF2, 0x0B, 0x4A } };
            static const GUID g_Balanced = { 0x381B4222, 0xF694, 0x41F0, { 0x96, 0x85, 0xFF, 0x5B, 0xB2, 0x60, 0xDF, 0x2E } };
            static const WCHAR szKey[] = L"Software\\Orosi\\QuickSettings";
            static const WCHAR szValue[] = L"EnergySaverRestore";
            HKEY hKey;
            DWORD cb;

            if (tile.bOn)
            {
                const GUID *pCurrent = TfyQsActiveScheme();
                if (RegCreateKeyExW(HKEY_CURRENT_USER, szKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS)
                {
                    if (pCurrent && !IsEqualGUID(*pCurrent, g_PowerSaver))
                        RegSetValueExW(hKey, szValue, 0, REG_BINARY, (const BYTE *)pCurrent, sizeof(GUID));
                    RegCloseKey(hKey);
                }
                if (!TfyQsSetActiveScheme(&g_PowerSaver))
                    return;
            }
            else
            {
                GUID Restore = g_Balanced;
                if (RegOpenKeyExW(HKEY_CURRENT_USER, szKey, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
                {
                    cb = sizeof(Restore);
                    RegQueryValueExW(hKey, szValue, NULL, NULL, (BYTE *)&Restore, &cb);
                    RegCloseKey(hKey);
                }
                if (!TfyQsSetActiveScheme(&Restore))
                    return;
            }
            break;
        }
        case TileKind::Accessibility:
            return;
    }
    BuildTiles();
    Layout();
    InvalidateRect(NULL, FALSE);
    NotifyWinEvent(EVENT_OBJECT_STATECHANGE, m_hWnd, OBJID_CLIENT, m_iFocus + 1);
}

VOID
Panel::MoreTile(UINT iTile)
{
    RECT rcAnchor = m_rcAnchor;
    HWND hwndOwner = m_hwndOwner;

    if (m_Tiles[iTile].Kind == TileKind::Accessibility)
    {
        /* FIXME: 24H2 opens a page of switches here (magnifier, sticky keys, on-screen keyboard) */
        TfyQsOpenSettings(L"ms-settings:easeofaccess");
        FadeOut();
        return;
    }
    if (m_Tiles[iTile].Kind == TileKind::Network && m_Net.bHasWlan)
    {
        ShowPage(Page::Wifi);
        return;
    }
    /* FIXME: the wired list and the Bluetooth devices open as their own flyouts until their pages move into the panel */
    HandOffFlyout(m_hWnd);
    FadeOut();
    if (m_Tiles[iTile].Kind == TileKind::Bluetooth)
        TrayBluetooth_Toggle(hwndOwner, &rcAnchor);
    else
        TfyNetworkToggle(hwndOwner, &rcAnchor, !m_Net.bHasWlan);
}

VOID
Panel::SetVolume(int nPercent)
{
    nPercent = max(0, min(nPercent, 100));
    m_nVolume = nPercent;
    if (m_pVolume)
    {
        BOOL bUnmute = m_bMute && nPercent > 0;

        if (!TfyRequestMaster(m_pDevice, nPercent, bUnmute ? FALSE : -1))
        {
            m_pVolume->SetMasterVolumeLevelScalar((float)nPercent / 100.0f, NULL);
            if (bUnmute)
                m_pVolume->SetMute(FALSE, NULL);
        }
        if (bUnmute)
            m_bMute = FALSE;
    }
    InterlockedExchange(&g_TfyAudioPercent, m_nVolume);
    InterlockedExchange(&g_TfyAudioMute, m_bMute);
    InvalidateRect(NULL, FALSE);
    UpdateWindow();
}

VOID
Panel::ToggleMute()
{
    m_bMute = !m_bMute;
    if (m_pVolume && !TfyRequestMaster(m_pDevice, -1, m_bMute))
        m_pVolume->SetMute(m_bMute, NULL);
    InterlockedExchange(&g_TfyAudioMute, m_bMute);
    InvalidateRect(NULL, FALSE);
}

VOID
Panel::SetBrightness(int nPercent)
{
    int nActual;

    nPercent = max(0, min(nPercent, 100));
    if (!TfyBrightnessSet(nPercent))
        return;
    m_nBrightness = TfyBrightnessQuery(&nActual) ? nActual : nPercent;
    InterlockedExchange(&g_TfyBrightness, m_nBrightness);
    InvalidateRect(NULL, FALSE);
    UpdateWindow();
}

int
Panel::SliderPercent(int iItem, int x) const
{
    const RECT &rc = m_Items[iItem].rc;
    int w = rc.right - rc.left;

    return w > 0 ? max(0, min(MulDiv(x - rc.left, 100, w), 100)) : 0;
}

VOID
Panel::NudgeSlider(int iItem, int nDelta)
{
    if (m_Items[iItem].Kind == ItemKind::VolumeSlider)
        SetVolume(nDelta == INT_MIN ? 0 : nDelta == INT_MAX ? 100 : m_nVolume + nDelta);
    else
        SetBrightness(nDelta == INT_MIN ? 0 : nDelta == INT_MAX ? 100 : m_nBrightness + nDelta);
    NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, iItem + 1);
}

VOID
Panel::Activate(int iItem)
{
    if (iItem < 0 || (UINT)iItem >= m_cItems)
        return;

    const Item item = m_Items[iItem];
    switch (item.Kind)
    {
        case ItemKind::TileToggle:
            if (m_Tiles[item.Index].bSplit)
                ToggleTile((UINT)item.Index);
            else
                MoreTile((UINT)item.Index);
            break;
        case ItemKind::TileMore:
            MoreTile((UINT)item.Index);
            break;
        case ItemKind::PageDots:
            m_iTilePage = (m_iTilePage + 1) % ((m_cTiles + TilesPerPage - 1) / TilesPerPage);
            Layout();
            Resize();
            NotifyWinEvent(EVENT_OBJECT_REORDER, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
            break;
        case ItemKind::VolumeMute:
            ToggleMute();
            NotifyWinEvent(EVENT_OBJECT_STATECHANGE, m_hWnd, OBJID_CLIENT, iItem + 1);
            break;
        case ItemKind::VolumeOutput:
            ShowPage(Page::Audio);
            break;
        case ItemKind::Back:
            ShowPage(Page::Main);
            break;
        case ItemKind::OutputDevice:
            if (TfySetDefaultRenderDevice(m_Devices[item.Index].szId))
            {
                LoadAudio();
                LoadDevices();
                InvalidateRect(NULL, FALSE);
                NotifyWinEvent(EVENT_OBJECT_SELECTION, m_hWnd, OBJID_CLIENT, iItem + 1);
            }
            break;
        case ItemKind::WifiRadio:
            m_Net.bWifiOn = !m_Net.bWifiOn;
            TfyQsWlanSetRadio(m_Net.bWifiOn);
            HidePassword();
            BuildTiles();
            TfyQsQueueWlanRefresh(m_hWnd, m_Net.bWifiOn);
            Layout();
            Resize();
            NotifyWinEvent(EVENT_OBJECT_STATECHANGE, m_hWnd, OBJID_CLIENT, iItem + 1);
            break;
        case ItemKind::WifiNetwork:
            SelectNetwork(item.Index);
            break;
        case ItemKind::WifiAuto:
            m_bAutoConnect = !m_bAutoConnect;
            InvalidateRect(NULL, FALSE);
            NotifyWinEvent(EVENT_OBJECT_STATECHANGE, m_hWnd, OBJID_CLIENT, iItem + 1);
            break;
        case ItemKind::WifiAction:
            NetworkAction();
            break;
        case ItemKind::WifiCancel:
            HidePassword();
            Layout();
            Resize();
            break;
        case ItemKind::WifiMore:
            TfyQsOpenSettings(L"ms-settings:network-wifi");
            FadeOut();
            break;
        case ItemKind::Battery:
            TfyQsOpenSettings(L"ms-settings:powersleep");
            FadeOut();
            break;
        case ItemKind::Settings:
            TfyQsOpenSettings(L"ms-settings:");
            FadeOut();
            break;
        case ItemKind::EditButton:
            SetEdit(TRUE);
            break;
        case ItemKind::DoneButton:
            SetEdit(FALSE);
            break;
        case ItemKind::AddButton:
            if (m_cHidden)
                ShowPage(Page::Add);
            break;
        case ItemKind::AddTileRow:
            AddHiddenTile((TileKind)item.Index);
            ShowPage(Page::Main);
            break;
        default:
            break;
    }
}

VOID
Panel::MoveFocus(int nStep)
{
    if (!m_cItems)
        return;
    m_iFocus = (m_iFocus + nStep + (int)m_cItems) % (int)m_cItems;
    m_bFocusVisible = TRUE;
    InvalidateRect(NULL, FALSE);
    NotifyFocus();
}

VOID
Panel::NotifyFocus()
{
    if (m_iFocus >= 0 && (UINT)m_iFocus < m_cItems)
        NotifyWinEvent(EVENT_OBJECT_FOCUS, m_hWnd, OBJID_CLIENT, m_iFocus + 1);
}

int
Panel::SelectedNetwork() const
{
    if (!m_szSelected[0])
        return -1;
    for (UINT i = 0; i < m_cNetworks; i++)
    {
        if (!wcscmp(m_Networks[i].szName, m_szSelected))
            return (int)i;
    }
    return -1;
}

VOID
Panel::LoadNetworks()
{
    BOOL bWifiOn = m_Net.bWifiOn;

    m_cNetworks = TfyQsCopyWlanRows(m_Networks, MaxNetworks, &bWifiOn, &m_bNetValid);
    if (m_bNetValid)
        m_Net.bWifiOn = bWifiOn;
    if (m_iNetFirst + NetworksShown > m_cNetworks)
        m_iNetFirst = m_cNetworks > NetworksShown ? m_cNetworks - NetworksShown : 0;
    if (m_szConnecting[0])
    {
        for (UINT i = 0; i < m_cNetworks; i++)
        {
            if (m_Networks[i].bConnected && !wcscmp(m_Networks[i].szName, m_szConnecting))
            {
                m_Failures.Clear(m_szConnecting);
                m_szConnecting[0] = UNICODE_NULL;
                KillTimer(TimerConnect);
            }
        }
    }
}

VOID
Panel::LayoutWifi()
{
    int y, iSel = SelectedNetwork();
    UINT iLast = min(m_cNetworks, m_iNetFirst + NetworksShown);

    m_size.cx = Sc(PanelWidth);
    AddItem(ItemKind::Back, 0, Sc(12), Sc(12), Sc(44), Sc(44));
    SetRect(&m_rcTitle, Sc(52), Sc(12), m_size.cx - Sc(80), Sc(44));
    AddItem(ItemKind::WifiRadio, 0, m_size.cx - Sc(64), Sc(18), m_size.cx - Sc(24), Sc(38));
    y = Sc(SubTitleH);
    if (m_Net.bWifiOn)
    {
        for (UINT i = m_iNetFirst; i < iLast; i++)
        {
            AddItem(ItemKind::WifiNetwork, (int)i, Sc(12), y, m_size.cx - Sc(12), y + Sc(NetRowH));
            y += Sc(NetRowH);
            if ((int)i != iSel)
                continue;
            if (m_bPassMode)
            {
                /* Prompt line, then the key box, then Next and Cancel */
                y += Sc(22);
                if (m_hwndEdit)
                {
                    ::SetWindowPos(m_hwndEdit, NULL, Sc(56), y, m_size.cx - Sc(84), Sc(30),
                                   SWP_NOZORDER | SWP_NOACTIVATE);
                }
                y += Sc(40);
                AddItem(ItemKind::WifiAction, (int)i, Sc(56), y, Sc(56) + Sc(130), y + Sc(32));
                AddItem(ItemKind::WifiCancel, (int)i, m_size.cx - Sc(28) - Sc(130), y, m_size.cx - Sc(28), y + Sc(32));
                y += Sc(44);
            }
            else
            {
                BOOL bBusy = m_Networks[i].bConnected || !wcscmp(m_szConnecting, m_Networks[i].szName);

                if (!bBusy)
                {
                    AddItem(ItemKind::WifiAuto, (int)i, Sc(56), y, Sc(56) + Sc(220), y + Sc(28));
                    y += Sc(34);
                }
                AddItem(ItemKind::WifiAction, (int)i, m_size.cx - Sc(28) - Sc(130), y, m_size.cx - Sc(28), y + Sc(32));
                y += Sc(44);
            }
        }
    }
    if (!m_Net.bWifiOn || !m_cNetworks)
        y += Sc(NetRowH);
    AddItem(ItemKind::WifiMore, 0, Sc(20), y + Sc(4), Sc(20) + Sc(180), y + Sc(36));
    y += Sc(48);
    SetRect(&m_rcDivider, 0, y - Sc(6), m_size.cx, y - Sc(5));
    SetRect(&m_rcFooter, 0, y, m_size.cx, y + Sc(FooterH));
    if (m_bBattery)
        AddItem(ItemKind::Battery, 0, Sc(14), y + Sc(8), Sc(104), y + Sc(FooterH - 8));
    AddItem(ItemKind::Settings, 0, m_size.cx - Sc(59), y + Sc(8), m_size.cx - Sc(27), y + Sc(FooterH - 8));
    m_size.cy = m_rcFooter.bottom;
}

VOID
Panel::NetworkStatus(UINT iNet, LPWSTR pszText, int cchText) const
{
    const TFYNETROW &row = m_Networks[iNet];
    unsigned long Reason = 0;
    bool bWin32 = false;
    WCHAR szBuf[96];

    pszText[0] = UNICODE_NULL;
    if (m_Failures.Find(row.szName, &Reason, &bWin32))
    {
        if (bWin32 && Reason == TFY_WLAN_ENTERPRISE)
            String(IDS_QS_ENTERPRISE, pszText, cchText);
        else if (bWin32 && Reason == TFY_WLAN_PROFILE)
            String(IDS_QS_PROFILE_FAILED, pszText, cchText);
        else
        {
            String(IDS_QS_CANT_CONNECT, szBuf, _countof(szBuf));
            StringCchPrintfW(pszText, cchText, bWin32 ? L"%s (error %lu)" : L"%s (reason 0x%08lX)", szBuf, Reason);
        }
    }
    else if (!wcscmp(m_szConnecting, row.szName))
        String(IDS_QS_CONNECTING, pszText, cchText);
    else if (row.bConnected)
        String(row.bSecure ? IDS_QS_CONNECTED_SECURED : IDS_QS_CONNECTED, pszText, cchText);
    else if ((int)iNet == SelectedNetwork())
        String(row.bSecure ? IDS_QS_SECURED : IDS_QS_OPEN, pszText, cchText);
}

VOID
Panel::SelectNetwork(int iNet)
{
    HidePassword();
    if (iNet == SelectedNetwork())
        m_szSelected[0] = UNICODE_NULL;
    else
        StringCchCopyW(m_szSelected, _countof(m_szSelected), m_Networks[iNet].szName);
    Layout();
    m_iFocus = max(0, FindItem(ItemKind::WifiNetwork, iNet));
    Resize();
    NotifyWinEvent(EVENT_OBJECT_STATECHANGE, m_hWnd, OBJID_CLIENT, m_iFocus + 1);
    NotifyWinEvent(EVENT_OBJECT_REORDER, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
}

VOID
Panel::ScrollNetworks(int nRows)
{
    int iFirst = (int)m_iNetFirst + nRows;
    int iMax = m_cNetworks > NetworksShown ? (int)(m_cNetworks - NetworksShown) : 0;

    iFirst = max(0, min(iFirst, iMax));
    if ((UINT)iFirst == m_iNetFirst)
        return;
    m_iNetFirst = (UINT)iFirst;
    Layout();
    Resize();
    NotifyWinEvent(EVENT_OBJECT_REORDER, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
}

VOID
Panel::ConnectNetwork(LPCWSTR pszKey)
{
    int iNet = SelectedNetwork();
    DWORD dwResult;

    if (iNet < 0)
        return;
    TFYNETROW &row = m_Networks[iNet];
    if (!m_Wlan.Load(m_hWnd, TRUE))
        return;
    /* A new click starts clean: only what this attempt reports is shown */
    m_Failures.Clear(row.szName);
    dwResult = m_Wlan.Connect(row, pszKey, m_bAutoConnect);
    if (dwResult == TFY_WLAN_NEEDS_KEY)
    {
        ShowPassword();
        return;
    }
    HidePassword();
    if (dwResult == ERROR_SUCCESS)
    {
        StringCchCopyW(m_szConnecting, _countof(m_szConnecting), row.szName);
        SetTimer(TimerConnect, ConnectTimeoutMs, NULL);
    }
    else
    {
        m_Failures.Record(row.szName, dwResult, true);
    }
    Layout();
    Resize();
    NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, FindItem(ItemKind::WifiNetwork, iNet) + 1);
}

VOID
Panel::NetworkAction()
{
    int iNet = SelectedNetwork();

    if (iNet < 0)
        return;
    if (m_bPassMode)
    {
        WCHAR szKey[256];

        szKey[0] = UNICODE_NULL;
        if (m_hwndEdit)
            ::GetWindowTextW(m_hwndEdit, szKey, _countof(szKey));
        if (szKey[0])
            ConnectNetwork(szKey);
        SecureZeroMemory(szKey, sizeof(szKey));
        return;
    }
    if (m_Networks[iNet].bConnected || !wcscmp(m_szConnecting, m_Networks[iNet].szName))
    {
        if (m_Wlan.Load(m_hWnd, TRUE))
            m_Wlan.Disconnect(m_Networks[iNet].ifGuid);
        m_szConnecting[0] = UNICODE_NULL;
        KillTimer(TimerConnect);
        TfyQsQueueWlanRefresh(m_hWnd, FALSE);
        return;
    }
    ConnectNetwork(NULL);
}

VOID
Panel::ShowPassword()
{
    if (!m_hwndEdit)
    {
        m_hwndEdit = ::CreateWindowExW(0, WC_EDITW, L"",
                                       WS_CHILD | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
                                       0, 0, 0, 0, m_hWnd, (HMENU)(INT_PTR)EditId,
                                       GetModuleHandleW(NULL), NULL);
        if (!m_hwndEdit)
            return;
        ::SendMessageW(m_hwndEdit, WM_SETFONT, (WPARAM)m_hFont, FALSE);
        ::SendMessageW(m_hwndEdit, EM_LIMITTEXT, 63, 0);
        SetWindowSubclass(m_hwndEdit, TfyFlyoutEditSubclassProc, 1, 0);
    }
    m_bPassMode = TRUE;
    Layout();
    Resize();
    ::ShowWindow(m_hwndEdit, SW_SHOW);
    ::SetFocus(m_hwndEdit);
}

VOID
Panel::HidePassword()
{
    m_bPassMode = FALSE;
    if (!m_hwndEdit)
        return;
    ::SetWindowTextW(m_hwndEdit, L"");
    ::DestroyWindow(m_hwndEdit);
    m_hwndEdit = NULL;
    if (::IsWindow(m_hWnd))
        ::SetFocus(m_hWnd);
}

VOID
Panel::PaintSwitch(ShellFrame::Canvas &canvas, const RECT &rc, BOOL bOn, BOOL bHot)
{
    int h = rc.bottom - rc.top, r = h / 2 - Sc(bHot ? 4 : 5);
    int cx = bOn ? rc.right - h / 2 : rc.left + h / 2, cy = (rc.top + rc.bottom) / 2;
    RECT rcKnob = { cx - r, cy - r, cx + r, cy + r };

    if (bOn)
    {
        canvas.FillRound(rc, (float)h / 2, m_Pal.AccentBg);
        canvas.FillEllipse(rcKnob, m_Pal.AccentText);
    }
    else
    {
        canvas.FrameRound(rc, (float)h / 2, m_Pal.DimText, 1.0f);
        canvas.FillEllipse(rcKnob, m_Pal.DimText);
    }
}

VOID
Panel::PaintButton(ShellFrame::Canvas &canvas, int iItem, LPCWSTR pszText, BOOL bPrimary)
{
    const RECT &rc = m_Items[iItem].rc;
    COLORREF crFill = bPrimary ? m_Pal.AccentBg : TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 24);

    if (m_iHot == iItem)
        crFill = TfyMix(crFill, bPrimary ? RGB(0, 0, 0) : m_Pal.PanelText, m_iPressed == iItem ? 40 : 20);
    canvas.FillRound(rc, (float)Sc(4), crFill);
    if (!bPrimary)
        canvas.FrameRound(rc, (float)Sc(4), TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 50));
    canvas.Text(pszText, rc, m_hFont, bPrimary ? m_Pal.AccentText : m_Pal.PanelText,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

VOID
Panel::PaintAdd(ShellFrame::Canvas &canvas)
{
    WCHAR szBuf[64];
    UINT i;

    String(IDS_QS_ADDTITLE, szBuf, _countof(szBuf));
    canvas.Text(szBuf, m_rcTitle, m_hFont, m_Pal.PanelText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    for (i = 0; i < m_cItems; i++)
    {
        const Item &item = m_Items[i];

        if (item.Kind == ItemKind::Back)
        {
            PaintHover(canvas, (int)i, (float)Sc(4));
            Glyph(canvas, item.rc, Sc(16), L"arrow_left_16_regular", m_Pal.PanelText);
        }
        else if (item.Kind == ItemKind::AddTileRow)
        {
            TileKind kind = (TileKind)item.Index;
            RECT rcText = item.rc;

            PaintHover(canvas, (int)i, (float)Sc(4));
            rcText.left += Sc(14);
            Glyph(canvas, RECT{ rcText.left, item.rc.top, rcText.left + Sc(20), item.rc.bottom }, Sc(20),
                  KindGlyph(kind), m_Pal.PanelText);
            rcText.left += Sc(32);
            canvas.Text(String(KindLabelId(kind), szBuf, _countof(szBuf)), rcText, m_hFont, m_Pal.PanelText,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
}

VOID
Panel::PaintWifi(ShellFrame::Canvas &canvas)
{
    WCHAR szBuf[160];
    int iSel = SelectedNetwork();

    for (UINT i = 0; i < m_cItems; i++)
    {
        const Item &item = m_Items[i];

        switch (item.Kind)
        {
            case ItemKind::Back:
                PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, item.rc, Sc(16), L"arrow_left_16_regular", m_Pal.PanelText);
                break;
            case ItemKind::WifiRadio:
                PaintSwitch(canvas, item.rc, m_Net.bWifiOn, m_iHot == (int)i);
                break;
            case ItemKind::WifiNetwork:
            {
                const TFYNETROW &row = m_Networks[item.Index];
                RECT rcRow = item.rc, rcIcon, rcName, rcStatus;
                UINT nIcon = row.nSignal >= 75 ? IDI_FLU_WIFI1 : row.nSignal >= 50 ? IDI_FLU_WIFI2 :
                             row.nSignal >= 25 ? IDI_FLU_WIFI3 : IDI_FLU_WIFI4;

                if (item.Index == iSel)
                {
                    int iNext = (int)i + 1;
                    while (iNext < (int)m_cItems && m_Items[iNext].Index == item.Index &&
                           (m_Items[iNext].Kind == ItemKind::WifiAuto || m_Items[iNext].Kind == ItemKind::WifiAction ||
                            m_Items[iNext].Kind == ItemKind::WifiCancel))
                        rcRow.bottom = m_Items[iNext++].rc.bottom + Sc(8);
                    canvas.FillRound(rcRow, (float)Sc(4), TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 18));
                }
                PaintHover(canvas, (int)i, (float)Sc(4));
                if (row.bConnected)
                {
                    RECT rcBar = { item.rc.left, item.rc.top + Sc(14), item.rc.left + Sc(3), item.rc.bottom - Sc(14) };
                    canvas.FillRound(rcBar, (float)Sc(1), m_Pal.AccentBg);
                }
                canvas.Graphics().Flush(Gdiplus::FlushIntentionSync);
                SetRect(&rcIcon, item.rc.left + Sc(12), item.rc.top + Sc(12), item.rc.left + Sc(36), item.rc.top + Sc(36));
                TfyDrawFluent(canvas.Dc(), &rcIcon, nIcon);
                if (row.bSecure)
                {
                    RECT rcLock = { rcIcon.right - Sc(9), rcIcon.bottom - Sc(10), rcIcon.right + Sc(1), rcIcon.bottom };
                    TfyDrawFluent(canvas.Dc(), &rcLock, IDI_FLU_LOCK);
                }
                NetworkStatus((UINT)item.Index, szBuf, _countof(szBuf));
                SetRect(&rcName, item.rc.left + Sc(48), item.rc.top, item.rc.right - Sc(12), item.rc.bottom);
                if (szBuf[0])
                {
                    rcName.bottom = item.rc.top + Sc(NetRowH / 2) + Sc(1);
                    rcName.top += Sc(4);
                    SetRect(&rcStatus, rcName.left, rcName.bottom, rcName.right, item.rc.bottom - Sc(4));
                    canvas.Text(szBuf, rcStatus, m_hFont, m_Failures.Find(row.szName, NULL) ? m_Pal.PanelText : m_Pal.DimText,
                                DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
                canvas.Text(row.szName, rcName, m_hFont, m_Pal.PanelText,
                            DT_LEFT | (szBuf[0] ? DT_BOTTOM : DT_VCENTER) | DT_SINGLELINE | DT_END_ELLIPSIS);
                if (m_bPassMode && item.Index == iSel)
                {
                    RECT rcPrompt = { item.rc.left + Sc(44), item.rc.bottom, item.rc.right - Sc(16), item.rc.bottom + Sc(22) };
                    canvas.Text(String(IDS_QS_ENTER_KEY, szBuf, _countof(szBuf)), rcPrompt, m_hFont, m_Pal.PanelText,
                                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
                break;
            }
            case ItemKind::WifiAuto:
            {
                RECT rcBox = { item.rc.left, item.rc.top + Sc(5), item.rc.left + Sc(18), item.rc.top + Sc(23) };
                RECT rcText = item.rc;

                if (m_bAutoConnect)
                {
                    canvas.FillRound(rcBox, (float)Sc(3), m_Pal.AccentBg);
                    Glyph(canvas, rcBox, Sc(12), L"checkmark_16_regular", m_Pal.AccentText);
                }
                else
                {
                    canvas.FrameRound(rcBox, (float)Sc(3), m_iHot == (int)i ? m_Pal.PanelText : m_Pal.DimText, 1.0f);
                }
                rcText.left = rcBox.right + Sc(10);
                canvas.Text(String(IDS_QS_AUTO, szBuf, _countof(szBuf)), rcText, m_hFont, m_Pal.PanelText,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                break;
            }
            case ItemKind::WifiAction:
            {
                const TFYNETROW &row = m_Networks[item.Index];
                BOOL bBusy = row.bConnected || !wcscmp(m_szConnecting, row.szName);
                UINT nId = m_bPassMode ? IDS_QS_NEXT : bBusy ? IDS_QS_DISCONNECT : IDS_QS_CONNECT;

                PaintButton(canvas, (int)i, String(nId, szBuf, _countof(szBuf)), !bBusy || m_bPassMode);
                break;
            }
            case ItemKind::WifiCancel:
                PaintButton(canvas, (int)i, String(IDS_QS_CANCEL, szBuf, _countof(szBuf)), FALSE);
                break;
            case ItemKind::WifiMore:
                PaintHover(canvas, (int)i, (float)Sc(4));
                canvas.Text(String(IDS_QS_MORE_WIFI_SETTINGS, szBuf, _countof(szBuf)), item.rc, m_hFont,
                            m_Pal.PanelText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                break;
            default:
                break;
        }
    }
    canvas.Text(String(IDS_QS_WIFI, szBuf, _countof(szBuf)), m_rcTitle, m_hFont, m_Pal.PanelText,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!m_Net.bWifiOn || !m_cNetworks)
    {
        RECT rc = { Sc(24), Sc(SubTitleH), m_size.cx - Sc(24), Sc(SubTitleH + NetRowH) };
        UINT nId = !m_Net.bWifiOn ? IDS_QS_WIFI_OFF : IDS_QS_NO_NETWORKS;

        canvas.Text(String(nId, szBuf, _countof(szBuf)), rc, m_hFont, m_Pal.DimText,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

LRESULT
Panel::OnWlanEvent(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    TFYWLANEVENT Event = *(TFYWLANEVENT *)lParam;
    LPCWSTR pszSsid;

    delete (TFYWLANEVENT *)lParam;
    /* Only what happens while the Wi-Fi page is shown counts; automatic retries elsewhere never surface */
    if (m_Page != Page::Wifi)
        return 0;
    if (Event.Source == WLAN_NOTIFICATION_SOURCE_MSM)
    {
        if (Event.Code == wlan_notification_msm_radio_state_change)
            TfyQsQueueWlanRefresh(m_hWnd, FALSE);
        return 0;
    }
    pszSsid = Event.szSsid[0] ? Event.szSsid : m_szConnecting;
    switch (Event.Code)
    {
        case wlan_notification_acm_scan_complete:
        case wlan_notification_acm_scan_fail:
            m_bScanning = FALSE;
            TfyQsQueueWlanRefresh(m_hWnd, FALSE);
            break;
        case wlan_notification_acm_connection_complete:
            if (Event.Reason == WLAN_REASON_CODE_SUCCESS)
            {
                m_Failures.Clear(pszSsid);
                if (!wcscmp(m_szConnecting, pszSsid))
                {
                    m_szConnecting[0] = UNICODE_NULL;
                    KillTimer(TimerConnect);
                }
                TfyQsQueueWlanRefresh(m_hWnd, FALSE);
                break;
            }
            /* fall through */
        case wlan_notification_acm_connection_attempt_fail:
            /* Shown once, in the row, and only for the attempt the user started */
            if (!m_szConnecting[0] || wcscmp(m_szConnecting, pszSsid))
                break;
            m_Failures.Record(m_szConnecting, Event.Reason, false);
            m_szConnecting[0] = UNICODE_NULL;
            KillTimer(TimerConnect);
            Layout();
            Resize();
            break;
        case wlan_notification_acm_disconnected:
        case wlan_notification_acm_interface_arrival:
        case wlan_notification_acm_interface_removal:
        case wlan_notification_acm_profile_change:
            TfyQsQueueWlanRefresh(m_hWnd, FALSE);
            break;
    }
    return 0;
}

LRESULT
Panel::OnNetRefresh(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (IsClosing() || m_iDrag >= 0)
        return 0;
    TfyQsNetSummary(&m_Net, FALSE);
    if (m_Page != Page::Wifi)
    {
        BuildTiles();
        Layout();
        Resize();
        return 0;
    }
    LoadNetworks();
    BuildTiles();
    if (wParam)
        SetTimer(TimerRescan, 2500, NULL);
    else
        m_bScanning = FALSE;
    Layout();
    Resize();
    NotifyWinEvent(EVENT_OBJECT_REORDER, m_hWnd, OBJID_CLIENT, CHILDID_SELF);
    return 0;
}

LRESULT
Panel::OnCtlColorEdit(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    HDC hdc = (HDC)wParam;
    COLORREF crBack = TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 24);

    if (m_hbrEdit)
        DeleteObject(m_hbrEdit);
    m_hbrEdit = CreateSolidBrush(crBack);
    SetTextColor(hdc, m_Pal.PanelText);
    SetBkColor(hdc, crBack);
    return (LRESULT)m_hbrEdit;
}

VOID
Panel::Glyph(ShellFrame::Canvas &canvas, const RECT &rc, int size, LPCWSTR pszGlyph, COLORREF cr)
{
    RECT rcGlyph;

    rcGlyph.left = (rc.left + rc.right - size) / 2;
    rcGlyph.top = (rc.top + rc.bottom - size) / 2;
    rcGlyph.right = rcGlyph.left + size;
    rcGlyph.bottom = rcGlyph.top + size;
    canvas.Icon(pszGlyph, rcGlyph, cr);
}

VOID
Panel::PaintHover(ShellFrame::Canvas &canvas, int iItem, float radius)
{
    if (iItem >= 0 && m_iHot == iItem)
    {
        canvas.FillRound(m_Items[iItem].rc, radius,
                         TfyMix(m_Pal.PanelBg, m_Pal.PanelText, m_iPressed == iItem ? 22 : 34));
    }
}

VOID
Panel::PaintTile(ShellFrame::Canvas &canvas, UINT iTile, const RECT &rcTile, const RECT &rcMore)
{
    const Tile &tile = m_Tiles[iTile];
    int iToggle = FindItem(ItemKind::TileToggle, (int)iTile);
    int iMore = FindItem(ItemKind::TileMore, (int)iTile);
    BOOL bActive = tile.bOn && tile.bEnabled;
    float radius = (float)Sc(4);
    COLORREF crFill, crInk;
    RECT rcGlyph = rcTile, rcLabel;

    if (bActive)
    {
        crFill = m_Pal.AccentBg;
        crInk = m_Pal.AccentText;
    }
    else
    {
        crFill = TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 20);
        crInk = tile.bEnabled ? m_Pal.PanelText : m_Pal.DimText;
    }
    canvas.FillRound(rcTile, radius, crFill);
    if (!bActive)
        canvas.FrameRound(rcTile, radius, TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 40));

    /* Hover lightens only the half under the pointer */
    const int Halves[] = { iToggle, iMore };
    for (int iHalf : Halves)
    {
        if (iHalf < 0 || m_iHot != iHalf)
            continue;
        const RECT &rcHalf = m_Items[iHalf].rc;
        canvas.Graphics().SetClip(Gdiplus::Rect(rcHalf.left, rcHalf.top, rcHalf.right - rcHalf.left,
                                                rcHalf.bottom - rcHalf.top));
        canvas.FillRound(rcTile, radius, TfyMix(crFill, bActive ? RGB(0, 0, 0) : m_Pal.PanelText,
                                                m_iPressed == iHalf ? 40 : 24));
        canvas.Graphics().ResetClip();
    }
    if (tile.bSplit)
    {
        rcGlyph.right = rcMore.left;
        canvas.Line(rcMore.left, rcTile.top, rcMore.left, rcTile.bottom,
                    bActive ? TfyMix(crFill, RGB(0, 0, 0), 60) : TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 40));
        Glyph(canvas, rcMore, Sc(12), L"chevron_right_12_regular", crInk);
    }
    if (tile.Kind == TileKind::Accessibility)
    {
        /* Non-split tile with a page behind it: glyph and chevron side by side */
        RECT rcLeft = rcTile, rcRight = rcTile;
        rcLeft.right = rcRight.left = (rcTile.left + rcTile.right) / 2 + Sc(4);
        rcLeft.left = rcLeft.right - Sc(24);
        rcRight.right = rcRight.left + Sc(16);
        Glyph(canvas, rcLeft, Sc(16), tile.pszGlyph, crInk);
        Glyph(canvas, rcRight, Sc(12), L"chevron_right_12_regular", crInk);
    }
    else
    {
        Glyph(canvas, rcGlyph, Sc(16), tile.pszGlyph, crInk);
    }

    SetRect(&rcLabel, rcTile.left - Sc(6), rcTile.bottom + Sc(8), rcTile.right + Sc(6),
            rcTile.bottom + Sc(8) + Sc(TileLabelH));
    canvas.Text(tile.szLabel, rcLabel, m_hFontLabel, tile.bEnabled ? m_Pal.PanelText : m_Pal.DimText,
                DT_CENTER | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);

    if (m_bEdit)
    {
        /* Edit mode: a minus badge to unpin the tile; a line marks the drop slot */
        RECT rcBadge = { rcTile.left - Sc(4), rcTile.top - Sc(4), rcTile.left + Sc(12), rcTile.top + Sc(12) };
        RECT rcBar;

        canvas.FillEllipse(rcBadge, m_Pal.PanelText);
        SetRect(&rcBar, rcBadge.left + Sc(3), rcBadge.top + Sc(6), rcBadge.right - Sc(3), rcBadge.top + Sc(8));
        canvas.Fill(rcBar, m_Pal.PanelBg);
        if (m_bTileDragging &&
            ((UINT)m_iDropBefore == iTile || ((UINT)m_iDropBefore == m_cTiles && iTile == m_cTiles - 1)))
        {
            int x = ((UINT)m_iDropBefore == iTile) ? rcTile.left : rcTile.right;
            canvas.Line(x, rcTile.top + Sc(4), x, rcTile.bottom - Sc(4), m_Pal.AccentBg);
        }
    }
}

VOID
Panel::PaintSlider(ShellFrame::Canvas &canvas, const RECT &rc, int nPercent, BOOL bHot)
{
    int xFill = rc.left + MulDiv(nPercent, rc.right - rc.left, 100);
    int cy = (rc.top + rc.bottom) / 2;
    int rOuter = Sc(10), rInner = bHot ? Sc(7) : Sc(5);
    RECT rcFill = rc, rcThumb, rcDot;

    canvas.FillRound(rc, (float)Sc(2), TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 140));
    rcFill.right = max(xFill, rcFill.left + Sc(4));
    canvas.FillRound(rcFill, (float)Sc(2), m_Pal.AccentBg);
    SetRect(&rcThumb, xFill - rOuter, cy - rOuter, xFill + rOuter, cy + rOuter);
    canvas.FillEllipse(rcThumb, TfyMix(m_Pal.PanelBg, m_Pal.PanelText, 30));
    SetRect(&rcDot, xFill - rInner, cy - rInner, xFill + rInner, cy + rInner);
    canvas.FillEllipse(rcDot, m_Pal.AccentBg);
}

VOID
Panel::PaintFocus(ShellFrame::Canvas &canvas)
{
    RECT rc;

    if (!m_bFocusVisible || m_iFocus < 0 || (UINT)m_iFocus >= m_cItems)
        return;
    rc = m_Items[m_iFocus].rc;
    if (m_Items[m_iFocus].Kind == ItemKind::BrightnessSlider || m_Items[m_iFocus].Kind == ItemKind::VolumeSlider)
        InflateRect(&rc, Sc(12), Sc(14));
    else
        InflateRect(&rc, Sc(2), Sc(2));
    canvas.FrameRound(rc, (float)Sc(6), m_Pal.PanelText, (float)Sc(2));
}

VOID
Panel::PaintMain(ShellFrame::Canvas &canvas)
{
    UINT cPages = (m_cTiles + TilesPerPage - 1) / TilesPerPage;

    for (UINT i = 0; i < m_cItems; i++)
    {
        const Item &item = m_Items[i];

        if (item.Kind != ItemKind::TileToggle)
            continue;
        RECT rcTile = item.rc, rcMore = { 0, 0, 0, 0 };
        int iMore = FindItem(ItemKind::TileMore, item.Index);
        if (iMore >= 0)
        {
            rcMore = m_Items[iMore].rc;
            rcTile.right = rcMore.right;
        }
        PaintTile(canvas, (UINT)item.Index, rcTile, rcMore);
    }
    if (cPages > 1)
    {
        int iDots = FindItem(ItemKind::PageDots);
        const RECT &rc = m_Items[iDots].rc;
        int cx = (rc.left + rc.right) / 2, y = rc.top + Sc(8);

        PaintHover(canvas, iDots, (float)Sc(4));
        for (UINT p = 0; p < cPages; p++)
        {
            int r = Sc(p == m_iTilePage ? 3 : 2);
            RECT rcDot = { cx - r, y - r, cx + r, y + r };
            canvas.FillEllipse(rcDot, p == m_iTilePage ? m_Pal.PanelText : m_Pal.DimText);
            y += Sc(10);
        }
        RECT rcArrow = { rc.left, y, rc.right, y + Sc(16) };
        Glyph(canvas, rcArrow, Sc(12), m_iTilePage + 1 < cPages ? L"chevron_down_12_regular" : L"chevron_up_12_regular",
              m_Pal.DimText);
    }

    canvas.Line(m_rcDivider.left, m_rcDivider.top, m_rcDivider.right, m_rcDivider.top,
                TfyMix(m_Pal.PanelBg, RGB(0, 0, 0), 70));
    for (UINT i = 0; i < m_cItems; i++)
    {
        const Item &item = m_Items[i];

        switch (item.Kind)
        {
            case ItemKind::BrightnessSlider:
                Glyph(canvas, m_rcBrightIcon, Sc(20), L"brightness_high_20_regular", m_Pal.PanelText);
                PaintSlider(canvas, item.rc, max(m_nBrightness, 0), m_iHot == (int)i || m_iDrag == (int)i);
                break;
            case ItemKind::VolumeMute:
            {
                LPCWSTR pszSpeaker = m_bMute ? L"speaker_mute_20_regular" :
                                     m_nVolume == 0 ? L"speaker_0_20_regular" :
                                     m_nVolume < 50 ? L"speaker_1_20_regular" : L"speaker_2_20_regular";
                PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, item.rc, Sc(20), pszSpeaker, m_Pal.PanelText);
                break;
            }
            case ItemKind::VolumeSlider:
                PaintSlider(canvas, item.rc, m_nVolume, m_iHot == (int)i || m_iDrag == (int)i);
                break;
            case ItemKind::VolumeOutput:
            {
                RECT rcLeft = item.rc, rcRight = item.rc;
                rcLeft.right = rcRight.left = item.rc.right - Sc(18);
                PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, rcLeft, Sc(20), L"headphones_20_regular", m_Pal.PanelText);
                Glyph(canvas, rcRight, Sc(12), L"chevron_right_12_regular", m_Pal.PanelText);
                break;
            }
            default:
                break;
        }
    }
}

VOID
Panel::PaintAudio(ShellFrame::Canvas &canvas)
{
    WCHAR szBuf[96];

    for (UINT i = 0; i < m_cItems; i++)
    {
        const Item &item = m_Items[i];

        if (item.Kind == ItemKind::Back)
        {
            PaintHover(canvas, (int)i, (float)Sc(4));
            Glyph(canvas, item.rc, Sc(16), L"arrow_left_16_regular", m_Pal.PanelText);
        }
        else if (item.Kind == ItemKind::OutputDevice)
        {
            const TFYAUDIODEV &dev = m_Devices[item.Index];
            RECT rcText = item.rc, rcMark = item.rc;

            PaintHover(canvas, (int)i, (float)Sc(4));
            if (dev.bDefault)
            {
                RECT rcBar = { item.rc.left, item.rc.top + Sc(12), item.rc.left + Sc(3), item.rc.bottom - Sc(12) };
                canvas.FillRound(rcBar, (float)Sc(1), m_Pal.AccentBg);
                rcMark.left = rcMark.right - Sc(36);
                Glyph(canvas, rcMark, Sc(16), L"checkmark_16_regular", m_Pal.PanelText);
            }
            rcText.left += Sc(14);
            rcText.right -= Sc(40);
            Glyph(canvas, RECT{ rcText.left, item.rc.top, rcText.left + Sc(20), item.rc.bottom }, Sc(20),
                  L"speaker_2_20_regular", m_Pal.PanelText);
            rcText.left += Sc(32);
            canvas.Text(dev.szName, rcText, m_hFont, m_Pal.PanelText,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
    }
    canvas.Text(String(IDS_QS_OUTPUT_TITLE, szBuf, _countof(szBuf)), m_rcTitle, m_hFont, m_Pal.PanelText,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!m_cDevices)
    {
        RECT rc = { Sc(24), Sc(SubTitleH), m_size.cx - Sc(24), Sc(SubTitleH + DeviceRowH) };
        canvas.Text(String(IDS_QS_NOOUTPUT, szBuf, _countof(szBuf)), rc, m_hFont, m_Pal.DimText,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
}

LRESULT
Panel::OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(&ps);
    RECT rc;

    GetClientRect(&rc);
    {
        ShellFrame::Canvas canvas(hdc, rc);

        canvas.Fill(rc, m_Pal.PanelBg);
        if (m_Page == Page::Audio)
            PaintAudio(canvas);
        else if (m_Page == Page::Add)
            PaintAdd(canvas);
        else if (m_Page == Page::Wifi)
            PaintWifi(canvas);
        else
            PaintMain(canvas);

        canvas.Fill(m_rcFooter, TfyMix(m_Pal.PanelBg, RGB(0, 0, 0), 60));
        for (UINT i = 0; i < m_cItems; i++)
        {
            const Item &item = m_Items[i];

            if (item.Kind == ItemKind::Battery)
            {
                WCHAR szPercent[16];
                RECT rcIcon = item.rc, rcText = item.rc;
                UINT nPercent = m_sps.BatteryLifePercent <= 100 ? m_sps.BatteryLifePercent : 0;
                UINT nIcon = m_sps.ACLineStatus == 1 ? IDI_FLU_BATTCHG :
                             nPercent <= 10 ? IDI_FLU_BATT0 : nPercent <= 35 ? IDI_FLU_BATT1 :
                             nPercent <= 60 ? IDI_FLU_BATT2 : nPercent <= 85 ? IDI_FLU_BATT3 : IDI_FLU_BATT4;

                PaintHover(canvas, (int)i, (float)Sc(4));
                canvas.Graphics().Flush(Gdiplus::FlushIntentionSync);
                rcIcon.left += Sc(4);
                rcIcon.right = rcIcon.left + Sc(28);
                TfyDrawFluent(canvas.Dc(), &rcIcon, nIcon);
                rcText.left = rcIcon.right + Sc(4);
                StringCchPrintfW(szPercent, _countof(szPercent), L"%u%%", nPercent);
                canvas.Text(szPercent, rcText, m_hFont, m_Pal.PanelText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
            else if (item.Kind == ItemKind::Settings)
            {
                PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, item.rc, Sc(20), L"settings_20_regular", m_Pal.PanelText);
            }
            else if (item.Kind == ItemKind::EditButton)
            {
                PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, item.rc, Sc(20), L"edit_20_regular", m_Pal.PanelText);
            }
            else if (item.Kind == ItemKind::DoneButton)
            {
                WCHAR szText[32];
                PaintButton(canvas, (int)i, String(IDS_QS_DONE, szText, _countof(szText)), TRUE);
            }
            else if (item.Kind == ItemKind::AddButton)
            {
                WCHAR szText[32];
                RECT rcText = item.rc;
                COLORREF cr = m_cHidden ? m_Pal.PanelText : m_Pal.DimText;

                if (m_cHidden)
                    PaintHover(canvas, (int)i, (float)Sc(4));
                Glyph(canvas, RECT{ item.rc.left, item.rc.top, item.rc.left + Sc(24), item.rc.bottom },
                      Sc(16), L"add_16_regular", cr);
                rcText.left += Sc(28);
                canvas.Text(String(IDS_QS_ADD, szText, _countof(szText)), rcText, m_hFont, cr,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            }
        }
        PaintFocus(canvas);
        canvas.Graphics().Flush(Gdiplus::FlushIntentionSync);
        TfyDrawFlyoutFrame(canvas.Dc(), &rc, &m_Pal);
    }
    EndPaint(&ps);
    return 0;
}

LRESULT
Panel::OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    return 1;
}

LRESULT
Panel::OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    int iHit;

    if (m_iDragTile >= 0 && m_bEdit)
    {
        if (!m_bTileDragging &&
            ((pt.x - m_ptTilePress.x > Sc(8) || m_ptTilePress.x - pt.x > Sc(8)) ||
             (pt.y - m_ptTilePress.y > Sc(8) || m_ptTilePress.y - pt.y > Sc(8))))
            m_bTileDragging = TRUE;
        if (m_bTileDragging)
        {
            int iHit2 = HitTest(pt);
            int iBefore = -1;

            if (iHit2 >= 0 && m_Items[iHit2].Kind == ItemKind::TileToggle)
            {
                const RECT &rc = m_Items[iHit2].rc;

                iBefore = m_Items[iHit2].Index + (pt.x >= (rc.left + rc.right) / 2 ? 1 : 0);
                if (iBefore == m_iDragTile || iBefore == (UINT)m_iDragTile + 1)
                    iBefore = -1;
            }
            if (iBefore != m_iDropBefore)
            {
                m_iDropBefore = iBefore;
                InvalidateRect(NULL, FALSE);
            }
        }
        return 0;
    }

    if (!m_bTracking)
    {
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&tme);
        m_bTracking = TRUE;
    }
    if (m_iDrag >= 0)
    {
        int nPercent = SliderPercent(m_iDrag, pt.x);

        if (m_Items[m_iDrag].Kind == ItemKind::VolumeSlider)
            SetVolume(nPercent);
        else
            SetBrightness(nPercent);
        return 0;
    }
    iHit = HitTest(pt);
    if (iHit != m_iHot)
    {
        m_iHot = iHit;
        InvalidateRect(NULL, FALSE);
    }
    return 0;
}

LRESULT
Panel::OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    m_bTracking = FALSE;
    if (m_iHot >= 0 && m_iDrag < 0)
    {
        m_iHot = -1;
        InvalidateRect(NULL, FALSE);
    }
    return 0;
}

LRESULT
Panel::OnLButtonDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

    m_bFocusVisible = FALSE;
    m_iPressed = HitTest(pt);
    if (m_iPressed >= 0)
    {
        ItemKind Kind = m_Items[m_iPressed].Kind;

        m_iFocus = m_iPressed;
        if (Kind == ItemKind::VolumeSlider || Kind == ItemKind::BrightnessSlider)
        {
            m_iDrag = m_iPressed;
            SetCapture();
            if (Kind == ItemKind::VolumeSlider)
                SetVolume(SliderPercent(m_iDrag, pt.x));
            else
                SetBrightness(SliderPercent(m_iDrag, pt.x));
        }
        else if (m_bEdit && Kind == ItemKind::TileToggle && m_Page == Page::Main)
        {
            m_iDragTile = m_Items[m_iPressed].Index;
            m_bTileDragging = FALSE;
            m_iDropBefore = -1;
            m_ptTilePress = pt;
            SetCapture();
        }
    }
    InvalidateRect(NULL, FALSE);
    return 0;
}

LRESULT
Panel::OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    int iPressed = m_iPressed;

    m_iPressed = -1;
    if (m_iDragTile >= 0)
    {
        int iTile = m_iDragTile;

        m_iDragTile = -1;
        ReleaseCapture();
        if (m_bTileDragging)
        {
            if (m_iDropBefore >= 0)
                MoveTile((UINT)iTile, (UINT)m_iDropBefore);
            m_bTileDragging = FALSE;
            m_iDropBefore = -1;
            InvalidateRect(NULL, FALSE);
            return 0;
        }
        /* A plain click in edit mode unpins when it lands on the minus badge */
        {
            int iItem = FindItem(ItemKind::TileToggle, iTile);

            if (iItem >= 0)
            {
                RECT rcBadge;

                SetRect(&rcBadge, m_Items[iItem].rc.left - Sc(4), m_Items[iItem].rc.top - Sc(4),
                        m_Items[iItem].rc.left + Sc(12), m_Items[iItem].rc.top + Sc(12));
                if (PtInRect(&rcBadge, pt))
                {
                    UnpinTile((UINT)iTile);
                    return 0;
                }
            }
        }
        InvalidateRect(NULL, FALSE);
        return 0;
    }
    if (m_iDrag >= 0)
    {
        int iDrag = m_iDrag;

        m_iDrag = -1;
        ReleaseCapture();
        NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, iDrag + 1);
        InvalidateRect(NULL, FALSE);
        return 0;
    }
    InvalidateRect(NULL, FALSE);
    if (iPressed >= 0 && iPressed == HitTest(pt))
    {
        if (m_bEdit && m_Items[iPressed].Kind == ItemKind::TileToggle)
        {
            /* In edit mode a tile body click only focuses; unpin is the badge or Delete */
            m_iFocus = iPressed;
            InvalidateRect(NULL, FALSE);
        }
        else
        {
            Activate(iPressed);
        }
    }
    return 0;
}

LRESULT
Panel::OnMouseWheel(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    int nDelta = GET_WHEEL_DELTA_WPARAM(wParam);
    UINT cPages = (m_cTiles + TilesPerPage - 1) / TilesPerPage;
    int iBright = FindItem(ItemKind::BrightnessSlider);

    ScreenToClient(&pt);
    if (m_Page == Page::Wifi)
    {
        ScrollNetworks(nDelta < 0 ? 1 : -1);
        return 0;
    }
    if (m_Page == Page::Main && pt.y < m_rcDivider.top && cPages > 1)
    {
        m_iTilePage = nDelta < 0 ? min(m_iTilePage + 1, cPages - 1) : (m_iTilePage ? m_iTilePage - 1 : 0);
        Layout();
        Resize();
        return 0;
    }
    if (iBright >= 0 && pt.y < m_Items[iBright].rc.bottom + Sc(SliderPitch / 2) && pt.y >= m_rcDivider.top)
        SetBrightness(m_nBrightness + (nDelta > 0 ? 2 : -2));
    else if (m_bHasVolume)
        SetVolume(m_nVolume + (nDelta > 0 ? 2 : -2));
    return 0;
}

LRESULT
Panel::OnGetDlgCode(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    return DLGC_WANTALLKEYS | DLGC_WANTARROWS | DLGC_WANTCHARS | DLGC_WANTTAB;
}

LRESULT
Panel::OnKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    BOOL bSlider = m_iFocus >= 0 && (UINT)m_iFocus < m_cItems &&
                   (m_Items[m_iFocus].Kind == ItemKind::VolumeSlider ||
                    m_Items[m_iFocus].Kind == ItemKind::BrightnessSlider);
    UINT cPages = (m_cTiles + TilesPerPage - 1) / TilesPerPage;

    if (m_bPassMode && m_hwndEdit && ::GetFocus() == m_hwndEdit && (wParam == VK_RETURN || wParam == VK_ESCAPE))
    {
        if (wParam == VK_RETURN)
            NetworkAction();
        else
        {
            HidePassword();
            Layout();
            Resize();
        }
        return 0;
    }
    switch (wParam)
    {
        case VK_ESCAPE:
            if (m_bEdit)
                SetEdit(FALSE);
            else if (m_Page != Page::Main)
                ShowPage(Page::Main);
            else
                FadeOut();
            break;
        case VK_TAB:
            MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            break;
        case VK_UP:
            MoveFocus(-1);
            break;
        case VK_DOWN:
            MoveFocus(1);
            break;
        case VK_LEFT:
        case VK_RIGHT:
            if (bSlider)
            {
                m_bFocusVisible = TRUE;
                NudgeSlider(m_iFocus, wParam == VK_RIGHT ? 1 : -1);
            }
            else if (m_bEdit && GetKeyState(VK_CONTROL) < 0 &&
                     m_iFocus >= 0 && m_Items[m_iFocus].Kind == ItemKind::TileToggle)
            {
                UINT iTile = (UINT)m_Items[m_iFocus].Index;
                UINT iBefore = wParam == VK_RIGHT ? iTile + 2 : iTile - 1;
                UINT iFinal;
                if (iBefore <= m_cTiles)
                {
                    iFinal = iTile < iBefore ? iBefore - 1 : iBefore;
                    MoveTile(iTile, iBefore);
                    if (iFinal >= m_cTiles)
                        iFinal = m_cTiles - 1;
                    m_iFocus = FindItem(ItemKind::TileToggle, (int)iFinal);
                    if (m_iFocus < 0)
                        m_iFocus = 0;
                    NotifyFocus();
                }
            }
            else
            {
                MoveFocus(wParam == VK_RIGHT ? 1 : -1);
            }
            break;
        case VK_DELETE:
            if (m_bEdit && m_iFocus >= 0 && m_Items[m_iFocus].Kind == ItemKind::TileToggle)
                UnpinTile((UINT)m_Items[m_iFocus].Index);
            break;
        case VK_HOME:
        case VK_END:
            if (bSlider)
                NudgeSlider(m_iFocus, wParam == VK_END ? INT_MAX : INT_MIN);
            break;
        case VK_PRIOR:
        case VK_NEXT:
            if (bSlider)
                NudgeSlider(m_iFocus, wParam == VK_NEXT ? -10 : 10);
            else if (m_Page == Page::Main && cPages > 1)
            {
                m_iTilePage = wParam == VK_NEXT ? min(m_iTilePage + 1, cPages - 1) : (m_iTilePage ? m_iTilePage - 1 : 0);
                Layout();
                Resize();
                m_iFocus = 0;
                NotifyFocus();
            }
            break;
        case VK_RETURN:
        case VK_SPACE:
            m_bFocusVisible = TRUE;
            if (m_bEdit && m_iFocus >= 0 && m_Items[m_iFocus].Kind == ItemKind::TileToggle)
                UnpinTile((UINT)m_Items[m_iFocus].Index);
            else
                Activate(m_iFocus);
            break;
        case VK_BACK:
            if (m_Page != Page::Main)
                ShowPage(Page::Main);
            break;
    }
    return 0;
}

LRESULT
Panel::OnActivate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (LOWORD(wParam) == WA_INACTIVE)
        FadeOut();
    else
        NotifyFocus();
    return 0;
}

LRESULT
Panel::OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    switch (wParam)
    {
        case TimerLoad:
            if (m_AnimPhase == TFY_OPEN)
                return 0;
            KillTimer(TimerLoad);
            LoadAudio();
            m_bLoaded = TRUE;
            Refresh(FALSE);
            TfyQsQueueWlanRefresh(m_hWnd, FALSE);
            Resize();
            SetTimer(TimerRefresh, RefreshMs, NULL);
            return 0;
        case TimerRefresh:
            if (m_iDrag < 0)
            {
                SIZE old = m_size;

                /* The network is listed on a worker; TFY_WM_NETREFRESH brings the result */
                Refresh(FALSE);
                TfyQsQueueWlanRefresh(m_hWnd, FALSE);
                if (old.cx != m_size.cx || old.cy != m_size.cy)
                    Resize();
                else
                    InvalidateRect(NULL, FALSE);
            }
            return 0;
        case TimerRescan:
            KillTimer(TimerRescan);
            TfyQsQueueWlanRefresh(m_hWnd, FALSE);
            return 0;
        case TimerConnect:
            KillTimer(TimerConnect);
            if (m_szConnecting[0])
            {
                /* No answer from the service: the user still gets one reason in the row */
                m_Failures.Record(m_szConnecting, ERROR_TIMEOUT, true);
                m_szConnecting[0] = UNICODE_NULL;
                Layout();
                InvalidateRect(NULL, FALSE);
            }
            return 0;
        case TimerTheme:
            KillTimer(TimerTheme);
            StartMenu2_GetFlyoutPalette(&m_Pal);
            RefreshFlyoutMaterial(m_hWnd, m_Pal.PanelBg);
            Layout();
            Resize();
            return 0;
    }
    HandleFlyoutAnimation(m_hWnd, wParam);
    return 0;
}

LRESULT
Panel::OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    SetTimer(TimerTheme, 150, NULL);
    return 0;
}

LRESULT
Panel::OnVolumeChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    int iSlider = FindItem(ItemKind::VolumeSlider);

    if (m_iDrag >= 0 && m_iDrag == iSlider)
        return 0;
    m_nVolume = (int)InterlockedCompareExchange(&g_TfyAudioPercent, 0, 0);
    m_bMute = InterlockedCompareExchange(&g_TfyAudioMute, 0, 0) != 0;
    InvalidateRect(NULL, FALSE);
    if (iSlider >= 0)
        NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, iSlider + 1);
    return 0;
}

LRESULT
Panel::OnBrightnessChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    int iSlider = FindItem(ItemKind::BrightnessSlider);

    if (iSlider < 0 || m_iDrag == iSlider)
        return 0;
    m_nBrightness = (int)InterlockedCompareExchange(&g_TfyBrightness, 0, 0);
    InvalidateRect(NULL, FALSE);
    NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, iSlider + 1);
    return 0;
}

LRESULT
Panel::OnDevicesChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    Refresh(FALSE);
    Resize();
    return 0;
}

LRESULT
Panel::OnPowerBroadcast(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (wParam == PBT_APMPOWERSTATUSCHANGE)
    {
        Refresh(FALSE);
        Resize();
    }
    return TRUE;
}

LRESULT
Panel::OnGetObject(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if ((LONG)lParam != OBJID_CLIENT)
    {
        bHandled = FALSE;
        return 0;
    }
    return AccessibleObject(this, wParam, lParam);
}

LRESULT
Panel::OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    KillTimer(TFY_TIMER_ANIM);
    KillTimer(TimerLoad);
    KillTimer(TimerRefresh);
    KillTimer(TimerTheme);
    KillTimer(TimerRescan);
    KillTimer(TimerConnect);
    m_Wlan.Unload();
    HidePassword();
    if (m_hbrEdit)
        DeleteObject(m_hbrEdit);
    m_hbrEdit = NULL;
    TrayMediaCard_Close();
    if (m_hFont)
        DeleteObject(m_hFont);
    if (m_hFontLabel)
        DeleteObject(m_hFontLabel);
    m_hFont = m_hFontLabel = NULL;
    m_pVolume.Release();
    m_pDevice.Release();
    m_pEnum.Release();
    if (m_bFrameStarted)
    {
        ShellFrame::Shutdown();
        m_bFrameStarted = FALSE;
    }
    if (::IsWindow(m_hwndOwner))
        ::InvalidateRect(m_hwndOwner, NULL, FALSE);
    return 0;
}

VOID
Panel::ItemName(UINT i, LPWSTR pszName, int cchName) const
{
    const Item &item = m_Items[i];
    WCHAR szFormat[64];
    UINT nPercent;

    pszName[0] = UNICODE_NULL;
    switch (item.Kind)
    {
        case ItemKind::TileToggle:
            if (m_Tiles[item.Index].Kind == TileKind::Bluetooth)
                String(IDS_QS_BLUETOOTH, pszName, cchName);
            else if (m_Tiles[item.Index].Kind == TileKind::Airplane)
                String(IDS_QS_AIRPLANE, pszName, cchName);
            else if (m_Tiles[item.Index].Kind == TileKind::EnergySaver)
                String(IDS_QS_ENERGYSAVER, pszName, cchName);
            else if (m_Tiles[item.Index].Kind == TileKind::Accessibility)
                String(IDS_QS_ACCESSIBILITY, pszName, cchName);
            else
                String(m_Net.bHasWlan ? IDS_QS_WIFI : IDS_QS_ETHERNET, pszName, cchName);
            break;
        case ItemKind::TileMore:
            String(m_Tiles[item.Index].Kind == TileKind::Bluetooth ? IDS_QS_MORE_BLUETOOTH : IDS_QS_MORE_WIFI,
                   pszName, cchName);
            break;
        case ItemKind::PageDots: String(IDS_QS_NEXTPAGE, pszName, cchName); break;
        case ItemKind::BrightnessSlider: String(IDS_QS_BRIGHTNESS, pszName, cchName); break;
        case ItemKind::VolumeMute: String(IDS_QS_MUTE, pszName, cchName); break;
        case ItemKind::VolumeSlider: String(IDS_QS_VOLUME, pszName, cchName); break;
        case ItemKind::VolumeOutput: String(IDS_QS_OUTPUT, pszName, cchName); break;
        case ItemKind::Settings: String(IDS_QS_SETTINGS, pszName, cchName); break;
        case ItemKind::EditButton: String(IDS_QS_EDIT, pszName, cchName); break;
        case ItemKind::DoneButton: String(IDS_QS_DONE, pszName, cchName); break;
        case ItemKind::AddButton: String(IDS_QS_ADD, pszName, cchName); break;
        case ItemKind::AddTileRow:
            String(KindLabelId((TileKind)item.Index), pszName, cchName);
            break;
        case ItemKind::Back: String(IDS_QS_BACK, pszName, cchName); break;
        case ItemKind::OutputDevice: StringCchCopyW(pszName, cchName, m_Devices[item.Index].szName); break;
        case ItemKind::WifiRadio: String(IDS_QS_WIFI, pszName, cchName); break;
        case ItemKind::WifiNetwork: StringCchCopyW(pszName, cchName, m_Networks[item.Index].szName); break;
        case ItemKind::WifiAuto: String(IDS_QS_AUTO, pszName, cchName); break;
        case ItemKind::WifiAction:
            String(m_bPassMode ? IDS_QS_NEXT : m_Networks[item.Index].bConnected ||
                   !wcscmp(m_szConnecting, m_Networks[item.Index].szName) ? IDS_QS_DISCONNECT : IDS_QS_CONNECT,
                   pszName, cchName);
            break;
        case ItemKind::WifiCancel: String(IDS_QS_CANCEL, pszName, cchName); break;
        case ItemKind::WifiMore: String(IDS_QS_MORE_WIFI_SETTINGS, pszName, cchName); break;
        case ItemKind::Battery:
            nPercent = m_sps.BatteryLifePercent <= 100 ? m_sps.BatteryLifePercent : 0;
            String(m_sps.ACLineStatus == 1 ? IDS_QS_BATTERY_CHARGING : IDS_QS_BATTERY, szFormat, _countof(szFormat));
            StringCchPrintfW(pszName, cchName, szFormat, nPercent);
            break;
    }
}

BOOL
Panel::ItemValue(UINT i, LPWSTR pszValue, int cchValue) const
{
    const Item &item = m_Items[i];

    switch (item.Kind)
    {
        case ItemKind::TileToggle:
            return SUCCEEDED(StringCchCopyW(pszValue, cchValue, m_Tiles[item.Index].szLabel));
        case ItemKind::BrightnessSlider:
            return SUCCEEDED(StringCchPrintfW(pszValue, cchValue, L"%d", max(m_nBrightness, 0)));
        case ItemKind::VolumeSlider:
            return SUCCEEDED(StringCchPrintfW(pszValue, cchValue, L"%d", m_nVolume));
        case ItemKind::WifiNetwork:
            NetworkStatus((UINT)item.Index, pszValue, cchValue);
            return pszValue[0] != UNICODE_NULL;
        default:
            return FALSE;
    }
}

DWORD
Panel::ItemRole(UINT i) const
{
    switch (m_Items[i].Kind)
    {
        case ItemKind::TileToggle:
            return m_Tiles[m_Items[i].Index].bSplit ? ROLE_SYSTEM_CHECKBUTTON : ROLE_SYSTEM_PUSHBUTTON;
        case ItemKind::VolumeMute:
            return ROLE_SYSTEM_CHECKBUTTON;
        case ItemKind::BrightnessSlider:
        case ItemKind::VolumeSlider:
            return ROLE_SYSTEM_SLIDER;
        case ItemKind::OutputDevice:
            return ROLE_SYSTEM_RADIOBUTTON;
        case ItemKind::WifiRadio:
        case ItemKind::WifiAuto:
            return ROLE_SYSTEM_CHECKBUTTON;
        case ItemKind::WifiNetwork:
            return ROLE_SYSTEM_LISTITEM;
        case ItemKind::WifiMore:
            return ROLE_SYSTEM_LINK;
        default:
            return ROLE_SYSTEM_PUSHBUTTON;
    }
}

DWORD
Panel::ItemState(UINT i) const
{
    const Item &item = m_Items[i];
    DWORD dwState = STATE_SYSTEM_FOCUSABLE;

    if ((int)i == m_iFocus && ::GetForegroundWindow() == m_hWnd)
        dwState |= STATE_SYSTEM_FOCUSED;
    if ((int)i == m_iHot)
        dwState |= STATE_SYSTEM_HOTTRACKED;
    if (item.Kind == ItemKind::TileToggle &&
        (m_Tiles[item.Index].bSplit || m_Tiles[item.Index].Kind == TileKind::Airplane ||
         m_Tiles[item.Index].Kind == TileKind::EnergySaver) &&
        m_Tiles[item.Index].bOn)
        dwState |= STATE_SYSTEM_CHECKED;
    if (item.Kind == ItemKind::TileToggle && !m_Tiles[item.Index].bEnabled)
        dwState |= STATE_SYSTEM_UNAVAILABLE;
    if (item.Kind == ItemKind::VolumeMute && m_bMute)
        dwState |= STATE_SYSTEM_CHECKED;
    if (item.Kind == ItemKind::OutputDevice && m_Devices[item.Index].bDefault)
        dwState |= STATE_SYSTEM_CHECKED;
    if ((item.Kind == ItemKind::WifiRadio && m_Net.bWifiOn) || (item.Kind == ItemKind::WifiAuto && m_bAutoConnect))
        dwState |= STATE_SYSTEM_CHECKED;
    if (item.Kind == ItemKind::WifiNetwork)
    {
        dwState |= STATE_SYSTEM_SELECTABLE;
        if (item.Index == SelectedNetwork())
            dwState |= STATE_SYSTEM_SELECTED | STATE_SYSTEM_EXPANDED;
        else
            dwState |= STATE_SYSTEM_COLLAPSED;
    }
    return dwState;
}

VOID
Panel::ItemDefaultAction(UINT i)
{
    m_iFocus = (int)i;
    Activate((int)i);
}

BOOL
Panel::ItemSetValue(UINT i, int nValue)
{
    if (m_Items[i].Kind == ItemKind::VolumeSlider)
        SetVolume(nValue);
    else if (m_Items[i].Kind == ItemKind::BrightnessSlider)
        SetBrightness(nValue);
    else
        return FALSE;
    NotifyWinEvent(EVENT_OBJECT_VALUECHANGE, m_hWnd, OBJID_CLIENT, (LONG)i + 1);
    return TRUE;
}

VOID
Panel::ItemScreenRect(UINT i, RECT *prc) const
{
    *prc = m_Items[i].rc;
    ::MapWindowPoints(m_hWnd, NULL, (POINT *)prc, 2);
}

int
Panel::ItemFromScreen(POINT pt) const
{
    ::ScreenToClient(m_hWnd, &pt);
    return HitTest(pt);
}

}

using namespace QuickSettings;

BOOL
TrayQuickSettings_IsOpen(VOID)
{
    return g_pPanel && g_pPanel->IsWindow() && g_pPanel->IsWindowVisible() && !g_pPanel->IsClosing();
}

/* A press on the owner button is a close-press when the panel is open, closing,
   or was dismissed so recently that this press is what dismissed it. */
BOOL
TrayQuickSettings_PressCloses(VOID)
{
    if (g_pPanel && g_pPanel->IsWindow() &&
        (g_pPanel->IsWindowVisible() || g_pPanel->IsClosing()))
        return TRUE;
    return GetTickCount64() - g_DismissTick < TFY_REOPEN_GUARD_MS;
}

VOID
TrayQuickSettings_Close(VOID)
{
    if (g_pPanel && g_pPanel->IsWindow() &&
        g_pPanel->IsWindowVisible() && !g_pPanel->IsClosing())
        g_pPanel->FadeOut();
}

/* The tray notify icons toggle the panel on release; remember on the forwarded
   press whether this click is the one that dismisses the open panel. */
VOID
TrayQuickSettings_NoteIconPress(VOID)
{
    g_QsIconPressTick = TrayQuickSettings_PressCloses() ? GetTickCount64() : 0;
}

/* Consume the remembered press: TRUE when the matching release must not reopen.
   Only a lost release can outlive the next press, so the window is generous. */
BOOL
TrayQuickSettings_IconPressDismisses(VOID)
{
    ULONGLONG tick = g_QsIconPressTick;
    g_QsIconPressTick = 0;
    return tick && GetTickCount64() - tick < TFY_ICONPRESS_VALID_MS;
}

VOID
TrayQuickSettings_Toggle(IN HWND hwndOwner, IN const RECT *prcAnchor)
{
    Panel *pPanel;

    if (GetTickCount64() - g_DismissTick < TFY_REOPEN_GUARD_MS)
        return;
    if (g_pPanel && g_pPanel->IsWindow())
    {
        if (g_pPanel->IsWindowVisible() && !g_pPanel->IsClosing())
        {
            g_pPanel->FadeOut();
            return;
        }
        if (g_pPanel->IsClosing())
            return;
        ::DestroyWindow(g_pPanel->m_hWnd);
        g_pPanel = nullptr;
    }
    pPanel = new Panel();
    if (!pPanel)
        return;
    if (!pPanel->Create(hwndOwner, CWindow::rcDefault, NULL))
    {
        delete pPanel;
        return;
    }
    g_pPanel = pPanel;
    pPanel->Open(hwndOwner, prcAnchor);
}

VOID
TrayQuickSettings_Destroy(VOID)
{
    if (g_pPanel && g_pPanel->IsWindow())
        ::DestroyWindow(g_pPanel->m_hWnd);
    g_pPanel = nullptr;
}
