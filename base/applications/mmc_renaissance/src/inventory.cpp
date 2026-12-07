#include "console.hpp"
#include <memory>
#include <algorithm>
namespace orosi {
void appendRegistrations(Rows& rows){
    // Registry layout used by mmc_new's snap-in discovery. Managed snap-ins also use an FX: prefix.
    HKEY key{};auto rc=RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\MMC\\SnapIns",0,KEY_READ,&key);
    if(rc==ERROR_FILE_NOT_FOUND)return;
    if(rc!=ERROR_SUCCESS)throw Failure{L"MMC snap-in registration",DWORD(rc),false};
    struct Key{HKEY k;~Key(){RegCloseKey(k);}} close{key};
    for(DWORD i=0;i<4096;++i){wchar_t sub[260]{};DWORD n=260;
        rc=RegEnumKeyExW(key,i,sub,&n,nullptr,nullptr,nullptr,nullptr);
        if(rc==ERROR_NO_MORE_ITEMS)break;
        if(rc!=ERROR_SUCCESS)throw Failure{L"Enumerate registered snap-ins",DWORD(rc),false};
        wchar_t name[512]{};DWORD bytes=sizeof(name);
        if(RegGetValueW(key,sub,L"NameString",RRF_RT_REG_SZ,nullptr,name,&bytes)!=ERROR_SUCCESS)name[0]=0;
        rows.push_back({name[0]?name:sub,L"Registered MMC snap-in",sub});
    }
}
void appendVolumes(Rows& rows,const std::function<bool()>& stop){
    wchar_t volume[MAX_PATH]{};auto h=FindFirstVolumeW(volume,MAX_PATH);
    if(h==INVALID_HANDLE_VALUE){wincheck(false,L"Enumerate local volumes");}
    struct Find{HANDLE h;~Find(){FindVolumeClose(h);}} close{h};
    do{
        if(stop())throw Failure{L"Volume enumeration",ERROR_CANCELLED,false};
        DWORD needed=0;std::vector<wchar_t> paths(512);
        if(!GetVolumePathNamesForVolumeNameW(volume,paths.data(),DWORD(paths.size()),&needed)){
            if(GetLastError()==ERROR_MORE_DATA&&needed<65536){paths.resize(needed);if(!GetVolumePathNamesForVolumeNameW(volume,paths.data(),needed,&needed))paths[0]=0;}
            else paths[0]=0;
        }
        Text mounts;for(auto p=paths.data();*p;p+=wcslen(p)+1){if(!mounts.empty())mounts+=L", ";mounts+=p;}
        rows.push_back({volume,L"Volume",mounts});
        if(rows.size()>=4096)return;
    }while(FindNextVolumeW(h,volume,MAX_PATH));
    if(GetLastError()!=ERROR_NO_MORE_FILES)wincheck(false,L"Read local volume");
}
}