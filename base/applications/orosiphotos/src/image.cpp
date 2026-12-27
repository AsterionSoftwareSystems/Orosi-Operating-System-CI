#include "image.hpp"
#include <shlobj.h>
#include <shlwapi.h>
#include <propvarutil.h>
#include <propsys.h>
#include <format>
#include <cmath>
#include <algorithm>
namespace photos
{
void checkHR(HRESULT hr)
{
    if (FAILED(hr))
        throw hr;
}
wstring folder(const wstring &path)
{
    return path.substr(0, path.find_last_of(L"\\/") + 1);
}
vector<wstring> siblings(const wstring &path, Cancel cancel)
{
    auto dir = folder(path);
    vector<wstring> out{path};
    WIN32_FIND_DATA data{};
    HANDLE h = FindFirstFileEx((dir + L"*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    struct Close
    {
        HANDLE h;
        ~Close()
        {
            FindClose(h);
        }
    } close{h};

    size_t chars = 0;
    do
    {
        if (cancel())
            return {};
        if (data.dwFileAttributes &
            (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        if (PathMatchSpec(data.cFileName, formats))
        {
            auto full = dir + data.cFileName;
            if (_wcsicmp(path.c_str(), full.c_str()) != 0)
            {
                chars += full.size();
                out.push_back(std::move(full));
                if (out.size() >= 50000 || chars > 8000000)
                    break;
            }
        }
    } while (FindNextFile(h, &data));
    std::sort(out.begin(), out.end(), [](auto &a, auto &b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    return out;
}
struct Value : PROPVARIANT
{
    Value()
    {
        PropVariantInit(static_cast<PROPVARIANT *>(this));
    }
    ~Value()
    {
        PropVariantClear(this);
    }
};
static UINT number(IWICMetadataQueryReader *r, PCWSTR key, UINT fallback = 0)
{
    Value v;
    if (!r || FAILED(r->GetMetadataByName(key, &v)))
        return fallback;
    return PropVariantToUInt32WithDefault(v, fallback);
}
static wstring describe(const wstring &path, Image &im, bool icc)
{
    wstring s = PathFindFileName(path.c_str());
    s += std::format(L"\r\n{} × {}   ·   {:.2f} MP\r\n", im.originalWidth, im.originalHeight,
                     im.originalWidth * double(im.originalHeight) / 1e6);
    if (icc)
        s += L"ICC → sRGB\r\n";
    if (im.preview && (im.width != im.originalWidth || im.height != im.originalHeight))
        s += std::format(L"Preview {} × {}\r\n", im.width, im.height);
    ComPtr<IPropertyStore> store;
    if (SUCCEEDED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_BESTEFFORT, IID_PPV_ARGS(&store))))
    {
        for (auto name : {L"System.ItemTypeText",
                          L"System.Size",
                          L"System.DateCreated",
                          L"System.DateModified",
                          L"System.Photo.DateTaken",
                          L"System.Photo.CameraManufacturer",
                          L"System.Photo.CameraModel",
                          L"System.Photo.LensManufacturer",
                          L"System.Photo.LensModel",
                          L"System.Photo.ISOSpeed",
                          L"System.Photo.FNumber",
                          L"System.Photo.ExposureTime",
                          L"System.Photo.FocalLength",
                          L"System.Photo.ExposureBias",
                          L"System.Image.ColorSpace",
                          L"System.GPS.Latitude",
                          L"System.GPS.LatitudeRef",
                          L"System.GPS.Longitude",
                          L"System.GPS.LongitudeRef",
                          L"System.GPS.Altitude",
                          L"System.Title",
                          L"System.Author",
                          L"System.Keywords",
                          L"System.Copyright",
                          L"System.Comment"})
        {
            PROPERTYKEY k{};
            Value v;
            WCHAR buf[512]{};
            if (FAILED(PSGetPropertyKeyFromName(name, &k)) || FAILED(store->GetValue(k, &v)) || v.vt == VT_EMPTY ||
                FAILED(PSFormatForDisplay(k, v, PDFF_DEFAULT, buf, 512)) || !*buf)
                continue;
            ComPtr<IPropertyDescription> d;
            PWSTR title = nullptr;
            if (SUCCEEDED(PSGetPropertyDescription(k, IID_PPV_ARGS(&d))))
                d->GetDisplayName(&title);
            s += L"\r\n";
            s += title ? title : wcsrchr(name, '.') + 1;
            CoTaskMemFree(title);
            s += L"\r\n";
            s += buf;
            s += L"\r\n";
        }
    }
    return s;
}
static void valid(UINT w, UINT h)
{
    if (!w || !h || w > 65535 || h > 65535 || UINT64(w) * h > 160000000)
        throw WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
}
Picture decode(const wstring &path, UINT page, UINT thumb, Cancel cancel, bool prefetch)
{
    if (thumb > 512)
        throw E_INVALIDARG;
    auto poll = [&] {
        if (cancel())
            throw E_ABORT;
    };
    poll();
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesEx(path.c_str(), GetFileExInfoStandard, &attr))
        throw HRESULT_FROM_WIN32(GetLastError());
    if (attr.nFileSizeHigh || attr.nFileSizeLow > 1024u * 1024 * 1024)
        throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    ComPtr<IWICImagingFactory> f;
    checkHR(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
    ComPtr<IWICBitmapDecoder> d;
    checkHR(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &d));
    GUID format{};
    UINT n = 0;
    checkHR(d->GetContainerFormat(&format));
    checkHR(d->GetFrameCount(&n));
    if (!n || page >= n || n > 100000)
        throw WINCODEC_ERR_BADIMAGE;
    bool gif = format == GUID_ContainerFormatGif;
    auto im = std::make_shared<Image>();
    im->container = format;
    // The native ADNG decoder exposes a rendered IFD, not the sensor data.
    im->preview = format == GUID_ContainerFormatAdng;
    im->modified = attr.ftLastWriteTime;
    im->fileBytes = attr.nFileSizeLow;
    if (format == GUID_ContainerFormatTiff)
        im->pages = n;
    if (format == GUID_ContainerFormatIco)
    {
        UINT best = 0;
        for (UINT i = 0; i < std::min(n, 256u); i++)
        {
            poll();
            ComPtr<IWICBitmapFrameDecode> icon;
            UINT x = 0, y = 0;
            if (SUCCEEDED(d->GetFrame(i, &icon)) && SUCCEEDED(icon->GetSize(&x, &y)) && x <= 1024 && y <= 1024 &&
                x * y > best)
            {
                best = x * y;
                page = i;
            }
        }
    }
    UINT count = gif && !thumb ? n : 1;
    if (prefetch && count > 1)
        throw E_ABORT;
    if (count > 2048)
        throw WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
    vector<DWORD> canvas;
    if (gif)
    {
        ComPtr<IWICMetadataQueryReader> r;
        checkHR(d->GetMetadataQueryReader(&r));
        im->width = number(r.Get(), L"/logscrdesc/Width");
        im->height = number(r.Get(), L"/logscrdesc/Height");
        valid(im->width, im->height);
        size_t pixels = size_t(im->width) * im->height;
        if (pixels * (count + 3ull) > 48ull * 1024 * 1024)
            throw WINCODEC_ERR_IMAGESIZEOUTOFRANGE;
        canvas.resize(pixels);
        im->plays = 1;
        Value loop;
        if (SUCCEEDED(r->GetMetadataByName(L"/appext/Data", &loop)) && loop.vt == (VT_VECTOR | VT_UI1) &&
            loop.caub.cElems >= 4)
        {
            auto b = loop.caub.pElems;
            if (b[0] == 3 && b[1] == 1)
            {
                UINT repeats = b[2] + 256 * b[3];
                im->plays = repeats ? repeats + 1 : 0;
            }
        }
    }
    bool icc = false;
    for (UINT i = 0; i < count; i++)
    {
        poll();
        ComPtr<IWICBitmapFrameDecode> frame;
        checkHR(d->GetFrame(page + i, &frame));
        UINT w, h;
        checkHR(frame->GetSize(&w, &h));
        valid(w, h);
        if (prefetch && UINT64(w) * h > 12000000)
            throw E_ABORT;
        if (gif && (w > im->width || h > im->height))
            throw WINCODEC_ERR_BADIMAGE;
        ComPtr<IWICMetadataQueryReader> r;
        frame->GetMetadataQueryReader(&r);
        ComPtr<IWICBitmapSource> src = frame;
        UINT orientation = number(r.Get(), L"/app1/ifd/{ushort=274}", number(r.Get(), L"/ifd/{ushort=274}", 1));
        if (!gif && orientation >= 2 && orientation <= 8)
        {
            constexpr int ops[] = {0, 0, 8, 2, 16, 1 | 8, 1, 1 | 16, 3};
            ComPtr<IWICBitmapFlipRotator> rot;
            checkHR(f->CreateBitmapFlipRotator(&rot));
            checkHR(rot->Initialize(src.Get(), WICBitmapTransformOptions(ops[orientation])));
            src = rot;
            checkHR(src->GetSize(&w, &h));
        }
        im->originalWidth = gif ? im->width : w;
        im->originalHeight = gif ? im->height : h;
        double factor =
            std::min({1., (thumb ? double(thumb) : 8192.) / std::max(im->originalWidth, im->originalHeight),
                      std::sqrt(32000000. / (double(w) * h))});
        if (factor < 1 && !gif)
        {
            im->preview |= !thumb;
            w = std::max(1u, UINT(w * factor));
            h = std::max(1u, UINT(h * factor));
            ComPtr<IWICBitmapScaler> scale;
            checkHR(f->CreateBitmapScaler(&scale));
            checkHR(scale->Initialize(src.Get(), w, h, WICBitmapInterpolationModeFant));
            src = scale;
        }
        poll();
        ComPtr<IWICColorContext> from, to;
        UINT actual = 0;
        if (!gif && SUCCEEDED(f->CreateColorContext(&from)) &&
            SUCCEEDED(frame->GetColorContexts(1, from.GetAddressOf(), &actual)) && actual == 1 &&
            SUCCEEDED(f->CreateColorContext(&to)) && SUCCEEDED(to->InitializeFromExifColorSpace(1)))
        {
            ComPtr<IWICColorTransform> transform;
            if (SUCCEEDED(f->CreateColorTransformer(&transform)) &&
                SUCCEEDED(transform->Initialize(src.Get(), from.Get(), to.Get(), GUID_WICPixelFormat32bppBGRA)))
            {
                src = transform;
                icc = true;
            }
        }
        ComPtr<IWICBitmapSource> converted;
        checkHR(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, src.Get(), &converted));
        Frame out;
        out.pixels.resize(size_t(w) * h);
        for (UINT row = 0; row < h; row += 256)
        {
            poll();
            UINT rows = std::min(256u, h - row);
            WICRect rect{0, int(row), int(w), int(rows)};
            checkHR(converted->CopyPixels(&rect, w * 4, w * rows * 4,
                                          reinterpret_cast<BYTE *>(out.pixels.data() + row * w)));
        }
        if (gif)
        {
            UINT x = number(r.Get(), L"/imgdesc/Left"), y = number(r.Get(), L"/imgdesc/Top");
            if (w > im->width || h > im->height || x > im->width - w || y > im->height - h)
                throw WINCODEC_ERR_BADIMAGE;
            UINT delay = number(r.Get(), L"/grctlext/Delay"), disposal = number(r.Get(), L"/grctlext/Disposal");
            out.ms = delay < 2 ? 100 : delay * 10;
            vector<DWORD> composed = canvas;
            for (UINT j = 0; j < h; j++)
                for (UINT k = 0; k < w; k++)
                {
                    auto p = out.pixels[j * w + k];
                    if (p >> 24)
                        composed[(y + j) * im->width + x + k] = p;
                }
            if (disposal == 2)
            {
                for (UINT j = 0; j < h; j++)
                    std::fill_n(canvas.begin() + (y + j) * im->width + x, w, 0);
            }
            else if (disposal != 3)
                canvas = composed;
            out.pixels = std::move(composed);
            if (thumb && factor < 1)
            {
                UINT tw = std::max(1u, UINT(im->width * factor)), th = std::max(1u, UINT(im->height * factor));
                for (UINT j = 0; j < th; j++)
                    for (UINT k = 0; k < tw; k++)
                        out.pixels[j * tw + k] = out.pixels[(j * im->height / th) * im->width + k * im->width / tw];
                out.pixels.resize(tw * th);
                out.pixels.shrink_to_fit();
                im->width = tw;
                im->height = th;
            }
        }
        else
        {
            im->width = w;
            im->height = h;
        }
        im->frames.push_back(std::move(out));
    }
    poll();
    if (!thumb)
        im->info = describe(path, *im, icc);
    return im;
}
} // namespace photos
