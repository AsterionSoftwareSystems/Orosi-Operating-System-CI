/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 11 and DXVA2 video decode capabilities, decoders and video processors of each adapter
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
/* A presenter converts and scales a frame into a render target with the video processor; the
   state it sets is the state it reads back. */
static ID3D11Texture2D *CreateProcessorTexture(ID3D11Device *Device, UINT Width, UINT Height, DXGI_FORMAT Format,
                                               UINT Bind, D3D11_USAGE Usage, UINT Cpu, const DWORD *Color)
{
    D3D11_TEXTURE2D_DESC TexDesc = { Width, Height, 1, 1, Format, { 1, 0 }, Usage, Bind, Cpu, 0 };
    D3D11_SUBRESOURCE_DATA Data, *Init = NULL;
    ID3D11Texture2D *Texture = NULL;
    DWORD *Pixels = NULL;
    UINT i;

    if (Color)
    {
        Pixels = HeapAlloc(GetProcessHeap(), 0, Width * Height * sizeof(*Pixels));
        if (!Pixels)
            return NULL;
        for (i = 0; i < Width * Height; i++)
            Pixels[i] = *Color;
        Data.pSysMem = Pixels;
        Data.SysMemPitch = Width * sizeof(*Pixels);
        Data.SysMemSlicePitch = 0;
        Init = &Data;
    }
    if (FAILED(ID3D11Device_CreateTexture2D(Device, &TexDesc, Init, &Texture)))
        Texture = NULL;
    HeapFree(GetProcessHeap(), 0, Pixels);
    return Texture;
}

static BOOL ColorClose(DWORD a, DWORD b)
{
    UINT Shift;
    for (Shift = 0; Shift < 24; Shift += 8)
    {
        int Diff = (int)((a >> Shift) & 0xff) - (int)((b >> Shift) & 0xff);
        if (Diff > 8 || Diff < -8)
            return FALSE;
    }
    return TRUE;
}

