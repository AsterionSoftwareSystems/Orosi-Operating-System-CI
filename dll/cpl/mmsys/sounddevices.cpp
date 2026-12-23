/*
 * PROJECT:     Orosi Multimedia Control Panel
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Windows 11-style playback/recording endpoint and level pages
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */


#include <string>
#include <vector>

#include "mmsys.h"

#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <endpointvolume.h>
#include <shellapi.h>
#include <reactos/colorscheme.h>

static const PROPERTYKEY DeviceDescriptionKey =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
static const PROPERTYKEY DeviceFriendlyNameKey =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
static const PROPERTYKEY DeviceInterfaceFriendlyNameKey =
    {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
static const PROPERTYKEY DeviceInstanceIdKey =
    {{0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}}, 256};

struct EndpointItem
{
    IMMDevice *device = nullptr;
    std::wstring id;
    std::wstring name;
    std::wstring shortName;
    std::wstring controller;
    std::wstring instanceId;
    DWORD state = 0;
    bool defaultDevice = false;
    bool defaultCommunications = false;

    ~EndpointItem()
    {
        if (device)
            device->Release();
    }
};

struct EndpointPageData
{
    EDataFlow flow;
    std::vector<EndpointItem *> items;
    HICON icon = nullptr;
    bool uninitializeCom = false;
};

struct DeviceContext
{
    IMMDevice *device;
    EDataFlow flow;
    std::wstring name;
    std::wstring controller;
    std::wstring instanceId;
};

struct LevelsPageData
{
    DeviceContext *device;
    IAudioEndpointVolume *volume;
    UINT channels;
};

struct BalanceData
{
    IAudioEndpointVolume *volume;
    float original[2];
};

static std::wstring
LoadText(UINT id)
{
    WCHAR text[160] = L"";
    LoadStringW(hApplet, id, text, _countof(text));
    return text;
}

static std::wstring
ReadStringProperty(IMMDevice *device, const PROPERTYKEY &key)
{
    IPropertyStore *store = nullptr;
    PROPVARIANT value;
    std::wstring result;

    PropVariantInit(&value);
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) &&
        SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
        result = value.pwszVal;
    PropVariantClear(&value);
    if (store)
        store->Release();
    return result;
}

/* The endpoint store has no instance id; the driver's filter device behind the connector does */
static std::wstring
ControllerInstanceId(IMMDeviceEnumerator *enumerator, IMMDevice *endpoint)
{
    IDeviceTopology *topology = nullptr;
    IConnector *connector = nullptr;
    IMMDevice *filter = nullptr;
    LPWSTR filterId = nullptr;
    std::wstring result;

    if (SUCCEEDED(endpoint->Activate(IID_IDeviceTopology, CLSCTX_INPROC_SERVER, nullptr,
                                     reinterpret_cast<void **>(&topology))) &&
        SUCCEEDED(topology->GetConnector(0, &connector)) &&
        SUCCEEDED(connector->GetDeviceIdConnectedTo(&filterId)) &&
        SUCCEEDED(enumerator->GetDevice(filterId, &filter)))
        result = ReadStringProperty(filter, DeviceInstanceIdKey);

    if (filter)
        filter->Release();
    CoTaskMemFree(filterId);
    if (connector)
        connector->Release();
    if (topology)
        topology->Release();
    return result;
}

static std::wstring
DefaultEndpointId(IMMDeviceEnumerator *enumerator, EDataFlow flow, ERole role)
{
    IMMDevice *device = nullptr;
    LPWSTR id = nullptr;
    std::wstring result;

    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, role, &device)))
    {
        if (SUCCEEDED(device->GetId(&id)) && id)
            result = id;
        CoTaskMemFree(id);
        device->Release();
    }
    return result;
}

static void
ClearEndpoints(HWND list, EndpointPageData *data)
{
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (EndpointItem *item : data->items)
        delete item;
    data->items.clear();
}

