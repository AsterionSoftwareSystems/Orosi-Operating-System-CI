/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Quick settings panel (network, Bluetooth, brightness, volume, battery, settings)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include "precomp.h"
#include "tfyshared.h"
#include <shellframe.h>

struct IAudioEndpointVolume;

namespace QuickSettings
{

enum class Page { Main, Audio };

enum class TileKind { Network, Bluetooth };

/* One focusable or clickable element of the visible page; the accessibility tree mirrors this list */
enum class ItemKind
{
    TileToggle,
    TileMore,
    PageDots,
    BrightnessSlider,
    VolumeMute,
    VolumeSlider,
    VolumeOutput,
    Battery,
    Settings,
    Back,
    OutputDevice
};

struct Tile
{
    TileKind Kind;
    BOOL bSplit;
    BOOL bOn;
    BOOL bEnabled;
    LPCWSTR pszGlyph;
    WCHAR szLabel[128];
};

struct Item
{
    ItemKind Kind;
    int Index;
    RECT rc;
};

constexpr UINT MaxTiles = 6;
constexpr UINT TilesPerPage = 6;
constexpr UINT MaxItems = 48;
constexpr UINT MaxDevices = 12;

LPCWSTR String(UINT nId, LPWSTR pszBuf, int cchBuf);

class Panel :
    public CWindowImpl<Panel, CWindow, CTrayFlyoutTraits>,
    public CTrayFlyoutAnimation
{
public:
    DECLARE_WND_CLASS_EX(TFY_QUICKSETTINGS_CLASS, CS_DROPSHADOW, COLOR_WINDOW)

    Panel();
    ~Panel();

    VOID Open(HWND hwndOwner, const RECT *prcAnchor);
    VOID FadeOut();
    BOOL IsClosing() const { return m_AnimPhase == TFY_CLOSE; }

    /* Accessibility: the visible items, their names, values and actions */
    UINT ItemCount() const { return m_cItems; }
    const Item &ItemAt(UINT i) const { return m_Items[i]; }
    VOID ItemName(UINT i, LPWSTR pszName, int cchName) const;
    BOOL ItemValue(UINT i, LPWSTR pszValue, int cchValue) const;
    DWORD ItemRole(UINT i) const;
    DWORD ItemState(UINT i) const;
    VOID ItemDefaultAction(UINT i);
    BOOL ItemSetValue(UINT i, int nValue);
    VOID ItemScreenRect(UINT i, RECT *prc) const;
    int ItemFromScreen(POINT pt) const;
    int FocusedItem() const { return m_iFocus; }

    virtual void OnFinalMessage(HWND hWnd) override;

private:
    SM2_FLYOUT_PALETTE m_Pal;
    HWND m_hwndOwner;
    RECT m_rcAnchor;
    SIZE m_size;
    HFONT m_hFont;
    HFONT m_hFontLabel;
    BOOL m_bFrameStarted;
    BOOL m_bLoaded;

    Page m_Page;
    UINT m_iTilePage;
    Tile m_Tiles[MaxTiles];
    UINT m_cTiles;
    Item m_Items[MaxItems];
    UINT m_cItems;
    RECT m_rcDivider;
    RECT m_rcFooter;
    RECT m_rcBrightIcon;
    RECT m_rcTitle;

    TFYQSNET m_Net;
    TFYDEVICES m_Radios;

    CComPtr<IMMDeviceEnumerator> m_pEnum;
    CComPtr<IMMDevice> m_pDevice;
    CComPtr<IAudioEndpointVolume> m_pVolume;
    int m_nVolume;
    BOOL m_bMute;
    BOOL m_bHasVolume;
    TFYAUDIODEV m_Devices[MaxDevices];
    UINT m_cDevices;

    int m_nBrightness;
    SYSTEM_POWER_STATUS m_sps;
    BOOL m_bBattery;

    int m_iHot;
    int m_iPressed;
    int m_iFocus;
    BOOL m_bFocusVisible;
    int m_iDrag;
    BOOL m_bTracking;

    int Sc(int v) const { return ShellScaleForDpi(v); }
    VOID LoadAudio();
    VOID LoadDevices();
    VOID Refresh(BOOL bQueryNetwork);
    VOID BuildTiles();
    VOID Layout();
    VOID LayoutMain();
    VOID LayoutAudio();
    VOID AddItem(ItemKind Kind, int Index, int left, int top, int right, int bottom);
    int FindItem(ItemKind Kind, int Index = 0) const;
    int HitTest(POINT pt) const;
    VOID Resize();
    VOID ShowPage(Page NewPage);
    VOID Activate(int iItem);
    VOID ToggleTile(UINT iTile);
    VOID MoreTile(UINT iTile);
    VOID SetVolume(int nPercent);
    VOID ToggleMute();
    VOID SetBrightness(int nPercent);
    int SliderPercent(int iItem, int x) const;
    VOID NudgeSlider(int iItem, int nDelta);
    VOID MoveFocus(int nStep);
    VOID NotifyFocus();

    VOID PaintMain(ShellFrame::Canvas &canvas);
    VOID PaintAudio(ShellFrame::Canvas &canvas);
    VOID PaintTile(ShellFrame::Canvas &canvas, UINT iTile, const RECT &rcTile, const RECT &rcMore);
    VOID PaintSlider(ShellFrame::Canvas &canvas, const RECT &rc, int nPercent, BOOL bHot);
    VOID PaintHover(ShellFrame::Canvas &canvas, int iItem, float radius);
    VOID PaintFocus(ShellFrame::Canvas &canvas);
    VOID Glyph(ShellFrame::Canvas &canvas, const RECT &rc, int size, LPCWSTR pszGlyph, COLORREF cr);

    LRESULT OnPaint(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnMouseMove(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnMouseLeave(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnLButtonDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnLButtonUp(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnMouseWheel(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnKeyDown(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnGetDlgCode(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnActivate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnTimer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnVolumeChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnBrightnessChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDevicesChanged(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnPowerBroadcast(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnGetObject(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);

    BEGIN_MSG_MAP(Panel)
        MESSAGE_HANDLER(TFY_WM_VOLUMECHANGED, OnVolumeChanged)
        MESSAGE_HANDLER(TFY_WM_BRIGHTNESSCHANGED, OnBrightnessChanged)
        MESSAGE_HANDLER(TFY_WM_DEVICESCHANGED, OnDevicesChanged)
        MESSAGE_HANDLER(WM_PAINT, OnPaint)
        MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMouseMove)
        MESSAGE_HANDLER(WM_MOUSELEAVE, OnMouseLeave)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnLButtonDown)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnLButtonUp)
        MESSAGE_HANDLER(WM_MOUSEWHEEL, OnMouseWheel)
        MESSAGE_HANDLER(WM_KEYDOWN, OnKeyDown)
        MESSAGE_HANDLER(WM_GETDLGCODE, OnGetDlgCode)
        MESSAGE_HANDLER(WM_ACTIVATE, OnActivate)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
        MESSAGE_HANDLER(WM_POWERBROADCAST, OnPowerBroadcast)
        MESSAGE_HANDLER(WM_GETOBJECT, OnGetObject)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
    END_MSG_MAP()
};

/* The open panel that owns hwnd, or NULL once it is gone */
Panel *FromWindow(HWND hwnd);

/* qsaccess.cpp */
LRESULT AccessibleObject(Panel *pPanel, WPARAM wParam, LPARAM lParam);

}
