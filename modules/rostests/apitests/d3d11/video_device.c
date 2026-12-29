/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 11 and DXVA2 video decode capabilities and decoders of each adapter
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <wine/test.h>

/* A player that found an NV12 profile creates a decoder for it and an NV12 decode target */
/* A player writes the picture parameters and the bitstream of a frame into the decoder's
   buffers; each buffer is lent out once until it is given back. */
static void TestDecoderBuffers(ID3D11Device *Device, ID3D11VideoDecoder *Decoder, ID3D11VideoDecoderOutputView *View)
{
    static const D3D11_VIDEO_DECODER_BUFFER_TYPE Types[] = { D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS,
                                                             D3D11_VIDEO_DECODER_BUFFER_BITSTREAM };
    ID3D11DeviceContext *Context = NULL;
    ID3D11VideoContext *Video = NULL;
    UINT Size, i;
    void *Data;
    HRESULT hr;

    ID3D11Device_GetImmediateContext(Device, &Context);
    hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext, (void **)&Video);
    ok(hr == S_OK, "video context 0x%08lx\n", hr);
    ID3D11DeviceContext_Release(Context);
    if (FAILED(hr))
        return;
    for (i = 0; i < ARRAYSIZE(Types); i++)
    {
        Size = 0;
        Data = NULL;
        hr = ID3D11VideoContext_GetDecoderBuffer(Video, Decoder, Types[i], &Size, &Data);
        ok(hr == S_OK && Size && Data, "buffer type %u: 0x%08lx size %u %p\n", Types[i], hr, Size, Data);
        if (FAILED(hr))
            continue;
        trace("  decoder buffer type %u size %u\n", Types[i], Size);
        memset(Data, 0, Size);
        hr = ID3D11VideoContext_GetDecoderBuffer(Video, Decoder, Types[i], &Size, &Data);
        ok(hr == E_INVALIDARG, "buffer type %u lent twice: 0x%08lx\n", Types[i], hr);
        hr = ID3D11VideoContext_ReleaseDecoderBuffer(Video, Decoder, Types[i]);
        ok(hr == S_OK, "release buffer type %u: 0x%08lx\n", Types[i], hr);
        hr = ID3D11VideoContext_ReleaseDecoderBuffer(Video, Decoder, Types[i]);
        ok(hr == E_INVALIDARG, "release buffer type %u again: 0x%08lx\n", Types[i], hr);
    }
    /* Begin and end a frame with nothing submitted: the driver's answer is only reported */
    hr = ID3D11VideoContext_DecoderBeginFrame(Video, Decoder, View, 0, NULL);
    trace("  DecoderBeginFrame 0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = ID3D11VideoContext_DecoderEndFrame(Video, Decoder);
        trace("  DecoderEndFrame 0x%08lx\n", hr);
    }
    ID3D11VideoContext_Release(Video);
}