static std::wstring
EndpointStatus(const EndpointItem *item)
{
    if (item->defaultDevice)
        return LoadText(IDS_ENDPOINT_DEFAULT);
    if (item->defaultCommunications)
        return LoadText(IDS_ENDPOINT_DEFAULT_COMM);
    if (item->state & DEVICE_STATE_ACTIVE)
        return LoadText(IDS_ENDPOINT_READY);
    if (item->state & DEVICE_STATE_DISABLED)
        return LoadText(IDS_ENDPOINT_DISABLED);
    if (item->state & DEVICE_STATE_UNPLUGGED)
        return LoadText(IDS_ENDPOINT_UNPLUGGED);
    return LoadText(IDS_ENDPOINT_UNAVAILABLE);
}

static EndpointItem *
SelectedEndpoint(HWND hwndDlg)
{
    HWND list = GetDlgItem(hwndDlg, IDC_ENDPOINT_LIST);
    LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    LRESULT itemData;

    if (index == LB_ERR)
        return nullptr;
    itemData = SendMessageW(list, LB_GETITEMDATA, index, 0);
    return itemData == LB_ERR ? nullptr : reinterpret_cast<EndpointItem *>(itemData);
}

static void
UpdateEndpointButtons(HWND hwndDlg)
{
    EndpointItem *item = SelectedEndpoint(hwndDlg);
    EnableWindow(GetDlgItem(hwndDlg, IDC_ENDPOINT_PROPERTIES), item != nullptr);
    EnableWindow(GetDlgItem(hwndDlg, IDC_ENDPOINT_SET_DEFAULT),
                 item && (item->state & DEVICE_STATE_ACTIVE) &&
                 (!item->defaultDevice || !item->defaultCommunications));
}

static void
RefreshEndpoints(HWND hwndDlg)
{
    EndpointPageData *data = reinterpret_cast<EndpointPageData *>(GetWindowLongPtrW(hwndDlg, GWLP_USERDATA));
    HWND list = GetDlgItem(hwndDlg, IDC_ENDPOINT_LIST);
    IMMDeviceEnumerator *enumerator = nullptr;
    IMMDeviceCollection *collection = nullptr;
    std::wstring oldSelection;
    UINT count = 0;
    int selectIndex = -1;

    if (!data)
        return;
    if (EndpointItem *selected = SelectedEndpoint(hwndDlg))
        oldSelection = selected->id;
    ClearEndpoints(list, data);

    if (FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IMMDeviceEnumerator, reinterpret_cast<void **>(&enumerator))))
    {
        UpdateEndpointButtons(hwndDlg);
        return;
    }

    std::wstring defaultId = DefaultEndpointId(enumerator, data->flow, eMultimedia);
    std::wstring communicationsId = DefaultEndpointId(enumerator, data->flow, eCommunications);
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(data->flow, DEVICE_STATEMASK_ALL, &collection)))
    {
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i)
        {
            IMMDevice *device = nullptr;
            LPWSTR id = nullptr;
            DWORD state = 0;

            if (FAILED(collection->Item(i, &device)))
                continue;
            if (FAILED(device->GetId(&id)) || !id || FAILED(device->GetState(&state)))
            {
                CoTaskMemFree(id);
                device->Release();
                continue;
            }

            EndpointItem *item = new EndpointItem;
            item->device = device;
            item->id = id;
            item->name = ReadStringProperty(device, DeviceFriendlyNameKey);
            item->shortName = ReadStringProperty(device, DeviceDescriptionKey);
            item->controller = ReadStringProperty(device, DeviceInterfaceFriendlyNameKey);
            item->instanceId = ControllerInstanceId(enumerator, device);
            item->state = state;
            item->defaultDevice = item->id == defaultId;
            item->defaultCommunications = item->id == communicationsId;
            if (item->name.empty())
                item->name = item->id;
            if (item->shortName.empty())
                item->shortName = item->name;
            CoTaskMemFree(id);

            std::wstring text = item->shortName + L", " + item->controller + L", " + EndpointStatus(item);
            int inserted = static_cast<int>(SendMessageW(list, LB_ADDSTRING, 0,
                                                         reinterpret_cast<LPARAM>(text.c_str())));
            if (inserted < 0)
            {
                delete item;
                continue;
            }
            SendMessageW(list, LB_SETITEMDATA, inserted, reinterpret_cast<LPARAM>(item));
            data->items.push_back(item);

            if ((!oldSelection.empty() && item->id == oldSelection) ||
                (oldSelection.empty() && item->defaultDevice))
                selectIndex = inserted;
        }
        collection->Release();
    }
    enumerator->Release();

    if (selectIndex < 0 && !data->items.empty())
        selectIndex = 0;
    if (selectIndex >= 0)
        SendMessageW(list, LB_SETCURSEL, selectIndex, 0);
    UpdateEndpointButtons(hwndDlg);
}

