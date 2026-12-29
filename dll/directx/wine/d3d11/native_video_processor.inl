/*
 * PROJECT:     LiberNT Direct3D 11 runtime
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Video processor of a device on a vendor user-mode driver: enumerators, processors, their views and state
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

/* The DDI and API video processor descriptions are the same structures */
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC) == sizeof(D3D11_VIDEO_PROCESSOR_CONTENT_DESC));
C_ASSERT(offsetof(D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC, Usage) == offsetof(D3D11_VIDEO_PROCESSOR_CONTENT_DESC, Usage));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_CAPS) == sizeof(D3D11_VIDEO_PROCESSOR_CAPS));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS) == sizeof(D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_CUSTOM_RATE) == sizeof(D3D11_VIDEO_PROCESSOR_CUSTOM_RATE));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_FILTER_RANGE) == sizeof(D3D11_VIDEO_PROCESSOR_FILTER_RANGE));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE) == sizeof(D3D11_VIDEO_PROCESSOR_COLOR_SPACE));
C_ASSERT(sizeof(D3D11_1DDI_VIDEO_COLOR) == sizeof(D3D11_VIDEO_COLOR));

static bool NativeVideoProcessorFunctions(const D3D11_1DDI_VIDEODEVICEFUNCS &video)
{
    return video.pfnCalcPrivateVideoProcessorEnumSize && video.pfnCreateVideoProcessorEnum
            && video.pfnDestroyVideoProcessorEnum && video.pfnCheckVideoProcessorFormat
            && video.pfnGetVideoProcessorCaps && video.pfnGetVideoProcessorRateConversionCaps;
}

/* The DXGI color spaces in the form of the version 0 description, which is what the driver's
   video table takes. HDR transfer functions have no such form: their nearest SDR space is used. */
static D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE NativeLegacyColorSpace(DXGI_COLOR_SPACE_TYPE type)
{
    D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space = {};

    space.YCbCr_Matrix = 1;
    switch (type)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020:
            break;
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G24_NONE_P2020:
            space.RGB_Range = 1;
            break;
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_NONE_P709_X601:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
            space.YCbCr_Matrix = 0;
            space.Nominal_Range = D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
            break;
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
            space.YCbCr_Matrix = 0;
            space.Nominal_Range = D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
            break;
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P2020:
        case DXGI_COLOR_SPACE_YCBCR_FULL_GHLG_TOPLEFT_P2020:
            space.Nominal_Range = D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
            break;
        default:
            space.Nominal_Range = D3D11_1DDI_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
            break;
    }
    return space;
}

/* Whether the version 0 description can carry the space: an SDR gamma and no custom space. */
static bool NativeLegacyColorSpaceExact(DXGI_COLOR_SPACE_TYPE type)
{
    switch (type)
    {
        case DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709:
        case DXGI_COLOR_SPACE_RGB_STUDIO_G22_NONE_P709:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_NONE_P709_X601:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601:
        case DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709:
        case DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709:
            return true;
        default:
            return false;
    }
}

