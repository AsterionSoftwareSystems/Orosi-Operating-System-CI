/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Flyout layer shared by the tray flyouts and the quick settings panel
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <reactos/dwmframe.h>
#include <cfgmgr32.h>

struct IMMDevice;
struct IMMDeviceEnumerator;

enum
{
    TFY_TIMER_ANIM = 1,
    TFY_TIMER_TICK = 2,
    TFY_TIMER_ALIVE = 3,
    TFY_TIMER_HOVER = 4
};

enum TFYANIM { TFY_NONE, TFY_OPEN, TFY_CLOSE };

enum
{
    TFY_ANIM_INTERVAL = 15,
    TFY_ANIM_OPEN_MS = 120,
    TFY_ANIM_CLOSE_MS = 90,
    TFY_ANIM_INITIAL_ALPHA = 48,
    TFY_ANIM_OFFSET = 8,
    TFY_REOPEN_GUARD_MS = TFY_ANIM_CLOSE_MS + 20,
    TFY_ANIM_MORPH_MS = 175,
    TFY_MORPH_HANDOFF_MS = 400,
    TFY_FLYOUT_RADIUS = 8
};

#define TFY_WM_VOLUMECHANGED     (WM_APP + 43)
#define TFY_WM_BRIGHTNESSCHANGED (WM_APP + 44)
#define TFY_WM_DEVICESCHANGED    (WM_APP + 45)

/* Window class every quick settings panel uses; the volume and brightness watchers post to it by name */
#define TFY_QUICKSETTINGS_CLASS L"TrayQuickSettingsFlyout"

typedef CWinTraits<WS_POPUP | WS_CLIPCHILDREN,
                   WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED> CTrayFlyoutTraits;

extern RECT g_rcTfyMorphFrom;
extern ULONGLONG g_TfyMorphTick;

int TfyFlyoutRadius(VOID);
VOID TfyRequestTransition(HWND hWnd, const RECT *prcFrom, BYTE FromAlpha, BYTE ToAlpha, UINT Ms);

class CTrayFlyoutAnimation
{
public:
    int m_AnimPhase;
    ULONGLONG m_AnimT0;
    POINT m_ptFinal;
    BYTE m_AnimAlpha;
    BYTE m_AnimStartAlpha;
    BOOL m_bSlideFromRight;
    HTHEME m_hFlyoutTheme;
    HTHEME m_hFlyoutButtonTheme;

    CTrayFlyoutAnimation() : m_AnimPhase(TFY_NONE), m_AnimT0(0),
                             m_AnimAlpha(255), m_AnimStartAlpha(255), m_bSlideFromRight(FALSE),
                             m_hFlyoutTheme(NULL), m_hFlyoutButtonTheme(NULL)
    {
        ZeroMemory(&m_ptFinal, sizeof(m_ptFinal));
    }

    ~CTrayFlyoutAnimation()
    {
        if (m_hFlyoutTheme)
            CloseThemeData(m_hFlyoutTheme);
        if (m_hFlyoutButtonTheme)
            CloseThemeData(m_hFlyoutButtonTheme);
    }

    VOID RefreshFlyoutMaterial(HWND hWnd, COLORREF crBackground)
    {
        LPCWSTR pszClass = ((GetRValue(crBackground) * 299 +
                             GetGValue(crBackground) * 587 +
                             GetBValue(crBackground) * 114) / 1000 < 128)
                                ? L"FlyoutDark" : L"FlyoutLight";

        if (m_hFlyoutTheme)
        {
            CloseThemeData(m_hFlyoutTheme);
            m_hFlyoutTheme = NULL;
        }
        if (m_hFlyoutButtonTheme)
        {
            CloseThemeData(m_hFlyoutButtonTheme);
            m_hFlyoutButtonTheme = NULL;
        }
        SetWindowTheme(hWnd, pszClass, NULL);
        m_hFlyoutTheme = OpenThemeData(hWnd, pszClass);
        m_hFlyoutButtonTheme = OpenThemeData(hWnd, L"Button");
    }