/* An empty id leaves that role as it is */
static BOOL
SetPreferredEndpoint(EDataFlow flow, const std::wstring &id, const std::wstring &voiceId)
{
    HKEY key;
    LONG error = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Wine\\Drivers\\wdmaud.drv",
                                 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (error != ERROR_SUCCESS)
        return FALSE;

    const WCHAR *valueName = flow == eRender ? L"DefaultOutput" : L"DefaultInput";
    const WCHAR *voiceValueName = flow == eRender ? L"DefaultVoiceOutput" : L"DefaultVoiceInput";
    if (!voiceId.empty())
        error = RegSetValueExW(key, voiceValueName, 0, REG_SZ,
                               reinterpret_cast<const BYTE *>(voiceId.c_str()),
                               static_cast<DWORD>((voiceId.size() + 1) * sizeof(WCHAR)));
    if (error == ERROR_SUCCESS && !id.empty())
        error = RegSetValueExW(key, valueName, 0, REG_SZ,
                               reinterpret_cast<const BYTE *>(id.c_str()),
                               static_cast<DWORD>((id.size() + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return error == ERROR_SUCCESS;
}

static void
OpenControllerProperties(HWND hwndDlg, const std::wstring &instanceId)
{
    WCHAR parameters[1024];
    if (instanceId.empty())
        return;
    if (SUCCEEDED(StringCchPrintfW(parameters, _countof(parameters),
                                   L"devmgr.dll,DeviceProperties_RunDLL /DeviceID %s",
                                   instanceId.c_str())))
        ShellExecuteW(hwndDlg, L"open", L"rundll32.exe", parameters, nullptr, SW_SHOWNORMAL);
}

static INT_PTR CALLBACK
GeneralDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    DeviceContext *context = reinterpret_cast<DeviceContext *>(GetWindowLongPtrW(hwndDlg, GWLP_USERDATA));

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            PROPSHEETPAGEW *page = reinterpret_cast<PROPSHEETPAGEW *>(lParam);
            context = reinterpret_cast<DeviceContext *>(page->lParam);
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
            SetDlgItemTextW(hwndDlg, IDC_DEVICE_RENAME, context->name.c_str());
            EnableWindow(GetDlgItem(hwndDlg, IDC_DEVICE_RENAME), FALSE);
            SetDlgItemTextW(hwndDlg, IDC_DEVICE_CONTROLLER,
                            context->controller.empty() ? LoadText(IDS_CONTROLLER_UNKNOWN).c_str() : context->controller.c_str());
            SetDlgItemTextW(hwndDlg, IDC_DEVICE_JACK, LoadText(IDS_JACK_UNKNOWN).c_str());
            EnableWindow(GetDlgItem(hwndDlg, IDC_CONTROLLER_PROPERTIES), !context->instanceId.empty());
            SendDlgItemMessageW(hwndDlg, IDC_DEVICE_USAGE, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(LoadText(IDS_USE_DEVICE).c_str()));
            SendDlgItemMessageW(hwndDlg, IDC_DEVICE_USAGE, CB_SETCURSEL, 0, 0);
            EnableWindow(GetDlgItem(hwndDlg, IDC_DEVICE_USAGE), FALSE);
            SendDlgItemMessageW(hwndDlg, IDC_DEVICE_ICON, STM_SETICON,
                                reinterpret_cast<WPARAM>(LoadIconW(hApplet,
                                    MAKEINTRESOURCEW(context->flow == eRender ? IDI_CPLICON : IDI_MICROPHONE_ICON))), 0);
            MmsysApplyDark(hwndDlg);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_CONTROLLER_PROPERTIES && HIWORD(wParam) == BN_CLICKED)
            {
                OpenControllerProperties(hwndDlg, context->instanceId);
                return TRUE;
            }
            break;

    }
    return FALSE;
}