static void TestDecoder(ID3D11Device *Device, ID3D11VideoDevice *Video, const GUID *Profile)
{
    D3D11_VIDEO_DECODER_DESC Desc = { 0 }, OutDesc;
    D3D11_VIDEO_DECODER_CONFIG Config, OutConfig;
    D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC ViewDesc = { 0 }, OutViewDesc;
    D3D11_TEXTURE2D_DESC TexDesc = { 0 };
    ID3D11VideoDecoderOutputView *View = NULL;
    ID3D11VideoDecoder *Decoder = NULL;
    ID3D11Texture2D *Texture = NULL;
    ID3D11Resource *Resource = NULL;
    UINT Configs = 0;
    HANDLE Driver = NULL;
    HRESULT hr;

    Desc.Guid = *Profile;
    Desc.SampleWidth = 1280;
    Desc.SampleHeight = 720;
    Desc.OutputFormat = DXGI_FORMAT_NV12;
    hr = ID3D11VideoDevice_GetVideoDecoderConfigCount(Video, &Desc, &Configs);
    trace("  decoder %s configs %u hr 0x%08lx\n", wine_dbgstr_guid(Profile), Configs, hr);
    if (FAILED(hr) || !Configs)
        return;
    hr = ID3D11VideoDevice_GetVideoDecoderConfig(Video, &Desc, 0, &Config);
    ok(hr == S_OK, "GetVideoDecoderConfig 0x%08lx\n", hr);
    if (FAILED(hr))
        return;

    hr = ID3D11VideoDevice_CreateVideoDecoder(Video, NULL, &Config, &Decoder);
    ok(hr == E_INVALIDARG, "CreateVideoDecoder without a description 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoDecoder(Video, &Desc, &Config, &Decoder);
    ok(hr == S_OK, "CreateVideoDecoder %s 1280x720 NV12 0x%08lx\n", wine_dbgstr_guid(Profile), hr);
    if (FAILED(hr))
        return;
    hr = ID3D11VideoDecoder_GetCreationParameters(Decoder, &OutDesc, &OutConfig);
    ok(hr == S_OK && !memcmp(&OutDesc, &Desc, sizeof(Desc)) && !memcmp(&OutConfig, &Config, sizeof(Config)),
       "GetCreationParameters 0x%08lx\n", hr);
    hr = ID3D11VideoDecoder_GetDriverHandle(Decoder, &Driver);
    ok(hr == S_OK && Driver, "GetDriverHandle 0x%08lx %p\n", hr, Driver);

    TexDesc.Width = 1280;
    TexDesc.Height = 720;
    TexDesc.MipLevels = 1;
    TexDesc.ArraySize = 4;
    TexDesc.Format = DXGI_FORMAT_NV12;
    TexDesc.SampleDesc.Count = 1;
    TexDesc.Usage = D3D11_USAGE_DEFAULT;
    TexDesc.BindFlags = D3D11_BIND_DECODER;
    hr = ID3D11Device_CreateTexture2D(Device, &TexDesc, NULL, &Texture);
    ok(hr == S_OK, "NV12 decode texture array 0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        ViewDesc.DecodeProfile = *Profile;
        ViewDesc.ViewDimension = D3D11_VDOV_DIMENSION_TEXTURE2D;
        ViewDesc.Texture2D.ArraySlice = 4;
        hr = ID3D11VideoDevice_CreateVideoDecoderOutputView(Video, (ID3D11Resource *)Texture, &ViewDesc, &View);
        ok(hr == E_INVALIDARG, "output view past the last slice 0x%08lx\n", hr);
        ViewDesc.Texture2D.ArraySlice = 3;
        hr = ID3D11VideoDevice_CreateVideoDecoderOutputView(Video, (ID3D11Resource *)Texture, &ViewDesc, &View);
        ok(hr == S_OK, "output view slice 3 0x%08lx\n", hr);
        if (SUCCEEDED(hr))
        {
            ID3D11VideoDecoderOutputView_GetDesc(View, &OutViewDesc);
            ok(!memcmp(&OutViewDesc, &ViewDesc, sizeof(ViewDesc)), "output view description differs\n");
            ID3D11VideoDecoderOutputView_GetResource(View, &Resource);
            ok(Resource == (ID3D11Resource *)Texture, "output view resource %p\n", Resource);
            if (Resource)
                ID3D11Resource_Release(Resource);
            TestDecoderBuffers(Device, Decoder, View);
            ID3D11VideoDecoderOutputView_Release(View);
        }
        ID3D11Texture2D_Release(Texture);
    }
    ID3D11VideoDecoder_Release(Decoder);
}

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
    BOOL Tested = FALSE;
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
        {
            ID3D11VideoContext1 *VideoContext1 = NULL;
            IUnknown *VideoContext2 = NULL;
            D3D11_VIDEO_DECODER_BUFFER_DESC1 Desc1 = { D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, 0, 16 };
            hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext1, (void **)&VideoContext1);
            ok(hr == S_OK, "QI ID3D11VideoContext1 0x%08lx\n", hr);
            hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext2, (void **)&VideoContext2);
            ok(hr == S_OK, "QI ID3D11VideoContext2 0x%08lx\n", hr);
            if (VideoContext2)
                IUnknown_Release(VideoContext2);
            if (VideoContext1)
            {
                hr = ID3D11VideoContext1_SubmitDecoderBuffers1(VideoContext1, NULL, 1, &Desc1);
                ok(hr == E_INVALIDARG, "SubmitDecoderBuffers1 without a decoder 0x%08lx\n", hr);
                ID3D11VideoContext1_Release(VideoContext1);
            }
        }
        if (VideoContext)
            ID3D11VideoContext_Release(VideoContext);

        /* Every video device is a version 1 video device (Windows 10 and later) */
        {
            ID3D11VideoDevice1 *Video1 = NULL;
            ID3D11VideoDevice *Back = NULL;
            hr = ID3D11Device_QueryInterface(Device, &IID_ID3D11VideoDevice1, (void **)&Video1);
            ok(hr == S_OK, "QI ID3D11VideoDevice1 0x%08lx\n", hr);
            if (Video1)
            {
                UINT Caps = 0xdeadbeef;
                DXGI_RATIONAL Rate = { 30, 1 };
                hr = ID3D11VideoDevice1_QueryInterface(Video1, &IID_ID3D11VideoDevice, (void **)&Back);
                ok(hr == S_OK && Back == (ID3D11VideoDevice *)Video1, "VideoDevice1 to VideoDevice 0x%08lx %p %p\n",
                   hr, Back, Video1);
                if (Back)
                    ID3D11VideoDevice_Release(Back);
                hr = ID3D11VideoDevice1_GetVideoDecoderCaps(Video1, NULL, 1920, 1080, &Rate, 0, NULL, &Caps);
                ok(hr == E_INVALIDARG, "GetVideoDecoderCaps without a profile 0x%08lx\n", hr);
                if (ID3D11VideoDevice_GetVideoDecoderProfileCount(Video) &&
                    SUCCEEDED(ID3D11VideoDevice_GetVideoDecoderProfile(Video, 0, &Profile)))
                {
                    hr = ID3D11VideoDevice1_GetVideoDecoderCaps(Video1, &Profile, 1920, 1080, &Rate, 0, NULL, &Caps);
                    ok(hr == S_OK, "GetVideoDecoderCaps of a listed profile 0x%08lx\n", hr);
                    ok(!(Caps & D3D11_VIDEO_DECODER_CAPS_UNSUPPORTED), "a listed profile reported unsupported: 0x%x\n", Caps);
                    trace("  profile 0 caps 0x%x\n", Caps);
                    {
                        /* A size the driver has no configuration for is unsupported */
                        D3D11_VIDEO_DECODER_DESC Huge = { Profile, 65536, 65536, DXGI_FORMAT_NV12 };
                        UINT Configs = 0;
                        if (SUCCEEDED(ID3D11VideoDevice_GetVideoDecoderConfigCount(Video, &Huge, &Configs)) && !Configs)
                        {
                            Caps = 0xdeadbeef;
                            hr = ID3D11VideoDevice1_GetVideoDecoderCaps(Video1, &Profile, 65536, 65536, &Rate, 0, NULL, &Caps);
                            ok(hr == S_OK && Caps == D3D11_VIDEO_DECODER_CAPS_UNSUPPORTED,
                               "profile 0 at 65536x65536 (no configuration): 0x%08lx caps 0x%x\n", hr, Caps);
                        }
                        else
                            skip("the driver has a configuration at 65536x65536 (%u)\n", Configs);
                    }
                }
                ID3D11VideoDevice1_Release(Video1);
            }
        }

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
            if (Formats && !Tested && IsEqualGUID(&Profile, &D3D11_DECODER_PROFILE_H264_VLD_NOFGT))
            {
                TestDecoder(Device, Video, &Profile);
                Tested = TRUE;
            }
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

