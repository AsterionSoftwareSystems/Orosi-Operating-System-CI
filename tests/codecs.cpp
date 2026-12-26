#include "image.hpp"
#include <cstdio>
#include <filesystem>
#include <cmath>

using namespace photos;
int wmain(int argc, wchar_t **argv)
{
    if (argc != 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int rc = 0;
    try
    {
        ComPtr<IWICImagingFactory> factory;
        checkHR(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
        ComPtr<IEnumUnknown> components;
        checkHR(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, &components));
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
        for (auto file : {L"color.webp", L"color.avif", L"color.heic", L"sensor.dng"})
        {
            auto path = base / file;
            if (!std::filesystem::is_regular_file(path))
            {
                wprintf(L"MISSING %ls\n", file);
                rc = 2;
                continue;
            }
            ComPtr<IWICBitmapDecoder> decoder;
            auto hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnDemand, &decoder);
            if (FAILED(hr))
            {
                wprintf(L"WIC CreateDecoderFromFilename %ls %08lx\n", file, hr);
                if (!rc)
                    rc = 1;
                continue;
            }
            try
            {
                checkHR(hr);
                GUID id{};
                checkHR(decoder->GetContainerFormat(&id));
                if (path.extension() == L".dng" && id == GUID_ContainerFormatTiff)
                {
                    wprintf(L"TIFF fallback, RAW not confirmed %ls\n", file);
                    if (!rc)
                        rc = 1;
                    continue;
                }
                decoder.Reset();
                auto image = decode(path.wstring());
                if (image->width != 128 || image->height != 96)
                    throw E_FAIL;
                DWORD p = image->frames[0].pixels[32 * 128 + 32];
                if (path.extension() != L".dng" &&
                    (abs(int((p >> 16) & 255) - 32) > 10 || abs(int((p >> 8) & 255) - 112) > 10 ||
                     abs(int(p & 255) - 204) > 10))
                    throw E_FAIL;
                if (decode(path.wstring(), 0, 64)->width != 64)
                    throw E_FAIL;
                wprintf(L"DECODED %ls 128x96 sample=%08lx\n", file, p);
            }
            catch (HRESULT e)
            {
                wprintf(L"Decode or verification failed %ls %08lx\n", file, e);
                if (!rc)
                    rc = 1;
            }
        }
    }
    catch (HRESULT e)
    {
        wprintf(L"Factory error %08lx\n", e);
        rc = 2;
    }
    CoUninitialize();
    return rc;
}
