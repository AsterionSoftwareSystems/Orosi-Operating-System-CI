/*
 * PROJECT:     Orosi Explorer
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Wi-Fi client shared by the network flyout and the quick settings Wi-Fi page
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"
#include <winsock2.h>
#include <wlanapi.h>
#include "qswlan.h"

struct CTfyWlanClient::Api
{
    HMODULE hModule = NULL;
    decltype(&WlanOpenHandle) Open = nullptr;
    decltype(&WlanCloseHandle) Close = nullptr;
    decltype(&WlanEnumInterfaces) Enum = nullptr;
    decltype(&WlanConnect) Connect = nullptr;
    decltype(&WlanDisconnect) Disconnect = nullptr;
    decltype(&WlanSetProfile) SetProfile = nullptr;
    decltype(&WlanRegisterNotification) Register = nullptr;
    decltype(&WlanSetInterface) Set = nullptr;
    decltype(&WlanFreeMemory) Free = nullptr;

    template <typename T>
    void Get(T &pfn, LPCSTR pszName)
    {
        pfn = reinterpret_cast<T>(GetProcAddress(hModule, pszName));
    }

    BOOL Load()
    {
        if (hModule)
            return Open && Close && Enum && Free;
        hModule = LoadLibraryW(L"wlanapi.dll");
        if (!hModule)
            return FALSE;
        Get(Open, "WlanOpenHandle");
        Get(Close, "WlanCloseHandle");
        Get(Enum, "WlanEnumInterfaces");
        Get(Connect, "WlanConnect");
        Get(Disconnect, "WlanDisconnect");
        Get(SetProfile, "WlanSetProfile");
        Get(Register, "WlanRegisterNotification");
        Get(Set, "WlanSetInterface");
        Get(Free, "WlanFreeMemory");
        return Open && Close && Enum && Free;
    }

    ~Api()
    {
        if (hModule)
            FreeLibrary(hModule);
    }
};

LPCWSTR
TfyWlanAuthName(const TFYNETROW &row)
{
    switch (row.auth)
    {
        case DOT11_AUTH_ALGO_RSNA_PSK: return L"WPA2PSK";
        case DOT11_AUTH_ALGO_WPA_PSK: return L"WPAPSK";
        case DOT11_AUTH_ALGO_WPA3_SAE: return L"WPA3SAE";
        case DOT11_AUTH_ALGO_RSNA: return L"WPA2";
        case DOT11_AUTH_ALGO_WPA: return L"WPA";
        case DOT11_AUTH_ALGO_80211_SHARED_KEY: return L"shared";
        default: return L"open";
    }
}

LPCWSTR
TfyWlanCipherName(const TFYNETROW &row)
{
    switch (row.cipher)
    {
        case DOT11_CIPHER_ALGO_CCMP: return L"AES";
        case DOT11_CIPHER_ALGO_TKIP: return L"TKIP";
        case DOT11_CIPHER_ALGO_WEP:
        case DOT11_CIPHER_ALGO_WEP40:
        case DOT11_CIPHER_ALGO_WEP104: return L"WEP";
        default: return row.bSecure ? L"AES" : L"none";
    }
}

BOOL
TfyWlanNeedsKey(const TFYNETROW &row)
{
    return row.bSecure && !row.bHasProfile;
}

BOOL
TfyWlanIsEnterprise(const TFYNETROW &row)
{
    return row.auth == DOT11_AUTH_ALGO_RSNA || row.auth == DOT11_AUTH_ALGO_WPA;
}

static VOID
XmlEscape(LPCWSTR pszIn, LPWSTR pszOut, SIZE_T cchOut)
{
    SIZE_T o = 0;

    for (; *pszIn && o + 8 < cchOut; pszIn++)
    {
        LPCWSTR pszEntity = NULL;

        switch (*pszIn)
        {
            case L'&': pszEntity = L"&amp;"; break;
            case L'<': pszEntity = L"&lt;"; break;
            case L'>': pszEntity = L"&gt;"; break;
            case L'"': pszEntity = L"&quot;"; break;
            case L'\'': pszEntity = L"&apos;"; break;
        }
        if (pszEntity)
        {
            while (*pszEntity)
                pszOut[o++] = *pszEntity++;
        }
        else
        {
            pszOut[o++] = *pszIn;
        }
    }
    pszOut[o] = UNICODE_NULL;
}

CTfyWlanClient::CTfyWlanClient() : m_pApi(NULL), m_hWlan(NULL), m_hwndNotify(NULL), m_bEvents(FALSE)
{
}

CTfyWlanClient::~CTfyWlanClient()
{
    Unload();
    delete m_pApi;
}

VOID WINAPI
CTfyWlanClient::Callback(PWLAN_NOTIFICATION_DATA pData, PVOID pContext)
{
    const CTfyWlanClient *pThis = static_cast<const CTfyWlanClient *>(pContext);
    TFYWLANEVENT *pEvent;

    if (!pData || !pThis || !pThis->m_hwndNotify)
        return;
    if (pData->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM &&
        pData->NotificationSource != WLAN_NOTIFICATION_SOURCE_MSM)
        return;
    if (!pThis->m_bEvents)
    {
        ::PostMessageW(pThis->m_hwndNotify, TFY_WM_WLANNOTIFY, (WPARAM)pData->NotificationCode,
                       (LPARAM)pData->NotificationSource);
        return;
    }
    pEvent = new TFYWLANEVENT();
    if (!pEvent)
        return;
    pEvent->Source = pData->NotificationSource;
    pEvent->Code = pData->NotificationCode;
    if (pData->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM &&
        (pData->NotificationCode == wlan_notification_acm_connection_complete ||
         pData->NotificationCode == wlan_notification_acm_connection_attempt_fail) &&
        pData->pData && pData->dwDataSize >= sizeof(WLAN_CONNECTION_NOTIFICATION_DATA))
    {
        const WLAN_CONNECTION_NOTIFICATION_DATA *pConnection =
            static_cast<const WLAN_CONNECTION_NOTIFICATION_DATA *>(pData->pData);
        int cch = MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)pConnection->dot11Ssid.ucSSID,
                                      (int)(pConnection->dot11Ssid.uSSIDLength < DOT11_SSID_MAX_LENGTH ? pConnection->dot11Ssid.uSSIDLength : DOT11_SSID_MAX_LENGTH),
                                      pEvent->szSsid, DOT11_SSID_MAX_LENGTH);
        pEvent->szSsid[cch > 0 ? cch : 0] = UNICODE_NULL;
        pEvent->Reason = pConnection->wlanReasonCode;
    }
    if (!::PostMessageW(pThis->m_hwndNotify, TFY_WM_WLANEVENT, 0, (LPARAM)pEvent))
        delete pEvent;
}

BOOL
CTfyWlanClient::Load(HWND hwndNotify, BOOL bEvents)
{
    DWORD dwVersion = 0, dwPrev = 0;

    if (!m_pApi)
        m_pApi = new Api();
    if (!m_pApi || !m_pApi->Load())
        return FALSE;
    if (m_hWlan)
        return TRUE;
    if (m_pApi->Open(2, NULL, &dwVersion, &m_hWlan) != ERROR_SUCCESS)
    {
        m_hWlan = NULL;
        return FALSE;
    }
    m_hwndNotify = hwndNotify;
    m_bEvents = bEvents;
    if (m_pApi->Register && hwndNotify)
    {
        m_pApi->Register(m_hWlan, WLAN_NOTIFICATION_SOURCE_ACM | WLAN_NOTIFICATION_SOURCE_MSM, TRUE,
                         Callback, this, NULL, &dwPrev);
    }
    return TRUE;
}

VOID
CTfyWlanClient::Unload()
{
    DWORD dwPrev = 0;

    if (!m_hWlan)
        return;
    if (m_pApi->Register && m_hwndNotify)
        m_pApi->Register(m_hWlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, NULL, NULL, NULL, &dwPrev);
    m_pApi->Close(m_hWlan, NULL);
    m_hWlan = NULL;
    m_hwndNotify = NULL;
}

BOOL
CTfyWlanClient::SetRadio(BOOL bOn)
{
    PWLAN_INTERFACE_INFO_LIST pInterfaces = NULL;

    if (!m_hWlan || !m_pApi->Set)
        return FALSE;
    if (m_pApi->Enum(m_hWlan, NULL, &pInterfaces) != ERROR_SUCCESS || !pInterfaces)
        return FALSE;
    for (DWORD i = 0; i < pInterfaces->dwNumberOfItems; i++)
    {
        WLAN_PHY_RADIO_STATE rs;

        ZeroMemory(&rs, sizeof(rs));
        rs.dwPhyIndex = 0;
        rs.dot11SoftwareRadioState = bOn ? dot11_radio_state_on : dot11_radio_state_off;
        rs.dot11HardwareRadioState = dot11_radio_state_on;
        m_pApi->Set(m_hWlan, &pInterfaces->InterfaceInfo[i].InterfaceGuid, wlan_intf_opcode_radio_state,
                    sizeof(rs), &rs, NULL);
    }
    m_pApi->Free(pInterfaces);
    return TRUE;
}

BOOL
CTfyWlanClient::SaveProfile(TFYNETROW &row, LPCWSTR pszKey, BOOL bAutoConnect)
{
    WCHAR szSsid[512], szKey[512], szXml[2048];
    DWORD dwReason = 0, dwRet;

    if (!m_hWlan || !m_pApi->SetProfile)
        return FALSE;
    XmlEscape(row.szName, szSsid, _countof(szSsid));
    szKey[0] = UNICODE_NULL;
    if (pszKey && pszKey[0])
        XmlEscape(pszKey, szKey, _countof(szKey));
    if (row.bSecure)
    {
        StringCchPrintfW(szXml, _countof(szXml),
            L"<?xml version=\"1.0\"?>"
            L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
            L"<name>%s</name><SSIDConfig><SSID><name>%s</name></SSID></SSIDConfig>"
            L"<connectionType>ESS</connectionType><connectionMode>%s</connectionMode>"
            L"<MSM><security><authEncryption><authentication>%s</authentication>"
            L"<encryption>%s</encryption><useOneX>false</useOneX></authEncryption>"
            L"<sharedKey><keyType>passPhrase</keyType><protected>false</protected>"
            L"<keyMaterial>%s</keyMaterial></sharedKey></security></MSM></WLANProfile>",
            szSsid, szSsid, bAutoConnect ? L"auto" : L"manual",
            TfyWlanAuthName(row), TfyWlanCipherName(row), szKey);
    }
    else
    {
        StringCchPrintfW(szXml, _countof(szXml),
            L"<?xml version=\"1.0\"?>"
            L"<WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
            L"<name>%s</name><SSIDConfig><SSID><name>%s</name></SSID></SSIDConfig>"
            L"<connectionType>ESS</connectionType><connectionMode>%s</connectionMode>"
            L"<MSM><security><authEncryption><authentication>open</authentication>"
            L"<encryption>none</encryption><useOneX>false</useOneX></authEncryption>"
            L"</security></MSM></WLANProfile>",
            szSsid, szSsid, bAutoConnect ? L"auto" : L"manual");
    }
    dwRet = m_pApi->SetProfile(m_hWlan, &row.ifGuid, 0, szXml, NULL, TRUE, NULL, &dwReason);
    SecureZeroMemory(szXml, sizeof(szXml));
    SecureZeroMemory(szKey, sizeof(szKey));
    if (dwRet != ERROR_SUCCESS)
        return FALSE;
    row.bHasProfile = TRUE;
    StringCchCopyW(row.szProfile, _countof(row.szProfile), row.szName);
    return TRUE;
}

DWORD
CTfyWlanClient::Connect(TFYNETROW &row, LPCWSTR pszKey, BOOL bAutoConnect)
{
    WLAN_CONNECTION_PARAMETERS params;
    DOT11_SSID ssid;

    if (!m_hWlan || !m_pApi->Connect)
        return ERROR_NOT_READY;
    if (TfyWlanIsEnterprise(row) && !row.bHasProfile)
        return TFY_WLAN_ENTERPRISE;
    if (TfyWlanNeedsKey(row) && (!pszKey || !pszKey[0]))
        return TFY_WLAN_NEEDS_KEY;
    ZeroMemory(&params, sizeof(params));
    ZeroMemory(&ssid, sizeof(ssid));
    params.dot11BssType = dot11_BSS_type_infrastructure;
    if (row.bHasProfile || row.bSecure || bAutoConnect)
    {
        if ((!row.bHasProfile || (pszKey && pszKey[0])) && !SaveProfile(row, pszKey, bAutoConnect))
            return TFY_WLAN_PROFILE;
        params.wlanConnectionMode = wlan_connection_mode_profile;
        params.strProfile = row.szProfile;
    }
    else
    {
        int cb = WideCharToMultiByte(CP_UTF8, 0, row.szName, -1, (LPSTR)ssid.ucSSID, DOT11_SSID_MAX_LENGTH, NULL, NULL);
        ssid.uSSIDLength = cb > 0 ? (ULONG)(cb - 1) : 0;
        params.wlanConnectionMode = wlan_connection_mode_discovery_unsecure;
        params.pDot11Ssid = &ssid;
    }
    return m_pApi->Connect(m_hWlan, &row.ifGuid, &params, NULL);
}

DWORD
CTfyWlanClient::Disconnect(const GUID &ifGuid)
{
    if (!m_hWlan || !m_pApi->Disconnect)
        return ERROR_NOT_READY;
    return m_pApi->Disconnect(m_hWlan, &ifGuid, NULL);
}