/* A sandboxed process creates its device, then lowers its token, then asks for the video device.
   The video device must still be there under a token that can open almost nothing. */
static void TestRestrictedToken(IDXGIAdapter *Adapter)
{
    ID3D11Device *Device = NULL, *Plain = NULL;
    ID3D11VideoDevice *Video = NULL;
    HANDLE Token = NULL, Restricted = NULL;
    SID_AND_ATTRIBUTES RestrictTo;
    BYTE NullSid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(NullSid);
    HRESULT hr, hrPlain;

    if (FAILED(D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Plain, NULL, NULL)))
        return;
    hrPlain = ID3D11Device_QueryInterface(Plain, &IID_ID3D11VideoDevice, (void **)&Video);
    if (Video)
        ID3D11VideoDevice_Release(Video);
    Video = NULL;
    ID3D11Device_Release(Plain);
    if (FAILED(hrPlain))
    {
        skip("no video device on this adapter\n");
        return;
    }

    hr = D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL, NULL);
    ok(hr == S_OK, "second device 0x%08lx\n", hr);
    if (FAILED(hr))
        return;
    CreateWellKnownSid(WinNullSid, NULL, NullSid, &Size);
    RestrictTo.Sid = NullSid;
    RestrictTo.Attributes = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_IMPERSONATE, &Token) ||
        !CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &RestrictTo, &Restricted) ||
        !ImpersonateLoggedOnUser(Restricted))
    {
        skip("restricted token %lu\n", GetLastError());
    }
    else
    {
        hr = ID3D11Device_QueryInterface(Device, &IID_ID3D11VideoDevice, (void **)&Video);
        RevertToSelf();
        ok(hr == S_OK, "QI ID3D11VideoDevice after the token was restricted 0x%08lx\n", hr);
        if (Video)
            ID3D11VideoDevice_Release(Video);
    }
    if (Restricted)
        CloseHandle(Restricted);
    if (Token)
        CloseHandle(Token);
    ID3D11Device_Release(Device);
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
        TestRestrictedToken(Adapter);
        IDXGIAdapter_Release(Adapter);
    }
    IDXGIFactory1_Release(Factory);
}