static void
RefreshLevels(HWND hwndDlg, LevelsPageData *data)
{
    float level = 0.0f;
    BOOL muted = FALSE;
    BOOL enabled = data && data->volume;

    if (enabled)
    {
        if (FAILED(data->volume->GetMasterVolumeLevelScalar(&level)))
            enabled = FALSE;
        data->volume->GetMute(&muted);
    }
    EnableWindow(GetDlgItem(hwndDlg, IDC_LEVEL_SLIDER), enabled);
    EnableWindow(GetDlgItem(hwndDlg, IDC_LEVEL_MUTE), enabled);
    EnableWindow(GetDlgItem(hwndDlg, IDC_LEVEL_BALANCE), enabled && data->channels == 2);
    if (enabled)
    {
        SendDlgItemMessageW(hwndDlg, IDC_LEVEL_SLIDER, TBM_SETPOS, TRUE,
                            static_cast<LPARAM>(level * 100.0f + 0.5f));
        WCHAR value[16];
        StringCchPrintfW(value, _countof(value), L"%d%%", static_cast<int>(level * 100.0f + 0.5f));
        SetDlgItemTextW(hwndDlg, IDC_LEVEL_VALUE, value);
        CheckDlgButton(hwndDlg, IDC_LEVEL_MUTE, muted ? BST_CHECKED : BST_UNCHECKED);
    }
}

