#pragma once
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <vector>
#include <string>
#include <memory>
#include <functional>
using Microsoft::WRL::ComPtr;
using std::vector;
using std::wstring;
namespace photos
{
inline constexpr auto formats = L"*.jpg;*.jpeg;*.jpe;*.jfif;*.png;*.bmp;*.gif;*.tif;*.tiff;*.ico;*.webp;*.heif;*."
                                L"heic;*.avif;*.raw;*.dng;*.cr2;*.cr3;*.nef;*.arw;*.orf;*.rw2;*.raf;*.pef;*.srw";
struct Frame
{
    vector<DWORD> pixels;
    UINT ms = 0;
};
struct Image
{
    UINT width = 0, height = 0, originalWidth = 0, originalHeight = 0, pages = 1, plays = 0;
    vector<Frame> frames;
    wstring info;
    GUID container{};
    FILETIME modified{};
    DWORD fileBytes = 0;
    bool preview = false;
};
using Picture = std::shared_ptr<Image>;
using Cancel = std::function<bool()>;
void checkHR(HRESULT hr);
Picture decode(
    const wstring &path, UINT page = 0, UINT thumb = 0, Cancel cancel = [] { return false; },
    bool prefetch = false);
vector<wstring> siblings(const wstring &path, Cancel cancel);
wstring folder(const wstring &path);
} // namespace photos