    VOID BeginFlyoutOpen(HWND hWnd, int x, int y, int cx, int cy,
                         COLORREF crBackground, BOOL bActivate = TRUE)
    {
        int nOffset = ShellScaleForDpi(TFY_ANIM_OFFSET);
        RECT rcFrom;

        RefreshFlyoutMaterial(hWnd, crBackground);
        m_ptFinal.x = x;
        m_ptFinal.y = y;
        m_AnimPhase = TFY_NONE;
        m_AnimT0 = GetTickCount64();
        m_AnimAlpha = 255;
        m_AnimStartAlpha = 255;
        SetLayeredWindowAttributes(hWnd, 0, 255, LWA_ALPHA);
        SetPropW(hWnd, DWM_PROP_CORNER_RADIUS,
                 (HANDLE)(ULONG_PTR)TfyFlyoutRadius());
        if (g_TfyMorphTick && m_AnimT0 - g_TfyMorphTick < TFY_MORPH_HANDOFF_MS)
        {
            rcFrom = g_rcTfyMorphFrom;
            TfyRequestTransition(hWnd, &rcFrom, 255, 255, TFY_ANIM_MORPH_MS);
        }
        else
        {
            if (m_bSlideFromRight)
                SetRect(&rcFrom, x + nOffset * 4, y, x + nOffset * 4 + cx, y + cy);
            else
                SetRect(&rcFrom, x, y + nOffset, x + cx, y + nOffset + cy);
            TfyRequestTransition(hWnd, &rcFrom, TFY_ANIM_INITIAL_ALPHA, 255, TFY_ANIM_OPEN_MS);
        }
        g_TfyMorphTick = 0;
        SetWindowPos(hWnd, HWND_TOPMOST, x, y, cx, cy,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (bActivate)
            SetForegroundWindow(hWnd);
        InvalidateRect(hWnd, NULL, FALSE);
        UpdateWindow(hWnd);
    }

    BOOL HandleFlyoutAnimation(HWND hWnd, WPARAM wParam)
    {
        if (wParam != TFY_TIMER_ANIM)
            return FALSE;

        KillTimer(hWnd, TFY_TIMER_ANIM);
        if (m_AnimPhase == TFY_CLOSE)
            DestroyWindow(hWnd);
        return TRUE;
    }

    BOOL BeginFlyoutClose(HWND hWnd)
    {
        if (m_AnimPhase == TFY_CLOSE)
            return FALSE;
        m_AnimPhase = TFY_CLOSE;
        m_AnimT0 = GetTickCount64();
        m_AnimStartAlpha = m_AnimAlpha;
        m_AnimAlpha = 0;
        TfyRequestTransition(hWnd, NULL, 255, 0, TFY_ANIM_CLOSE_MS);
        RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
        SetTimer(hWnd, TFY_TIMER_ANIM, TFY_ANIM_CLOSE_MS + TFY_ANIM_INTERVAL, NULL);
        return TRUE;
    }

    VOID HandOffFlyout(HWND hWnd)
    {
        if (::GetWindowRect(hWnd, &g_rcTfyMorphFrom))
            g_TfyMorphTick = GetTickCount64();
    }
};

/* Drawing */
COLORREF TfyMix(COLORREF a, COLORREF b, int t);
VOID TfyDrawFlyoutFrame(HDC hdc, const RECT *prc, const SM2_FLYOUT_PALETTE *pPal);
HFONT TfyCreateFont(int nHeight, int nWeight);
VOID TfyDrawFluent(HDC hdc, const RECT *prc, UINT nId);
VOID TfyW11Position(HWND hwndOwner, const RECT *prcAnchor, SIZE size, BOOL bCenter, POINT *ppt);

/* Audio: g_TfyAudio* is kept current by the endpoint volume watcher */
struct TFYAUDIODEV
{
    WCHAR szId[256];
    WCHAR szName[128];
    BOOL bDefault;
};

extern volatile LONG g_TfyAudioPercent;
extern volatile LONG g_TfyAudioMute;
VOID TfyEnumRenderDevices(IMMDeviceEnumerator *pEnum, CAtlArray<TFYAUDIODEV> &Devices);
BOOL TfySetDefaultRenderDevice(LPCWSTR pszId);
BOOL TfyRequestMaster(IMMDevice *pDevice, int nPercent, int nMute);

/* Brightness: g_TfyBrightness is kept current by the brightness watcher */
extern volatile LONG g_TfyBrightness;
BOOL TfyBrightnessQuery(int *pnPercent);
BOOL TfyBrightnessSet(int nPercent);

/* Network */
struct TFYQSNET
{
    BOOL bHasWlan;
    BOOL bWifiOn;
    BOOL bWifiConnected;
    BOOL bWiredActive;
    WCHAR szWifi[128];
    WCHAR szWired[128];
};

VOID TfyQsNetSummary(TFYQSNET *pNet, BOOL bQueryNow);
VOID TfyQsWlanSetRadio(BOOL bOn);
VOID TfyNetworkToggle(HWND hwndOwner, const RECT *prcAnchor, BOOL bWiredSettings);

/* Device radios switched by enabling or disabling their PnP device */
struct TFYDEVICES
{
    WCHAR szInstance[8][MAX_DEVICE_ID_LEN];
    BOOL bDisabled[8];
    UINT cDevices;
};

VOID TfyQueryWiredAdapters(TFYDEVICES *pDevices);
VOID TfyQueryBluetoothRadios(TFYDEVICES *pDevices);
BOOL TfyDevicesOn(const TFYDEVICES *pDevices);
BOOL TfyToggleDevices(HWND hWnd, TFYDEVICES *pDevices, BOOL bEnable);

/* Shell */
VOID TfyQsOpenSettings(LPCWSTR pszUri);
/* Active power scheme: the GUID lasts until the next call, NULL on failure */
const GUID *TfyQsActiveScheme(VOID);
BOOL TfyQsSetActiveScheme(const GUID *pScheme);
/* Quick settings panel: press/release split so a press that dismisses the panel
   is not turned into a reopen by the matching release */
BOOL TrayQuickSettings_PressCloses(VOID);
VOID TrayQuickSettings_Close(VOID);
/* Edit subclass that forwards Enter and Esc to the parent as WM_KEYDOWN */
LRESULT CALLBACK TfyFlyoutEditSubclassProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData);
VOID TrayMediaCard_Open(HWND hwndOwner, const RECT *prcQuickSettings);
VOID TrayMediaCard_Close(VOID);
