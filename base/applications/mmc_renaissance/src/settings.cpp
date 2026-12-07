// SPDX-License-Identifier: GPL-3.0-or-later
#include "console.hpp"
#include <lm.h>
#include <gpedit.h>
#include <wrl/client.h>
#include <algorithm>

namespace orosi {
namespace {
void netCheck(DWORD e,const wchar_t* operation){if(e)throw Failure{operation,e,false};}
struct NetBuffer { LPBYTE p{};~NetBuffer(){if(p)NetApiBufferFree(p);} };
struct Handle {SC_HANDLE h;~Handle(){if(h)CloseServiceHandle(h);} };
struct Key {HKEY h{};~Key(){if(h)RegCloseKey(h);} };
unsigned integer(const Text& text,unsigned maximum){
    if(text.empty()||text.size()>10)throw Failure{L"Expected a nonnegative integer",ERROR_INVALID_DATA,false};
    unsigned n=0;
    for(wchar_t c:text){if(c<L'0'||c>L'9'||unsigned(c-L'0')>maximum||n>(maximum-unsigned(c-L'0'))/10)
        throw Failure{L"Value outside allowed range",ERROR_INVALID_DATA,false};n=n*10+unsigned(c-L'0');}
    return n;
}
Text setting(Module module,const Target& target,const Row& row,const Text* next){
    Text server=L"\\\\"+target.machine;auto host=target.machine.empty()?nullptr:server.data();DWORD param=0;
    if(module==Module::Configuration&&row.type==L"Boot configuration"&&target.machine.empty())return bootSetting(row,next);
    if(module==Module::Services||module==Module::Configuration){
        Handle manager{OpenSCManagerW(host,nullptr,SC_MANAGER_CONNECT)};wincheck(manager.h!=nullptr,L"Connect to SCM");
        Handle service{OpenServiceW(manager.h,row.name.c_str(),next?SERVICE_CHANGE_CONFIG:SERVICE_QUERY_CONFIG)};wincheck(service.h!=nullptr,L"Open service configuration");
        static const wchar_t* modes[]={L"Boot",L"System",L"Automatic",L"Manual",L"Disabled"};
        if(next){DWORD type=0;while(type<std::size(modes)&&*next!=modes[type])++type;
            if(type<SERVICE_AUTO_START||type>SERVICE_DISABLED)throw Failure{L"Invalid Win32 service startup",ERROR_INVALID_PARAMETER,false};
            wincheck(ChangeServiceConfigW(service.h,SERVICE_NO_CHANGE,type,SERVICE_NO_CHANGE,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr)!=FALSE,L"Set startup type");return *next;}
        DWORD size=0;QueryServiceConfigW(service.h,nullptr,0,&size);if(!size)wincheck(false,L"Size service configuration");
        std::vector<BYTE> data(size);auto cfg=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(data.data());
        wincheck(QueryServiceConfigW(service.h,cfg,size,&size)!=FALSE,L"Read startup type");
        if(cfg->dwStartType>=std::size(modes))throw Failure{L"Unknown service startup type",ERROR_INVALID_DATA,false};return modes[cfg->dwStartType];
    }
    if(module==Module::Users||module==Module::Shares){NetBuffer buffer;
        if(module==Module::Shares){Text share=row.name;if(next){SHARE_INFO_1004 info{const_cast<LPWSTR>(next->c_str())};netCheck(NetShareSetInfo(host,share.data(),1004,reinterpret_cast<LPBYTE>(&info),&param),L"Set share comment");return *next;}
            netCheck(NetShareGetInfo(host,share.data(),1,&buffer.p),L"Read share");auto s=reinterpret_cast<SHARE_INFO_1*>(buffer.p)->shi1_remark;return s?s:L"";}
        if(row.type==L"Group"){if(next){LOCALGROUP_INFO_1002 info{const_cast<LPWSTR>(next->c_str())};netCheck(NetLocalGroupSetInfo(host,row.name.c_str(),1002,reinterpret_cast<LPBYTE>(&info),&param),L"Set group comment");return *next;}
            netCheck(NetLocalGroupGetInfo(host,row.name.c_str(),1,&buffer.p),L"Read group");auto s=reinterpret_cast<LOCALGROUP_INFO_1*>(buffer.p)->lgrpi1_comment;return s?s:L"";}
        if(next){USER_INFO_1007 info{const_cast<LPWSTR>(next->c_str())};netCheck(NetUserSetInfo(host,row.name.c_str(),1007,reinterpret_cast<LPBYTE>(&info),&param),L"Set account comment");return *next;}
        netCheck(NetUserGetInfo(host,row.name.c_str(),1,&buffer.p),L"Read user");auto s=reinterpret_cast<USER_INFO_1*>(buffer.p)->usri1_comment;return s?s:L"";
    }
    if(module==Module::Disks){if(!target.machine.empty()||row.type!=L"Volume")throw Failure{L"Select a local volume",ERROR_NOT_SUPPORTED,false};
        if(next){wincheck(SetVolumeLabelW(row.name.c_str(),next->c_str())!=FALSE,L"Set volume label");return *next;}
        wchar_t label[MAX_PATH]{};wincheck(GetVolumeInformationW(row.name.c_str(),label,MAX_PATH,nullptr,nullptr,nullptr,nullptr,0)!=FALSE,L"Read volume label");return label;
    }
    if(module==Module::Security){bool length=row.name==L"Minimum password length";
        if(next){auto n=integer(*next,length?LM20_PWLEN:24u);
            if(length){USER_MODALS_INFO_1001 info{n};netCheck(NetUserModalsSet(host,1001,reinterpret_cast<LPBYTE>(&info),&param),L"Set minimum password length");}
            else{USER_MODALS_INFO_1005 info{n};netCheck(NetUserModalsSet(host,1005,reinterpret_cast<LPBYTE>(&info),&param),L"Set password history length");}return *next;}
        NetBuffer buf;netCheck(NetUserModalsGet(host,0,&buf.p),L"Read password policy");auto info=reinterpret_cast<USER_MODALS_INFO_0*>(buf.p);return std::to_wstring(length?info->usrmod0_min_passwd_len:info->usrmod0_password_hist_len);
    }
    if(module==Module::Policy){
        Microsoft::WRL::ComPtr<IGroupPolicyObject> gpo;checked(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(gpo.GetAddressOf())),L"Open policy object");
        DWORD flags=GPO_OPEN_LOAD_REGISTRY|(next?0:GPO_OPEN_READ_ONLY);
        checked(host?gpo->OpenRemoteMachineGPO(host,flags):gpo->OpenLocalMachineGPO(flags),L"Open policy registry");
        Key root,sub;checked(gpo->GetRegistryKey(GPO_SECTION_USER,&root.h),L"Open user policy hive");
        constexpr auto key=L"Software\\Policies\\Microsoft\\Windows\\Control Panel\\Desktop";constexpr auto field=L"ScreenSaveTimeOut";
        if(!next){wchar_t buf[64]{};DWORD bytes=sizeof(buf);auto e=RegGetValueW(root.h,key,field,RRF_RT_REG_SZ,nullptr,buf,&bytes);
            if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return L"";netCheck(e,L"Read screen saver timeout");return buf;}
        if(!next->empty()){integer(*next,86400);netCheck(RegCreateKeyExW(root.h,key,0,nullptr,0,KEY_SET_VALUE,nullptr,&sub.h,nullptr),L"Open desktop policy");
            netCheck(RegSetValueExW(sub.h,field,0,REG_SZ,reinterpret_cast<const BYTE*>(next->c_str()),DWORD((next->size()+1)*sizeof(wchar_t))),L"Write timeout policy");}
        else{netCheck(RegOpenKeyExW(root.h,key,0,KEY_SET_VALUE,&sub.h),L"Open desktop policy");netCheck(RegDeleteValueW(sub.h,field),L"Remove timeout policy");}
        GUID extension=REGISTRY_EXTENSION_GUID;GUID tool={0x85b5033d,0x3987,0x4bcd,{0x88,0xa3,0x7e,0x4b,0x35,0x23,0xc9,0xe0}};
        checked(gpo->Save(FALSE,TRUE,&extension,&tool),L"Commit user policy");return *next;
    }throw Failure{L"Unsupported setting",ERROR_NOT_SUPPORTED,false};
}
}
Text settingLabel(Module m,const Row& r){
    if(m==Module::Configuration&&r.type==L"Boot configuration")return r.name;
    if(m==Module::Services||(m==Module::Configuration&&r.type==L"Service startup"))return L"Service startup type";
    if(m==Module::Users||m==Module::Shares)return L"Comment";
    if(m==Module::Disks&&r.type==L"Volume")return L"Volume label";
    if(m==Module::Security&&r.type==L"Account policy")return r.name;
    if(m==Module::Policy&&r.type==L"User configuration")return L"Screen saver timeout in seconds (blank removes policy)";
    return {};
}
Text readSetting(Module m,const Target& t,const Row& r){if(settingLabel(m,r).empty())throw Failure{L"No editable setting",ERROR_NOT_SUPPORTED,false};return setting(m,t,r,nullptr);}
void writeSetting(Module m,const Target& t,const Row& r,const Text& original,const Text& next){
    if(readSetting(m,t,r)!=original)throw Failure{L"Setting changed since opening. Reopen the editor.",ERROR_REVISION_MISMATCH,false};
    if(original!=next)setting(m,t,r,&next);
}
}