static void TestProcessor(ID3D11Device *Device, ID3D11DeviceContext *Context, ID3D11VideoDevice *Video,
                          const DXGI_ADAPTER_DESC *Desc)
{
    static const DWORD Blue = 0xff2050c0;
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Content = { D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, { 30, 1 }, 32, 32,
                                                   { 30, 1 }, 64, 64, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL };
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC Got;
    D3D11_VIDEO_PROCESSOR_CAPS Caps;
    D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS Rate;
    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC InDesc = { 0, D3D11_VPIV_DIMENSION_TEXTURE2D, { { 0, 0 } } };
    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC OutDesc = { D3D11_VPOV_DIMENSION_TEXTURE2D, { { 0 } } };
    D3D11_VIDEO_PROCESSOR_STREAM Stream;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ID3D11VideoProcessorEnumerator *Enum = NULL;
    ID3D11VideoProcessorEnumerator1 *Enum1 = NULL;
    ID3D11VideoProcessor *Processor = NULL;
    ID3D11VideoContext *VideoContext = NULL;
    ID3D11VideoContext1 *VideoContext1 = NULL;
    ID3D11VideoProcessorInputView *Input = NULL, *Nv12View = NULL;
    ID3D11VideoProcessorInputView *Past[8];
    UINT i;
    ID3D11VideoProcessorOutputView *Output = NULL, *Bad = NULL;
    ID3D11Texture2D *Source = NULL, *Target = NULL, *Staging = NULL, *Nv12 = NULL;
    DXGI_COLOR_SPACE_TYPE Space;
    RECT Rect = { 0, 0, 32, 32 }, GotRect;
    BOOL Enable, Supported;
    UINT Flags;
    HRESULT hr;

    hr = ID3D11VideoDevice_CreateVideoProcessorEnumerator(Video, NULL, &Enum);
    ok(hr == E_INVALIDARG, "CreateVideoProcessorEnumerator without a description 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoProcessorEnumerator(Video, &Content, &Enum);
    trace("  video processor enumerator 0x%08lx\n", hr);
    if (hr == E_NOTIMPL && Desc->VendorId == 0x1414)
    {
        skip("no video processor on the software adapter\n");
        return;
    }
    ok(hr == S_OK, "'%ls': CreateVideoProcessorEnumerator 0x%08lx\n", Desc->Description, hr);
    if (FAILED(hr))
        return;

    hr = ID3D11VideoProcessorEnumerator_GetVideoProcessorContentDesc(Enum, &Got);
    ok(hr == S_OK && !memcmp(&Got, &Content, sizeof(Got)), "content description 0x%08lx\n", hr);
    Flags = 0;
    hr = ID3D11VideoProcessorEnumerator_CheckVideoProcessorFormat(Enum, DXGI_FORMAT_NV12, &Flags);
    ok(hr == S_OK && (Flags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT), "NV12 input 0x%08lx flags 0x%x\n", hr, Flags);
    Flags = 0;
    hr = ID3D11VideoProcessorEnumerator_CheckVideoProcessorFormat(Enum, DXGI_FORMAT_B8G8R8A8_UNORM, &Flags);
    ok(hr == S_OK && (Flags & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT), "BGRA output 0x%08lx flags 0x%x\n", hr, Flags);
    trace("  BGRA support 0x%x\n", Flags);
    memset(&Caps, 0, sizeof(Caps));
    hr = ID3D11VideoProcessorEnumerator_GetVideoProcessorCaps(Enum, &Caps);
    ok(hr == S_OK && Caps.RateConversionCapsCount && Caps.MaxInputStreams,
       "caps 0x%08lx: %u rates %u streams\n", hr, Caps.RateConversionCapsCount, Caps.MaxInputStreams);
    trace("  processor caps device 0x%x feature 0x%x filter 0x%x rates %u streams %u states %u\n", Caps.DeviceCaps,
          Caps.FeatureCaps, Caps.FilterCaps, Caps.RateConversionCapsCount, Caps.MaxInputStreams, Caps.MaxStreamStates);
    hr = ID3D11VideoProcessorEnumerator_GetVideoProcessorRateConversionCaps(Enum, Caps.RateConversionCapsCount, &Rate);
    ok(hr == E_INVALIDARG, "rate conversion caps past the end 0x%08lx\n", hr);
    hr = ID3D11VideoProcessorEnumerator_GetVideoProcessorRateConversionCaps(Enum, 0, &Rate);
    ok(hr == S_OK, "rate conversion caps 0 0x%08lx\n", hr);

    hr = ID3D11VideoProcessorEnumerator_QueryInterface(Enum, &IID_ID3D11VideoProcessorEnumerator1, (void **)&Enum1);
    ok(hr == S_OK, "QI ID3D11VideoProcessorEnumerator1 0x%08lx\n", hr);
    if (Enum1)
    {
        Supported = FALSE;
        hr = ID3D11VideoProcessorEnumerator1_CheckVideoProcessorFormatConversion(Enum1, DXGI_FORMAT_NV12,
                DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709, DXGI_FORMAT_B8G8R8A8_UNORM,
                DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, &Supported);
        ok(hr == S_OK && Supported, "NV12 709 to BGRA sRGB 0x%08lx supported %d\n", hr, Supported);
        ID3D11VideoProcessorEnumerator1_Release(Enum1);
    }

    hr = ID3D11VideoDevice_CreateVideoProcessor(Video, Enum, Caps.RateConversionCapsCount, &Processor);
    ok(hr == E_INVALIDARG, "CreateVideoProcessor with a rate index past the end 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoProcessor(Video, Enum, 0, &Processor);
    ok(hr == S_OK, "CreateVideoProcessor 0x%08lx\n", hr);
    if (FAILED(hr))
        goto done;
    ID3D11VideoProcessor_GetContentDesc(Processor, &Got);
    ok(!memcmp(&Got, &Content, sizeof(Got)), "processor content description differs\n");

    hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext, (void **)&VideoContext);
    ok(hr == S_OK, "QI ID3D11VideoContext 0x%08lx\n", hr);
    hr = ID3D11DeviceContext_QueryInterface(Context, &IID_ID3D11VideoContext1, (void **)&VideoContext1);
    ok(hr == S_OK, "QI ID3D11VideoContext1 0x%08lx\n", hr);
    if (!VideoContext || !VideoContext1)
        goto done;

    /* The state set is the state read back */
    ID3D11VideoContext1_VideoProcessorSetStreamColorSpace1(VideoContext1, Processor, 0,
            DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    Space = 0;
    ID3D11VideoContext1_VideoProcessorGetStreamColorSpace1(VideoContext1, Processor, 0, &Space);
    ok(Space == DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709, "stream color space %u\n", Space);
    ID3D11VideoContext1_VideoProcessorSetOutputColorSpace1(VideoContext1, Processor,
            DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709);
    Space = 0;
    ID3D11VideoContext1_VideoProcessorGetOutputColorSpace1(VideoContext1, Processor, &Space);
    ok(Space == DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709, "output color space %u\n", Space);
    ID3D11VideoContext1_VideoProcessorSetOutputColorSpace1(VideoContext1, Processor,
            DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    ID3D11VideoContext_VideoProcessorSetStreamSourceRect(VideoContext, Processor, 0, TRUE, &Rect);
    Enable = FALSE;
    memset(&GotRect, 0, sizeof(GotRect));
    ID3D11VideoContext_VideoProcessorGetStreamSourceRect(VideoContext, Processor, 0, &Enable, &GotRect);
    ok(Enable && EqualRect(&GotRect, &Rect), "source rect %d %s\n", Enable, wine_dbgstr_rect(&GotRect));
    Enable = FALSE;
    ID3D11VideoContext_VideoProcessorGetStreamAutoProcessingMode(VideoContext, Processor, 0, &Enable);
    ok(Enable, "auto processing is on by default\n");
    ID3D11VideoContext_VideoProcessorSetStreamAutoProcessingMode(VideoContext, Processor, 0, FALSE);
    ID3D11VideoContext_VideoProcessorGetStreamAutoProcessingMode(VideoContext, Processor, 0, &Enable);
    ok(!Enable, "auto processing after it was turned off\n");

    /* Views: an enumerator is required and an output must be a render target */
    Source = CreateProcessorTexture(Device, 32, 32, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                                    D3D11_USAGE_DEFAULT, 0, &Blue);
    Target = CreateProcessorTexture(Device, 64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_RENDER_TARGET,
                                    D3D11_USAGE_DEFAULT, 0, NULL);
    Staging = CreateProcessorTexture(Device, 64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, 0, D3D11_USAGE_STAGING,
                                     D3D11_CPU_ACCESS_READ, NULL);
    ok(Source && Target && Staging, "textures %p %p %p\n", Source, Target, Staging);
    if (!Source || !Target || !Staging)
        goto done;
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(Video, (ID3D11Resource *)Source, NULL, &InDesc, &Input);
    ok(hr == E_INVALIDARG, "input view without an enumerator 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(Video, (ID3D11Resource *)Source, Enum, &OutDesc, &Bad);
    ok(hr == E_INVALIDARG, "output view of a texture that is no render target 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoProcessorInputView(Video, (ID3D11Resource *)Source, Enum, &InDesc, &Input);
    ok(hr == S_OK, "BGRA input view 0x%08lx\n", hr);
    hr = ID3D11VideoDevice_CreateVideoProcessorOutputView(Video, (ID3D11Resource *)Target, Enum, &OutDesc, &Output);
    ok(hr == S_OK, "BGRA output view 0x%08lx\n", hr);
    if (!Input || !Output)
        goto done;

    memset(&Stream, 0, sizeof(Stream));
    Stream.Enable = TRUE;
    Stream.pInputSurface = Input;
    hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 0, 0, &Stream);
    ok(hr == E_INVALIDARG, "Blt of no stream 0x%08lx\n", hr);
    Stream.pInputSurface = NULL;
    hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 0, 1, &Stream);
    ok(hr == E_INVALIDARG, "Blt of an enabled stream without a surface 0x%08lx\n", hr);
    Stream.pInputSurface = Input;
    /* The 32x32 frame scaled to the whole 64x64 target */
    ID3D11VideoContext1_VideoProcessorSetStreamColorSpace1(VideoContext1, Processor, 0,
            DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 0, 1, &Stream);
    ok(hr == S_OK, "BGRA to BGRA Blt 0x%08lx\n", hr);
    ID3D11DeviceContext_CopyResource(Context, (ID3D11Resource *)Staging, (ID3D11Resource *)Target);
    hr = ID3D11DeviceContext_Map(Context, (ID3D11Resource *)Staging, 0, D3D11_MAP_READ, 0, &Mapped);
    ok(hr == S_OK, "Map 0x%08lx\n", hr);
    if (SUCCEEDED(hr))
    {
        DWORD Center = ((DWORD *)((BYTE *)Mapped.pData + 32 * Mapped.RowPitch))[32];
        DWORD Corner = ((DWORD *)((BYTE *)Mapped.pData + 63 * Mapped.RowPitch))[63];
        ok(ColorClose(Center, Blue), "center pixel 0x%08lx, expected about 0x%08lx\n", Center, Blue);
        ok(ColorClose(Corner, Blue), "corner pixel 0x%08lx, expected about 0x%08lx\n", Corner, Blue);
        trace("  processed pixels 0x%08lx 0x%08lx\n", Center, Corner);
        ID3D11DeviceContext_Unmap(Context, (ID3D11Resource *)Staging, 0);
    }

    /* A decode target converted to the render target */
    Nv12 = CreateProcessorTexture(Device, 32, 32, DXGI_FORMAT_NV12, D3D11_BIND_DECODER, D3D11_USAGE_DEFAULT, 0, NULL);
    if (Nv12)
    {
        hr = ID3D11VideoDevice_CreateVideoProcessorInputView(Video, (ID3D11Resource *)Nv12, Enum, &InDesc, &Nv12View);
        ok(hr == S_OK, "NV12 input view 0x%08lx\n", hr);
        if (Nv12View)
        {
            ID3D11VideoContext1_VideoProcessorSetStreamColorSpace1(VideoContext1, Processor, 0,
                    DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
            Stream.pInputSurface = Nv12View;
            hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 1, 1, &Stream);
            ok(hr == S_OK, "NV12 to BGRA Blt 0x%08lx\n", hr);
        }
    }
    else
        skip("no NV12 decode texture\n");

    /* Reference frames past the rate conversion caps of the processor are refused before any is read */
    ID3D11VideoProcessor_GetRateConversionCaps(Processor, &Rate);
    trace("  rate 0 past %u future %u\n", Rate.PastFrames, Rate.FutureFrames);
    for (i = 0; i < ARRAYSIZE(Past); i++)
        Past[i] = Input;
    Stream.pInputSurface = Input;
    if (Rate.PastFrames < ARRAYSIZE(Past))
    {
        Stream.PastFrames = Rate.PastFrames + 1;
        Stream.ppPastSurfaces = Past;
        hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 2, 1, &Stream);
        ok(hr == E_INVALIDARG, "Blt of %u past frames 0x%08lx\n", Stream.PastFrames, hr);
    }
    Stream.PastFrames = 0x80000000;
    Stream.ppPastSurfaces = Past;
    hr = ID3D11VideoContext_VideoProcessorBlt(VideoContext, Processor, Output, 2, 1, &Stream);
    ok(hr == E_INVALIDARG, "Blt of 0x80000000 past frames 0x%08lx\n", hr);
    Stream.PastFrames = 0;
    Stream.ppPastSurfaces = NULL;

done:
    if (Nv12View) ID3D11VideoProcessorInputView_Release(Nv12View);
    if (Nv12) ID3D11Texture2D_Release(Nv12);
    if (Output) ID3D11VideoProcessorOutputView_Release(Output);
    if (Input) ID3D11VideoProcessorInputView_Release(Input);
    if (Staging) ID3D11Texture2D_Release(Staging);
    if (Target) ID3D11Texture2D_Release(Target);
    if (Source) ID3D11Texture2D_Release(Source);
    if (VideoContext1) ID3D11VideoContext1_Release(VideoContext1);
    if (VideoContext) ID3D11VideoContext_Release(VideoContext);
    if (Processor) ID3D11VideoProcessor_Release(Processor);
    ID3D11VideoProcessorEnumerator_Release(Enum);
}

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
        TestProcessor(Device, Context, Video, Desc);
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
