/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Quick settings panel (network, Bluetooth, brightness, volume, battery, settings)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <limits.h>
#include <windowsx.h>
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

constexpr UINT_PTR TimerLoad = 0x61;
constexpr UINT_PTR TimerRefresh = 0x62;
constexpr UINT_PTR TimerTheme = 0x63;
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

Panel *
FromWindow(HWND hwnd)
{
    return (g_pPanel && hwnd && g_pPanel->m_hWnd == hwnd) ? g_pPanel : nullptr;
}

Panel::Panel() :
    m_hwndOwner(NULL), m_hFont(NULL), m_hFontLabel(NULL), m_bFrameStarted(FALSE), m_bLoaded(FALSE),
    m_Page(Page::Main), m_iTilePage(0), m_cTiles(0), m_cItems(0),
    m_nVolume(0), m_bMute(FALSE), m_bHasVolume(FALSE), m_cDevices(0),
    m_nBrightness(-1), m_bBattery(FALSE),
    m_iHot(-1), m_iPressed(-1), m_iFocus(0), m_bFocusVisible(FALSE), m_iDrag(-1), m_bTracking(FALSE)
{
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

VOID
Panel::BuildTiles()
{
    WCHAR szBuf[64];
    Tile *pTile;

    m_cTiles = 0;
    ZeroMemory(m_Tiles, sizeof(m_Tiles));
    if (m_Net.bHasWlan || m_Net.bWiredActive)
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
    if (m_Radios.cDevices)
    {
        pTile = &m_Tiles[m_cTiles++];
        pTile->Kind = TileKind::Bluetooth;
        pTile->bSplit = TRUE;
        pTile->bEnabled = TRUE;
        pTile->bOn = TfyDevicesOn(&m_Radios);
        pTile->pszGlyph = L"bluetooth_20_regular";
        String(IDS_QS_BLUETOOTH, pTile->szLabel, _countof(pTile->szLabel));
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

    y = cy + Sc(FooterGap);
    SetRect(&m_rcFooter, 0, y, m_size.cx, y + Sc(FooterH));
    if (m_bBattery)
        AddItem(ItemKind::Battery, 0, Sc(14), y + Sc(8), Sc(104), y + Sc(FooterH - 8));
    AddItem(ItemKind::Settings, 0, m_size.cx - Sc(59), y + Sc(8), m_size.cx - Sc(27), y + Sc(FooterH - 8));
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
    else
    {
        m_iFocus = max(0, FindItem(ItemKind::VolumeOutput));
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

    /* FIXME: the network list and the Bluetooth devices open as their own flyouts until their pages move into the panel */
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
        case ItemKind::Battery:
            TfyQsOpenSettings(L"ms-settings:powersleep");
            FadeOut();
            break;
        case ItemKind::Settings:
            TfyQsOpenSettings(L"ms-settings:");
            FadeOut();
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
    Glyph(canvas, rcGlyph, Sc(16), tile.pszGlyph, crInk);

    SetRect(&rcLabel, rcTile.left - Sc(6), rcTile.bottom + Sc(8), rcTile.right + Sc(6),
            rcTile.bottom + Sc(8) + Sc(TileLabelH));
    canvas.Text(tile.szLabel, rcLabel, m_hFontLabel, tile.bEnabled ? m_Pal.PanelText : m_Pal.DimText,
                DT_CENTER | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);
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
        Activate(iPressed);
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

    switch (wParam)
    {
        case VK_ESCAPE:
            if (m_Page != Page::Main)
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
            else
            {
                MoveFocus(wParam == VK_RIGHT ? 1 : -1);
            }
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
            Refresh(TRUE);
            Resize();
            SetTimer(TimerRefresh, RefreshMs, NULL);
            return 0;
        case TimerRefresh:
            if (m_iDrag < 0)
            {
                SIZE old = m_size;

                Refresh(TRUE);
                if (old.cx != m_size.cx || old.cy != m_size.cy)
                    Resize();
                else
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
        case ItemKind::Back: String(IDS_QS_BACK, pszName, cchName); break;
        case ItemKind::OutputDevice: StringCchCopyW(pszName, cchName, m_Devices[item.Index].szName); break;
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
    if (item.Kind == ItemKind::TileToggle && m_Tiles[item.Index].bSplit && m_Tiles[item.Index].bOn)
        dwState |= STATE_SYSTEM_CHECKED;
    if (item.Kind == ItemKind::TileToggle && !m_Tiles[item.Index].bEnabled)
        dwState |= STATE_SYSTEM_UNAVAILABLE;
    if (item.Kind == ItemKind::VolumeMute && m_bMute)
        dwState |= STATE_SYSTEM_CHECKED;
    if (item.Kind == ItemKind::OutputDevice && m_Devices[item.Index].bDefault)
        dwState |= STATE_SYSTEM_CHECKED;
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
