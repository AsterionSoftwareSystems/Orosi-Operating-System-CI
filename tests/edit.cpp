#include "edit.hpp"
#include <filesystem>
#include <cstdio>
using namespace photos;
namespace fs = std::filesystem;
static void verify(bool value, const char *name)
{
    printf("%s %s\n", value ? "PASS" : "FAIL", name);
    if (!value)
        throw E_FAIL;
}
template <class F> bool rejected(F f)
{
    try
    {
        f();
        return false;
    }
    catch (HRESULT)
    {
        return true;
    }
}
static void suite(const fs::path &root)
{
    Image image;
    image.width = 3;
    image.height = 2;
    image.frames.push_back({{0xff110000, 0xff220000, 0xff330000, 0xff440000, 0xff550000, 0xff660000}, 0});
    EditState s;
    s.selectAspect(image, 0);
    auto original = s;
    s.rotate(image);
    verify(preview(image, s, 2, 3) == vector<DWORD>{0x440000, 0x110000, 0x550000, 0x220000, 0x660000, 0x330000},
           "Clockwise pixel order");
    for (int i = 0; i < 3; i++)
        s.rotate(image);
    verify(s == original, "Four quarter turns");
    s.mirror(image, true);
    verify(preview(image, s, 3, 2)[0] == 0x330000, "Horizontal flip");
    s.mirror(image, false);
    verify(preview(image, s, 3, 2)[0] == 0x660000, "Vertical flip");
    s = original;
    s.selectAspect(image, 2);
    verify(s.crop == Crop{0, 0, 2, 2}, "Centered square");
    s.crop = {1, 0, 2, 2};
    verify(preview(image, s, 2, 2, true) == vector<DWORD>{0x220000, 0x330000, 0x550000, 0x660000},
           "Adjustment preview samples crop only");
    s.selectAspect(image, 5);
    s.rotate(image);
    verify(s.aspect == 6 && s.crop == Crop{0, 0, 2, 3}, "Portrait ratio");
    s = original;
    s.adjustments[1] = 100;
    verify(preview(image, s, 3, 2)[0] == 0xffffff, "Brightness clamp");
    s = original;
    s.adjustments[2] = -100;
    verify(preview(image, s, 3, 2)[0] == 0x808080, "Contrast midpoint");
    s = original;
    s.adjustments[3] = -100;
    auto gray = preview(image, s, 3, 2)[0];
    verify(gray == ((gray & 255) * 0x010101), "Desaturation");
    s = original;
    s.adjustments[0] = 157;
    verify(preview(image, s, 3, 2) != preview(image, original, 3, 2), "Fine rotation");
    auto png = (root / L"crop.png").wstring(), jpg = (root / L"out.jpg").wstring();
    s = original;
    s.crop = {1, 0, 2, 2};
    exportImage(image, s, png, false);
    auto out = decode(png);
    verify(out->width == 2 && out->height == 2 &&
               out->frames[0].pixels == vector<DWORD>{0xff220000, 0xff330000, 0xff550000, 0xff660000},
           "PNG exact crop");
    verify(rejected([&] { exportImage(image, s, png, false); }), "Save copy refuses existing file");
    EditState changed;
    changed.selectAspect(*out, 0);
    changed.mirror(*out, true);
    exportImage(*out, changed, png, true);
    verify(decode(png)->frames[0].pixels[0] == 0xff330000, "Replace matching PNG");
    ++out->fileBytes;
    verify(rejected([&] { exportImage(*out, changed, png, true); }), "Reject stale overwrite");
    exportImage(image, s, jpg, false);
    auto jpeg = decode(jpg);
    verify(jpeg->width == 2 && jpeg->container == GUID_ContainerFormatJpeg, "JPEG export");
    HANDLE reader = CreateFile(jpg.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    verify(reader != INVALID_HANDLE_VALUE, "Lock JPEG fixture");
    bool locked = rejected([&] { exportImage(*jpeg, changed, jpg, true); });
    CloseHandle(reader);
    verify(locked && decode(jpg)->frames[0].pixels == jpeg->frames[0].pixels, "Locked JPEG remains intact");
    exportImage(*jpeg, changed, jpg, true);
    verify(decode(jpg)->height == 2, "JPEG overwrite");
    s.crop.x = 3;
    verify(rejected([&] { exportImage(image, s, (root / L"bad.png").wstring(), false); }), "Reject invalid crop");
    image.frames[0].pixels[0] = 0x80800000;
    exportImage(image, original, (root / L"alpha.png").wstring(), false);
    verify(decode((root / L"alpha.png").wstring())->frames[0].pixels[0] == 0x80800000, "Alpha round trip");
    for (auto &f : fs::directory_iterator(root))
        verify(f.path().extension() != L".tmp", "No staging file left");
}
int wmain()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 2;
    auto root = fs::temp_directory_path() / (L"OrosiEditTests-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(root))
        return 2;
    int rc = 0;
    try
    {
        suite(root);
    }
    catch (HRESULT hr)
    {
        printf("HRESULT %08lx\n", hr);
        rc = 1;
    }
    for (auto name : {L"crop.png", L"out.jpg", L"bad.png", L"alpha.png"})
        fs::remove(root / name);
    fs::remove(root);
    CoUninitialize();
    return rc;
}