static INT_PTR CALLBACK
BalanceDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    BalanceData *data = reinterpret_cast<BalanceData *>(GetWindowLongPtrW(hwndDlg, GWLP_USERDATA));
    switch (uMsg)
    {
        case WM_INITDIALOG:
            data = reinterpret_cast<BalanceData *>(lParam);
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
            SendDlgItemMessageW(hwndDlg, IDC_BALANCE_LEFT, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendDlgItemMessageW(hwndDlg, IDC_BALANCE_RIGHT, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendDlgItemMessageW(hwndDlg, IDC_BALANCE_LEFT, TBM_SETPOS, TRUE,
                                static_cast<LPARAM>(data->original[0] * 100.0f + 0.5f));
            SendDlgItemMessageW(hwndDlg, IDC_BALANCE_RIGHT, TBM_SETPOS, TRUE,
                                static_cast<LPARAM>(data->original[1] * 100.0f + 0.5f));
            MmsysApplyDark(hwndDlg);
            return TRUE;

        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lParam) == GetDlgItem(hwndDlg, IDC_BALANCE_LEFT) ||
                reinterpret_cast<HWND>(lParam) == GetDlgItem(hwndDlg, IDC_BALANCE_RIGHT))
            {
                UINT channel = reinterpret_cast<HWND>(lParam) == GetDlgItem(hwndDlg, IDC_BALANCE_LEFT) ? 0 : 1;
                int id = channel == 0 ? IDC_BALANCE_LEFT : IDC_BALANCE_RIGHT;
                float level = static_cast<float>(SendDlgItemMessageW(hwndDlg, id, TBM_GETPOS, 0, 0)) / 100.0f;
                data->volume->SetChannelVolumeLevelScalar(channel, level, nullptr);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK)
            {
                EndDialog(hwndDlg, IDOK);
                return TRUE;
            }
            if (LOWORD(wParam) == IDCANCEL)
            {
                data->volume->SetChannelVolumeLevelScalar(0, data->original[0], nullptr);
                data->volume->SetChannelVolumeLevelScalar(1, data->original[1], nullptr);
                EndDialog(hwndDlg, IDCANCEL);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

static INT_PTR CALLBACK
LevelsDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    LevelsPageData *data = reinterpret_cast<LevelsPageData *>(GetWindowLongPtrW(hwndDlg, GWLP_USERDATA));
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            PROPSHEETPAGEW *page = reinterpret_cast<PROPSHEETPAGEW *>(lParam);
            DeviceContext *context = reinterpret_cast<DeviceContext *>(page->lParam);
            data = new LevelsPageData{context, nullptr, 0};
            context->device->Activate(IID_IAudioEndpointVolume, CLSCTX_INPROC_SERVER, nullptr,
                                      reinterpret_cast<void **>(&data->volume));
            if (data->volume)
                data->volume->GetChannelCount(&data->channels);
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
            SendDlgItemMessageW(hwndDlg, IDC_LEVEL_SLIDER, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SendDlgItemMessageW(hwndDlg, IDC_DEVICE_ICON, STM_SETICON,
                                reinterpret_cast<WPARAM>(LoadIconW(hApplet,
                                    MAKEINTRESOURCEW(context->flow == eRender ? IDI_CPLICON : IDI_MICROPHONE_ICON))), 0);
            RefreshLevels(hwndDlg, data);
            MmsysApplyDark(hwndDlg);
            return TRUE;
        }

        case WM_HSCROLL:
            if (data && data->volume && reinterpret_cast<HWND>(lParam) == GetDlgItem(hwndDlg, IDC_LEVEL_SLIDER))
            {
                float level = static_cast<float>(SendDlgItemMessageW(hwndDlg, IDC_LEVEL_SLIDER, TBM_GETPOS, 0, 0)) / 100.0f;
                data->volume->SetMasterVolumeLevelScalar(level, nullptr);
                WCHAR value[16];
                StringCchPrintfW(value, _countof(value), L"%d%%", static_cast<int>(level * 100.0f + 0.5f));
                SetDlgItemTextW(hwndDlg, IDC_LEVEL_VALUE, value);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            if (data && data->volume && LOWORD(wParam) == IDC_LEVEL_MUTE && HIWORD(wParam) == BN_CLICKED)
            {
                data->volume->SetMute(IsDlgButtonChecked(hwndDlg, IDC_LEVEL_MUTE) == BST_CHECKED, nullptr);
                return TRUE;
            }
            if (data && data->volume && LOWORD(wParam) == IDC_LEVEL_BALANCE && HIWORD(wParam) == BN_CLICKED)
            {
                BalanceData balance = {data->volume, {0.0f, 0.0f}};
                if (FAILED(data->volume->GetChannelVolumeLevelScalar(0, &balance.original[0])) ||
                    FAILED(data->volume->GetChannelVolumeLevelScalar(1, &balance.original[1])))
                    return TRUE;
                DialogBoxParamW(hApplet, MAKEINTRESOURCEW(IDD_DEVICE_BALANCE), hwndDlg,
                                BalanceDlgProc, reinterpret_cast<LPARAM>(&balance));
                RefreshLevels(hwndDlg, data);
                return TRUE;
            }
            break;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_SETACTIVE)
            {
                RefreshLevels(hwndDlg, data);
                return TRUE;
            }
            break;

        case WM_DESTROY:
            if (data)
            {
                if (data->volume)
                    data->volume->Release();
                delete data;
                SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, 0);
            }
            break;
    }
    return FALSE;
}

