#include "console.hpp"
#include <sddl.h>
#include <aclapi.h>
#include <lm.h>
#include <taskschd.h>
#include <comdef.h>
#include <wrl/client.h>
namespace orosi {
namespace {
constexpr SECURITY_INFORMATION requested=OWNER_SECURITY_INFORMATION|GROUP_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION;
Text textDescriptor(PSECURITY_DESCRIPTOR sd){
    if(!sd)throw Failure{L"Security descriptor unavailable",ERROR_INVALID_SECURITY_DESCR,false};
    wchar_t* raw=nullptr;wincheck(ConvertSecurityDescriptorToStringSecurityDescriptorW(sd,SDDL_REVISION_1,requested,&raw,nullptr)!=FALSE,L"Format security descriptor");
    struct Free{LPWSTR p;~Free(){LocalFree(p);}} free{raw};return raw;
}
struct Service{SC_HANDLE h;~Service(){if(h)CloseServiceHandle(h);}};
Microsoft::WRL::ComPtr<IRegisteredTask> scheduled(const Target& t,const Text& path){
    using Microsoft::WRL::ComPtr;ComPtr<ITaskService> scheduler;
    checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&scheduler)),L"Task Scheduler");
    _variant_t server,empty;if(!t.machine.empty())server=t.machine.c_str();
    checked(scheduler->Connect(server,empty,empty,empty),L"Connect to scheduler");
    auto slash=path.rfind(L'\\');if(slash==Text::npos)throw Failure{L"Task path",ERROR_INVALID_NAME,false};
    auto parent=slash?path.substr(0,slash):Text(L"\\");ComPtr<ITaskFolder> folder;
    checked(scheduler->GetFolder(_bstr_t(parent.c_str()),&folder),L"Read task folder");
    ComPtr<IRegisteredTask> task;checked(folder->GetTask(_bstr_t(path.substr(slash+1).c_str()),&task),L"Read scheduled task");return task;
}
}
Text taskDefinition(const Target& t,const Text& path){auto task=scheduled(t,path);_bstr_t xml;checked(task->get_Xml(xml.GetAddress()),L"Read task definition");return xml.length()?Text(static_cast<const wchar_t*>(xml),xml.length()):Text{};}
void controlTask(const Target& target,const Text& path,bool run){
    auto task=scheduled(target,path);
    if(run){Microsoft::WRL::ComPtr<IRunningTask> instance;_variant_t args;checked(task->Run(args,&instance),L"Run scheduled task");}
    else checked(task->Stop(0),L"Stop scheduled task");
}
void enableTask(const Target& target,const Text& path,bool enable){
    auto task=scheduled(target,path);checked(task->put_Enabled(enable?VARIANT_TRUE:VARIANT_FALSE),L"Change scheduled task enabled state");
}
namespace {
Microsoft::WRL::ComPtr<ITaskFolder> taskFolder(const Target& t,const Text& path){
    using Microsoft::WRL::ComPtr;ComPtr<ITaskService> scheduler;
    checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&scheduler)),L"Task Scheduler");
    _variant_t server,empty;if(!t.machine.empty())server=t.machine.c_str();
    checked(scheduler->Connect(server,empty,empty,empty),L"Connect to scheduler");
    ComPtr<ITaskFolder> folder;checked(scheduler->GetFolder(_bstr_t(path.empty()?L"\\":path.c_str()),&folder),L"Read task folder");return folder;
}
Text parentOf(const Text& path,Text& leaf){
    auto slash=path.rfind(L'\\');if(slash==Text::npos||slash+1>=path.size())throw Failure{L"Task path",ERROR_INVALID_NAME,false};
    leaf=path.substr(slash+1);return slash?path.substr(0,slash):Text(L"\\");
}
}
void registerTaskAs(const Target& target,const Text& path,const Text& xml,bool replace,const Text& user,const Text& password,int logonType){
    Text leaf;auto folder=taskFolder(target,parentOf(path,leaf));_variant_t none,account,secret;
    if(!user.empty())account=user.c_str();if(!password.empty())secret=password.c_str();
    struct Wipe{_variant_t& v;~Wipe(){if(V_VT(&v)==VT_BSTR&&V_BSTR(&v))SecureZeroMemory(V_BSTR(&v),SysStringByteLen(V_BSTR(&v)));}} wipe{secret}; // the password copy, also when registration fails
    Microsoft::WRL::ComPtr<IRegisteredTask> task;
    checked(folder->RegisterTask(_bstr_t(leaf.c_str()),_bstr_t(xml.c_str()),replace?TASK_CREATE_OR_UPDATE:TASK_CREATE,account,secret,TASK_LOGON_TYPE(logonType),none,&task),
        replace?L"Save scheduled task":L"Create scheduled task");
}
void registerTask(const Target& target,const Text& path,const Text& xml,bool replace){
    Text leaf;auto folder=taskFolder(target,parentOf(path,leaf));_variant_t none;
    TASK_LOGON_TYPE logon=TASK_LOGON_NONE;
    {Microsoft::WRL::ComPtr<ITaskService> scheduler;Microsoft::WRL::ComPtr<ITaskDefinition> def;Microsoft::WRL::ComPtr<IPrincipal> principal;
     checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&scheduler)),L"Task Scheduler");
     _variant_t server,empty;if(!target.machine.empty())server=target.machine.c_str();checked(scheduler->Connect(server,empty,empty,empty),L"Connect to scheduler");
     checked(scheduler->NewTask(0,&def),L"New task definition");checked(def->put_XmlText(_bstr_t(xml.c_str())),L"Parse task definition");
     checked(def->get_Principal(&principal),L"Read task principal");checked(principal->get_LogonType(&logon),L"Read task logon type");}
    Microsoft::WRL::ComPtr<IRegisteredTask> task;
    checked(folder->RegisterTask(_bstr_t(leaf.c_str()),_bstr_t(xml.c_str()),replace?TASK_CREATE_OR_UPDATE:TASK_CREATE,none,none,logon,none,&task),replace?L"Save scheduled task":L"Create scheduled task");
}
void deleteTask(const Target& target,const Text& path){
    Text leaf;auto folder=taskFolder(target,parentOf(path,leaf));checked(folder->DeleteTask(_bstr_t(leaf.c_str()),0),L"Delete scheduled task");
}
void createTaskFolder(const Target& target,const Text& path){
    Text leaf;auto parent=taskFolder(target,parentOf(path,leaf));Microsoft::WRL::ComPtr<ITaskFolder> created;_variant_t none;
    checked(parent->CreateFolder(_bstr_t(leaf.c_str()),none,&created),L"Create task folder");
}
void deleteTaskFolder(const Target& target,const Text& path){
    Text leaf;auto parent=taskFolder(target,parentOf(path,leaf));checked(parent->DeleteFolder(_bstr_t(leaf.c_str()),0),L"Delete task folder");
}
bool hasPermissions(Module mode){return mode==Module::Services||mode==Module::Shares||mode==Module::Tasks;}
Text permissions(Module mode,const Target& t,const Text& name){
    if(mode==Module::Services){
        Service manager{OpenSCManagerW(t.machine.empty()?nullptr:t.machine.c_str(),nullptr,SC_MANAGER_CONNECT)};
        wincheck(manager.h!=nullptr,L"Open manager for permission query");
        Service service{OpenServiceW(manager.h,name.c_str(),READ_CONTROL)};wincheck(service.h!=nullptr,L"Open service for READ_CONTROL");
        DWORD n=0;QueryServiceObjectSecurity(service.h,requested,nullptr,0,&n);
        DWORD error=GetLastError();if(error!=ERROR_INSUFFICIENT_BUFFER)throw Failure{L"Read service descriptor size",error,false};
        std::vector<BYTE> buffer(n);wincheck(QueryServiceObjectSecurity(service.h,requested,buffer.data(),n,&n)!=FALSE,L"Read service descriptor");
        return textDescriptor(buffer.data());
    }
    if(mode==Module::Shares){
        Text host=L"\\\\"+t.machine;LPBYTE raw=nullptr;
        auto rc=NetShareGetInfo(t.machine.empty()?nullptr:host.data(),const_cast<LPWSTR>(name.c_str()),502,&raw);
        if(rc!=NERR_Success)throw Failure{L"Read share security descriptor",rc,false};
        struct Free{LPBYTE p;~Free(){NetApiBufferFree(p);}} free{raw};return textDescriptor(reinterpret_cast<SHARE_INFO_502*>(raw)->shi502_security_descriptor);
    }
    if(mode==Module::Tasks){
        auto task=scheduled(t,name);_bstr_t sd;checked(task->GetSecurityDescriptor(requested,sd.GetAddress()),L"Read task permissions");
        return sd.length()?Text(static_cast<const wchar_t*>(sd)):Text{};
    }
    throw Failure{L"This provider does not expose a security descriptor",ERROR_NOT_SUPPORTED,false};
}
}