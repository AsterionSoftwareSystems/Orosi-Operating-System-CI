#include "console.hpp"
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cwctype>
namespace orosi {
const std::vector<Snapin>& catalog(){
    static const std::vector<Snapin> list={
        {Module::Computer,L"compmgmt",L"Computer Management",L"compmgmt.msc"},
        {Module::Devices,L"devmgmt",L"Device Manager",L"devmgmt.msc"},
        {Module::Disks,L"diskmgmt",L"Disk Management",L"diskmgmt.msc"},
        {Module::Events,L"eventvwr",L"Event Viewer",L"eventvwr.msc"},
        {Module::Services,L"services",L"Services",L"services.msc"},
        {Module::Certificates,L"certmgr",L"Certificate Manager",L"certmgr.msc"},
        {Module::Users,L"lusrmgr",L"Local Users and Groups",L"lusrmgr.msc"},
        {Module::Tasks,L"taskschd",L"Task Scheduler",L"taskschd.msc"},
        {Module::Performance,L"perfmon",L"Performance Monitor",L"perfmon.msc"},
        {Module::Shares,L"fsmgmt",L"Shared Folders",L"fsmgmt.msc"},
        {Module::Information,L"msinfo32",L"System Information",L"msinfo32.exe"},
        {Module::Configuration,L"msconfig",L"System Configuration",L"msconfig.exe"},
        {Module::Security,L"secpol",L"Local Security Policy",L"secpol.msc"},
        {Module::Policy,L"gpedit",L"Group Policy Editor",L"gpedit.msc"}};
    return list;
}
const Snapin* lookup(const Text& key){
    if(!_wcsicmp(key.c_str(),L"servman"))return lookup(L"services");
    if(!_wcsicmp(key.c_str(),L"certlm"))return lookup(L"certmgr");
    if(!_wcsicmp(key.c_str(),L"msconfig_new"))return lookup(L"msconfig");
    for(auto& s:catalog())if(!_wcsicmp(s.key,key.c_str()))return &s;
    return nullptr;
}
Text describe(const Failure& f){
    wchar_t message[1024]{},code[24]{};FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,nullptr,f.code,0,message,1024,nullptr);
    if(!*message)if(auto evt=GetModuleHandleW(L"wevtapi.dll"))FormatMessageW(FORMAT_MESSAGE_FROM_HMODULE|FORMAT_MESSAGE_IGNORE_INSERTS,evt,f.code,0,message,1024,nullptr);
    swprintf_s(code,L"0x%08lX",f.code);Text result=f.where+L" ("+code+L")";if(*message)result+=L"  "+Text(message);
    while(!result.empty()&&iswspace(result.back()))result.pop_back();return result;
}
void checked(HRESULT hr,const wchar_t* where){if(FAILED(hr))throw Failure{where,DWORD(hr),true};}
void wincheck(bool success,const wchar_t* where){if(!success){auto err=GetLastError();throw Failure{where,err,false};}}
bool validMachine(const Text& name){
    if(name.empty())return true;
    if(name.size()>253||name.front()==L'.'||name.back()==L'.')return false;
    size_t count=0;wchar_t prev=0;
    for(auto c:name){if(c==L'.'){if(!count||prev==L'-')return false;count=0;}
        else{if(!(iswalnum(c)||c==L'-')||(!count&&c==L'-')||++count>63)return false;}prev=c;}return prev!=L'-';
}
Text modulePath(){wchar_t buf[32768]{};auto n=GetModuleFileNameW(nullptr,buf,DWORD(std::size(buf)));wincheck(n&&n<std::size(buf),L"Executable path");return buf;}
Text systemPath(const Text& name){wchar_t sys[MAX_PATH]{};auto n=GetSystemDirectoryW(sys,MAX_PATH);wincheck(n&&n<MAX_PATH,L"System directory");return Text(sys)+L"\\"+name;}
Text policyDefinitionsPath(){wchar_t win[MAX_PATH]{};auto n=GetWindowsDirectoryW(win,MAX_PATH);wincheck(n&&n<MAX_PATH,L"Windows directory");return Text(win)+L"\\PolicyDefinitions";}
Text quote(const Text& value){
    Text out=L"\"";size_t slash=0;
    for(auto c:value){if(c==L'\\'){++slash;continue;}out.append(c==L'"'?2*slash+1:slash,L'\\');slash=0;out+=c;}
    out.append(2*slash,L'\\');return out+L"\"";
}
const Snapin* recoveredFile(const Text& file,bool& machineCertificates){
    std::filesystem::path path(file);auto stem=path.stem().wstring();auto s=lookup(stem);if(!s)return nullptr;
    struct Entry{const wchar_t* key;int id;};
    static constexpr Entry legacy[]={{L"compmgmt",101},{L"devmgmt",102},{L"diskmgmt",103},{L"eventvwr",104},{L"services",105},{L"certmgr",106},{L"certlm",107},{L"lusrmgr",108}};
    for(auto& e:legacy){if(_wcsicmp(stem.c_str(),e.key))continue;auto r=FindResourceW(nullptr,MAKEINTRESOURCEW(e.id),RT_RCDATA);
        if(!r)return nullptr;DWORD n=SizeofResource(nullptr,r);std::error_code ec;if(std::filesystem::file_size(path,ec)!=n||ec)return nullptr;
        std::ifstream in(path,std::ios::binary);std::string bytes(n,'\0');if(!in.read(bytes.data(),n))return nullptr;
        auto p=LockResource(LoadResource(nullptr,r));if(p&&memcmp(p,bytes.data(),n)==0){machineCertificates=e.id==107;return s;}
    }return nullptr;
}
}