class NativeVideoProcessorEnumerator : public NativeChild<ID3D11VideoProcessorEnumerator1, &IID_ID3D11VideoProcessorEnumerator1>
{
public:
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc = {};
    D3D11_VIDEO_PROCESSOR_CAPS caps = {};
    D3D11_1DDI_HVIDEOPROCESSORENUM handle = {};
    bool created = false;
    explicit NativeVideoProcessorEnumerator(NativeDevice *d) : NativeChild(d) {}
    ~NativeVideoProcessorEnumerator()
    {
        NativeLock guard(device);
        if (created) device->video_functions.pfnDestroyVideoProcessorEnum(device->driver_device, handle);
        HeapFree(GetProcessHeap(), 0, handle.pDrvPrivate);
    }
    bool Extends(REFIID iid) override { return IsEqualGUID(iid, IID_ID3D11VideoProcessorEnumerator); }
    UINT FormatSupport(DXGI_FORMAT format)
    {
        NativeLock guard(device);
        UINT flags = 0;
        device->BeginCall();
        device->video_functions.pfnCheckVideoProcessorFormat(device->driver_device, handle, format, &flags);
        return FAILED(device->operation_error) ? 0 : flags;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorContentDesc(D3D11_VIDEO_PROCESSOR_CONTENT_DESC *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = desc;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CheckVideoProcessorFormat(DXGI_FORMAT format, UINT *flags) override
    {
        if (!flags) return E_INVALIDARG;
        *flags = FormatSupport(format);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorCaps(D3D11_VIDEO_PROCESSOR_CAPS *out) override
    {
        if (!out) return E_INVALIDARG;
        *out = caps;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorRateConversionCaps(UINT index,
            D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *out) override
    {
        if (!out || index >= caps.RateConversionCapsCount) return E_INVALIDARG;
        NativeLock guard(device);
        ZeroMemory(out, sizeof(*out));
        device->BeginCall();
        device->video_functions.pfnGetVideoProcessorRateConversionCaps(device->driver_device, handle, index,
                reinterpret_cast<D3D11_1DDI_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *>(out));
        return device->operation_error;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorCustomRate(UINT index, UINT rate_index,
            D3D11_VIDEO_PROCESSOR_CUSTOM_RATE *out) override
    {
        D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS rate = {};
        HRESULT hr;

        if (!out) return E_INVALIDARG;
        if (FAILED(hr = GetVideoProcessorRateConversionCaps(index, &rate))) return hr;
        if (rate_index >= rate.CustomRateCount || !device->video_functions.pfnGetVideoProcessorCustomRate)
            return E_INVALIDARG;
        NativeLock guard(device);
        ZeroMemory(out, sizeof(*out));
        device->BeginCall();
        device->video_functions.pfnGetVideoProcessorCustomRate(device->driver_device, handle, index, rate_index,
                reinterpret_cast<D3D11_1DDI_VIDEO_PROCESSOR_CUSTOM_RATE *>(out));
        return device->operation_error;
    }
    HRESULT STDMETHODCALLTYPE GetVideoProcessorFilterRange(D3D11_VIDEO_PROCESSOR_FILTER filter,
            D3D11_VIDEO_PROCESSOR_FILTER_RANGE *out) override
    {
        if (!out || (UINT)filter > D3D11_VIDEO_PROCESSOR_FILTER_STEREO_ADJUSTMENT
                || !(caps.FilterCaps & (1u << filter)) || !device->video_functions.pfnGetVideoProcessorFilterRange)
            return E_INVALIDARG;
        NativeLock guard(device);
        ZeroMemory(out, sizeof(*out));
        device->BeginCall();
        device->video_functions.pfnGetVideoProcessorFilterRange(device->driver_device, handle,
                static_cast<D3D11_1DDI_VIDEO_PROCESSOR_FILTER>(filter),
                reinterpret_cast<D3D11_1DDI_VIDEO_PROCESSOR_FILTER_RANGE *>(out));
        return device->operation_error;
    }
    /* The driver's table takes the version 0 color spaces only, so a conversion is supported when
       both formats are and both spaces have that form. */
    HRESULT STDMETHODCALLTYPE CheckVideoProcessorFormatConversion(DXGI_FORMAT input_format,
            DXGI_COLOR_SPACE_TYPE input_space, DXGI_FORMAT output_format, DXGI_COLOR_SPACE_TYPE output_space,
            BOOL *supported) override
    {
        if (!supported) return E_INVALIDARG;
        *supported = (FormatSupport(input_format) & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT)
                && (FormatSupport(output_format) & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)
                && NativeLegacyColorSpaceExact(input_space) && NativeLegacyColorSpaceExact(output_space);
        return S_OK;
    }
};

static NativeVideoProcessorEnumerator *NativeProcessorEnumOf(ID3D11VideoProcessorEnumerator *enumerator, NativeDevice *device)
{
    if (!enumerator) return NULL;
    NativeVideoProcessorEnumerator *object = static_cast<NativeVideoProcessorEnumerator *>(
            static_cast<ID3D11VideoProcessorEnumerator1 *>(enumerator));
    return object->device == device ? object : NULL;
}

/* The state of one input stream, kept so that the Get methods return what was set. */
struct NativeVideoStream
{
    D3D11_VIDEO_FRAME_FORMAT frame_format;
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE color_space;
    DXGI_COLOR_SPACE_TYPE color_space1;
    D3D11_VIDEO_PROCESSOR_OUTPUT_RATE output_rate;
    BOOL repeat_frame;
    DXGI_RATIONAL custom_rate;
    BOOL source_enable, dest_enable;
    RECT source, dest;
    BOOL alpha_enable;
    float alpha;
    UINT palette_count;
    UINT palette[256];
    BOOL aspect_enable;
    DXGI_RATIONAL source_aspect, dest_aspect;
    BOOL luma_enable;
    float luma_lower, luma_upper;
    BOOL stereo_enable, left_first, base_view;
    D3D11_VIDEO_PROCESSOR_STEREO_FORMAT stereo_format;
    D3D11_VIDEO_PROCESSOR_STEREO_FLIP_MODE flip_mode;
    int mono_offset;
    BOOL auto_processing;
    BOOL filter_enable[D3D11_VIDEO_PROCESSOR_FILTER_STEREO_ADJUSTMENT + 1];
    int filter_level[D3D11_VIDEO_PROCESSOR_FILTER_STEREO_ADJUSTMENT + 1];
    BOOL rotation_enable;
    D3D11_VIDEO_PROCESSOR_ROTATION rotation;
    BOOL mirror_enable, mirror_horizontal, mirror_vertical;
};

class NativeVideoProcessor : public NativeChild<ID3D11VideoProcessor, &IID_ID3D11VideoProcessor>
{
public:
    NativeVideoProcessorEnumerator *enumerator = NULL;
    D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS rate_caps = {};
    D3D11_1DDI_HVIDEOPROCESSOR handle = {};
    bool created = false;
    NativeVideoStream *streams = NULL;
    UINT stream_count = 0;
    BOOL target_enable = FALSE;
    RECT target = {};
    BOOL background_ycbcr = FALSE;
    D3D11_VIDEO_COLOR background = {};
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE color_space = {};
    DXGI_COLOR_SPACE_TYPE color_space1 = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE alpha_fill = D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE_OPAQUE;
    UINT alpha_fill_stream = 0;
    BOOL constriction_enable = FALSE;
    SIZE constriction = {};
    BOOL stereo_enable = FALSE;
    BOOL shader_usage = FALSE;
    explicit NativeVideoProcessor(NativeDevice *d) : NativeChild(d) {}
    ~NativeVideoProcessor()
    {
        NativeLock guard(device);
        if (created) device->video_functions.pfnDestroyVideoProcessor(device->driver_device, handle);
        HeapFree(GetProcessHeap(), 0, handle.pDrvPrivate);
        HeapFree(GetProcessHeap(), 0, streams);
        if (enumerator) enumerator->Drop();
    }
    NativeVideoStream *Stream(UINT index) { return index < stream_count ? &streams[index] : NULL; }
    void STDMETHODCALLTYPE GetContentDesc(D3D11_VIDEO_PROCESSOR_CONTENT_DESC *out) override { if (out) *out = enumerator->desc; }
    void STDMETHODCALLTYPE GetRateConversionCaps(D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *out) override { if (out) *out = rate_caps; }
};

/* An input or output surface of a video processor: one subresource of a 2D texture. */
template<class Interface, const GUID *iid, class Desc>
class NativeVideoProcessorView : public NativeChild<Interface, iid>
{
public:
    ID3D11Resource *texture = NULL;
    Desc desc = {};
    void *handle = NULL;
    bool created = false;
    NativeVideoProcessorEnumerator *enumerator = NULL;
    explicit NativeVideoProcessorView(NativeDevice *d) : NativeChild<Interface, iid>(d) {}
    /* Called by the final class after the driver's view is destroyed. */
    void FreeState()
    {
        HeapFree(GetProcessHeap(), 0, handle);
        if (texture) NativeDropResource(texture);
        if (enumerator) enumerator->Drop();
    }
    bool Extends(REFIID requested) override { return IsEqualGUID(requested, IID_ID3D11View); }
    void STDMETHODCALLTYPE GetResource(ID3D11Resource **out) override { if (out) { *out = texture; texture->AddRef(); } }
    void STDMETHODCALLTYPE GetDesc(Desc *out) override { if (out) *out = desc; }
};

class NativeVideoProcessorInputView : public NativeVideoProcessorView<ID3D11VideoProcessorInputView,
        &IID_ID3D11VideoProcessorInputView, D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC>
{
public:
    explicit NativeVideoProcessorInputView(NativeDevice *d) : NativeVideoProcessorView(d) {}
    ~NativeVideoProcessorInputView()
    {
        NativeLock guard(device);
        D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW driver_view = {handle};
        if (created) device->video_functions.pfnDestroyVideoProcessorInputView(device->driver_device, driver_view);
        FreeState();
    }
};

class NativeVideoProcessorOutputView : public NativeVideoProcessorView<ID3D11VideoProcessorOutputView,
        &IID_ID3D11VideoProcessorOutputView, D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC>
{
public:
    explicit NativeVideoProcessorOutputView(NativeDevice *d) : NativeVideoProcessorView(d) {}
    ~NativeVideoProcessorOutputView()
    {
        NativeLock guard(device);
        D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW driver_view = {handle};
        if (created) device->video_functions.pfnDestroyVideoProcessorOutputView(device->driver_device, driver_view);
        FreeState();
    }
};

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorEnumerator(const D3D11_VIDEO_PROCESSOR_CONTENT_DESC *desc,
        ID3D11VideoProcessorEnumerator **enumerator)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;

    if (enumerator) *enumerator = NULL;
    if (!desc || !enumerator || !desc->InputWidth || !desc->InputHeight || !desc->OutputWidth || !desc->OutputHeight
            || (UINT)desc->InputFrameFormat > D3D11_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST
            || (UINT)desc->Usage > D3D11_VIDEO_USAGE_OPTIMAL_QUALITY) return E_INVALIDARG;
    if (!NativeVideoProcessorFunctions(video)) return E_NOTIMPL;

    NativeLock guard(device);
    D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM args = {};
    memcpy(&args.Desc, desc, sizeof(args.Desc));

    NativeVideoProcessorEnumerator *object = new NativeVideoProcessorEnumerator(device);
    if (!object) return E_OUTOFMEMORY;
    object->desc = *desc;
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoProcessorEnumSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; object->Release(); return hr; }
    object->handle.pDrvPrivate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle.pDrvPrivate) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HRTVIDEOPROCESSORENUM runtime_enum = {static_cast<ID3D11VideoProcessorEnumerator *>(object)};
    device->BeginCall();
    HRESULT hr = video.pfnCreateVideoProcessorEnum(device->driver_device, &args, object->handle, runtime_enum);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the video processor enumerator, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    device->BeginCall();
    video.pfnGetVideoProcessorCaps(device->driver_device, object->handle,
            reinterpret_cast<D3D11_1DDI_VIDEO_PROCESSOR_CAPS *>(&object->caps));
    if (FAILED(hr = device->operation_error)) { object->Release(); return hr; }
    TRACE("Video processor caps: device %#x feature %#x filter %#x, %u rates, %u streams, %u states.\n",
            object->caps.DeviceCaps, object->caps.FeatureCaps, object->caps.FilterCaps,
            object->caps.RateConversionCapsCount, object->caps.MaxInputStreams, object->caps.MaxStreamStates);
    *enumerator = object;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessor(ID3D11VideoProcessorEnumerator *enumerator,
        UINT rate_index, ID3D11VideoProcessor **processor)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;
    NativeVideoProcessorEnumerator *source = NativeProcessorEnumOf(enumerator, device);

    if (processor) *processor = NULL;
    if (!source || !processor || rate_index >= source->caps.RateConversionCapsCount) return E_INVALIDARG;
    if (!video.pfnCalcPrivateVideoProcessorSize || !video.pfnCreateVideoProcessor || !video.pfnDestroyVideoProcessor
            || !video.pfnVideoProcessorBlt) return E_NOTIMPL;

    NativeLock guard(device);
    D3D11_1DDIARG_CREATEVIDEOPROCESSOR args = {};
    args.hVideoProcessorEnum = source->handle;
    args.RateConversionCapsIndex = rate_index;

    NativeVideoProcessor *object = new NativeVideoProcessor(device);
    if (!object) return E_OUTOFMEMORY;
    object->enumerator = source;
    source->Retain();
    HRESULT hr = source->GetVideoProcessorRateConversionCaps(rate_index, &object->rate_caps);
    if (FAILED(hr)) { object->Release(); return hr; }
    object->stream_count = source->caps.MaxInputStreams ? source->caps.MaxInputStreams : 1;
    object->streams = static_cast<NativeVideoStream *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
            object->stream_count * sizeof(*object->streams)));
    if (!object->streams) { object->Release(); return E_OUTOFMEMORY; }
    for (UINT i = 0; i < object->stream_count; i++)
    {
        NativeVideoStream &stream = object->streams[i];
        stream.color_space1 = DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601;
        stream.alpha = 1.0f;
        stream.source_aspect.Numerator = stream.source_aspect.Denominator = 1;
        stream.dest_aspect.Numerator = stream.dest_aspect.Denominator = 1;
        stream.auto_processing = TRUE;
    }
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoProcessorSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { hr = device->operation_error; object->Release(); return hr; }
    object->handle.pDrvPrivate = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle.pDrvPrivate) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HRTVIDEOPROCESSOR runtime_processor = {static_cast<ID3D11VideoProcessor *>(object)};
    device->BeginCall();
    hr = video.pfnCreateVideoProcessor(device->driver_device, &args, object->handle, runtime_processor);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the video processor, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    *processor = object;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorInputView(ID3D11Resource *resource,
        ID3D11VideoProcessorEnumerator *enumerator, const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC *desc,
        ID3D11VideoProcessorInputView **view)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;
    NativeVideoProcessorEnumerator *source = NativeProcessorEnumOf(enumerator, device);

    if (view) *view = NULL;
    if (!resource || !source || !desc || !view || desc->ViewDimension != D3D11_VPIV_DIMENSION_TEXTURE2D)
        return E_INVALIDARG;
    if (!video.pfnCalcPrivateVideoProcessorInputViewSize || !video.pfnCreateVideoProcessorInputView
            || !video.pfnDestroyVideoProcessorInputView) return E_NOTIMPL;

    NativeLock guard(device);
    NativeTextureInfo info;
    NativeTextureInfo *texture = GetNativeTexture(resource, device, &info);
    if (!texture || texture->dimension != D3D10DDIRESOURCE_TEXTURE2D
            || desc->Texture2D.MipSlice >= texture->desc.MipLevels
            || desc->Texture2D.ArraySlice >= texture->desc.ArraySize) return E_INVALIDARG;

    D3D11_1DDIARG_CREATEVIDEOPROCESSORINPUTVIEW args = {};
    args.hDrvResource = texture->handle;
    args.hDrvVideoProcessorEnum = source->handle;
    args.FourCC = desc->FourCC;
    args.MipSlice = desc->Texture2D.MipSlice;
    args.FirstArraySlice = desc->Texture2D.ArraySlice;
    args.ArraySize = 1;

    NativeVideoProcessorInputView *object = new NativeVideoProcessorInputView(device);
    if (!object) return E_OUTOFMEMORY;
    object->texture = resource;
    NativeRetainResource(resource);
    object->enumerator = source;
    source->Retain();
    object->desc = *desc;
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoProcessorInputViewSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; object->Release(); return hr; }
    object->handle = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW driver_view = {object->handle};
    D3D11_1DDI_HRTVIDEOPROCESSORINPUTVIEW runtime_view = {static_cast<ID3D11VideoProcessorInputView *>(object)};
    device->BeginCall();
    HRESULT hr = video.pfnCreateVideoProcessorInputView(device->driver_device, &args, driver_view, runtime_view);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the video processor input view, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    *view = object;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoProcessorOutputView(ID3D11Resource *resource,
        ID3D11VideoProcessorEnumerator *enumerator, const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC *desc,
        ID3D11VideoProcessorOutputView **view)
{
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions;
    NativeVideoProcessorEnumerator *source = NativeProcessorEnumOf(enumerator, device);
    UINT mip, first, count;

    if (view) *view = NULL;
    if (!resource || !source || !desc || !view) return E_INVALIDARG;
    if (desc->ViewDimension == D3D11_VPOV_DIMENSION_TEXTURE2D)
    {
        mip = desc->Texture2D.MipSlice;
        first = 0;
        count = 1;
    }
    else if (desc->ViewDimension == D3D11_VPOV_DIMENSION_TEXTURE2DARRAY)
    {
        mip = desc->Texture2DArray.MipSlice;
        first = desc->Texture2DArray.FirstArraySlice;
        count = desc->Texture2DArray.ArraySize;
    }
    else return E_INVALIDARG;
    if (!video.pfnCalcPrivateVideoProcessorOutputViewSize || !video.pfnCreateVideoProcessorOutputView
            || !video.pfnDestroyVideoProcessorOutputView) return E_NOTIMPL;

    NativeLock guard(device);
    NativeTextureInfo info;
    NativeTextureInfo *texture = GetNativeTexture(resource, device, &info);
    if (!texture || texture->dimension != D3D10DDIRESOURCE_TEXTURE2D
            || !(texture->desc.BindFlags & D3D11_BIND_RENDER_TARGET)
            || mip >= texture->desc.MipLevels || !count || first >= texture->desc.ArraySize
            || count > texture->desc.ArraySize - first) return E_INVALIDARG;

    D3D11_1DDIARG_CREATEVIDEOPROCESSOROUTPUTVIEW args = {};
    args.hDrvResource = texture->handle;
    args.hDrvVideoProcessorEnum = source->handle;
    args.MipSlice = mip;
    args.FirstArraySlice = first;
    args.ArraySize = count;

    NativeVideoProcessorOutputView *object = new NativeVideoProcessorOutputView(device);
    if (!object) return E_OUTOFMEMORY;
    object->texture = resource;
    NativeRetainResource(resource);
    object->enumerator = source;
    source->Retain();
    object->desc = *desc;
    device->BeginCall();
    SIZE_T size = video.pfnCalcPrivateVideoProcessorOutputViewSize(device->driver_device, &args);
    if (FAILED(device->operation_error)) { HRESULT hr = device->operation_error; object->Release(); return hr; }
    object->handle = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
    if (!object->handle) { object->Release(); return E_OUTOFMEMORY; }
    D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW driver_view = {object->handle};
    D3D11_1DDI_HRTVIDEOPROCESSOROUTPUTVIEW runtime_view = {static_cast<ID3D11VideoProcessorOutputView *>(object)};
    device->BeginCall();
    HRESULT hr = video.pfnCreateVideoProcessorOutputView(device->driver_device, &args, driver_view, runtime_view);
    if (SUCCEEDED(hr)) hr = device->operation_error;
    if (FAILED(hr))
    {
        WARN("Driver refused the video processor output view, hr %#lx.\n", hr);
        object->Release();
        return hr;
    }
    object->created = true;
    *view = object;
    return S_OK;
}

