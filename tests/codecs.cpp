#include "image.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <shlwapi.h>
#include <cmath>
#include <cstdio>
#include <filesystem>

using namespace photos;
namespace
{
struct Sample
{
    PCWSTR file;
    const GUID &decoder;
    bool dng = false;
};
void transforms(PCWSTR name, const GUID &type)
{
    MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, type};
    IMFActivate **found = nullptr;
    UINT32 count = 0;
    HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL, &input, nullptr, &found, &count);
    wprintf(L"MF %ls decoder candidates=%u hr=%08lx\n", name, count, hr);
    for (UINT32 i = 0; i < count; i++)
        found[i]->Release();
    CoTaskMemFree(found);
}
struct Result
{
    UINT w = 0, h = 0;
    GUID format{};
    DWORD color = 0;
    bool embedded = false;
};
Result readPixels(IWICBitmapDecoder *decoder, PCWSTR &stage)
{
    Result r;
    stage = L"container";
    checkHR(decoder->GetContainerFormat(&r.format));
    ComPtr<IWICBitmapFrameDecode> frame;
    stage = L"frame";
    checkHR(decoder->GetFrame(0, &frame));
    stage = L"dimensions";
    checkHR(frame->GetSize(&r.w, &r.h));
    if (!r.w || !r.h || r.w > 512 || r.h > 512)
        throw E_INVALIDARG;
    ComPtr<IWICBitmapSource> src;
    stage = L"convert";
    checkHR(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, frame.Get(), &src));
    vector<DWORD> pixels(size_t(r.w) * r.h);
    stage = L"pixels";
    checkHR(src->CopyPixels(nullptr, r.w * 4, r.w * r.h * 4, reinterpret_cast<BYTE *>(pixels.data())));
    r.color = pixels[(r.h / 2) * r.w + r.w / 2];
    r.embedded = r.format == GUID_ContainerFormatAdng;
    return r;
}
// Direct WIC path. Does not call the viewer's decode routine.
HRESULT wic(IWICImagingFactory *factory, const wstring &path, const GUID *clsid, PCWSTR name, Result &result)
{
    PCWSTR stage = L"CreateDecoderFromFilename";
    try
    {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IStream> stream;
        if (!clsid)
        {
            checkHR(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                       WICDecodeMetadataCacheOnDemand, &decoder));
        }
        else
        {
            stage = L"stream";
            checkHR(
                SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, nullptr, &stream));
            if (*clsid == GUID_NULL)
            {
                stage = L"CreateDecoderFromStream";
                checkHR(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                         &decoder));
            }
            else
            {
                stage = L"CoCreateInstance";
                checkHR(CoCreateInstance(*clsid, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder)));
                stage = L"Initialize";
                checkHR(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand));
            }
        }
        result = readPixels(decoder.Get(), stage);
        wprintf(L" %ls %ux%u %08lx %ls\n", name, result.w, result.h, result.color,
                result.embedded                             ? L"ADNG preview"
                : result.format == GUID_ContainerFormatTiff ? L"TIFF"
                : result.format == GUID_ContainerFormatRaw  ? L"RAW"
                                                            : L"");
        return S_OK;
    }
    catch (HRESULT e)
    {
        wprintf(L" %ls %ls %08lx\n", name, stage, e);
        return e;
    }
}
bool compare(IWICImagingFactory *f, const wstring &path, const Sample &sample)
{
    wprintf(L"%ls\n", sample.file);
    Result automatic, other;
    HRESULT hr = wic(f, path, nullptr, L"file", automatic);
    wic(f, path, &GUID_NULL, L"stream", other);
    wic(f, path, &sample.decoder, L"explicit", other);
    if (sample.dng)
        wic(f, path, &CLSID_WICRAWDecoder, L"raw-extension", other);
    PCWSTR stage = L"decode";
    try
    {
        auto image = decode(path);
        stage = L"thumbnail";
        auto thumb = decode(path, 0, 64);
        DWORD p = image->frames[0].pixels[(image->height / 2) * image->width + image->width / 2];
        bool same = SUCCEEDED(hr) && image->width == automatic.w && image->height == automatic.h &&
                    p == automatic.color && image->container == automatic.format && thumb->width == 64 &&
                    thumb->height == 48 && image->preview == automatic.embedded;
        bool expected =
            sample.dng && !automatic.embedded
                ? (automatic.format == GUID_ContainerFormatRaw && automatic.w == 128 && automatic.h == 96)
                : (automatic.w == (sample.dng ? 96u : 128u) && automatic.h == (sample.dng ? 72u : 96u) &&
                   abs(int((p >> 16) & 255) - 32) <= 10 && abs(int((p >> 8) & 255) - 112) <= 10 &&
                   abs(int(p & 255) - 204) <= 10);
        wprintf(L" viewer %ux%u thumbnail=%ux%u %ls\n", image->width, image->height, thumb->width, thumb->height,
                same && expected ? L"MATCH" : L"CHECK OUTPUT");
        return same && expected;
    }
    catch (HRESULT e)
    {
        wprintf(L" viewer %ls %08lx %ls\n", stage, e, e == hr ? L"same failure" : L"CHECK DIFFERENCE");
        return false;
    }
}
} // namespace
int wmain(int argc, wchar_t **argv)
{
    if (argc != 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int rc = 0;
    try
    {
        if (SUCCEEDED(MFStartup(MF_VERSION)))
        {
            transforms(L"H264", MFVideoFormat_H264);
            transforms(L"HEVC", MFVideoFormat_HEVC);
            transforms(L"AV1", MFVideoFormat_AV1);
            MFShutdown();
        }
        else
            wprintf(L"MFStartup unavailable\n");
        ComPtr<IWICImagingFactory> f;
        checkHR(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
        ComPtr<IEnumUnknown> components;
        checkHR(f->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, &components));
        ComPtr<IUnknown> item;
        while (components->Next(1, &item, nullptr) == S_OK)
        {
            ComPtr<IWICBitmapCodecInfo> info;
            if (SUCCEEDED(item.As(&info)))
            {
                WCHAR name[256]{}, ext[2048]{};
                UINT n = 0;
                info->GetFriendlyName(256, name, &n);
                info->GetFileExtensions(2048, ext, &n);
                wprintf(L"WIC %ls %ls\n", name, ext);
            }
            item.Reset();
        }
        auto base = std::filesystem::absolute(argv[1]).make_preferred();
        const Sample samples[] = {
            {L"control.png", CLSID_WICPngDecoder},       {L"control.jpg", CLSID_WICJpegDecoder},
            {L"color.webp", CLSID_WICWebpDecoder},       {L"color.avif", CLSID_WICHeifDecoder},
            {L"color.heic", CLSID_WICHeifDecoder},       {L"sensor.dng", CLSID_WICAdngDecoder, true},
            {L"preview.dng", CLSID_WICAdngDecoder, true}};
        for (auto &sample : samples)
        {
            auto path = base / sample.file;
            if (!std::filesystem::is_regular_file(path))
            {
                wprintf(L"MISSING %ls\n", sample.file);
                rc = 2;
                continue;
            }
            if (!compare(f.Get(), path.wstring(), sample) && !rc)
                rc = 1;
        }
    }
    catch (HRESULT e)
    {
        wprintf(L"Factory error %08lx\n", e);
        rc = 2;
    }
    catch (...)
    {
        rc = 2;
    }
    CoUninitialize();
    return rc;
}
