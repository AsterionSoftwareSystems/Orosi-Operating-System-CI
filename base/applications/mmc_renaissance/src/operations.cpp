// Orosi: management operations of the Services and Device Manager modules, without UI, so the window
// and the Orosi VM readback tests (tests/operations.cpp) run the same code. Language: C++.
#include "console.hpp"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <winsvc.h>
#include <shellapi.h>
namespace orosi {
namespace {
struct Sc{SC_HANDLE h;~Sc(){if(h)CloseServiceHandle(h);}};
struct DevSet{HDEVINFO h;~DevSet(){if(h!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(h);}};
Text host(const Target& t){return t.machine.empty()?Text{}:L"\\\\"+t.machine;}
SC_HANDLE openService(const Target& t,SC_HANDLE& manager,const Text& name,DWORD access){
    Text h=host(t);manager=OpenSCManagerW(t.machine.empty()?nullptr:h.c_str(),nullptr,SC_MANAGER_CONNECT);wincheck(manager!=nullptr,L"Connect to SCM");
    auto s=OpenServiceW(manager,name.c_str(),access);if(!s){DWORD e=GetLastError();CloseServiceHandle(manager);manager=nullptr;throw Failure{L"Open service "+name,e,false};}return s;
}
bool selectDevice(DevSet& set,SP_DEVINFO_DATA& dev,const Text& instance){
    set.h=SetupDiCreateDeviceInfoList(nullptr,nullptr);wincheck(set.h!=INVALID_HANDLE_VALUE,L"Open device information set");dev={sizeof(dev)};
    wincheck(SetupDiOpenDeviceInfoW(set.h,instance.c_str(),nullptr,0,&dev)!=FALSE,L"Select exact device instance");return true;
}
bool needsRestart(DevSet& set,SP_DEVINFO_DATA& dev){SP_DEVINSTALL_PARAMS_W p{sizeof(p)};return SetupDiGetDeviceInstallParamsW(set.h,&dev,&p)&&(p.Flags&(DI_NEEDRESTART|DI_NEEDREBOOT));}
}
void controlService(const Target& t,const Text& name,ServiceOp op){
    SC_HANDLE m=nullptr;DWORD access=op==ServiceOp::Start?SERVICE_START:op==ServiceOp::Stop?SERVICE_STOP:SERVICE_PAUSE_CONTINUE;
    Sc manager{nullptr},service{openService(t,m,name,access)};manager.h=m;SERVICE_STATUS st{};BOOL ok=FALSE;
    switch(op){case ServiceOp::Start:ok=StartServiceW(service.h,0,nullptr);break;case ServiceOp::Stop:ok=ControlService(service.h,SERVICE_CONTROL_STOP,&st);break;
    case ServiceOp::Pause:ok=ControlService(service.h,SERVICE_CONTROL_PAUSE,&st);break;case ServiceOp::Resume:ok=ControlService(service.h,SERVICE_CONTROL_CONTINUE,&st);break;}
    wincheck(ok!=FALSE,L"Service control request");
}
// lpCommand = program, parameters and an optional /fail=%1%, as the Recovery page's Run program group composes it
void splitRecoveryCommand(const Text& c,Text& program,Text& parameters,bool& failCount){
    Text s=c;failCount=false;while(!s.empty()&&s.back()==L' ')s.pop_back();
    if(s.size()>=wcslen(L"/fail=%1%")&&!_wcsicmp(s.c_str()+s.size()-wcslen(L"/fail=%1%"),L"/fail=%1%")){failCount=true;s.resize(s.size()-wcslen(L"/fail=%1%"));while(!s.empty()&&s.back()==L' ')s.pop_back();}
    size_t end;if(!s.empty()&&s[0]==L'"'){end=s.find(L'"',1);program=s.substr(1,end==Text::npos?Text::npos:end-1);end=end==Text::npos?s.size():end+1;}
    else{end=s.find(L' ');program=s.substr(0,end);if(end==Text::npos)end=s.size();}
    parameters=s.substr(end);size_t b=parameters.find_first_not_of(L' ');parameters=b==Text::npos?Text{}:parameters.substr(b);
}
Text joinRecoveryCommand(const Text& program,const Text& parameters,bool failCount){
    if(program.empty())return {};Text c=program.find(L' ')!=Text::npos?L"\""+program+L"\"":program;if(!parameters.empty())c+=L" "+parameters;if(failCount)c+=Text(L" ")+L"/fail=%1%";return c;}
void startServiceWithParameters(const Target& t,const Text& name,const Text& parameters){
    if(parameters.find_first_not_of(L" \t")==Text::npos){controlService(t,name,ServiceOp::Start);return;}
    SC_HANDLE m=nullptr;Sc manager{nullptr},service{openService(t,m,name,SERVICE_START)};manager.h=m;
    int argc=0;LPWSTR* argv=CommandLineToArgvW(parameters.c_str(),&argc);wincheck(argv!=nullptr,L"Split start parameters");
    std::vector<LPCWSTR> args(argv,argv+argc);BOOL ok=StartServiceW(service.h,DWORD(args.size()),args.data());DWORD e=GetLastError();LocalFree(argv);SetLastError(e);
    wincheck(ok!=FALSE,L"Service control request");
}
DWORD waitServiceState(const Target& t,const Text& name,DWORD wanted,DWORD timeoutMs){
    SC_HANDLE m=nullptr;Sc service{openService(t,m,name,SERVICE_QUERY_STATUS)},manager{m};SERVICE_STATUS_PROCESS s{};DWORD n=0,start=GetTickCount();
    for(;;){wincheck(QueryServiceStatusEx(service.h,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&s),sizeof(s),&n)!=FALSE,L"Query service status");
        if(s.dwCurrentState==wanted||GetTickCount()-start>timeoutMs)return s.dwCurrentState;Sleep(250);}
}
ServiceConfig readServiceConfig(const Target& t,const Text& name){
    SC_HANDLE m=nullptr;Sc service{openService(t,m,name,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS)},manager{m};ServiceConfig c;DWORD n=0;
    QueryServiceConfigW(service.h,nullptr,0,&n);std::vector<BYTE> b(n?n:1);wincheck(n&&QueryServiceConfigW(service.h,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data()),n,&n),L"Read service configuration");
    auto q=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data());c.startType=q->dwStartType;c.account=q->lpServiceStartName?q->lpServiceStartName:L"";
    c.serviceType=q->dwServiceType;c.interactive=(q->dwServiceType&SERVICE_INTERACTIVE_PROCESS)!=0;
    SERVICE_DELAYED_AUTO_START_INFO d{};if(QueryServiceConfig2W(service.h,SERVICE_CONFIG_DELAYED_AUTO_START_INFO,reinterpret_cast<BYTE*>(&d),sizeof(d),&n))c.delayed=d.fDelayedAutostart!=FALSE;
    n=0;QueryServiceConfig2W(service.h,SERVICE_CONFIG_TRIGGER_INFO,nullptr,0,&n);
    if(n){std::vector<BYTE> tb(n);if(QueryServiceConfig2W(service.h,SERVICE_CONFIG_TRIGGER_INFO,tb.data(),n,&n))c.triggered=reinterpret_cast<SERVICE_TRIGGER_INFO*>(tb.data())->cTriggers>0;}
    n=0;QueryServiceConfig2W(service.h,SERVICE_CONFIG_FAILURE_ACTIONS,nullptr,0,&n);
    c.recovery.count=0;
    if(n){std::vector<BYTE> fb(n);if(QueryServiceConfig2W(service.h,SERVICE_CONFIG_FAILURE_ACTIONS,fb.data(),n,&n)){auto f=reinterpret_cast<SERVICE_FAILURE_ACTIONSW*>(fb.data());
        c.recovery.resetSeconds=f->dwResetPeriod;c.recovery.count=f->cActions<3?f->cActions:3;c.recovery.command=f->lpCommand?f->lpCommand:L"";c.recovery.rebootMessage=f->lpRebootMsg?f->lpRebootMsg:L"";for(DWORD i=0;i<f->cActions&&i<3;++i){c.recovery.actions[i]=f->lpsaActions[i].Type;c.recovery.delayMs[i]=f->lpsaActions[i].Delay;}}}
    SERVICE_FAILURE_ACTIONS_FLAG flag{};if(QueryServiceConfig2W(service.h,SERVICE_CONFIG_FAILURE_ACTIONS_FLAG,reinterpret_cast<BYTE*>(&flag),sizeof(flag),&n))c.recovery.onNonCrashFailures=flag.fFailureActionsOnNonCrashFailures!=FALSE;
    return c;
}
Text startupLabel(const ServiceConfig& c){
    switch(c.startType){case SERVICE_AUTO_START:return Text(L"Automatic")+(c.delayed?L" (Delayed Start)":L"")+(c.triggered?L" (Trigger Start)":L"");
    case SERVICE_DEMAND_START:return c.triggered?L"Manual (Trigger Start)":L"Manual";case SERVICE_DISABLED:return L"Disabled";case SERVICE_BOOT_START:return L"Boot";default:return L"System";}
}
void setServiceStartup(const Target& t,const Text& name,DWORD type,bool delayed){
    SC_HANDLE m=nullptr;Sc service{openService(t,m,name,SERVICE_CHANGE_CONFIG)},manager{m};
    wincheck(ChangeServiceConfigW(service.h,SERVICE_NO_CHANGE,type,SERVICE_NO_CHANGE,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr)!=FALSE,L"Set startup type");
    SERVICE_DELAYED_AUTO_START_INFO d{type==SERVICE_AUTO_START&&delayed};
    if(type==SERVICE_AUTO_START||!delayed)wincheck(ChangeServiceConfig2W(service.h,SERVICE_CONFIG_DELAYED_AUTO_START_INFO,&d)!=FALSE,L"Set delayed start");
}
void setServiceAccount(const Target& t,const Text& name,const Text& account,const Text& password,int interactive){
    DWORD type=SERVICE_NO_CHANGE;
    if(interactive>=0){auto c=readServiceConfig(t,name);type=interactive?c.serviceType|SERVICE_INTERACTIVE_PROCESS:c.serviceType&~SERVICE_INTERACTIVE_PROCESS;if(type==c.serviceType)type=SERVICE_NO_CHANGE;}
    SC_HANDLE m=nullptr;Sc service{openService(t,m,name,SERVICE_CHANGE_CONFIG)},manager{m};
    wincheck(ChangeServiceConfigW(service.h,type,SERVICE_NO_CHANGE,SERVICE_NO_CHANGE,nullptr,nullptr,nullptr,nullptr,account.c_str(),password.c_str(),nullptr)!=FALSE,L"Set service logon account");
}
void setServiceRecovery(const Target& t,const Text& name,const ServiceRecovery& r){
    SC_HANDLE m=nullptr;bool restart=false,reboot=false;for(auto a:r.actions){restart|=a==SC_ACTION_RESTART;reboot|=a==SC_ACTION_REBOOT;}
    // A reboot action needs SeShutdownPrivilege enabled, as on Windows; the previous state comes back afterwards.
    struct Privilege{HANDLE token=nullptr;TOKEN_PRIVILEGES previous{};DWORD size=0;bool changed=false;
        ~Privilege(){if(changed)AdjustTokenPrivileges(token,FALSE,&previous,0,nullptr,nullptr);if(token)CloseHandle(token);}} privilege;
    if(reboot&&OpenProcessToken(GetCurrentProcess(),TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY,&privilege.token)){TOKEN_PRIVILEGES tp{1};LookupPrivilegeValueW(nullptr,SE_SHUTDOWN_NAME,&tp.Privileges[0].Luid);
        tp.Privileges[0].Attributes=SE_PRIVILEGE_ENABLED;privilege.changed=AdjustTokenPrivileges(privilege.token,FALSE,&tp,sizeof(privilege.previous),&privilege.previous,&privilege.size)&&GetLastError()==ERROR_SUCCESS;}
    Sc service{openService(t,m,name,SERVICE_CHANGE_CONFIG|(restart?SERVICE_START:0))},manager{m};
    SC_ACTION actions[3];for(int i=0;i<3;++i)actions[i]={r.actions[i],r.delayMs[i]};Text command=r.command,message=r.rebootMessage;
    SERVICE_FAILURE_ACTIONSW f{r.resetSeconds,message.data(),command.data(),r.count<3?r.count:3,actions};
    wincheck(ChangeServiceConfig2W(service.h,SERVICE_CONFIG_FAILURE_ACTIONS,&f)!=FALSE,L"Set service recovery actions");
    SERVICE_FAILURE_ACTIONS_FLAG flag{r.onNonCrashFailures};
    wincheck(ChangeServiceConfig2W(service.h,SERVICE_CONFIG_FAILURE_ACTIONS_FLAG,&flag)!=FALSE,L"Set recovery for stops with errors");
}
bool setDeviceEnabled(const Text& instance,bool enable){
    DevSet set{INVALID_HANDLE_VALUE};SP_DEVINFO_DATA dev{};selectDevice(set,dev,instance);
    SP_PROPCHANGE_PARAMS change{};change.ClassInstallHeader.cbSize=sizeof(SP_CLASSINSTALL_HEADER);change.ClassInstallHeader.InstallFunction=DIF_PROPERTYCHANGE;
    change.StateChange=enable?DICS_ENABLE:DICS_DISABLE;change.Scope=DICS_FLAG_CONFIGSPECIFIC;
    wincheck(SetupDiSetClassInstallParamsW(set.h,&dev,&change.ClassInstallHeader,sizeof(change))!=FALSE,L"Set device change parameters");
    wincheck(SetupDiCallClassInstaller(DIF_PROPERTYCHANGE,set.h,&dev)!=FALSE,L"Apply device state change");return needsRestart(set,dev);
}
bool uninstallDevice(const Text& instance){
    DevSet set{INVALID_HANDLE_VALUE};SP_DEVINFO_DATA dev{};selectDevice(set,dev,instance);
    SP_REMOVEDEVICE_PARAMS rm{};rm.ClassInstallHeader.cbSize=sizeof(SP_CLASSINSTALL_HEADER);rm.ClassInstallHeader.InstallFunction=DIF_REMOVE;rm.Scope=DI_REMOVEDEVICE_GLOBAL;
    wincheck(SetupDiSetClassInstallParamsW(set.h,&dev,&rm.ClassInstallHeader,sizeof(rm))!=FALSE,L"Set device removal parameters");
    wincheck(SetupDiCallClassInstaller(DIF_REMOVE,set.h,&dev)!=FALSE,L"Uninstall device");return needsRestart(set,dev);
}
void rescanDevices(){
    DEVINST root=0;auto cr=CM_Locate_DevNodeW(&root,nullptr,CM_LOCATE_DEVNODE_NORMAL);if(cr!=CR_SUCCESS)throw Failure{L"Locate the device tree root",CM_MapCrToWin32Err(cr,ERROR_NOT_FOUND),false};
    cr=CM_Reenumerate_DevNode(root,CM_REENUMERATE_SYNCHRONOUS);if(cr!=CR_SUCCESS)throw Failure{L"Scan for hardware changes",CM_MapCrToWin32Err(cr,ERROR_GEN_FAILURE),false};
}
DeviceState deviceState(const Text& instance){
    DeviceState s;DEVINST d=0;auto cr=CM_Locate_DevNodeW(&d,const_cast<DEVINSTID_W>(instance.c_str()),CM_LOCATE_DEVNODE_NORMAL);
    if(cr!=CR_SUCCESS){s.present=false;return s;}s.present=true;ULONG status=0,problem=0;
    if(CM_Get_DevNode_Status(&status,&problem,d,0)==CR_SUCCESS){s.status=status;s.problem=(status&DN_HAS_PROBLEM)?problem:0;s.started=(status&DN_STARTED)!=0;}
    return s;
}
}
