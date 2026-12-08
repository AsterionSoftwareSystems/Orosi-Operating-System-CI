/*
 * PROJECT:     LiberNT Update service
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     In-box trusted image list rows applied at service start (TIL-SERVICING-PROPOSAL section 5)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Language: C++ (new code in the C service, owner language policy 2026-12-07).
 * %SystemRoot%\inf\til-inbox.inf comes from the install medium, the authority that installed the
 * binaries; the build writes one [TrustedImages] row per audited component:
 *   <component> = <listed path>,<sha256 hex of the linked binary>,<roles>,<argument rule>,<audit>
 * Each row goes through TilWriteEntry with that hash as ExpectedHash: a binary that does not match
 * gets no entry (ERROR_INVALID_DATA) and keeps prompting. Every row is journaled.
 */
#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
extern "C" {
#include "../../system/servicing/libservicing/libservicing.h"
#include <til.h>
}

namespace {
std::string utf8(const std::wstring& w){
    int n=WideCharToMultiByte(CP_UTF8,0,w.c_str(),-1,nullptr,0,nullptr,nullptr);std::string s(n>0?n-1:0,'\0');
    if(n>1)WideCharToMultiByte(CP_UTF8,0,w.c_str(),-1,&s[0],n,nullptr,nullptr);
    for(auto& c:s)if(c=='"'||c=='\\'||static_cast<unsigned char>(c)<0x20)c='_';return s;}
bool parseHash(const std::wstring& hex,BYTE out[TIL_HASH_SIZE]){
    if(hex.size()!=TIL_HASH_SIZE*2)return false;
    for(size_t i=0;i<TIL_HASH_SIZE;++i){unsigned v=0;if(swscanf(hex.c_str()+2*i,L"%2x",&v)!=1)return false;out[i]=static_cast<BYTE>(v);}return true;}
std::vector<std::wstring> split(const std::wstring& s){std::vector<std::wstring> f;size_t a=0;
    for(;;){size_t b=s.find(L',',a);auto t=s.substr(a,b==std::wstring::npos?std::wstring::npos:b-a);
        while(!t.empty()&&iswspace(t.front()))t.erase(0,1);while(!t.empty()&&iswspace(t.back()))t.pop_back();f.push_back(t);if(b==std::wstring::npos)break;a=b+1;}return f;}
// A listed image must be a file directly in %SystemRoot%\System32: never a directory a user can write.
bool systemImage(const std::wstring& listed){
    if(listed.empty()||listed.find(L"..")!=std::wstring::npos||listed.find_first_of(L"/*?\"<>|")!=std::wstring::npos)return false;
    WCHAR expanded[MAX_PATH],sys[MAX_PATH];DWORD n=ExpandEnvironmentStringsW(listed.c_str(),expanded,MAX_PATH);
    UINT s=GetSystemDirectoryW(sys,MAX_PATH);if(!n||n>MAX_PATH||!s||s>=MAX_PATH)return false;
    std::wstring path=expanded,dir=std::wstring(sys)+L"\\";
    if(path.size()<=dir.size()||_wcsnicmp(path.c_str(),dir.c_str(),dir.size()))return false;
    std::wstring name=path.substr(dir.size());return name.find_first_of(L"\\:%")==std::wstring::npos;}
void journal(const LN_TARGET& target,const std::wstring& component,const std::wstring& hash,const char* phase,DWORD error){
    WCHAR* dir=LnTargetPath(&target,L"journal");if(!dir)return;DWORD e=LnEnsureDir(dir);free(dir);if(e)return;
    WCHAR* path=LnTargetPath(&target,L"journal\\til-operations.jsonl");if(!path)return;
    HANDLE f=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);free(path);if(f==INVALID_HANDLE_VALUE)return;
    char line[512];int n=_snprintf(line,sizeof(line),"{\"verb\":\"inbox\",\"id\":\"%s\",\"version\":\"\",\"manifestSha256\":\"%s\",\"phase\":\"%s\",\"error\":%lu}\n",
        utf8(component).c_str(),utf8(hash).c_str(),phase,static_cast<unsigned long>(error));
    DWORD w=0;if(n>0&&static_cast<size_t>(n)<sizeof(line)){WriteFile(f,line,static_cast<DWORD>(n),&w,nullptr);FlushFileBuffers(f);}CloseHandle(f);}
}

extern "C" DWORD LnApplyTilInbox(void)
{
    WCHAR windir[MAX_PATH];UINT n=GetSystemWindowsDirectoryW(windir,MAX_PATH);if(!n||n>=MAX_PATH)return ERROR_PATH_NOT_FOUND;
    std::wstring inf=std::wstring(windir)+L"\\inf\\til-inbox.inf";
    if(GetFileAttributesW(inf.c_str())==INVALID_FILE_ATTRIBUTES)return ERROR_SUCCESS; // no in-box rows on this image
    // a fresh install has no servicing tree yet: the SYSTEM writer creates it (secure)
    LN_TARGET target;DWORD error=LnTargetOpen(&target,LnTargetOnline,nullptr,TRUE);if(error)return error;
    std::vector<WCHAR> section(32768);DWORD got=GetPrivateProfileSectionW(L"TrustedImages",section.data(),static_cast<DWORD>(section.size()),inf.c_str());
    if(got>=section.size()-2){journal(target,L"til-inbox.inf",L"","list-too-large",ERROR_MORE_DATA);return ERROR_MORE_DATA;}
    for(const WCHAR* p=section.data();*p;p+=wcslen(p)+1){
        std::wstring row=p;size_t eq=row.find(L'=');if(eq==std::wstring::npos||!eq)continue;
        std::wstring component=row.substr(0,eq);while(!component.empty()&&iswspace(component.back()))component.pop_back();
        auto f=split(row.substr(eq+1));BYTE hash[TIL_HASH_SIZE];
        if(f.size()!=5||!parseHash(f[1],hash)){journal(target,component,f.size()>1?f[1]:L"","row-invalid",ERROR_INVALID_DATA);continue;}
        if(!systemImage(f[0])){journal(target,component,f[1],"path-refused",ERROR_ACCESS_DENIED);continue;}
        TIL_SNAPSHOT current{};
        if(TilReadEntry(component.c_str(),&current)==ERROR_SUCCESS&&current.Present&&!memcmp(current.Sha256,hash,TIL_HASH_SIZE)&&!_wcsicmp(current.Path,f[0].c_str())){
            journal(target,component,f[1],"present",ERROR_SUCCESS);continue;}
        TIL_ENTRY entry{};entry.Path=f[0].c_str();entry.Roles=wcstoul(f[2].c_str(),nullptr,10);entry.ArgumentRule=wcstoul(f[3].c_str(),nullptr,10);
        entry.Audit=f[4].c_str();entry.ExpectedHash=hash;entry.Package=nullptr;
        DWORD e=TilWriteEntry(component.c_str(),&entry);
        journal(target,component,f[1],e==ERROR_SUCCESS?"written":e==ERROR_INVALID_DATA?"hash-mismatch":"refused",e);
    }
    return ERROR_SUCCESS;
}
