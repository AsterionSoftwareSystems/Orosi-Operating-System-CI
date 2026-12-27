#include "edit.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <shlwapi.h>
#include <objbase.h>

namespace photos
{
double EditState::ratio(const Image &im) const
{
    constexpr double ratios[] = {0, 0, 1, 4. / 3, 3. / 4, 3. / 2, 2. / 3, 16. / 9, 9. / 16, 5. / 4, 4. / 5};
    if (aspect < 0 || aspect >= int(std::size(ratios)))
        throw E_INVALIDARG;
    return aspect == 1 ? double(width(im)) / height(im) : ratios[aspect];
}
void EditState::selectAspect(const Image &im, int index)
{
    aspect = index;
    int w = width(im), h = height(im);
    crop = {0, 0, w, h};
    double r = ratio(im);
    if (r > 0)
    {
        if (w > h * r)
            crop.w = std::max(1, int(std::round(h * r)));
        else
            crop.h = std::max(1, int(std::round(w / r)));
        crop.x = (w - crop.w) / 2;
        crop.y = (h - crop.h) / 2;
    }
}
void EditState::rotate(const Image &im)
{
    crop = {height(im) - crop.y - crop.h, crop.x, crop.h, crop.w};
    turns = (turns + 1) % 4;
    std::swap(flipX, flipY);
    if (aspect >= 3)
        aspect += (aspect % 2 ? 1 : -1);
}
void EditState::mirror(const Image &im, bool horizontal)
{
    if (horizontal)
    {
        flipX = !flipX;
        crop.x = width(im) - crop.w - crop.x;
    }
    else
    {
        flipY = !flipY;
        crop.y = height(im) - crop.h - crop.y;
    }
    adjustments[0] = -adjustments[0];
}

namespace
{
// Inverse mapping keeps quarter turns lossless. A fine rotation zooms just
// enough to avoid introducing empty triangular corners.
class Sampler
{
    const Image &im;
    const EditState &e;
    const DWORD *src;
    double cs, sn, bias, gain, sat;
    int w, h;

