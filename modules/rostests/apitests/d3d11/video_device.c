/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 11 and DXVA2 video decode capabilities of each adapter
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <wine/test.h>

/* A browser asks for its decode device this way: the adapter it renders with, BGRA and video
   support. The video device it then queries must list the adapter's decode profiles. */
static void TestD3D11Adapter(IDXGIAdapter *Adapter, const DXGI_ADAPTER_DESC *Desc)
{
    static const D3D_FEATURE_LEVEL Levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                                D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    ID3D11VideoDevice *Video = NULL;
    ID3D11VideoContext *VideoContext = NULL;
    D3D_FEATURE_LEVEL Level = 0;
    UINT Count, i, Formats;
    HRESULT hr, hrPlain, hrVideo;
    GUID Profile;

    hr = D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                           Levels, ARRAYSIZE(Levels), D3D11_SDK_VERSION, &Device, &Level, &Context);
    hrVideo = hr;
    trace("adapter '%ls' %04x:%04x: create with VIDEO_SUPPORT 0x%08lx level 0x%x\n",
          Desc->Description, Desc->VendorId, Desc->DeviceId, hr, Level);
    if (FAILED(hr))
    {
        /* Without video support the same device must still be creatable */
        hrPlain = D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                    Levels, ARRAYSIZE(Levels), D3D11_SDK_VERSION, &Device, &Level, &Context);
        trace("  create without VIDEO_SUPPORT 0x%08lx\n", hrPlain);
        if (FAILED(hrPlain))
            return;
    }

    hr = ID3D11Device_QueryInterface(Device, &IID_ID3D11VideoDevice, (void **)&Video);
    trace("  QI ID3D11VideoDevice 0x%08lx\n", hr);
    /* A device the driver created with video support has a video device */
    ok(FAILED(hrVideo) || hr == S_OK, "'%ls': created with VIDEO_SUPPORT but QI ID3D11VideoDevice 0x%08lx\n",
       Desc->Description, hr);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext, (void **)&VideoContext);
        ok(hr == S_OK, "a device with a video device has a video context: 0x%08lx\n", hr);
        if (VideoContext)
            ID3D11VideoContext_Release(VideoContext);

        Count = ID3D11VideoDevice_GetVideoDecoderProfileCount(Video);
        trace("  decoder profiles %u\n", Count);
        for (i = 0; i < Count; i++)
        {
            hr = ID3D11VideoDevice_GetVideoDecoderProfile(Video, i, &Profile);
            ok(hr == S_OK, "profile %u: 0x%08lx\n", i, hr);
            Formats = 0;
            if (SUCCEEDED(hr))
            {
                BOOL Supported = FALSE;
                if (SUCCEEDED(ID3D11VideoDevice_CheckVideoDecoderFormat(Video, &Profile, DXGI_FORMAT_NV12, &Supported)))
                    Formats = Supported;
            }
            trace("  profile %u %s nv12 %u\n", i, wine_dbgstr_guid(&Profile), Formats);
        }
        hr = ID3D11VideoDevice_GetVideoDecoderProfile(Video, Count, &Profile);
        ok(hr == E_INVALIDARG, "profile past the end: 0x%08lx\n", hr);
        ID3D11VideoDevice_Release(Video);
    }
    ID3D11DeviceContext_Release(Context);
    ID3D11Device_Release(Device);
}

START_TEST(dxva2_service)
{
    D3DPRESENT_PARAMETERS Params = { 0 };
    IDirectXVideoDecoderService *Service = NULL;
    IDirect3DDevice9Ex *Device = NULL;
    IDirect3D9Ex *D3D = NULL;
    GUID *Guids = NULL;
    UINT Count = 0, i;
    HWND Window;
    HRESULT hr;

    hr = Direct3DCreate9Ex(D3D_SDK_VERSION, &D3D);
    if (FAILED(hr))
    {
        skip("Direct3DCreate9Ex 0x%08lx\n", hr);
        return;
    }
    Window = CreateWindowW(L"static", L"dxva2", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    Params.Windowed = TRUE;
    Params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Params.hDeviceWindow = Window;
    Params.BackBufferFormat = D3DFMT_UNKNOWN;
    hr = IDirect3D9Ex_CreateDeviceEx(D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Window,
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
                                     &Params, NULL, &Device);
    trace("d3d9ex HAL device 0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = DXVA2CreateVideoService((IDirect3DDevice9 *)Device, &IID_IDirectXVideoDecoderService, (void **)&Service);
        trace("DXVA2CreateVideoService decoder 0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IDirectXVideoDecoderService_GetDecoderDeviceGuids(Service, &Count, &Guids);
            /* Windows 11 on the Basic Render Driver answers E_FAIL with no GUIDs */
            ok(hr == S_OK || (hr == E_FAIL && !Count && !Guids), "GetDecoderDeviceGuids 0x%08lx count %u\n", hr, Count);
            trace("dxva2 decoder guids %u\n", Count);
            for (i = 0; i < Count && Guids; i++)
                trace("  dxva2 %u %s\n", i, wine_dbgstr_guid(&Guids[i]));
            CoTaskMemFree(Guids);
            IDirectXVideoDecoderService_Release(Service);
        }
        IDirect3DDevice9Ex_Release(Device);
    }
    DestroyWindow(Window);
    IDirect3D9Ex_Release(D3D);
}

START_TEST(video_device)
{
    IDXGIFactory1 *Factory;
    IDXGIAdapter *Adapter;
    DXGI_ADAPTER_DESC Desc;
    UINT i;
    HRESULT hr;

    hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&Factory);
    ok(hr == S_OK, "CreateDXGIFactory1 0x%08lx\n", hr);
    if (FAILED(hr))
        return;
    for (i = 0; IDXGIFactory1_EnumAdapters(Factory, i, &Adapter) == S_OK; i++)
    {
        IDXGIAdapter_GetDesc(Adapter, &Desc);
        TestD3D11Adapter(Adapter, &Desc);
        IDXGIAdapter_Release(Adapter);
    }
    IDXGIFactory1_Release(Factory);
}
