/*
 * PROJECT:     LiberNT Direct3D 11 runtime
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ID3D11VideoDevice of a device on a vendor user-mode driver: decode capabilities, decoders and decode targets
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

/* The DDI and API decoder descriptions are the same structures */
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_DECODER_DESC) == sizeof(D3D11_VIDEO_DECODER_DESC));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_DECODER_CONFIG) == sizeof(D3D11_VIDEO_DECODER_CONFIG));
C_ASSERT(offsetof(D3D11_1DDI_VIDEO_DECODER_DESC, OutputFormat) == offsetof(D3D11_VIDEO_DECODER_DESC, OutputFormat));
C_ASSERT(offsetof(D3D11_1DDI_VIDEO_DECODER_CONFIG, ConfigDecoderSpecific) == offsetof(D3D11_VIDEO_DECODER_CONFIG, ConfigDecoderSpecific));

/* The driver's video table, asked for once. A driver without it (or without the decode
   capability entries) has no video device, as on Windows. */
bool NativeDevice::VideoFunctions()
{
    NativeLock guard(this);
    if (!video_state)
    {
        D3D11_1DDI_VIDEO_INPUT input = {};
        D3D11_1DDI_VIDEO_OUTPUT output = {};

        video_state = -1;
        input.Relocate = FALSE;
        input.p11VideoDeviceFuncs = &video_functions;
        if (retrieve_subobject && SUCCEEDED(retrieve_subobject(driver_device, D3D11_1DDI_VIDEO_FUNCTIONS,
                sizeof(input), &input, sizeof(output), &output))
                && video_functions.pfnGetVideoDecoderProfileCount && video_functions.pfnGetVideoDecoderProfile
                && video_functions.pfnCheckVideoDecoderFormat && video_functions.pfnGetVideoDecoderConfigCount
                && video_functions.pfnGetVideoDecoderConfig)
            video_state = 1;
        else
            memset(&video_functions, 0, sizeof(video_functions));
        TRACE("Native UMD video functions: %s.\n", video_state > 0 ? "present" : "absent");
    }
    return video_state > 0;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::QueryInterface(REFIID iid, void **out)
{
    if (!out) return E_INVALIDARG;
    if (IsEqualGUID(iid, IID_ID3D11VideoDevice))
    {
        *out = static_cast<ID3D11VideoDevice *>(this);
        AddRef();
        return S_OK;
    }
    return device->QueryInterface(iid, out);
}

ULONG STDMETHODCALLTYPE NativeVideoDevice::AddRef() { return device->AddRef(); }
ULONG STDMETHODCALLTYPE NativeVideoDevice::Release() { return device->Release(); }

UINT STDMETHODCALLTYPE NativeVideoDevice::GetVideoDecoderProfileCount()
{
    NativeLock guard(device);
    UINT count = 0;

    device->BeginCall();
    if (FAILED(device->operation_error)) return 0;
    device->video_functions.pfnGetVideoDecoderProfileCount(device->driver_device, &count);
    return FAILED(device->operation_error) ? 0 : count;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetVideoDecoderProfile(UINT index, GUID *profile)
{
    NativeLock guard(device);

    if (!profile || index >= GetVideoDecoderProfileCount()) return E_INVALIDARG;
    device->BeginCall();
    device->video_functions.pfnGetVideoDecoderProfile(device->driver_device, index, profile);
    return device->operation_error;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CheckVideoDecoderFormat(const GUID *profile, DXGI_FORMAT format,
        BOOL *supported)
{
    NativeLock guard(device);

    if (!profile || !supported) return E_INVALIDARG;
    *supported = FALSE;
    device->BeginCall();
    if (FAILED(device->operation_error)) return device->operation_error;
    device->video_functions.pfnCheckVideoDecoderFormat(device->driver_device, profile, format, supported);
    if (FAILED(device->operation_error)) *supported = FALSE;
    return device->operation_error;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetVideoDecoderConfigCount(const D3D11_VIDEO_DECODER_DESC *desc,
        UINT *count)
{
    NativeLock guard(device);

    if (!desc || !count) return E_INVALIDARG;
    *count = 0;
    device->BeginCall();
    if (FAILED(device->operation_error)) return device->operation_error;
    device->video_functions.pfnGetVideoDecoderConfigCount(device->driver_device,
            reinterpret_cast<const D3D11_1DDI_VIDEO_DECODER_DESC *>(desc), count);
    if (FAILED(device->operation_error)) *count = 0;
    return device->operation_error;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetVideoDecoderConfig(const D3D11_VIDEO_DECODER_DESC *desc, UINT index,
        D3D11_VIDEO_DECODER_CONFIG *config)
{
    NativeLock guard(device);
    UINT count = 0;
    HRESULT hr;

    if (!config) return E_INVALIDARG;
    if (FAILED(hr = GetVideoDecoderConfigCount(desc, &count))) return hr;
    if (index >= count) return E_INVALIDARG;
    device->BeginCall();
    device->video_functions.pfnGetVideoDecoderConfig(device->driver_device,
            reinterpret_cast<const D3D11_1DDI_VIDEO_DECODER_DESC *>(desc), index,
            reinterpret_cast<D3D11_1DDI_VIDEO_DECODER_CONFIG *>(config));
    return device->operation_error;
}

/* A decoder of the driver. The frames are decoded through the video context (later); the object
   itself only owns the driver's decoder. */
class NativeVideoDecoder : public NativeChild<ID3D11VideoDecoder, &IID_ID3D11VideoDecoder>
{
public:
    D3D11_VIDEO_DECODER_DESC desc = {};
    D3D11_VIDEO_DECODER_CONFIG config = {};
    D3D11_1DDI_HDECODE handle = {};
    bool created = false;
    explicit NativeVideoDecoder(NativeDevice *d) : NativeChild(d) {}
    ~NativeVideoDecoder()
    {
        NativeLock guard(device);
        if (created) device->video_functions.pfnDestroyVideoDecoder(device->driver_device, handle);
        HeapFree(GetProcessHeap(), 0, handle.pDrvPrivate);
    }
    HRESULT STDMETHODCALLTYPE GetCreationParameters(D3D11_VIDEO_DECODER_DESC *out_desc,
            D3D11_VIDEO_DECODER_CONFIG *out_config) override
    {
        if (!out_desc || !out_config) return E_INVALIDARG;
        *out_desc = desc;
        *out_config = config;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDriverHandle(HANDLE *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = handle.pDrvPrivate;
        return S_OK;
    }
};

/* A decode target: one array slice of a texture created with D3D11_BIND_DECODER. */
class NativeVideoDecoderOutputView : public NativeChild<ID3D11VideoDecoderOutputView, &IID_ID3D11VideoDecoderOutputView>
{
public:
    ID3D11Resource *texture = NULL;
    D3D10DDI_HRESOURCE resource_handle = {};
    D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC desc = {};
    D3D11_1DDI_HVIDEODECODEROUTPUTVIEW handle = {};
    bool created = false;
    explicit NativeVideoDecoderOutputView(NativeDevice *d) : NativeChild(d) {}
    ~NativeVideoDecoderOutputView()
    {
        NativeLock guard(device);
        if (created) device->video_functions.pfnDestroyVideoDecoderOutputView(device->driver_device, handle);
        HeapFree(GetProcessHeap(), 0, handle.pDrvPrivate);
        if (texture) NativeDropResource(texture);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override
    {
        if (IsEqualGUID(iid, IID_ID3D11View))
        {
            if (!out) return E_INVALIDARG;
            *out = static_cast<ID3D11VideoDecoderOutputView *>(this); AddRef(); return S_OK;
        }
        return NativeChild::QueryInterface(iid, out);
    }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource **out) override { if (out) { *out = texture; texture->AddRef(); } }
    void STDMETHODCALLTYPE GetDesc(D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *out) override { if (out) *out = desc; }
};

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoDecoder(const D3D11_VIDEO_DECODER_DESC *desc,
        const D3D11_VIDEO_DECODER_CONFIG *config, ID3D11VideoDecoder **decoder)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;

    if (decoder) *decoder = NULL;
    if (!desc || !config || !decoder) return E_INVALIDARG;
    if (!video.pfnCalcPrivateVideoDecoderSize || !video.pfnCreateVideoDecoder || !video.pfnDestroyVideoDecoder)
        return E_NOTIMPL;

    NativeLock guard(device);
    D3D11_1DDIARG_CREATEVIDEODECODER args = {};
    memcpy(&args.Desc, desc, sizeof(args.Desc));
    memcpy(&args.Config, config, sizeof(args.Config));

    NativeVideoDecoder *object = new NativeVideoDecoder(device);
    if (!object) return E_OUTOFMEMORY;
    object->desc = *desc;
    object->config = *config;
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoDecoderSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; object->Release(); return hr; }
    object->handle.pDrvPrivate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle.pDrvPrivate) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HRTDECODE runtime_decoder = {static_cast<ID3D11VideoDecoder *>(object)};
    device->BeginCall();
    HRESULT hr = video.pfnCreateVideoDecoder(device->driver_device, &args, object->handle, runtime_decoder);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the video decoder, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    *decoder = object;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessor(ID3D11VideoProcessorEnumerator *, UINT,
        ID3D11VideoProcessor **processor)
{
    if (processor) *processor = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateAuthenticatedChannel(D3D11_AUTHENTICATED_CHANNEL_TYPE,
        ID3D11AuthenticatedChannel **channel)
{
    if (channel) *channel = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateCryptoSession(const GUID *, const GUID *, const GUID *,
        ID3D11CryptoSession **session)
{
    if (session) *session = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoDecoderOutputView(ID3D11Resource *resource,
        const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *desc, ID3D11VideoDecoderOutputView **view)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;

    if (view) *view = NULL;
    if (!resource || !desc || !view || desc->ViewDimension != D3D11_VDOV_DIMENSION_TEXTURE2D) return E_INVALIDARG;
    if (!video.pfnCalcPrivateVideoDecoderOutputViewSize || !video.pfnCreateVideoDecoderOutputView
            || !video.pfnDestroyVideoDecoderOutputView) return E_NOTIMPL;

    NativeLock guard(device);
    NativeTextureInfo info;
    NativeTextureInfo *texture = GetNativeTexture(resource, device, &info);
    if (!texture || texture->dimension != D3D10DDIRESOURCE_TEXTURE2D
            || !(texture->desc.BindFlags & D3D11_BIND_DECODER)
            || desc->Texture2D.ArraySlice >= texture->desc.ArraySize) return E_INVALIDARG;

    D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW args = {};
    args.hDrvResource = texture->handle;
    args.DecodeProfile = desc->DecodeProfile;
    args.MipSlice = 0;
    args.FirstArraySlice = desc->Texture2D.ArraySlice;
    args.ArraySize = 1;

    NativeVideoDecoderOutputView *object = new NativeVideoDecoderOutputView(device);
    if (!object) return E_OUTOFMEMORY;
    object->texture = resource;
    NativeRetainResource(resource);
    object->resource_handle = texture->handle;
    object->desc = *desc;
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoDecoderOutputViewSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; object->Release(); return hr; }
    object->handle.pDrvPrivate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle.pDrvPrivate) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HRTVIDEODECODEROUTPUTVIEW runtime_view = {static_cast<ID3D11VideoDecoderOutputView *>(object)};
    device->BeginCall();
    HRESULT hr = video.pfnCreateVideoDecoderOutputView(device->driver_device, &args, object->handle, runtime_view);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the decoder output view, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    *view = object;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorInputView(ID3D11Resource *, ID3D11VideoProcessorEnumerator *,
        const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC *, ID3D11VideoProcessorInputView **view)
{
    if (view) *view = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorOutputView(ID3D11Resource *, ID3D11VideoProcessorEnumerator *,
        const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC *, ID3D11VideoProcessorOutputView **view)
{
    if (view) *view = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorEnumerator(const D3D11_VIDEO_PROCESSOR_CONTENT_DESC *,
        ID3D11VideoProcessorEnumerator **enumerator)
{
    if (enumerator) *enumerator = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetContentProtectionCaps(const GUID *, const GUID *,
        D3D11_VIDEO_CONTENT_PROTECTION_CAPS *)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CheckCryptoKeyExchange(const GUID *, const GUID *, UINT, GUID *)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::SetPrivateData(REFGUID guid, UINT size, const void *data)
{
    return device->SetPrivateData(guid, size, data);
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::SetPrivateDataInterface(REFGUID guid, const IUnknown *data)
{
    return device->SetPrivateDataInterface(guid, data);
}
