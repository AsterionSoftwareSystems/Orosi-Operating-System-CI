#include "../src/shell.cpp"
#include <cstdio>
#include <filesystem>
int wmain()
{
    if (FAILED(OleInitialize(nullptr)))
        return 2;
    auto suffix = std::to_wstring(GetCurrentProcessId());
    auto key = L"Software\\OrosiPhotosTest-" + suffix;
    auto path = std::filesystem::temp_directory_path() / (L"OrosiPhotosTest-" + suffix + L".lnk");
    if (std::filesystem::exists(path))
        return 3;
    HKEY root = nullptr;
    DWORD created = 0;
    auto status =
        RegCreateKeyEx(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &root, &created);
    if (status != ERROR_SUCCESS || created != REG_CREATED_NEW_KEY)
        return 4;
    int rc = 0;
    try
    {
        Registration test{root, path.wstring()};
        auto open = classes + L".jpg\\OpenWithProgids";
        test.write(classes + L".jpg", nullptr, L"Existing.Default");
        test.write(open, L"Existing.Application", L"preserve");
        test.apply(false);
        test.apply(false);
        if (!std::filesystem::exists(path) || test.read(registered, L"Orosi Photos") != capabilities ||
            test.read(capabilities + L"\\FileAssociations", L".jpg") != prog ||
            !test.read(classes + prog + action).ends_with(L"\" \"%1\""))
            throw E_FAIL;
        puts("PASS register, shortcut and upgrade");
        test.apply(true);
        if (std::filesystem::exists(path) || !test.read(registered, L"Orosi Photos").empty() ||
            !test.read(classes + prog + action).empty() || test.read(classes + L".jpg") != L"Existing.Default" ||
            test.read(open, L"Existing.Application") != L"preserve")
            throw E_FAIL;
        puts("PASS unregister and preserve existing handlers");
    }
    catch (HRESULT hr)
    {
        printf("Registration HRESULT 0x%08lx\n", hr);
        rc = 1;
    }
    if (std::filesystem::exists(path))
        DeleteFile(path.c_str());
    RegCloseKey(root);
    if (RegDeleteTree(HKEY_CURRENT_USER, key.c_str()) != ERROR_SUCCESS)
        rc = 1;
    OleUninitialize();
    return rc;
}