static void
ShowDeviceProperties(HWND hwndDlg, EndpointItem *item, EDataFlow flow)
{
    DeviceContext context = {item->device, flow, item->name, item->controller, item->instanceId};
    PROPSHEETPAGEW pages[2];
    PROPSHEETHEADERW header = {};

    context.device->AddRef();
    InitPropSheetPage(&pages[0], IDD_DEVICE_GENERAL, GeneralDlgProc);
    InitPropSheetPage(&pages[1], IDD_DEVICE_LEVELS, LevelsDlgProc);
    pages[0].lParam = reinterpret_cast<LPARAM>(&context);
    pages[1].lParam = reinterpret_cast<LPARAM>(&context);

    header.dwSize = sizeof(header);
    header.dwFlags = PSH_PROPSHEETPAGE | PSH_PROPTITLE | PSH_USEICONID;
    header.hwndParent = hwndDlg;
    header.hInstance = hApplet;
    header.pszIcon = MAKEINTRESOURCEW(flow == eRender ? IDI_CPLICON : IDI_MICROPHONE_ICON);
    header.pszCaption = context.name.c_str();
    header.nPages = _countof(pages);
    header.ppsp = pages;
    PropertySheetW(&header);
    context.device->Release();
}

static void
DrawBadge(HDC hdc, const RECT &badge, const EndpointItem *item)
{
    bool usable = (item->state & DEVICE_STATE_ACTIVE) != 0;
    if (usable && !item->defaultDevice && !item->defaultCommunications)
        return;

    int size = badge.right - badge.left;
    COLORREF fill = usable ? RGB(16, 124, 16) :
                    (item->state & DEVICE_STATE_UNPLUGGED) ? RGB(196, 43, 28) : RGB(118, 118, 118);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN edge = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
    HPEN mark = CreatePen(PS_SOLID, size / 8 > 1 ? size / 8 : 1, RGB(255, 255, 255));
    HGDIOBJ oldBrush = SelectObject(hdc, brush);
    HGDIOBJ oldPen = SelectObject(hdc, edge);
    Ellipse(hdc, badge.left, badge.top, badge.right, badge.bottom);
    SelectObject(hdc, mark);

    auto x = [&](int percent) { return badge.left + size * percent / 100; };
    auto y = [&](int percent) { return badge.top + size * percent / 100; };
    if (!usable)
    {
        POINT arrow[] = {{x(50), y(22)}, {x(50), y(74)}, {x(30), y(54)}, {x(50), y(74)}, {x(70), y(54)}};
        Polyline(hdc, arrow, _countof(arrow));
    }
    else if (item->defaultDevice)
    {
        POINT check[] = {{x(24), y(52)}, {x(42), y(70)}, {x(76), y(32)}};
        Polyline(hdc, check, _countof(check));
    }
    else
    {
        POINT handset[] = {{x(30), y(26)}, {x(38), y(52)}, {x(48), y(62)}, {x(74), y(70)}};
        Polyline(hdc, handset, _countof(handset));
    }

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(mark);
    DeleteObject(edge);
    DeleteObject(brush);
}

