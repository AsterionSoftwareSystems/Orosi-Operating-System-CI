/*
 * PROJECT:     LiberNT Direct3D 11 runtime
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ID3D11VideoDevice of a device on a vendor user-mode driver: decode capabilities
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

/* Decoding itself and video processing come later: a caller that cannot create a decoder falls
   back to its own (software) decoder, as with a driver without the profile. */
HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoDecoder(const D3D11_VIDEO_DECODER_DESC *, const D3D11_VIDEO_DECODER_CONFIG *,
        ID3D11VideoDecoder **decoder)
{
    FIXME("Native video decoder creation is not implemented.\n");
    if (decoder) *decoder = NULL;
    return E_NOTIMPL;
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

HRESULT STDMETHODCALLTYPE NativeVideoDevice::CreateVideoDecoderOutputView(ID3D11Resource *,
        const D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC *, ID3D11VideoDecoderOutputView **view)
{
    if (view) *view = NULL;
    return E_NOTIMPL;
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