  public:
    Sampler(const Image &i, const EditState &state) : im(i), e(state), src(nullptr), w(e.width(i)), h(e.height(i))
    {
        if (i.preview || i.frames.size() != 1 || i.pages != 1 || w < 1 || h < 1 || uint64_t(w) * h > 32000000 ||
            i.frames[0].pixels.size() != size_t(w) * h || e.turns < 0 || e.turns > 3)
            throw E_INVALIDARG;
        src = i.frames[0].pixels.data();
        double theta = e.adjustments[0] * std::numbers::pi / 1800.;
        double z = std::cos(theta) + std::abs(std::sin(theta)) * std::max(double(w) / h, double(h) / w);
        cs = std::cos(theta) / z;
        sn = std::sin(theta) / z;
        gain = 1 + e.adjustments[2] * .01;
        bias = .5 * (1 - gain) + e.adjustments[1] * .01;
        sat = 1 + e.adjustments[3] * .01;
    }
    DWORD operator()(double x, double y) const
    {
        double u = x - (w - 1) * .5, v = y - (h - 1) * .5;
        double a = (cs * u + sn * v) * (e.flipX ? -1 : 1), b = (cs * v - sn * u) * (e.flipY ? -1 : 1);
        switch (e.turns)
        {
        case 1:
            x = b;
            y = -a;
            break;
        case 2:
            x = -a;
            y = -b;
            break;
        case 3:
            x = -b;
            y = a;
            break;
        default:
            x = a;
            y = b;
        }
        int iw = int(im.width), ih = int(im.height);
        x = std::clamp(x + (iw - 1) * .5, 0., double(iw - 1));
        y = std::clamp(y + (ih - 1) * .5, 0., double(ih - 1));
        int ix = int(x), iy = int(y), nx = std::min(ix + 1, iw - 1), ny = std::min(iy + 1, ih - 1);
        double fx = x - ix, fy = y - iy;
        DWORD p = src[iy * iw + ix], q = src[iy * iw + nx], r = src[ny * iw + ix], s = src[ny * iw + nx];
        if (!fx && !fy && !bias && gain == 1 && sat == 1)
            return p;
        auto channel = [&](int shift) {
            auto c = [&](DWORD d) { return double((d >> shift) & 255); };
            return (c(p) * (1 - fx) + c(q) * fx) * (1 - fy) + (c(r) * (1 - fx) + c(s) * fx) * fy;
        };
        double alpha = std::round(channel(24)), red = channel(16), green = channel(8), blue = channel(0);
        double gray = red * .2126 + green * .7152 + blue * .0722;
        auto adjust = [&](double c) {
            return DWORD(std::clamp((gray + (c - gray) * sat) * gain + bias * alpha, 0., alpha) + .5);
        };
        return (DWORD(alpha) << 24) | (adjust(red) << 16) | (adjust(green) << 8) | adjust(blue);
    }
};

void encode(IStream *out, const Image &image, const EditState &state, bool png)
{
    Sampler sample(image, state);
    auto [x, y, w, h] = state.crop;
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x > state.width(image) - w || y > state.height(image) - h)
        throw E_INVALIDARG;
    ComPtr<IWICImagingFactory> factory;
    checkHR(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmapEncoder> encoder;
    checkHR(factory->CreateEncoder(png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, nullptr, &encoder));
    checkHR(encoder->Initialize(out, WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    checkHR(encoder->CreateNewFrame(&frame, &options));
    if (!png && options)
    {
        wchar_t name[] = L"ImageQuality";
        PROPBAG2 option{};
        option.pstrName = name;
        VARIANT quality{};
        quality.vt = VT_R4;
        quality.fltVal = .95f;
        checkHR(options->Write(1, &option, &quality));
    }
    checkHR(frame->Initialize(options.Get()));
    checkHR(frame->SetSize(w, h));
    auto wanted = png ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    auto fmt = wanted;
    checkHR(frame->SetPixelFormat(&fmt));
    if (fmt != wanted)
        throw WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    UINT stride = w * (png ? 4 : 3);
    vector<BYTE> rows(size_t(stride) * 16);
    for (int row = 0; row < h; row += 16)
    {
        int lines = std::min(h - row, 16);
        BYTE *ptr = rows.data();
        for (int j = 0; j < lines; j++)
            for (int i = 0; i < w; i++)
            {
                DWORD p = sample(x + i, y + j + row);
                UINT alpha = p >> 24;
                for (int shift : {0, 8, 16})
                {
                    UINT c = (p >> shift) & 255;
                    *ptr++ = BYTE(png ? (alpha ? (c * 255 + alpha / 2) / alpha : 0) : c + 255 - alpha);
                }
                if (png)
                    *ptr++ = BYTE(alpha);
            }
        checkHR(frame->WritePixels(lines, stride, lines * stride, rows.data()));
    }
    checkHR(frame->Commit());
    checkHR(encoder->Commit());
}
} // namespace
vector<DWORD> preview(const Image &im, const EditState &state, int w, int h, bool cropped)
{
    if (w <= 0 || h <= 0 || uint64_t(w) * h > 2000000)
        throw E_INVALIDARG;
    Sampler sample(im, state);
    vector<DWORD> out(size_t(w) * h);
    auto region = cropped ? state.crop : Crop{0, 0, state.width(im), state.height(im)};
    double sx = region.w / double(w), sy = region.h / double(h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            DWORD p = sample(region.x + (x + .5) * sx - .5, region.y + (y + .5) * sy - .5);
            DWORD bg = ((x / 10 + y / 10) % 2 ? 170 : 215) * (255 - (p >> 24)) / 255;
            out[y * w + x] = (p & 0xffffff) + bg * 0x10101;
        }
    return out;
}
void exportImage(const Image &image, const EditState &state, const wstring &destination, bool replace)
{
    auto ext = PathFindExtension(destination.c_str());
    bool png = !_wcsicmp(ext, L".png");
    if (!png && _wcsicmp(ext, L".jpg") && _wcsicmp(ext, L".jpeg"))
        throw E_INVALIDARG;
    auto dir = folder(destination);
    if (dir.empty() || destination.substr(dir.size()).find(L':') != wstring::npos)
        throw E_INVALIDARG;
    GUID guid{};
    checkHR(CoCreateGuid(&guid));
    wchar_t token[40]{};
    if (!StringFromGUID2(guid, token, 40))
        throw E_FAIL;
    wstring temp = dir + token + L".tmp";
    ComPtr<IStream> stream;
    checkHR(SHCreateStreamOnFileEx(temp.c_str(), STGM_WRITE | STGM_SHARE_EXCLUSIVE | STGM_FAILIFTHERE,
                                   FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream));
    try
    {
        encode(stream.Get(), image, state, png);
        checkHR(stream->Commit(STGC_DEFAULT));
        stream.Reset();
        if (!replace)
        {
            if (!MoveFileEx(temp.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
                throw HRESULT_FROM_WIN32(GetLastError());
            return;
        }
        // Short-lived readers can prevent replacement. Recheck the original on every attempt.
        for (unsigned attempt = 0; attempt < 4; ++attempt)
        {
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (image.container != (png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg) ||
                !GetFileAttributesEx(destination.c_str(), GetFileExInfoStandard, &data) ||
                data.dwFileAttributes &
                    (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY) ||
                data.nFileSizeHigh || data.nFileSizeLow != image.fileBytes ||
                CompareFileTime(&data.ftLastWriteTime, &image.modified))
                throw HRESULT_FROM_WIN32(ERROR_FILE_INVALID);
            if (ReplaceFile(destination.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr))
                return;
            DWORD error = GetLastError();
            if (attempt == 3 || (error != ERROR_UNABLE_TO_REMOVE_REPLACED && error != ERROR_SHARING_VIOLATION))
                throw HRESULT_FROM_WIN32(error);
            Sleep(20u << attempt);
        }
    }
    catch (...)
    {
        stream.Reset();
        DeleteFile(temp.c_str());
        throw;
    }
}
} // namespace photos
