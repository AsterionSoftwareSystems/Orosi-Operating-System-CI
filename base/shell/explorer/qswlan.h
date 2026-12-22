/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Wi-Fi client shared by the network flyout and the quick settings Wi-Fi page
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

/* Needs <wlanapi.h> */

#define TFY_WM_WLANNOTIFY (WM_APP + 41)
#define TFY_WM_NETREFRESH (WM_APP + 42)
#define TFY_WM_WLANEVENT  (WM_APP + 47)

struct TFYNETROW
{
    WCHAR szName[128];
    WCHAR szStatus[96];
    WCHAR szProfile[128];
    GUID ifGuid;
    int nType;
    int nSignal;
    BOOL bConnected;
    BOOL bHasProfile;
    BOOL bSecure;
    BOOL bConnectable;
    DOT11_AUTH_ALGORITHM auth;
    DOT11_CIPHER_ALGORITHM cipher;
    RECT rc;
    RECT rcButton;
    RECT rcButton2;
    RECT rcCheck;
    RECT rcEdit;
    RECT rcReveal;
    RECT rcInfo;
};

/* Posted with TFY_WM_WLANEVENT; the receiver frees it with delete */
struct TFYWLANEVENT
{
    DWORD Source;
    DWORD Code;
    DWORD Reason;
    WCHAR szSsid[DOT11_SSID_MAX_LENGTH + 1];
};

/* trayflyouts.cpp: refresh the shared network cache on a worker; hWnd gets TFY_WM_NETREFRESH (wParam = bScan) */
BOOL TfyQsQueueWlanRefresh(HWND hWnd, BOOL bScan);
/* The Wi-Fi networks of the last refresh, best first */
UINT TfyQsCopyWlanRows(TFYNETROW *pRows, UINT cMax, BOOL *pbWifiOn, BOOL *pbValid);

LPCWSTR TfyWlanAuthName(const TFYNETROW &row);
LPCWSTR TfyWlanCipherName(const TFYNETROW &row);
BOOL TfyWlanNeedsKey(const TFYNETROW &row);
BOOL TfyWlanIsEnterprise(const TFYNETROW &row);

/* Connect results besides Win32 errors from WlanConnect */
#define TFY_WLAN_ENTERPRISE  0xE0570001
#define TFY_WLAN_NEEDS_KEY   0xE0570002
#define TFY_WLAN_PROFILE     0xE0570003

class CTfyWlanClient
{
public:
    CTfyWlanClient();
    ~CTfyWlanClient();

    /* bEvents: post TFY_WM_WLANEVENT with the SSID and reason; otherwise TFY_WM_WLANNOTIFY (code, source) */
    BOOL Load(HWND hwndNotify, BOOL bEvents);
    VOID Unload();
    BOOL SetRadio(BOOL bOn);
    BOOL SaveProfile(TFYNETROW &row, LPCWSTR pszKey, BOOL bAutoConnect);
    DWORD Connect(TFYNETROW &row, LPCWSTR pszKey, BOOL bAutoConnect);
    DWORD Disconnect(const GUID &ifGuid);

private:
    struct Api;
    Api *m_pApi;
    HANDLE m_hWlan;
    HWND m_hwndNotify;
    BOOL m_bEvents;

    static VOID WINAPI Callback(PWLAN_NOTIFICATION_DATA pData, PVOID pContext);
};
