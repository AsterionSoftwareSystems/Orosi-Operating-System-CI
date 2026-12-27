#include "image.hpp"
#include <cstdio>
#include <chrono>
#include <filesystem>
using namespace photos;
using namespace std::chrono;
void expect(bool ok, const char *label)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok)
        throw E_FAIL;
}
template <class Fn> bool fails(Fn fn)
{
    try
    {
        fn();
    }
    catch (HRESULT hr)
    {
        return FAILED(hr);
    }
    return false;
}
int wmain(int argc, wchar_t **argv)
{
    if (argc < 2 || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    int result = 0;
    try
    {
        auto ico = decode(argv[1]);
        expect(ico->width == 256 && ico->height == 256, "ICO largest frame");
        expect(decode(argv[1], 0, 64)->width == 64, "Thumbnail dimensions");
        expect(fails([&] { decode(argv[1], 0, 0, [] { return true; }); }), "Cancellation");
        if (argc > 2)
        {
            auto dir = std::filesystem::absolute(argv[2]).make_preferred();
            auto read = [&](const wchar_t *path, UINT page = 0) { return decode((dir / path).wstring(), page); };
            expect(read(L"ordinary.bmp")->width == 96, "BMP");
            auto png = read(L"alpha.png");
            expect(png->frames.front().pixels[0] == 0x80800000, "PNG premultiplication");
            expect(fails([&] { read(L"broken.png"); }), "Truncation");
            auto tif = read(L"two.tiff");
            expect(tif->pages == 2 && read(L"two.tiff", 1)->frames[0].pixels[0] != tif->frames[0].pixels[0],
                   "TIFF pages");
            expect(fails([&] { read(L"two.tiff", 2); }), "TIFF page bound");
            auto gif = read(L"loop.gif");
            expect(gif->frames.size() == 2 && gif->frames[0].ms == 80 && gif->frames[1].ms == 150 &&
                       gif->plays == 0,
                   "GIF timing and loop");
            auto jpg = read(L"portrait.jpg");
            expect(jpg->width == 64 && jpg->height == 96, "EXIF rotation");
            expect(jpg->info.contains(L"Orosi Test"), "Camera metadata");
            expect(jpg->info.contains(L"ICC"), "ICC transform");
            auto large = read(L"large.jpg");
            expect(large->preview && large->width <= 8192 && large->width * large->height <= 32000000,
                   "Large image preview");
            auto list = siblings((dir / L"alpha.png").wstring(), [] { return false; });
            expect(list.size() >= 7, "Folder enumeration");
            printf("Optional WebP %s\n", fails([&] { read(L"optional.webp"); }) ? "unavailable" : "decoded");
        }
        if (argc > 3)
        {
            for (int i = 0; i < 5; i++)
            {
                auto start = steady_clock::now();
                auto img = decode(argv[3]);
                printf("Decode %ux%u %lld ms\n", img->width, img->height,
                       duration_cast<milliseconds>(steady_clock::now() - start).count());
            }
        }
    }
    catch (HRESULT hr)
    {
        printf("HRESULT 0x%08lx\n", hr);
        result = 1;
    }
    CoUninitialize();
    return result;
}