static NativeVideoProcessor *NativeProcessorOf(ID3D11VideoProcessor *processor, NativeDevice *device)
{
    if (!processor) return NULL;
    NativeVideoProcessor *object = static_cast<NativeVideoProcessor *>(processor);
    return object->device == device ? object : NULL;
}

/* Each setter keeps the value for its Get method and passes it to the driver when the driver has
   the entry. A processor of another device or a stream past the processor's count is ignored. */
#define NATIVE_PROCESSOR(processor) \
    NativeVideoProcessor *object = NativeProcessorOf(processor, device); \
    if (!object) return; \
    NativeLock guard(device); \
    const D3D11_1DDI_VIDEODEVICEFUNCS &video = device->video_functions; (void)video
#define NATIVE_STREAM(processor, index) \
    NATIVE_PROCESSOR(processor); \
    NativeVideoStream *stream = object->Stream(index); \
    if (!stream) return
#define NATIVE_PROCESSOR_CALL(entry, ...) \
    do { if (video.entry) { device->BeginCall(); video.entry(device->driver_device, object->handle, __VA_ARGS__); } } while (0)

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputTargetRect(ID3D11VideoProcessor *processor, BOOL enable,
        const RECT *rect)
{
    NATIVE_PROCESSOR(processor);
    if (enable && !rect) return;
    object->target_enable = enable;
    if (enable) object->target = *rect;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputTargetRect, enable, enable ? &object->target : NULL);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputBackgroundColor(ID3D11VideoProcessor *processor, BOOL ycbcr,
        const D3D11_VIDEO_COLOR *color)
{
    NATIVE_PROCESSOR(processor);
    if (!color) return;
    object->background_ycbcr = ycbcr;
    object->background = *color;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputBackgroundColor, ycbcr,
            reinterpret_cast<const D3D11_1DDI_VIDEO_COLOR *>(&object->background));
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputColorSpace(ID3D11VideoProcessor *processor,
        const D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    NATIVE_PROCESSOR(processor);
    if (!space) return;
    object->color_space = *space;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputColorSpace,
            reinterpret_cast<const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *>(space));
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputAlphaFillMode(ID3D11VideoProcessor *processor,
        D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE mode, UINT stream_index)
{
    NATIVE_PROCESSOR(processor);
    object->alpha_fill = mode;
    object->alpha_fill_stream = stream_index;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputAlphaFillMode,
            static_cast<D3D11_1DDI_VIDEO_PROCESSOR_ALPHA_FILL_MODE>(mode), stream_index);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputConstriction(ID3D11VideoProcessor *processor, BOOL enable,
        SIZE size)
{
    NATIVE_PROCESSOR(processor);
    object->constriction_enable = enable;
    object->constriction = size;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputConstriction, enable, size);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputStereoMode(ID3D11VideoProcessor *processor, BOOL enable)
{
    NATIVE_PROCESSOR(processor);
    object->stereo_enable = enable;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputStereoMode, enable);
}

