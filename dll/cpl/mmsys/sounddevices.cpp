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
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <shellapi.h>

static const PROPERTYKEY DeviceFriendlyNameKey =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
static const PROPERTYKEY DeviceDescriptionKey =
    {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
static const PROPERTYKEY DeviceInstanceIdKey =
    {{0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}}, 256};

struct EndpointItem
{
    IMMDevice *device = nullptr;
    std::wstring id;
    std::wstring name;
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
    HIMAGELIST imageList = nullptr;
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
    ListView_DeleteAllItems(list);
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
    int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    LVITEMW row = {};

    if (index < 0)
        return nullptr;
    row.mask = LVIF_PARAM;
    row.iItem = index;
    if (!ListView_GetItem(list, &row))
        return nullptr;
    return reinterpret_cast<EndpointItem *>(row.lParam);
}

static void
UpdateEndpointButtons(HWND hwndDlg)
{
    EndpointItem *item = SelectedEndpoint(hwndDlg);
    EnableWindow(GetDlgItem(hwndDlg, IDC_ENDPOINT_PROPERTIES), item != nullptr);
    EnableWindow(GetDlgItem(hwndDlg, IDC_ENDPOINT_SET_DEFAULT),
                 item && (item->state & DEVICE_STATE_ACTIVE) && !item->defaultDevice);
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
            item->controller = ReadStringProperty(device, DeviceDescriptionKey);
            item->instanceId = ReadStringProperty(device, DeviceInstanceIdKey);
            item->state = state;
            item->defaultDevice = item->id == defaultId;
            item->defaultCommunications = item->id == communicationsId;
            if (item->name.empty())
                item->name = item->id;
            CoTaskMemFree(id);

            LVITEMW row = {};
            row.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
            row.iItem = static_cast<int>(data->items.size());
            row.pszText = const_cast<LPWSTR>(item->name.c_str());
            row.lParam = reinterpret_cast<LPARAM>(item);
            row.iImage = 0;
            int inserted = ListView_InsertItem(list, &row);
            std::wstring status = EndpointStatus(item);
            ListView_SetItemText(list, inserted, 1, const_cast<LPWSTR>(status.c_str()));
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
    {
        ListView_SetItemState(list, selectIndex, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(list, selectIndex, FALSE);
    }
    UpdateEndpointButtons(hwndDlg);
}

static BOOL
SetPreferredEndpoint(EDataFlow flow, const std::wstring &id)
{
    HKEY key;
    LONG error = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Wine\\Drivers\\wdmaud.drv",
                                 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (error != ERROR_SUCCESS)
        return FALSE;

    const WCHAR *valueName = flow == eRender ? L"DefaultOutput" : L"DefaultInput";
    error = RegSetValueExW(key, valueName, 0, REG_SZ,
                           reinterpret_cast<const BYTE *>(id.c_str()),
                           static_cast<DWORD>((id.size() + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return error == ERROR_SUCCESS;
}

static BOOL
SetFriendlyName(DeviceContext *context, const WCHAR *name)
{
    IPropertyStore *store = nullptr;
    PROPVARIANT value;
    HRESULT hr = context->device->OpenPropertyStore(STGM_READWRITE, &store);
    if (FAILED(hr))
        return FALSE;

    PropVariantInit(&value);
    value.vt = VT_LPWSTR;
    value.pwszVal = const_cast<LPWSTR>(name);
    hr = store->SetValue(DeviceFriendlyNameKey, value);
    if (SUCCEEDED(hr))
        hr = store->Commit();
    store->Release();
    if (SUCCEEDED(hr))
        context->name = name;
    return SUCCEEDED(hr);
}

static void
OpenControllerProperties(HWND hwndDlg, const std::wstring &instanceId)
{
    WCHAR parameters[1024];
    if (instanceId.empty())
        return;
    if (SUCCEEDED(StringCchPrintfW(parameters, _countof(parameters),
                                   L"devmgr.dll,DeviceProperties_RunDLL /DeviceID \"%s\"",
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
            if (LOWORD(wParam) == IDC_DEVICE_RENAME && HIWORD(wParam) == EN_CHANGE)
            {
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                return TRUE;
            }
            if (LOWORD(wParam) == IDC_CONTROLLER_PROPERTIES && HIWORD(wParam) == BN_CLICKED)
            {
                OpenControllerProperties(hwndDlg, context->instanceId);
                return TRUE;
            }
            break;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_APPLY)
            {
                WCHAR name[256];
                GetDlgItemTextW(hwndDlg, IDC_DEVICE_RENAME, name, _countof(name));
                if (!name[0] || !SetFriendlyName(context, name))
                {
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                    return TRUE;
                }
                SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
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
            for (int id : {IDC_BALANCE_LEFT, IDC_BALANCE_RIGHT})
                SendDlgItemMessageW(hwndDlg, id, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            data->volume->GetChannelVolumeLevelScalar(0, &data->original[0]);
            data->volume->GetChannelVolumeLevelScalar(1, &data->original[1]);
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

            HWND list = GetDlgItem(hwndDlg, IDC_ENDPOINT_LIST);
            ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            LVCOLUMNW column = {LVCF_TEXT | LVCF_WIDTH};
            std::wstring device = LoadText(IDS_ENDPOINT_DEVICE);
            column.pszText = const_cast<LPWSTR>(device.c_str());
            column.cx = 174;
            ListView_InsertColumn(list, 0, &column);
            std::wstring status = LoadText(IDS_ENDPOINT_STATUS);
            column.pszText = const_cast<LPWSTR>(status.c_str());
            column.cx = 90;
            ListView_InsertColumn(list, 1, &column);

            data->imageList = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 1, 0);
            HICON icon = LoadIconW(hApplet, MAKEINTRESOURCEW(flow == eRender ? IDI_CPLICON : IDI_MICROPHONE_ICON));
            ImageList_AddIcon(data->imageList, icon);
            ListView_SetImageList(list, data->imageList, LVSIL_SMALL);
            RefreshEndpoints(hwndDlg);
            MmsysApplyDark(hwndDlg);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            NMHDR *header = reinterpret_cast<NMHDR *>(lParam);
            if (header->idFrom == IDC_ENDPOINT_LIST &&
                (header->code == LVN_ITEMCHANGED || header->code == NM_CLICK))
            {
                UpdateEndpointButtons(hwndDlg);
                return TRUE;
            }
            if (header->idFrom == IDC_ENDPOINT_LIST && header->code == NM_DBLCLK)
            {
                if (EndpointItem *item = SelectedEndpoint(hwndDlg))
                {
                    ShowDeviceProperties(hwndDlg, item, flow);
                    RefreshEndpoints(hwndDlg);
                }
                return TRUE;
            }
            if (header->code == PSN_SETACTIVE)
            {
                RefreshEndpoints(hwndDlg);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_ENDPOINT_SET_DEFAULT && HIWORD(wParam) == BN_CLICKED)
            {
                if (EndpointItem *item = SelectedEndpoint(hwndDlg))
                {
                    if (SetPreferredEndpoint(flow, item->id))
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
                if (data->imageList)
                    ImageList_Destroy(data->imageList);
                bool uninitialize = data->uninitializeCom;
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
