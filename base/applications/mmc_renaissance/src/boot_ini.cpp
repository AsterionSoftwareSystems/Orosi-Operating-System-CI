// Original workflow from Orosi msconfig_new/freeldrpage.c, licensed under the LGPL.
 // Copyright 2005–2006 Christoph von Wittich, 2011 Gregor Schneider,
 // 2011–2012 Hermes BELUSCA - MAITO. See upstream/base/applications/msconfig_new.
// Native adapter for the FreeLoader and boot.ini workflow in msconfig_new/freeldrpage.c.
#include "console.hpp"
#include <filesystem>
#include <array>
namespace orosi {
namespace {
Text bootValue(const Text& file,const wchar_t* section,const wchar_t* key){
    std::array<wchar_t,4096> buf{};DWORD len=GetPrivateProfileStringW(section,key,L"",buf.data(),DWORD(buf.size()),file.c_str());
    if(len>=buf.size()-1)throw Failure{L"Boot configuration value is too long",ERROR_MORE_DATA,false};return Text(buf.data(),len);
}
const wchar_t* section(const Text& file){return !_wcsicmp(std::filesystem::path(file).filename().c_str(),L"freeldr.ini")?L"FREELOADER":L"boot loader";}
const wchar_t* defaultKey(const Text& file){return !_wcsicmp(section(file),L"FREELOADER")?L"DefaultOS":L"default";}
Text systemBootPath(const wchar_t* leaf){wchar_t dir[MAX_PATH]{};UINT n=GetSystemWindowsDirectoryW(dir,MAX_PATH);if(!n||n>=MAX_PATH)throw Failure{L"System Windows directory",ERROR_PATH_NOT_FOUND,false};return (std::filesystem::path(dir).root_path()/leaf).wstring();}
}
Rows bootFileRows(const Text& path){
    if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES){auto e=GetLastError();if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return {};throw Failure{L"Read boot configuration",e,false};}
    Rows rows;std::vector<wchar_t> entries(32768);auto count=GetPrivateProfileSectionW(L"Operating Systems",entries.data(),DWORD(entries.size()),path.c_str());
    if(count>=entries.size()-2)throw Failure{L"Boot entry list exceeds limit",ERROR_MORE_DATA,false};
    for(auto p=entries.data();*p;p+=wcslen(p)+1){Text entry=p;auto sep=entry.find(L'=');if(sep!=Text::npos&&sep>0)rows.push_back({entry.substr(0,sep),L"Boot entry",entry.substr(sep+1)});}
    if(rows.empty())return {};
    rows.push_back({L"Boot menu timeout",L"Boot configuration",bootValue(path,section(path),L"TimeOut")});
    rows.push_back({L"Default boot entry",L"Boot configuration",bootValue(path,section(path),defaultKey(path))});return rows;
}
void appendBootRows(Rows& out){
    for(auto leaf:{L"freeldr.ini",L"boot.ini"}){auto rows=bootFileRows(systemBootPath(leaf));if(rows.empty())continue;
        for(auto& row:rows){if(out.size()>=4096)return;row.identity.assign(1,BYTE(*leaf==L'f'));out.push_back(std::move(row));}return;}
}
Text bootSetting(const Row& row,const Text* next){
    if(row.identity.size()!=1)throw Failure{L"Missing boot file identity",ERROR_INVALID_DATA,false};
    auto file=systemBootPath(row.identity[0]?L"freeldr.ini":L"boot.ini");auto rows=bootFileRows(file);
    if(rows.empty())throw Failure{L"Boot configuration disappeared",ERROR_FILE_NOT_FOUND,false};
    bool timeout=row.name==L"Boot menu timeout";auto key=timeout?L"TimeOut":defaultKey(file);
    if(!next)return bootValue(file,section(file),key);
    if(timeout){if(next->empty()||next->size()>3||next->find_first_not_of(L"0123456789")!=Text::npos)throw Failure{L"Timeout must be 0–999 seconds",ERROR_INVALID_DATA,false};}
    else {bool found=false;for(auto& entry:rows)if(entry.type==L"Boot entry"&&!_wcsicmp(entry.name.c_str(),next->c_str()))found=true;
        if(!found)throw Failure{L"Default must name a listed boot entry",ERROR_INVALID_NAME,false};}
    wincheck(WritePrivateProfileStringW(section(file),key,next->c_str(),file.c_str())!=FALSE,L"Update boot menu");return *next;
}
}