static void
DrawEndpoint(const DRAWITEMSTRUCT *draw, HICON icon)
{
    const EndpointItem *item = reinterpret_cast<const EndpointItem *>(draw->itemData);
    bool dark = ShellAppsUseDarkMode() != FALSE;
    bool selected = (draw->itemState & ODS_SELECTED) != 0;
    COLORREF back = dark ? RGB(43, 43, 43) : GetSysColor(COLOR_WINDOW);
    COLORREF fore = dark ? RGB(255, 255, 255) : GetSysColor(COLOR_WINDOWTEXT);
    COLORREF dim = dark ? RGB(200, 200, 200) : GetSysColor(COLOR_GRAYTEXT);

    if (selected)
    {
        back = GetSysColor(COLOR_HIGHLIGHT);
        fore = dim = GetSysColor(COLOR_HIGHLIGHTTEXT);
    }
    COLORREF oldBack = SetBkColor(draw->hDC, back);
    ExtTextOutW(draw->hDC, 0, 0, ETO_OPAQUE, &draw->rcItem, L"", 0, nullptr);

    if (item && draw->itemID != static_cast<UINT>(-1))
    {
        int cx = GetSystemMetrics(SM_CXICON);
        int cy = GetSystemMetrics(SM_CYICON);
        int left = draw->rcItem.left + 6;
        int top = draw->rcItem.top + (draw->rcItem.bottom - draw->rcItem.top - cy) / 2;
        DrawIconEx(draw->hDC, left, top, icon, cx, cy, 0, nullptr, DI_NORMAL);
        RECT badge = {left + cx / 2, top + cy / 2, left + cx + 2, top + cy + 2};
        DrawBadge(draw->hDC, badge, item);

        TEXTMETRICW metrics;
        GetTextMetricsW(draw->hDC, &metrics);
        RECT line = draw->rcItem;
        line.left = left + cx + 12;
        line.right -= 4;
        line.top += (draw->rcItem.bottom - draw->rcItem.top - 3 * metrics.tmHeight) / 2;
        const std::wstring texts[] = {item->shortName, item->controller, EndpointStatus(item)};
        int oldMode = SetBkMode(draw->hDC, TRANSPARENT);
        COLORREF oldText = SetTextColor(draw->hDC, fore);
        for (const std::wstring &text : texts)
        {
            line.bottom = line.top + metrics.tmHeight;
            DrawTextW(draw->hDC, text.c_str(), -1, &line, DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            line.top = line.bottom;
            SetTextColor(draw->hDC, dim);
        }
        SetTextColor(draw->hDC, oldText);
        SetBkMode(draw->hDC, oldMode);
    }
    if (draw->itemState & ODS_FOCUS)
        DrawFocusRect(draw->hDC, &draw->rcItem);
    SetBkColor(draw->hDC, oldBack);
}

static void
SetEndpointItemHeight(HWND list)
{
    HDC hdc = GetDC(list);
    HGDIOBJ oldFont = SelectObject(hdc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
    TEXTMETRICW metrics;
    GetTextMetricsW(hdc, &metrics);
    SelectObject(hdc, oldFont);
    ReleaseDC(list, hdc);

    int text = 3 * metrics.tmHeight;
    int icon = GetSystemMetrics(SM_CYICON);
    SendMessageW(list, LB_SETITEMHEIGHT, 0, (text > icon ? text : icon) + 10);
}

/* role is eMultimedia, eCommunications, or ERole_enum_count for both */
static void
MakeDefault(HWND hwndDlg, EDataFlow flow, ERole role)
{
    EndpointItem *item = SelectedEndpoint(hwndDlg);
    std::wstring id, voiceId;

    if (!item)
        return;
    if (role != eCommunications)
        id = item->id;
    if (role != eMultimedia)
        voiceId = item->id;
    if (role == eMultimedia)
    {
        /* Without its own value the communications role would follow the default one */
        IMMDeviceEnumerator *enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_IMMDeviceEnumerator, reinterpret_cast<void **>(&enumerator))))
        {
            voiceId = DefaultEndpointId(enumerator, flow, eCommunications);
            enumerator->Release();
        }
    }
    if (SetPreferredEndpoint(flow, id, voiceId))
        RefreshEndpoints(hwndDlg);
}

static void
ShowDefaultMenu(HWND hwndDlg, EDataFlow flow)
{
    EndpointItem *item = SelectedEndpoint(hwndDlg);
    HMENU menu;
    RECT button;

    if (!item || !(menu = CreatePopupMenu()))
        return;
    AppendMenuW(menu, MF_STRING | (item->defaultDevice ? MF_GRAYED : 0), 1,
                LoadText(IDS_ENDPOINT_DEFAULT).c_str());
    AppendMenuW(menu, MF_STRING | (item->defaultCommunications ? MF_GRAYED : 0), 2,
                LoadText(IDS_ENDPOINT_DEFAULT_COMM).c_str());
    GetWindowRect(GetDlgItem(hwndDlg, IDC_ENDPOINT_SET_DEFAULT), &button);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, button.right, button.bottom,
                                0, hwndDlg, nullptr);
    DestroyMenu(menu);
    if (choice)
        MakeDefault(hwndDlg, flow, choice == 1 ? eMultimedia : eCommunications);
}

