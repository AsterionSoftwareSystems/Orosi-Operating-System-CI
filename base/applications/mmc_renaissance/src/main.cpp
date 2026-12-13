#include "console.hpp"
#include "msinfo.hpp"
#include "disk_ops.hpp"
#include "devmgr.hpp"
#include "perfmon.hpp"
#include "fsmgmt.hpp"
#include <shellapi.h>
#include <filesystem>
#include <memory>
namespace {
using namespace orosi;
int execute(const std::vector<Text>& args){
#ifdef OROSI_SYSTEM_CONFIGURATION_ONLY
    (void)args;return showConfiguration(); // the autoElevate image never parses arguments or documents
#endif
    auto stem=std::filesystem::path(modulePath()).stem().wstring();
    if(args.empty()&&(!_wcsicmp(stem.c_str(),L"msconfig")||!_wcsicmp(stem.c_str(),L"msconfig_new")))return showConfiguration();
    auto entry=lookup(stem);const Snapin* active=entry?entry:&catalog().front();
    Target target;target.machineCertificates=!_wcsicmp(stem.c_str(),L"certlm");
    Text report, nfo, pendingDocument, infoFile;WorkspaceView workspace;
    for(size_t i=0;i<args.size();++i){
        const auto& arg=args[i];
        if(!arg.starts_with(L"/")&&!_wcsicmp(std::filesystem::path(arg).extension().c_str(),L".nfo")){ // msinfo32 file.nfo
            infoFile=std::filesystem::absolute(arg).wstring();active=lookup(L"msinfo32");continue;}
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
        else if(!_wcsnicmp(arg.c_str(),L"/l:",3)&&arg.size()>3){ // Windows eventvwr: open a saved log
            target.channel=std::filesystem::absolute(arg.substr(3)).wstring();target.logFile=true;active=lookup(L"eventvwr");}
        else if(!_wcsnicmp(arg.c_str(),L"/taskpage:",10)){ // Task Scheduler: the page the task preview opens on
            const wchar_t* pages[]={L"general",L"triggers",L"actions",L"conditions",L"settings",L"history"};int found=-1;
            for(int p=0;p<6;++p)if(!_wcsicmp(arg.c_str()+10,pages[p]))found=p;
            if(found<0)throw Failure{L"Unknown task page "+arg.substr(10),ERROR_INVALID_PARAMETER,false};workspace.taskPage=found;}
        else if(!_wcsicmp(arg.c_str(),L"/a")||!_wcsicmp(arg.c_str(),L"/s"))continue; // /s: Windows shortcuts pass it; no splash here
        else if(!_wcsicmp(arg.c_str(),sizeof(void*)==8?L"/64":L"/32"))continue;
        else throw Failure{L"Unsupported console argument "+arg,ERROR_INVALID_PARAMETER,false};
    }
    if(!pendingDocument.empty()){
        if(!target.machine.empty()||!report.empty()||!nfo.empty())throw Failure{L"Unsupported document target or report option",ERROR_NOT_SUPPORTED,false};
        if(!loadWorkspace(pendingDocument,active,target,workspace)){active=openDocument(nullptr,pendingDocument);if(!active)return 0;}
    }
    if(!report.empty()||!nfo.empty()){if(active->id!=Module::Information)throw Failure{L"/report and /nfo require System Information",ERROR_INVALID_PARAMETER,false};
        auto tree=msinfo::liveTree();msinfo::fillAll(tree,target,[]{return false;});
        if(!report.empty()){auto t=msinfo::reportText(tree,0);saveBytes(report,t.data(),t.size()*sizeof(wchar_t));}
        if(!nfo.empty()){auto x=msinfo::nfoXml(tree);saveBytes(nfo,x.data(),x.size()*sizeof(wchar_t));}return 0;}
    if(active->id==Module::Information)return msinfo::showInformation(std::move(target),infoFile);
    // Disk Management is its own window, as diskmgmt.msc is on Windows 11 (Computer Management keeps it in its tree)
    if(active->id==Module::Disks&&pendingDocument.empty())return showDiskManagement(std::move(target));
    // Device Manager is its own window, as devmgmt.msc is on Windows 11 (Computer Management keeps it in its tree)
    if(active->id==Module::Devices&&pendingDocument.empty())return devmgr::showDeviceManager(std::move(target));
    // Performance Monitor is its own window, as perfmon.msc is on Windows 11 (Computer Management keeps it in its tree);
    // the shipped perfmon.msc is a Performance workspace, so a loaded document of that module opens it too
    if(active->id==Module::Performance)return perfmon::showPerformanceMonitor(std::move(target));
    // Shared Folders is its own window, as fsmgmt.msc is on Windows 11 (Computer Management keeps it in its tree)
    if(active->id==Module::Shares&&pendingDocument.empty())return fsmgmt::showSharedFolders(std::move(target));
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