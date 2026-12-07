#include "console.hpp"
#include <shellapi.h>
#include <filesystem>
#include <memory>
namespace {
using namespace orosi;
int execute(const std::vector<Text>& args){
    auto stem=std::filesystem::path(modulePath()).stem().wstring();
    auto entry=lookup(stem);const Snapin* active=entry?entry:&catalog().front();
    Target target;target.machineCertificates=!_wcsicmp(stem.c_str(),L"certlm");
    Text report, nfo, pendingDocument;WorkspaceView workspace;
    for(size_t i=0;i<args.size();++i){
        const auto& arg=args[i];
        if(!arg.starts_with(L"/")&&!_wcsicmp(std::filesystem::path(arg).extension().c_str(),L".msc")){
            if(!pendingDocument.empty())throw Failure{L"Multiple console documents",ERROR_INVALID_PARAMETER,false};
            auto path=std::filesystem::absolute(arg);
            if(!std::filesystem::exists(path)&&!std::filesystem::path(arg).has_parent_path()){
                auto adjacent=std::filesystem::path(modulePath()).parent_path()/arg;
                if(std::filesystem::exists(adjacent))path=adjacent;
                else if(auto builtIn=lookup(path.stem().wstring())){active=builtIn;target.machineCertificates=!_wcsicmp(path.stem().c_str(),L"certlm");continue;}
            }
            if(!std::filesystem::is_regular_file(path))throw Failure{L"Console file "+arg,ERROR_FILE_NOT_FOUND,false};
            auto s=recoveredFile(path.wstring(),target.machineCertificates);if(!s){pendingDocument=path.wstring();continue;}
            active=s;
        }else if(!_wcsicmp(arg.c_str(),L"/module")&&i+1<args.size()){
            auto key=args[++i];active=lookup(key);if(!active)throw Failure{L"Unknown module "+key,ERROR_INVALID_PARAMETER,false};target.machineCertificates=!_wcsicmp(key.c_str(),L"certlm");
        }else if(!_wcsnicmp(arg.c_str(),L"/computer:",10)){target.machine=arg.substr(10);if(target.machine.empty()||!validMachine(target.machine))throw Failure{L"Invalid computer name",ERROR_INVALID_NAME,false};}
        else if(!_wcsicmp(arg.c_str(),L"/computer")&&i+1<args.size()){target.machine=args[++i];if(target.machine.empty()||!validMachine(target.machine))throw Failure{L"Invalid computer name",ERROR_INVALID_NAME,false};}
        else if(!_wcsicmp(arg.c_str(),L"/report")&&i+1<args.size())report=args[++i];
        else if(!_wcsicmp(arg.c_str(),L"/nfo")&&i+1<args.size())nfo=args[++i];
        else if(!_wcsicmp(arg.c_str(),L"/a")||!_wcsicmp(arg.c_str(),L"/s"))continue; // /s: Windows shortcuts pass it; no splash here
        else if(!_wcsicmp(arg.c_str(),sizeof(void*)==8?L"/64":L"/32"))continue;
        else throw Failure{L"Unsupported console argument "+arg,ERROR_INVALID_PARAMETER,false};
    }
    if(!pendingDocument.empty()){
        if(!target.machine.empty()||!report.empty()||!nfo.empty())throw Failure{L"Unsupported document target or report option",ERROR_NOT_SUPPORTED,false};
        if(!loadWorkspace(pendingDocument,active,target,workspace)){active=openDocument(nullptr,pendingDocument);if(!active)return 0;}
    }
    if(!report.empty()||!nfo.empty()){if(active->id!=Module::Information)throw Failure{L"/report and /nfo require System Information",ERROR_INVALID_PARAMETER,false};
        // Every page of the category tree, System Summary first: /report as text sections, /nfo as XML
        auto stop=[]{return false;};auto xml=[](const Text& s){Text o;for(auto ch:s){if(ch==L'&')o+=L"&amp;";else if(ch==L'<')o+=L"&lt;";else if(ch==L'>')o+=L"&gt;";else if(ch==L'"')o+=L"&quot;";else o+=ch;}return o;};
        Text text(1,wchar_t(0xfeff)),doc=Text(1,wchar_t(0xfeff))+L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n<MsInfo>\r\n";
        auto page=[&](const Text& title,const Rows& rows){text+=L"["+title+L"]\r\n\r\n";doc+=L"<Category name=\""+xml(title)+L"\">\r\n";
            for(auto& r:rows){text+=r.name+L"\t"+r.type+L"\t"+r.value+L"\r\n";doc+=L"<Data><Item>"+xml(r.name)+L"</Item><Category>"+xml(r.type)+L"</Category><Value>"+xml(r.value)+L"</Value></Data>\r\n";}
            text+=L"\r\n";doc+=L"</Category>\r\n";};
        target.channel=L"summary";page(L"System Summary",inspect(active->id,target,stop));
        for(auto& c:infoCategories()){target.channel=c.key;Rows rows;
            try{rows=inspect(active->id,target,stop);}catch(const Failure& f){rows.push_back({L"Unavailable",c.title,describe(f)});}
            page(c.title,rows);}
        doc+=L"</MsInfo>\r\n";
        if(!report.empty())saveBytes(report,text.data(),text.size()*sizeof(wchar_t));
        if(!nfo.empty())saveBytes(nfo,doc.data(),doc.size()*sizeof(wchar_t));return 0;}
    // Performance Monitor starts sampling at once, as on Windows; a saved workspace keeps its own setting.
    if(pendingDocument.empty()&&active->id==Module::Performance)workspace.live=true;
    return show(*active,std::move(target),workspace);
}
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int){
    using namespace orosi;HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);int code=1;
    try{checked(init,L"Initialize COM");
        checked(CoInitializeSecurity(nullptr,-1,nullptr,nullptr,RPC_C_AUTHN_LEVEL_DEFAULT,RPC_C_IMP_LEVEL_IMPERSONATE,nullptr,EOAC_NONE,nullptr),L"Initialize COM security");
        int n=0;auto raw=CommandLineToArgvW(GetCommandLineW(),&n);wincheck(raw!=nullptr,L"Read arguments");
        std::unique_ptr<wchar_t*,decltype(&LocalFree)> holder(raw,LocalFree);
        code=execute(std::vector<Text>(raw+1,raw+n));
    }catch(const Failure& e){MessageBoxW(nullptr,describe(e).c_str(),L"Orosi Management Console",MB_ICONERROR);}
    catch(const std::exception& e){MessageBoxA(nullptr,e.what(),"Orosi Management Console",MB_ICONERROR);}
    if(SUCCEEDED(init))CoUninitialize();return code;
}