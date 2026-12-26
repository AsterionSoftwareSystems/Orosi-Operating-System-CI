#include "image.hpp"
#include <shlobj.h>
#include <shlwapi.h>
#include <propkey.h>
#include <propvarutil.h>

using namespace photos;
namespace
{
const wstring classes = L"Software\\Classes\\";
const wstring prog = L"Orosi.Photos.Image";
const wstring capabilities = L"Software\\Orosi\\Photos\\Capabilities";
const wstring registered = L"Software\\RegisteredApplications";
const wstring app = L"Applications\\OrosiPhotos.exe";
const wstring verb = L"SystemFileAssociations\\image\\shell\\OrosiPhotos";
const wstring action = L"\\shell\\open\\command";
struct Registration
{
    HKEY root;
    wstring path;
    void write(const wstring &key, PCWSTR name, const wstring &value)
    {
        auto rc = RegSetKeyValue(root, key.c_str(), name, REG_SZ, value.c_str(),
                                 DWORD((value.size() + 1) * sizeof(wchar_t)));
        checkHR(HRESULT_FROM_WIN32(rc));
    }
    wstring read(const wstring &key, PCWSTR name = nullptr)
    {
        wchar_t buf[32768]{};
        DWORD size = sizeof buf;
        LSTATUS rc = RegGetValue(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf, &size);
        if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND)
            return {};
        checkHR(HRESULT_FROM_WIN32(rc));
        return buf;
    }
    void removeEntry(const wstring &key, PCWSTR name = nullptr)
    {
        auto rc = name ? RegDeleteKeyValue(root, key.c_str(), name) : RegDeleteTree(root, key.c_str());
        if (rc != ERROR_FILE_NOT_FOUND && rc != ERROR_PATH_NOT_FOUND)
            checkHR(HRESULT_FROM_WIN32(rc));
    }
    void shortcut(const wstring &exe, bool remove)
    {

        ComPtr<IShellLink> link;
        checkHR(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)));
        ComPtr<IPersistFile> persist;
        checkHR(link.As(&persist));
        if (PathFileExists(path.c_str()))
        {
            checkHR(persist->Load(path.c_str(), STGM_READ));
            wchar_t existing[32768]{};
            checkHR(link->GetPath(existing, 32768, nullptr, SLGP_RAWPATH));
            if (_wcsicmp(existing, exe.c_str()))
                throw E_ACCESSDENIED;
            if (remove && !DeleteFile(path.c_str()))
                throw HRESULT_FROM_WIN32(GetLastError());
            return;
        }
        if (remove)
            return;
        checkHR(link->SetPath(exe.c_str()));
        checkHR(link->SetIconLocation(exe.c_str(), 0));
        ComPtr<IPropertyStore> store;
        checkHR(link.As(&store));
        PROPVARIANT id{};
        checkHR(InitPropVariantFromString(L"Orosi.Photos", &id));
        HRESULT hr = store->SetValue(PKEY_AppUserModel_ID, id);
        PropVariantClear(&id);
        checkHR(hr);
        checkHR(store->Commit());
        checkHR(persist->Save(path.c_str(), TRUE));
    }
    void apply(bool remove)
    {
        wchar_t buf[32768]{};
        auto size = GetModuleFileName(nullptr, buf, 32768);
        if (!size || size >= 32768)
            throw E_FAIL;
        wstring exe = buf, command = L"\"" + exe + L"\" \"%1\"", icon = L"\"" + exe + L"\",0";
        auto owner = read(capabilities, L"OrosiExecutable");
        if ((remove || !owner.empty()) && _wcsicmp(owner.c_str(), exe.c_str()))
            throw E_ACCESSDENIED;
        for (auto key : {classes + prog + action, classes + app + action, classes + verb + L"\\command"})
        {
            auto value = read(key);
            if (!value.empty() && value != command)
                throw E_ACCESSDENIED;
        }
        auto current = read(registered, L"Orosi Photos");
        if (!current.empty() && current != capabilities)
            throw E_ACCESSDENIED;
        shortcut(exe, remove);
        if (!remove)
        {
            write(capabilities, L"OrosiExecutable", exe);
            write(capabilities, L"ApplicationName", L"Orosi Photos");
            write(capabilities, L"ApplicationDescription", L"Orosi Photo Viewer");
            write(capabilities, L"ApplicationIcon", icon);
            write(classes + prog, nullptr, L"Orosi Photos");
            write(classes + prog + L"\\DefaultIcon", nullptr, icon);
            write(classes + prog + action, nullptr, command);
            write(classes + app, L"FriendlyAppName", L"Orosi Photos");
            write(classes + app + action, nullptr, command);
            write(classes + verb, nullptr, L"Orosi Photos");
            write(classes + verb, L"Icon", icon);
            write(classes + verb + L"\\command", nullptr, command);
            write(registered, L"Orosi Photos", capabilities);
        }
        for (auto ext :
             {L".jpg", L".jpeg", L".jpe", L".jfif", L".bmp", L".png", L".gif", L".tif", L".tiff", L".ico"})
        {
            auto key = classes + ext + L"\\OpenWithProgids";
            if (remove)
                removeEntry(key, prog.c_str());
            else
            {
                write(key, prog.c_str(), L"");
                write(capabilities + L"\\FileAssociations", ext, prog);
                write(classes + app + L"\\SupportedTypes", ext, L"");
            }
        }
        if (remove)
        {
            removeEntry(registered, L"Orosi Photos");
            removeEntry(classes + verb);
            removeEntry(classes + app);
            removeEntry(classes + prog);
            removeEntry(capabilities);
        }
    }
};
} // namespace

void registerViewer(bool remove)
{
    PWSTR dir = nullptr;
    checkHR(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &dir));
    wstring path = wstring(dir) + L"\\Orosi Photos.lnk";
    CoTaskMemFree(dir);
    Registration{HKEY_CURRENT_USER, path}.apply(remove);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