static INT_PTR
EndpointDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam, EDataFlow flow)
{
    EndpointPageData *data = reinterpret_cast<EndpointPageData *>(GetWindowLongPtrW(hwndDlg, GWLP_USERDATA));
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            data = new EndpointPageData;
            data->flow = flow;
            data->uninitializeCom = SUCCEEDED(hr);
            SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));

            SetEndpointItemHeight(GetDlgItem(hwndDlg, IDC_ENDPOINT_LIST));
            data->icon = static_cast<HICON>(LoadImageW(hApplet,
                MAKEINTRESOURCEW(flow == eRender ? IDI_CPLICON : IDI_MICROPHONE_ICON), IMAGE_ICON,
                GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
            SendDlgItemMessageW(hwndDlg, IDC_ENDPOINT_SET_DEFAULT, BM_SETSTYLE, BS_SPLITBUTTON, TRUE);
            RefreshEndpoints(hwndDlg);
            MmsysApplyDark(hwndDlg);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            NMHDR *header = reinterpret_cast<NMHDR *>(lParam);
            if (header->idFrom == IDC_ENDPOINT_SET_DEFAULT && header->code == BCN_DROPDOWN)
            {
                ShowDefaultMenu(hwndDlg, flow);
                return TRUE;
            }
            if (header->code == PSN_SETACTIVE)
            {
                RefreshEndpoints(hwndDlg);
                return TRUE;
            }
            break;
        }

        case WM_DRAWITEM:
            if (data && wParam == IDC_ENDPOINT_LIST)
            {
                DrawEndpoint(reinterpret_cast<const DRAWITEMSTRUCT *>(lParam), data->icon);
                return TRUE;
            }
            break;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ENDPOINT_SET_DEFAULT && HIWORD(wParam) == BN_CLICKED)
            {
                MakeDefault(hwndDlg, flow, ERole_enum_count);
                return TRUE;
            }
            if (LOWORD(wParam) == IDC_ENDPOINT_LIST && HIWORD(wParam) == LBN_SELCHANGE)
            {
                UpdateEndpointButtons(hwndDlg);
                return TRUE;
            }
            if (LOWORD(wParam) == IDC_ENDPOINT_LIST && HIWORD(wParam) == LBN_DBLCLK)
            {
                if (EndpointItem *item = SelectedEndpoint(hwndDlg))
                {
                    ShowDeviceProperties(hwndDlg, item, flow);
                    RefreshEndpoints(hwndDlg);
                }
                return TRUE;
            }
            if (LOWORD(wParam) == IDC_ENDPOINT_PROPERTIES && HIWORD(wParam) == BN_CLICKED)
            {
                if (EndpointItem *item = SelectedEndpoint(hwndDlg))
                {
                    ShowDeviceProperties(hwndDlg, item, flow);
                    RefreshEndpoints(hwndDlg);
                }
                return TRUE;
            }
            break;

        case WM_DESTROY:
            if (data)
            {
                ClearEndpoints(GetDlgItem(hwndDlg, IDC_ENDPOINT_LIST), data);
                bool uninitialize = data->uninitializeCom;
                if (data->icon)
                    DestroyIcon(data->icon);
                delete data;
                SetWindowLongPtrW(hwndDlg, GWLP_USERDATA, 0);
                if (uninitialize)
                    CoUninitialize();
            }
            break;
    }
    return FALSE;
}

INT_PTR CALLBACK
PlaybackDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    return EndpointDlgProc(hwndDlg, uMsg, wParam, lParam, eRender);
}

INT_PTR CALLBACK
RecordingDlgProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    return EndpointDlgProc(hwndDlg, uMsg, wParam, lParam, eCapture);
}