HRESULT STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputExtension(ID3D11VideoProcessor *processor,
        const GUID *guid, UINT size, void *data)
{
    NativeVideoProcessor *object = NativeProcessorOf(processor, device);
    if (!object || !guid) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoProcessorSetOutputExtension) return E_NOTIMPL;
    NativeLock guard(device);
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoProcessorSetOutputExtension(device->driver_device, object->handle,
            guid, size, data);
    return FAILED(hr) ? hr : device->operation_error;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputTargetRect(ID3D11VideoProcessor *processor, BOOL *enable,
        RECT *rect)
{
    NATIVE_PROCESSOR(processor);
    if (enable) *enable = object->target_enable;
    if (rect) *rect = object->target;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputBackgroundColor(ID3D11VideoProcessor *processor,
        BOOL *ycbcr, D3D11_VIDEO_COLOR *color)
{
    NATIVE_PROCESSOR(processor);
    if (ycbcr) *ycbcr = object->background_ycbcr;
    if (color) *color = object->background;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputColorSpace(ID3D11VideoProcessor *processor,
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    NATIVE_PROCESSOR(processor);
    if (space) *space = object->color_space;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputAlphaFillMode(ID3D11VideoProcessor *processor,
        D3D11_VIDEO_PROCESSOR_ALPHA_FILL_MODE *mode, UINT *stream_index)
{
    NATIVE_PROCESSOR(processor);
    if (mode) *mode = object->alpha_fill;
    if (stream_index) *stream_index = object->alpha_fill_stream;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputConstriction(ID3D11VideoProcessor *processor, BOOL *enable,
        SIZE *size)
{
    NATIVE_PROCESSOR(processor);
    if (enable) *enable = object->constriction_enable;
    if (size) *size = object->constriction;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputStereoMode(ID3D11VideoProcessor *processor, BOOL *enable)
{
    NATIVE_PROCESSOR(processor);
    if (enable) *enable = object->stereo_enable;
}

HRESULT STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputExtension(ID3D11VideoProcessor *processor,
        const GUID *guid, UINT size, void *data)
{
    NativeVideoProcessor *object = NativeProcessorOf(processor, device);
    if (!object || !guid) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoProcessorGetOutputExtension) return E_NOTIMPL;
    NativeLock guard(device);
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoProcessorGetOutputExtension(device->driver_device, object->handle,
            guid, size, data);
    return FAILED(hr) ? hr : device->operation_error;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamFrameFormat(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_FRAME_FORMAT format)
{
    NATIVE_STREAM(processor, index);
    stream->frame_format = format;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamFrameFormat, index, static_cast<D3D11_1DDI_VIDEO_FRAME_FORMAT>(format));
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamColorSpace(ID3D11VideoProcessor *processor, UINT index,
        const D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    NATIVE_STREAM(processor, index);
    if (!space) return;
    stream->color_space = *space;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamColorSpace, index,
            reinterpret_cast<const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *>(space));
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamOutputRate(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_PROCESSOR_OUTPUT_RATE rate, BOOL repeat, const DXGI_RATIONAL *custom)
{
    NATIVE_STREAM(processor, index);
    if (rate == D3D11_VIDEO_PROCESSOR_OUTPUT_RATE_CUSTOM && !custom) return;
    stream->output_rate = rate;
    stream->repeat_frame = repeat;
    if (custom) stream->custom_rate = *custom;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamOutputRate, index,
            static_cast<D3D11_1DDI_VIDEO_PROCESSOR_OUTPUT_RATE>(rate), repeat, custom);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamSourceRect(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, const RECT *rect)
{
    NATIVE_STREAM(processor, index);
    if (enable && !rect) return;
    stream->source_enable = enable;
    if (enable) stream->source = *rect;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamSourceRect, index, enable, enable ? &stream->source : NULL);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamDestRect(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, const RECT *rect)
{
    NATIVE_STREAM(processor, index);
    if (enable && !rect) return;
    stream->dest_enable = enable;
    if (enable) stream->dest = *rect;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamDestRect, index, enable, enable ? &stream->dest : NULL);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamAlpha(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, float alpha)
{
    NATIVE_STREAM(processor, index);
    stream->alpha_enable = enable;
    stream->alpha = alpha;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamAlpha, index, enable, alpha);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamPalette(ID3D11VideoProcessor *processor, UINT index,
        UINT count, const UINT *entries)
{
    NATIVE_STREAM(processor, index);
    if (count > ARRAY_SIZE(stream->palette) || (count && !entries)) return;
    stream->palette_count = count;
    if (count) memcpy(stream->palette, entries, count * sizeof(*entries));
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamPalette, index, count, entries);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamPixelAspectRatio(ID3D11VideoProcessor *processor,
        UINT index, BOOL enable, const DXGI_RATIONAL *source, const DXGI_RATIONAL *dest)
{
    NATIVE_STREAM(processor, index);
    if (enable && (!source || !dest)) return;
    stream->aspect_enable = enable;
    if (enable)
    {
        stream->source_aspect = *source;
        stream->dest_aspect = *dest;
    }
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamPixelAspectRatio, index, enable, source, dest);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamLumaKey(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, float lower, float upper)
{
    NATIVE_STREAM(processor, index);
    stream->luma_enable = enable;
    stream->luma_lower = lower;
    stream->luma_upper = upper;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamLumaKey, index, enable, lower, upper);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamStereoFormat(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, D3D11_VIDEO_PROCESSOR_STEREO_FORMAT format, BOOL left_first, BOOL base_view,
        D3D11_VIDEO_PROCESSOR_STEREO_FLIP_MODE flip_mode, int mono_offset)
{
    NATIVE_STREAM(processor, index);
    stream->stereo_enable = enable;
    stream->stereo_format = format;
    stream->left_first = left_first;
    stream->base_view = base_view;
    stream->flip_mode = flip_mode;
    stream->mono_offset = mono_offset;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamStereoFormat, index, enable,
            static_cast<D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FORMAT>(format), left_first, base_view,
            static_cast<D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FLIP_MODE>(flip_mode), mono_offset);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamAutoProcessingMode(ID3D11VideoProcessor *processor,
        UINT index, BOOL enable)
{
    NATIVE_STREAM(processor, index);
    stream->auto_processing = enable;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamAutoProcessingMode, index, enable);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamFilter(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_PROCESSOR_FILTER filter, BOOL enable, int level)
{
    NATIVE_STREAM(processor, index);
    if ((UINT)filter >= ARRAY_SIZE(stream->filter_enable)) return;
    stream->filter_enable[filter] = enable;
    stream->filter_level[filter] = level;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamFilter, index, static_cast<D3D11_1DDI_VIDEO_PROCESSOR_FILTER>(filter),
            enable, level);
}

HRESULT STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamExtension(ID3D11VideoProcessor *processor, UINT index,
        const GUID *guid, UINT size, void *data)
{
    NativeVideoProcessor *object = NativeProcessorOf(processor, device);
    if (!object || !guid || !object->Stream(index)) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoProcessorSetStreamExtension) return E_NOTIMPL;
    NativeLock guard(device);
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoProcessorSetStreamExtension(device->driver_device, object->handle,
            index, guid, size, data);
    return FAILED(hr) ? hr : device->operation_error;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamFrameFormat(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_FRAME_FORMAT *format)
{
    NATIVE_STREAM(processor, index);
    if (format) *format = stream->frame_format;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamColorSpace(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE *space)
{
    NATIVE_STREAM(processor, index);
    if (space) *space = stream->color_space;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamOutputRate(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_PROCESSOR_OUTPUT_RATE *rate, BOOL *repeat, DXGI_RATIONAL *custom)
{
    NATIVE_STREAM(processor, index);
    if (rate) *rate = stream->output_rate;
    if (repeat) *repeat = stream->repeat_frame;
    if (custom) *custom = stream->custom_rate;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamSourceRect(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, RECT *rect)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->source_enable;
    if (rect) *rect = stream->source;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamDestRect(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, RECT *rect)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->dest_enable;
    if (rect) *rect = stream->dest;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamAlpha(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, float *alpha)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->alpha_enable;
    if (alpha) *alpha = stream->alpha;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamPalette(ID3D11VideoProcessor *processor, UINT index,
        UINT count, UINT *entries)
{
    NATIVE_STREAM(processor, index);
    if (!entries) return;
    for (UINT i = 0; i < count; i++)
        entries[i] = i < stream->palette_count ? stream->palette[i] : 0;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamPixelAspectRatio(ID3D11VideoProcessor *processor,
        UINT index, BOOL *enable, DXGI_RATIONAL *source, DXGI_RATIONAL *dest)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->aspect_enable;
    if (source) *source = stream->source_aspect;
    if (dest) *dest = stream->dest_aspect;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamLumaKey(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, float *lower, float *upper)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->luma_enable;
    if (lower) *lower = stream->luma_lower;
    if (upper) *upper = stream->luma_upper;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamStereoFormat(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, D3D11_VIDEO_PROCESSOR_STEREO_FORMAT *format, BOOL *left_first, BOOL *base_view,
        D3D11_VIDEO_PROCESSOR_STEREO_FLIP_MODE *flip_mode, int *mono_offset)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->stereo_enable;
    if (format) *format = stream->stereo_format;
    if (left_first) *left_first = stream->left_first;
    if (base_view) *base_view = stream->base_view;
    if (flip_mode) *flip_mode = stream->flip_mode;
    if (mono_offset) *mono_offset = stream->mono_offset;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamAutoProcessingMode(ID3D11VideoProcessor *processor,
        UINT index, BOOL *enable)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->auto_processing;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamFilter(ID3D11VideoProcessor *processor, UINT index,
        D3D11_VIDEO_PROCESSOR_FILTER filter, BOOL *enable, int *level)
{
    NATIVE_STREAM(processor, index);
    if ((UINT)filter >= ARRAY_SIZE(stream->filter_enable)) return;
    if (enable) *enable = stream->filter_enable[filter];
    if (level) *level = stream->filter_level[filter];
}

HRESULT STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamExtension(ID3D11VideoProcessor *processor, UINT index,
        const GUID *guid, UINT size, void *data)
{
    NativeVideoProcessor *object = NativeProcessorOf(processor, device);
    if (!object || !guid || !object->Stream(index)) return E_INVALIDARG;
    if (!device->video_functions.pfnVideoProcessorGetStreamExtension) return E_NOTIMPL;
    NativeLock guard(device);
    device->BeginCall();
    HRESULT hr = device->video_functions.pfnVideoProcessorGetStreamExtension(device->driver_device, object->handle,
            index, guid, size, data);
    return FAILED(hr) ? hr : device->operation_error;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamRotation(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, D3D11_VIDEO_PROCESSOR_ROTATION rotation)
{
    NATIVE_STREAM(processor, index);
    stream->rotation_enable = enable;
    stream->rotation = rotation;
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamRotation, index, enable,
            static_cast<D3D11_1DDI_VIDEO_PROCESSOR_ROTATION>(rotation));
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamRotation(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, D3D11_VIDEO_PROCESSOR_ROTATION *rotation)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->rotation_enable;
    if (rotation) *rotation = stream->rotation;
}

/* The version 1 color spaces reach the driver in their version 0 form; the space set is kept as
   given, so the Get methods return it. */
void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputColorSpace1(ID3D11VideoProcessor *processor,
        DXGI_COLOR_SPACE_TYPE type)
{
    NATIVE_PROCESSOR(processor);
    D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space = NativeLegacyColorSpace(type);
    object->color_space1 = type;
    memcpy(&object->color_space, &space, sizeof(space));
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetOutputColorSpace, &space);
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetOutputShaderUsage(ID3D11VideoProcessor *processor, BOOL usage)
{
    NATIVE_PROCESSOR(processor);
    object->shader_usage = usage;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputColorSpace1(ID3D11VideoProcessor *processor,
        DXGI_COLOR_SPACE_TYPE *type)
{
    NATIVE_PROCESSOR(processor);
    if (type) *type = object->color_space1;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetOutputShaderUsage(ID3D11VideoProcessor *processor, BOOL *usage)
{
    NATIVE_PROCESSOR(processor);
    if (usage) *usage = object->shader_usage;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamColorSpace1(ID3D11VideoProcessor *processor, UINT index,
        DXGI_COLOR_SPACE_TYPE type)
{
    NATIVE_STREAM(processor, index);
    D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE space = NativeLegacyColorSpace(type);
    stream->color_space1 = type;
    memcpy(&stream->color_space, &space, sizeof(space));
    NATIVE_PROCESSOR_CALL(pfnVideoProcessorSetStreamColorSpace, index, &space);
}

/* Mirroring is a WDDM 2.0 entry, not in the table used here: the state is kept and not applied. */
void STDMETHODCALLTYPE NativeContext::VideoProcessorSetStreamMirror(ID3D11VideoProcessor *processor, UINT index,
        BOOL enable, BOOL horizontal, BOOL vertical)
{
    NATIVE_STREAM(processor, index);
    stream->mirror_enable = enable;
    stream->mirror_horizontal = horizontal;
    stream->mirror_vertical = vertical;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamColorSpace1(ID3D11VideoProcessor *processor, UINT index,
        DXGI_COLOR_SPACE_TYPE *type)
{
    NATIVE_STREAM(processor, index);
    if (type) *type = stream->color_space1;
}

void STDMETHODCALLTYPE NativeContext::VideoProcessorGetStreamMirror(ID3D11VideoProcessor *processor, UINT index,
        BOOL *enable, BOOL *horizontal, BOOL *vertical)
{
    NATIVE_STREAM(processor, index);
    if (enable) *enable = stream->mirror_enable;
    if (horizontal) *horizontal = stream->mirror_horizontal;
    if (vertical) *vertical = stream->mirror_vertical;
}

#undef NATIVE_PROCESSOR_CALL
#undef NATIVE_STREAM
#undef NATIVE_PROCESSOR

static bool NativeInputViewHandle(ID3D11VideoProcessorInputView *view, NativeDevice *device,
        D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW *handle)
{
    handle->pDrvPrivate = NULL;
    if (!view) return true;
    NativeVideoProcessorInputView *object = static_cast<NativeVideoProcessorInputView *>(view);
    if (object->device != device) return false;
    handle->pDrvPrivate = object->handle;
    return true;
}

static bool NativeInputViewHandles(ID3D11VideoProcessorInputView *const *views, UINT count, NativeDevice *device,
        D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW *handles)
{
    if (count && !views) return false;
    for (UINT i = 0; i < count; i++)
        if (!views[i] || !NativeInputViewHandle(views[i], device, &handles[i])) return false;
    return true;
}

HRESULT STDMETHODCALLTYPE NativeContext::VideoProcessorBlt(ID3D11VideoProcessor *processor,
        ID3D11VideoProcessorOutputView *view, UINT frame, UINT count, const D3D11_VIDEO_PROCESSOR_STREAM *streams)
{
    NativeVideoProcessor *object = NativeProcessorOf(processor, device);
    NativeVideoProcessorOutputView *target = static_cast<NativeVideoProcessorOutputView *>(view);
    SIZE_T surfaces = 0;

    if (!object || !target || target->device != device || !count || !streams || count > object->stream_count)
        return E_INVALIDARG;
    for (UINT i = 0; i < count; i++)
    {
        if (!streams[i].Enable) continue;
        if (!streams[i].pInputSurface) return E_INVALIDARG;
        /* the reference frames a stream passes are bounded by the rate conversion the processor was made for */
        if (streams[i].PastFrames > object->rate_caps.PastFrames
                || streams[i].FutureFrames > object->rate_caps.FutureFrames)
            return E_INVALIDARG;
        surfaces += 2 * ((SIZE_T)streams[i].PastFrames + streams[i].FutureFrames);
    }

    NativeLock guard(device);
    D3D11_1DDI_VIDEO_PROCESSOR_STREAM *ddi = static_cast<D3D11_1DDI_VIDEO_PROCESSOR_STREAM *>(HeapAlloc(GetProcessHeap(),
            HEAP_ZERO_MEMORY, count * sizeof(*ddi) + surfaces * sizeof(D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW)));
    if (!ddi) return E_OUTOFMEMORY;
    D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW *next = reinterpret_cast<D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW *>(ddi + count);
    HRESULT hr = S_OK;
    for (UINT i = 0; i < count && SUCCEEDED(hr); i++)
    {
        const D3D11_VIDEO_PROCESSOR_STREAM &in = streams[i];
        D3D11_1DDI_VIDEO_PROCESSOR_STREAM &out = ddi[i];

        out.Enable = in.Enable;
        out.OutputIndex = in.OutputIndex;
        out.InputFrameOrField = in.InputFrameOrField;
        if (!in.Enable) continue;
        out.PastFrames = in.PastFrames;
        out.FutureFrames = in.FutureFrames;
        if (!NativeInputViewHandle(in.pInputSurface, device, &out.hInputSurface)
                || !NativeInputViewHandle(in.pInputSurfaceRight, device, &out.hInputSurfaceRight))
        {
            hr = E_INVALIDARG;
            break;
        }
        if (in.PastFrames)
        {
            out.pPastSurfaces = next;
            if (!NativeInputViewHandles(in.ppPastSurfaces, in.PastFrames, device, next)) hr = E_INVALIDARG;
            next += in.PastFrames;
            if (in.ppPastSurfacesRight)
            {
                out.pPastSurfacesRight = next;
                if (!NativeInputViewHandles(in.ppPastSurfacesRight, in.PastFrames, device, next)) hr = E_INVALIDARG;
            }
            next += in.PastFrames;
        }
        if (in.FutureFrames)
        {
            out.pFutureSurfaces = next;
            if (!NativeInputViewHandles(in.ppFutureSurfaces, in.FutureFrames, device, next)) hr = E_INVALIDARG;
            next += in.FutureFrames;
            if (in.ppFutureSurfacesRight)
            {
                out.pFutureSurfacesRight = next;
                if (!NativeInputViewHandles(in.ppFutureSurfacesRight, in.FutureFrames, device, next)) hr = E_INVALIDARG;
            }
            next += in.FutureFrames;
        }
    }
    if (SUCCEEDED(hr))
    {
        D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW output = {target->handle};
        device->BeginCall();
        hr = device->video_functions.pfnVideoProcessorBlt(device->driver_device, object->handle, output, frame, count, ddi);
        if (SUCCEEDED(hr)) hr = device->operation_error;
        if (FAILED(hr)) WARN("Driver video processor blit failed, hr %#lx.\n", hr);
    }
    HeapFree(GetProcessHeap(), 0, ddi);
    return hr;
}
