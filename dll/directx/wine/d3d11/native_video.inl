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
        D3D11_1DDI_VIDEO_OUTPUT output = {};
        HRESULT hr = E_NOTIMPL;

        video_state = -1;
        /* The sub-device ID carries the DDI version: the video table has to match the
           interface the device was created with, or the driver's decoder state is missing. */
        if (retrieve_subobject && ddi11_1)
        {
            D3D11_1DDI_VIDEO_INPUT input = {};
            input.Relocate = FALSE;
            input.p11VideoDeviceFuncs = &video_functions;
            hr = retrieve_subobject(driver_device, D3D11_1DDI_VIDEO_FUNCTIONS, sizeof(input), &input,
                    sizeof(output), &output);
        }
        else if (retrieve_subobject)
        {
            NATIVE_WDDM20_VIDEODEVICEFUNCS table = {};
            NATIVE_WDDM20_VIDEO_INPUT input = {};
            input.Relocate = FALSE;
            input.pWDDM2_0VideoDeviceFuncs = &table;
            hr = retrieve_subobject(driver_device, NATIVE_WDDM20_VIDEO_FUNCTIONS, sizeof(input), &input,
                    sizeof(output), &output);
            if (SUCCEEDED(hr)) video_functions = table.Base;
        }
        if (SUCCEEDED(hr)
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
    if (IsEqualGUID(iid, IID_ID3D11VideoDevice) || IsEqualGUID(iid, IID_ID3D11VideoDevice1))
    {
        *out = static_cast<ID3D11VideoDevice1 *>(this);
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

/* One buffer of each type the driver asked for, written by the caller between GetDecoderBuffer
   and ReleaseDecoderBuffer and handed to the driver by SubmitDecoderBuffers. */
struct NativeDecoderBuffer
{
    D3D11_1DDI_VIDEO_DECODER_BUFFER_INFO info;
    NativeBuffer *buffer;
    bool mapped;
};

static PFND3D10DDI_RESOURCEMAP NativeDecoderBufferMap(NativeDevice *device, UINT usage, D3D10_DDI_MAP *type)
{
    switch (usage)
    {
        case D3D10_DDI_USAGE_STAGING: *type = D3D10_DDI_MAP_WRITE; return device->functions.pfnStagingResourceMap;
        case D3D10_DDI_USAGE_DYNAMIC: *type = D3D10_DDI_MAP_WRITE_DISCARD; return device->functions.pfnDynamicResourceMapDiscard;
        default: *type = D3D10_DDI_MAP_WRITE; return device->functions.pfnResourceMap;
    }
}

static PFND3D10DDI_RESOURCEUNMAP NativeDecoderBufferUnmap(NativeDevice *device, UINT usage)
{
    switch (usage)
    {
        case D3D10_DDI_USAGE_STAGING: return device->functions.pfnStagingResourceUnmap;
        case D3D10_DDI_USAGE_DYNAMIC: return device->functions.pfnDynamicResourceUnmap;
        default: return device->functions.pfnResourceUnmap;
    }
}

/* A decoder of the driver with the buffers it decodes from. */
class NativeVideoDecoder : public NativeChild<ID3D11VideoDecoder, &IID_ID3D11VideoDecoder>
{
public:
    D3D11_VIDEO_DECODER_DESC desc = {};
    D3D11_VIDEO_DECODER_CONFIG config = {};
    D3D11_1DDI_HDECODE handle = {};
    bool created = false;
    NativeDecoderBuffer buffers[16] = {};
    UINT buffer_count = 0;
    explicit NativeVideoDecoder(NativeDevice *d) : NativeChild(d) {}
    ~NativeVideoDecoder()
    {
        NativeLock guard(device);
        for (UINT i = 0; i < buffer_count; i++)
        {
            if (!buffers[i].buffer) continue;
            if (buffers[i].mapped)
            {
                PFND3D10DDI_RESOURCEUNMAP unmap = NativeDecoderBufferUnmap(device, buffers[i].info.Usage);
                if (unmap) unmap(device->driver_device, buffers[i].buffer->handle, 0);
            }
            buffers[i].buffer->Release();
        }
        if (created) device->video_functions.pfnDestroyVideoDecoder(device->driver_device, handle);
        HeapFree(GetProcessHeap(), 0, handle.pDrvPrivate);
    }
    NativeDecoderBuffer *Buffer(UINT type)
    {
        for (UINT i = 0; i < buffer_count; i++)
            if (buffers[i].info.Type == type && buffers[i].buffer) return &buffers[i];
        return NULL;
    }
    HRESULT CreateBuffers();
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
    if (FAILED(hr = object->CreateBuffers()))
    {
        WARN("Could not create the decoder buffers, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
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

/* No crypto session type is exposed, so there is no private data to size. */
HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetCryptoSessionPrivateDataSize(const GUID *crypto_type,
        const GUID *, const GUID *key_exchange_type, UINT *input_size, UINT *output_size)
{
    if (!crypto_type || !key_exchange_type || !input_size || !output_size) return E_INVALIDARG;
    *input_size = *output_size = 0;
    return E_NOTIMPL;
}

/* A profile the driver lists decodes in real time at any size it accepts; profiles it does not list,
   and any crypto type (none is exposed), are reported as unsupported. */
HRESULT STDMETHODCALLTYPE NativeVideoDevice::GetVideoDecoderCaps(const GUID *profile, UINT width, UINT height,
        const DXGI_RATIONAL *, UINT, const GUID *crypto_type, UINT *caps)
{
    if (!profile || !caps || !width || !height) return E_INVALIDARG;
    *caps = D3D11_VIDEO_DECODER_CAPS_UNSUPPORTED;
    static const GUID no_crypto = {};
    if (crypto_type && !IsEqualGUID(*crypto_type, no_crypto)) return S_OK;
    UINT count = GetVideoDecoderProfileCount();
    for (UINT i = 0; i < count; ++i)
    {
        GUID listed;
        if (SUCCEEDED(GetVideoDecoderProfile(i, &listed)) && IsEqualGUID(listed, *profile))
        {
            /* The driver tells which sizes it decodes only through its configurations: the profile is
               supported at this size if some output format it accepts has a configuration there. */
            static const DXGI_FORMAT formats[] = { DXGI_FORMAT_NV12, DXGI_FORMAT_P010, DXGI_FORMAT_P016,
                    DXGI_FORMAT_420_OPAQUE, DXGI_FORMAT_YUY2, DXGI_FORMAT_AYUV, DXGI_FORMAT_Y210,
                    DXGI_FORMAT_Y410, DXGI_FORMAT_Y216, DXGI_FORMAT_Y416 };
            for (UINT f = 0; f < ARRAYSIZE(formats); ++f)
            {
                BOOL supported = FALSE;
                D3D11_VIDEO_DECODER_DESC desc = { *profile, width, height, formats[f] };
                UINT configs = 0;
                if (FAILED(CheckVideoDecoderFormat(profile, formats[f], &supported)) || !supported) continue;
                if (SUCCEEDED(GetVideoDecoderConfigCount(&desc, &configs)) && configs)
                {
                    *caps = 0;
                    break;
                }
            }
            break;
        }
    }
    return S_OK;
}

/* Decoder downsampling is a WDDM 2.0 driver feature that is not wired up: report it as unsupported. */
HRESULT STDMETHODCALLTYPE NativeVideoDevice::CheckVideoDecoderDownsampling(const D3D11_VIDEO_DECODER_DESC *input_desc,
        DXGI_COLOR_SPACE_TYPE, const D3D11_VIDEO_DECODER_CONFIG *input_config, const DXGI_RATIONAL *,
        const D3D11_VIDEO_SAMPLE_DESC *output_desc, BOOL *supported, BOOL *real_time_hint)
{
    if (!input_desc || !input_config || !output_desc || !supported || !real_time_hint) return E_INVALIDARG;
    *supported = FALSE;
    *real_time_hint = FALSE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::RecommendVideoDecoderDownsampleParameters(
        const D3D11_VIDEO_DECODER_DESC *input_desc, DXGI_COLOR_SPACE_TYPE, const D3D11_VIDEO_DECODER_CONFIG *input_config,
        const DXGI_RATIONAL *, D3D11_VIDEO_SAMPLE_DESC *recommended)
{
    if (!input_desc || !input_config || !recommended) return E_INVALIDARG;
    return DXGI_ERROR_UNSUPPORTED;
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

/* The driver says which buffers a decoder of this description uses, their size and usage; the
   runtime creates them as buffers bound for decoding. */
HRESULT NativeVideoDecoder::CreateBuffers()
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;
    const D3D11_1DDI_VIDEO_DECODER_DESC *ddi_desc = reinterpret_cast<const D3D11_1DDI_VIDEO_DECODER_DESC *>(&desc);
    UINT count = 0;

    if (!video.pfnGetVideoDecoderBufferTypeCount || !video.pfnGetVideoDecoderBufferInfo) return S_OK;
    device->BeginCall();
    video.pfnGetVideoDecoderBufferTypeCount(device->driver_device, ddi_desc, &count);
    if (FAILED(device->operation_error)) return device->operation_error;
    if (count > ARRAY_SIZE(buffers))
    {
        WARN("Driver reports %u decoder buffer types, using the first %u.\n", count, (UINT)ARRAY_SIZE(buffers));
        count = ARRAY_SIZE(buffers);
    }
    for (UINT i = 0; i < count; i++)
    {
        D3D11_1DDI_VIDEO_DECODER_BUFFER_INFO info = {};

        device->BeginCall();
        video.pfnGetVideoDecoderBufferInfo(device->driver_device, ddi_desc, i, &info);
        if (FAILED(device->operation_error)) return device->operation_error;
        if (!info.Size || Buffer(info.Type)) continue;

        NativeBuffer *buffer = new NativeBuffer(device);
        if (!buffer) return E_OUTOFMEMORY;
        if (!buffer->runtime_handle.handle) { buffer->Release(); return E_OUTOFMEMORY; }
        buffer->desc.ByteWidth = info.Size;
        buffer->desc.Usage = static_cast<D3D11_USAGE>(info.Usage);
        buffer->desc.BindFlags = D3D11_BIND_DECODER;
        buffer->desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        D3D10DDI_MIPINFO mip = {info.Size, 1, 1, info.Size, 1, 1};
        D3D11DDIARG_CREATERESOURCE args = {};
        args.pMipInfoList = &mip;
        args.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
        args.Usage = info.Usage;
        args.BindFlags = D3D11_BIND_DECODER;
        args.MapFlags = D3D11_CPU_ACCESS_WRITE >> 16;
        args.Format = DXGI_FORMAT_UNKNOWN;
        args.SampleDesc.Count = 1;
        args.MipLevels = args.ArraySize = 1;
        args.DecoderBufferType = info.Type;
        SIZE_T size = device->functions.pfnCalcPrivateResourceSize(device->driver_device, &args);
        buffer->handle.pDrvPrivate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
        if (!buffer->handle.pDrvPrivate) { buffer->Release(); return E_OUTOFMEMORY; }
        device->BeginCall();
        device->functions.pfnCreateResource(device->driver_device, &args, buffer->handle, buffer->runtime_handle);
        if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; buffer->Release(); return hr; }
        buffer->created = true;
        buffers[buffer_count].info = info;
        buffers[buffer_count].buffer = buffer;
        buffers[buffer_count].mapped = false;
        buffer_count++;
        TRACE("Decoder buffer type %u size %u usage %u.\n", info.Type, info.Size, info.Usage);
    }
    return S_OK;
}

static NativeVideoDecoder *NativeDecoderOf(ID3D11VideoDecoder *decoder, NativeDevice *device)
{
    if (!decoder) return NULL;
    NativeVideoDecoder *object = static_cast<NativeVideoDecoder *>(decoder);
    return object->device == device ? object : NULL;
}

HRESULT STDMETHODCALLTYPE NativeContext::GetDecoderBuffer(ID3D11VideoDecoder *decoder,
        D3D11_VIDEO_DECODER_BUFFER_TYPE type, UINT *size, void **data)
{
    NativeVideoDecoder *object = NativeDecoderOf(decoder, device);
    D3D10_DDI_MAP map_type;

    if (!object || !size || !data) return E_INVALIDARG;
    NativeLock guard(device);
    /* The API buffer types are the DDI ones minus one */
    NativeDecoderBuffer *buffer = object->Buffer(type + 1);
    if (!buffer || buffer->mapped) return E_INVALIDARG;
    PFND3D10DDI_RESOURCEMAP map = NativeDecoderBufferMap(device, buffer->info.Usage, &map_type);
    if (!map) return E_NOTIMPL;
    D3D10DDI_MAPPED_SUBRESOURCE mapped = {};
    device->BeginCall();
    map(device->driver_device, buffer->buffer->handle, 0, map_type, 0, &mapped);
    if (FAILED(device->operation_error)) return device->operation_error;
    if (!mapped.pData)
    {
        PFND3D10DDI_RESOURCEUNMAP unmap = NativeDecoderBufferUnmap(device, buffer->info.Usage);
        if (unmap) unmap(device->driver_device, buffer->buffer->handle, 0);
        return E_FAIL;
    }
    buffer->mapped = true;
    *data = mapped.pData;
    *size = buffer->info.Size;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeContext::ReleaseDecoderBuffer(ID3D11VideoDecoder *decoder,
        D3D11_VIDEO_DECODER_BUFFER_TYPE type)
{
    NativeVideoDecoder *object = NativeDecoderOf(decoder, device);

    if (!object) return E_INVALIDARG;
    NativeLock guard(device);
    NativeDecoderBuffer *buffer = object->Buffer(type + 1);
    if (!buffer || !buffer->mapped) return E_INVALIDARG;
    PFND3D10DDI_RESOURCEUNMAP unmap = NativeDecoderBufferUnmap(device, buffer->info.Usage);
    if (!unmap) return E_NOTIMPL;
    device->BeginCall();
    unmap(device->driver_device, buffer->buffer->handle, 0);
    buffer->mapped = false;
    return device->operation_error;
}

HRESULT STDMETHODCALLTYPE NativeContext::DecoderBeginFrame(ID3D11VideoDecoder *decoder,
        ID3D11VideoDecoderOutputView *view, UINT key_size, const void *key)
{
    NativeVideoDecoder *object = NativeDecoderOf(decoder, device);

    if (!object || !view || (key_size && !key)) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoDecoderBeginFrame) return E_NOTIMPL;
    NativeVideoDecoderOutputView *target = static_cast<NativeVideoDecoderOutputView *>(view);
    if (target->device != device) return E_INVALIDARG;
    NativeLock guard(device);
    D3D11_1DDIARG_VIDEODECODERBEGINFRAME args = {};
    args.hOutputView = target->handle;
    args.pContentKey = key;
    args.ContentKeySize = key_size;
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoDecoderBeginFrame(device->driver_device, object->handle, &args);
    return FAILED(hr) ? hr : device->operation_error;
}

HRESULT STDMETHODCALLTYPE NativeContext::DecoderEndFrame(ID3D11VideoDecoder *decoder)
{
    NativeVideoDecoder *object = NativeDecoderOf(decoder, device);

    if (!object) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoDecoderEndFrame) return E_NOTIMPL;
    NativeLock guard(device);
    device->BeginCall();
    device->video_functions.pfnVideoDecoderEndFrame(device->driver_device, object->handle);
    return device->operation_error;
}

/* The version 1 description carries the same buffer fields; subsample mappings belong to a crypto
   session, and none is exposed. */
HRESULT STDMETHODCALLTYPE NativeContext::SubmitDecoderBuffers1(ID3D11VideoDecoder *decoder, UINT count,
        const D3D11_VIDEO_DECODER_BUFFER_DESC1 *descs)
{
    D3D11_VIDEO_DECODER_BUFFER_DESC legacy[16];

    if (!count || !descs || count > ARRAY_SIZE(legacy)) return E_INVALIDARG;
    for (UINT i = 0; i < count; i++)
    {
        if (descs[i].pSubSampleMappingBlock || descs[i].SubSampleMappingCount) return E_INVALIDARG;
        ZeroMemory(&legacy[i], sizeof(legacy[i]));
        legacy[i].BufferType = descs[i].BufferType;
        legacy[i].DataOffset = descs[i].DataOffset;
        legacy[i].DataSize = descs[i].DataSize;
        legacy[i].pIV = descs[i].pIV;
        legacy[i].IVSize = descs[i].IVSize;
    }
    return SubmitDecoderBuffers(decoder, count, legacy);
}

/* Each description names a buffer by its type; the caller must have released it first. */
HRESULT STDMETHODCALLTYPE NativeContext::SubmitDecoderBuffers(ID3D11VideoDecoder *decoder, UINT count,
        const D3D11_VIDEO_DECODER_BUFFER_DESC *descs)
{
    NativeVideoDecoder *object = NativeDecoderOf(decoder, device);
    D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC ddi[16];

    if (!object || !count || !descs || count > ARRAY_SIZE(ddi)) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoDecoderSubmitBuffers) return E_NOTIMPL;
    NativeLock guard(device);
    for (UINT i = 0; i < count; i++)
    {
        const D3D11_VIDEO_DECODER_BUFFER_DESC &in = descs[i];
        NativeDecoderBuffer *buffer = object->Buffer(in.BufferType + 1);

        if (!buffer || buffer->mapped || in.DataOffset > buffer->info.Size
                || in.DataSize > buffer->info.Size - in.DataOffset) return E_INVALIDARG;
        ZeroMemory(&ddi[i], sizeof(ddi[i]));
        ddi[i].hResource = buffer->buffer->handle;
        ddi[i].BufferType = static_cast<D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE>(in.BufferType + 1);
        ddi[i].BufferIndex = in.BufferIndex;
        ddi[i].DataOffset = in.DataOffset;
        ddi[i].DataSize = in.DataSize;
        ddi[i].FirstMBaddress = in.FirstMBaddress;
        ddi[i].NumMBsInBuffer = in.NumMBsInBuffer;
        ddi[i].Width = in.Width;
        ddi[i].Height = in.Height;
        ddi[i].Stride = in.Stride;
        ddi[i].ReservedBits = in.ReservedBits;
        ddi[i].pIV = in.pIV;
        ddi[i].IVSize = in.IVSize;
        ddi[i].PartialEncryption = in.PartialEncryption;
        ddi[i].EncryptedBlockInfo.NumEncryptedBytesAtBeginning = in.EncryptedBlockInfo.NumEncryptedBytesAtBeginning;
        ddi[i].EncryptedBlockInfo.NumBytesInSkipPattern = in.EncryptedBlockInfo.NumBytesInSkipPattern;
        ddi[i].EncryptedBlockInfo.NumBytesInEncryptPattern = in.EncryptedBlockInfo.NumBytesInEncryptPattern;
    }
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoDecoderSubmitBuffers(device->driver_device, object->handle, count, ddi);
    return FAILED(hr) ? hr : device->operation_error;
}
