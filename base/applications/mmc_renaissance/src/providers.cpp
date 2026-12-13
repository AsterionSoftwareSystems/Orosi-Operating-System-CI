#include "console.hpp"
#include "event_views.hpp"
#include <wbemidl.h>
#include <wrl/client.h>
#include <comdef.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <lm.h>
#include <winsvc.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <wincrypt.h>
#include <atlstr.h>
#include "../upstream/base/applications/mscutils/certmgr/CCert.hpp"
#include <winevt.h>
#include <taskschd.h>
#include <userenv.h>
#include <initguid.h>
#include <gpedit.h>
#include "admx.hpp"
#include "gpo_files.hpp"
#include <set>
#include <map>
#include <memory>
#include <algorithm>
#include <chrono>
#include <cstring>
namespace orosi {
using Microsoft::WRL::ComPtr;
using Cancel=std::function<bool()>;
using namespace std::chrono;
namespace {
constexpr size_t limit=4096;
void checkpoint(const Cancel& stop){if(stop())throw Failure{L"Query cancelled",ERROR_CANCELLED,false};}
template<class T,auto release> struct Owner {
    T p; ~Owner(){if(p)release(p);}
    Owner(T value):p(value){} Owner(const Owner&)=delete;
};
struct Variant {VARIANT v;Variant(){VariantInit(&v);}~Variant(){VariantClear(&v);}};
Text value(IWbemClassObject* item,const wchar_t* field){
    Variant v;checked(item->Get(field,0,&v.v,nullptr,nullptr),field);
    if(v.v.vt==VT_EMPTY||v.v.vt==VT_NULL)return {};
    Variant s;checked(VariantChangeType(&s.v,&v.v,0,VT_BSTR),field);
    return s.v.bstrVal?s.v.bstrVal:L"";
}
Rows wmi(const Target& t,const wchar_t* ns,const wchar_t* query,const wchar_t* a,const wchar_t* b,const wchar_t* c,const Cancel& stop){
    ComPtr<IWbemLocator> locator;
    checked(CoCreateInstance(CLSID_WbemLocator,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&locator)),L"WMI locator");
    Text path=t.machine.empty()?Text(ns):L"\\\\"+t.machine+L"\\"+ns;
    ComPtr<IWbemServices> service;
    checked(locator->ConnectServer(_bstr_t(path.c_str()),nullptr,nullptr,nullptr,WBEM_FLAG_CONNECT_USE_MAX_WAIT,nullptr,nullptr,&service),path.c_str());
    auto secure=[](IUnknown* obj){checked(CoSetProxyBlanket(obj,RPC_C_AUTHN_DEFAULT,RPC_C_AUTHZ_DEFAULT,COLE_DEFAULT_PRINCIPAL,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IMPERSONATE,nullptr,EOAC_NONE),L"WMI proxy security");};
    secure(service.Get());ComPtr<IEnumWbemClassObject> enumerator;
    checked(service->ExecQuery(_bstr_t(L"WQL"),_bstr_t(query),WBEM_FLAG_FORWARD_ONLY|WBEM_FLAG_RETURN_IMMEDIATELY,nullptr,&enumerator),L"WMI query");
    secure(enumerator.Get());Rows out;auto end=steady_clock::now()+seconds(25);
    while(out.size()<limit){
        checkpoint(stop);if(steady_clock::now()>end)throw Failure{L"WMI enumeration",ERROR_TIMEOUT,false};
        ComPtr<IWbemClassObject> item;ULONG count=0;
        auto hr=enumerator->Next(500,1,&item,&count);checked(hr,L"WMI enumeration");
        if(count)out.push_back({value(item.Get(),a),value(item.Get(),b),value(item.Get(),c)});
        else if(hr!=WBEM_S_TIMEDOUT)break;
    }
    return out;
}
const wchar_t* remote(const Target& t){return t.machine.empty()?nullptr:t.machine.c_str();}
Text unc(const Target& t){return t.machine.empty()?L"":L"\\\\"+t.machine;}
Text serviceState(DWORD state){
    switch(state){case SERVICE_RUNNING:return L"Running";case SERVICE_STOPPED:return L"Stopped";case SERVICE_PAUSED:return L"Paused";
    case SERVICE_START_PENDING:return L"Starting";case SERVICE_STOP_PENDING:return L"Stopping";case SERVICE_PAUSE_PENDING:return L"Pausing";
    case SERVICE_CONTINUE_PENDING:return L"Resuming";default:return std::to_wstring(state);}
}
Rows services(const Target& t,const Cancel& stop){
    Owner<SC_HANDLE,CloseServiceHandle> scm(OpenSCManagerW(remote(t),nullptr,SC_MANAGER_CONNECT|SC_MANAGER_ENUMERATE_SERVICE));
    wincheck(scm.p!=nullptr,L"Open service manager");DWORD resume=0;Rows out;
    std::vector<BYTE> buf(256*1024);
    do{checkpoint(stop);DWORD needed=0,count=0;
        BOOL ok=EnumServicesStatusExW(scm.p,SC_ENUM_PROCESS_INFO,SERVICE_WIN32,SERVICE_STATE_ALL,buf.data(),DWORD(buf.size()),&needed,&count,&resume,nullptr);
        DWORD err=ok?0:GetLastError();if(err&&err!=ERROR_MORE_DATA)throw Failure{L"Enumerate services",err,false};
        auto entries=reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
        for(DWORD i=0;i<count&&out.size()<limit;++i){auto& e=entries[i];DWORD state=e.ServiceStatusProcess.dwCurrentState;
            Row row{e.lpServiceName,e.lpDisplayName,serviceState(state)};Text description,startup,account;
            if(Owner<SC_HANDLE,CloseServiceHandle> svc(OpenServiceW(scm.p,e.lpServiceName,SERVICE_QUERY_CONFIG));svc.p){
                DWORD n=0;QueryServiceConfigW(svc.p,nullptr,0,&n);std::vector<BYTE> cfg(n?n:1);
                if(n&&QueryServiceConfigW(svc.p,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cfg.data()),n,&n)){auto c=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cfg.data());
                    startup=c->dwStartType==SERVICE_AUTO_START?L"Automatic":c->dwStartType==SERVICE_DEMAND_START?L"Manual":c->dwStartType==SERVICE_DISABLED?L"Disabled":c->dwStartType==SERVICE_BOOT_START?L"Boot":L"System";
                    account=c->lpServiceStartName?c->lpServiceStartName:L"";
                    if(!_wcsicmp(account.c_str(),L"LocalSystem"))account=L"Local System";else if(!_wcsnicmp(account.c_str(),L"NT AUTHORITY\\",13))account=account.substr(13);}
                n=0;QueryServiceConfig2W(svc.p,SERVICE_CONFIG_DESCRIPTION,nullptr,0,&n);std::vector<BYTE> d(n?n:1);
                if(n&&QueryServiceConfig2W(svc.p,SERVICE_CONFIG_DESCRIPTION,d.data(),n,&n)){auto s=reinterpret_cast<SERVICE_DESCRIPTIONW*>(d.data())->lpDescription;if(s)description=s;}}
            try{startup=startupLabel(readServiceConfig(t,e.lpServiceName));}catch(const Failure&){}
            row.cells={e.lpDisplayName,description,state==SERVICE_STOPPED?Text{}:serviceState(state),startup,account};out.push_back(std::move(row));}
        if(ok||out.size()==limit)break;
        if(!count)throw Failure{L"Service buffer limit",ERROR_MORE_DATA,false};
    }while(resume);
    return out;
}
Rows devices(const Target& t,const Cancel& stop){
    HDEVINFO h=SetupDiGetClassDevsExW(nullptr,nullptr,nullptr,DIGCF_ALLCLASSES|(t.hiddenDevices?0:DIGCF_PRESENT),nullptr,remote(t),nullptr);
    wincheck(h!=INVALID_HANDLE_VALUE,L"Open device inventory");
    Owner<HDEVINFO,SetupDiDestroyDeviceInfoList> owner(h);Rows out;
    for(DWORD i=0;out.size()<limit;++i){
        checkpoint(stop);SP_DEVINFO_DATA d{sizeof(d)};
        if(!SetupDiEnumDeviceInfo(h,i,&d)){if(GetLastError()==ERROR_NO_MORE_ITEMS)break;wincheck(false,L"Enumerate devices");}
        wchar_t id[MAX_DEVICE_ID_LEN]{};wincheck(SetupDiGetDeviceInstanceIdW(h,&d,id,MAX_DEVICE_ID_LEN,nullptr)!=0,L"Device instance ID");
        auto property=[&](DWORD key){wchar_t buf[1024]{};DWORD type=0;
            if(!SetupDiGetDeviceRegistryPropertyW(h,&d,key,&type,reinterpret_cast<BYTE*>(buf),sizeof(buf)-sizeof(wchar_t),nullptr)||type!=REG_SZ)return Text{};
            return Text(buf);};
        auto label=property(SPDRP_FRIENDLYNAME);if(label.empty())label=property(SPDRP_DEVICEDESC);
        if(t.hiddenDevices){DEVINST present=0;if(t.machine.empty()&&CM_Locate_DevNodeW(&present,id,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS)label=(label.empty()?Text(id):label)+L" (not connected)";}
        if(t.byConnection&&t.machine.empty()){ // keyed by the parent devnode so a tree node lists its children
            Text parent;DEVINST node=0,up=0;wchar_t pid[MAX_DEVICE_ID_LEN]{};
            if(CM_Locate_DevNodeW(&node,id,CM_LOCATE_DEVNODE_NORMAL)==CR_SUCCESS&&CM_Get_Parent(&up,node,0)==CR_SUCCESS&&CM_Get_Device_IDW(up,pid,MAX_DEVICE_ID_LEN,0)==CR_SUCCESS)parent=pid;
            Text name=label.empty()?Text(id):label;out.push_back({name,parent,id,{},{name,property(SPDRP_CLASS),id}});continue;}
        out.push_back({label.empty()?id:label,property(SPDRP_CLASS),id});
    }
    std::stable_sort(out.begin(),out.end(),[](const Row& a,const Row& b){int c=_wcsicmp(a.type.c_str(),b.type.c_str());return c?c<0:_wcsicmp(a.name.c_str(),b.name.c_str())<0;});
    return out;
}
Rows net(const Target& t,Module module,const Cancel& stop){
    auto server=unc(t);LPCWSTR name=server.empty()?nullptr:server.c_str();Rows out;
    int kinds=module==Module::Users?2:1;
    for(int kind=0;kind<kinds;++kind){
        DWORD resume=0;DWORD_PTR groupResume=0;
        do{checkpoint(stop);BYTE* buffer=nullptr;DWORD count=0,total=0;
            auto status=module==Module::Shares?NetShareEnum(const_cast<LPWSTR>(name),1,&buffer,65536,&count,&total,&resume):
                kind==0?NetUserEnum(name,0,FILTER_NORMAL_ACCOUNT,&buffer,65536,&count,&total,&resume):
                    NetLocalGroupEnum(name,1,&buffer,65536,&count,&total,&groupResume);
            Owner<BYTE*,NetApiBufferFree> owner(buffer);
            if(status!=NERR_Success&&status!=ERROR_MORE_DATA)throw Failure{L"Network management enumeration",status,false};
            for(DWORD i=0;i<count&&out.size()<limit;++i){
                if(module==Module::Shares){auto& s=reinterpret_cast<SHARE_INFO_1*>(buffer)[i];out.push_back({s.shi1_netname,L"Share",s.shi1_remark?s.shi1_remark:L""});}
                else if(!kind){out.push_back({reinterpret_cast<USER_INFO_0*>(buffer)[i].usri0_name,L"User",L""});}
                else{auto& g=reinterpret_cast<LOCALGROUP_INFO_1*>(buffer)[i];out.push_back({g.lgrpi1_name,L"Group",g.lgrpi1_comment?g.lgrpi1_comment:L""});}
            }
            if(status==NERR_Success||out.size()==limit)break;
            if(!count)throw Failure{L"Network enumeration",ERROR_MORE_DATA,false};
        }while(true);
    }return out;
}
Rows certificates(const Target& t,const Cancel& stop){
    Rows out;for(auto name:{L"MY",L"ROOT",L"CA",L"TrustedPublisher",L"Disallowed"}){
        checkpoint(stop);Text path=t.machine.empty()?Text(name):unc(t)+L"\\"+name;
        if(!t.machine.empty()&&!t.machineCertificates)throw Failure{L"Remote current-user certificate store",ERROR_NOT_SUPPORTED,false};
        DWORD scope=t.machineCertificates?CERT_SYSTEM_STORE_LOCAL_MACHINE:CERT_SYSTEM_STORE_CURRENT_USER;
        HCERTSTORE store=CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,scope|CERT_STORE_READONLY_FLAG|CERT_STORE_OPEN_EXISTING_FLAG,path.c_str());
        if(!store){DWORD e=GetLastError();if(e==ERROR_FILE_NOT_FOUND)continue;throw Failure{L"Open certificate store "+path,e,false};}
        struct Close{HCERTSTORE h;~Close(){CertCloseStore(h,0);}} close{store};
        struct Context{PCCERT_CONTEXT p=nullptr;~Context(){if(p)CertFreeCertificateContext(p);}} ctx;
        while(out.size()<limit){checkpoint(stop);ctx.p=CertEnumCertificatesInStore(store,ctx.p);if(!ctx.p){
            DWORD e=GetLastError();if(e!=DWORD(CRYPT_E_NOT_FOUND)&&e!=ERROR_NO_MORE_ITEMS)throw Failure{L"Enumerate certificates",e,false};break;}
            CCert cert(ctx.p);
            DWORD size=20;std::vector<BYTE> hash(size);
            wincheck(CertGetCertificateContextProperty(ctx.p,CERT_SHA1_HASH_PROP_ID,hash.data(),&size)!=FALSE,L"Certificate identity");
            hash.resize(size);
            out.push_back({cert.GetSubjectName().GetString(),name,cert.GetIssuerName().GetString(),std::move(hash)});
        }
    }return out;
}
Rows events(const Target& t,const Cancel& stop){
    if(t.channel==L"@overview"&&t.view.empty()&&!t.logFile){Row r;r.name=L"Overview";r.type=L"Overview";r.value=eventOverview(t);return {std::move(r)};}
    EVT_HANDLE session=nullptr;if(!t.machine.empty()){
        EVT_RPC_LOGIN login{};login.Server=const_cast<LPWSTR>(t.machine.c_str());login.Flags=EvtRpcLoginAuthDefault;
        session=EvtOpenSession(EvtRpcLogin,&login,0,0);wincheck(session!=nullptr,L"Open remote event session");}
    Owner<EVT_HANDLE,EvtClose> connection(session);
    Owner<EVT_HANDLE,EvtClose> q(!t.view.empty()?EvtQuery(session,nullptr,t.view.c_str(),EvtQueryChannelPath|EvtQueryReverseDirection)
        :EvtQuery(session,t.channel.c_str(),t.query.empty()?L"*":t.query.c_str(),(t.logFile?EvtQueryFilePath:EvtQueryChannelPath)|EvtQueryReverseDirection));
    if(!q.p&&GetLastError()==ERROR_EVT_CHANNEL_NOT_FOUND&&t.view.empty()&&!t.logFile&&t.channel==L"ForwardedEvents")return {}; // Windows lists Forwarded Events as an empty log until a subscription feeds it
    wincheck(q.p!=nullptr,(L"Query event log "+t.channel).c_str());
    Owner<EVT_HANDLE,EvtClose> context(EvtCreateRenderContext(0,nullptr,EvtRenderContextSystem));
    wincheck(context.p!=nullptr,L"Create event render context");Rows out;
    while(out.size()<1000){checkpoint(stop);EVT_HANDLE e=nullptr;DWORD count=0;
        if(!EvtNext(q.p,1,&e,2000,0,&count)){if(GetLastError()==ERROR_NO_MORE_ITEMS)break;wincheck(false,L"Read event log");}
        Owner<EVT_HANDLE,EvtClose> entry(e);DWORD bytes=0,n=0;EvtRender(context.p,e,EvtRenderEventValues,0,nullptr,&bytes,&n);
        if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||bytes>4*1024*1024)wincheck(false,L"Read event properties");
        std::vector<BYTE> buffer(bytes);wincheck(EvtRender(context.p,e,EvtRenderEventValues,bytes,buffer.data(),&bytes,&n)!=0,L"Render event properties");
        auto p=reinterpret_cast<EVT_VARIANT*>(buffer.data());
        if(n>EvtSystemEventRecordId){
            Text description=t.channel+L" record "+std::to_wstring(p[EvtSystemEventRecordId].UInt64Val);
            ULARGE_INTEGER timestamp{};timestamp.QuadPart=p[EvtSystemTimeCreated].FileTimeVal;
            FILETIME ft{timestamp.LowPart,timestamp.HighPart};SYSTEMTIME utc{};wchar_t date[40]{};
            if(FileTimeToSystemTime(&ft,&utc)){swprintf_s(date,L"  %04u-%02u-%02u %02u:%02u:%02u UTC",utc.wYear,utc.wMonth,utc.wDay,utc.wHour,utc.wMinute,utc.wSecond);description+=date;}
            auto record=p[EvtSystemEventRecordId].UInt64Val;std::vector<BYTE> identity(sizeof(record));memcpy(identity.data(),&record,sizeof(record));
            if(!t.view.empty()&&n>EvtSystemChannel&&p[EvtSystemChannel].Type==EvtVarTypeString&&p[EvtSystemChannel].StringVal){ // a custom view spans logs: the row remembers its own
                Text channel=p[EvtSystemChannel].StringVal;description=channel+L" record "+std::to_wstring(record);
                auto bytes=reinterpret_cast<const BYTE*>(channel.data());identity.insert(identity.end(),bytes,bytes+channel.size()*sizeof(wchar_t));}
            Text source=p[EvtSystemProviderName].Type==EvtVarTypeString&&p[EvtSystemProviderName].StringVal?p[EvtSystemProviderName].StringVal:L"";
            BYTE level=p[EvtSystemLevel].Type==EvtVarTypeByte?p[EvtSystemLevel].ByteVal:0;USHORT task=p[EvtSystemTask].Type==EvtVarTypeUInt16?p[EvtSystemTask].UInt16Val:0;
            const wchar_t* levels[]={L"Information",L"Critical",L"Error",L"Warning",L"Information",L"Verbose"};
            Row row{source,L"Event "+std::to_wstring(p[EvtSystemEventID].UInt16Val),description,std::move(identity)};
            row.cells={level<6?levels[level]:std::to_wstring(level),localTime(ft),source,std::to_wstring(p[EvtSystemEventID].UInt16Val),task?L"("+std::to_wstring(task)+L")":L"None"};
            out.push_back(std::move(row));
        }
    }return out;
}
Text taskTime(const FILETIME& utc){
    SYSTEMTIME st{};wchar_t text[40]{};
    if(!FileTimeToSystemTime(&utc,&st))return L"unknown";
    swprintf_s(text,L"%04u-%02u-%02u %02u:%02u:%02u UTC",st.wYear,st.wMonth,st.wDay,st.wHour,st.wMinute,st.wSecond);return text;
}
Text taskResult(DWORD result){
    wchar_t text[24]{};
    if(result==0x00041301)return L"running";if(result==0x00041303)return L"has not run";
    swprintf_s(text,result?L"result 0x%08lX":L"success",result);return text;
}
// Windows 11 Task Scheduler list columns: Name, Status, Triggers, Next Run Time, Last Run Time, Last Run Result, Author, Created
Text listTime(DATE d){SYSTEMTIME st{};if(d<=0||!VariantTimeToSystemTime(d,&st))return {};wchar_t date[64]{},time[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&st,nullptr,date,64,nullptr);GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,0,&st,nullptr,time,64);return Text(date)+L" "+time;}
Text lastResult(DWORD code){wchar_t hex[24]{};swprintf_s(hex,L"(0x%lX)",code);
    if(code==0)return Text(L"The operation completed successfully. ")+hex;if(code==0x00041303)return Text(L"The task has not yet run. ")+hex;
    if(code==0x00041301)return Text(L"The task is currently running. ")+hex;wchar_t* msg=nullptr;
    if(FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,nullptr,code,0,reinterpret_cast<wchar_t*>(&msg),0,nullptr)&&msg){
        Text t=msg;LocalFree(msg);while(!t.empty()&&(t.back()==L'\n'||t.back()==L'\r'||t.back()==L' '))t.pop_back();return t+L" "+hex;}return hex;}
std::vector<Text> taskCells(const Row& row,IRegisteredTask* item){
    Text leaf=row.name.substr(row.name.rfind(L'\\')+1),triggers,author,created;DATE next=0,last=0;LONG code=0x00041303;
    _bstr_t xml;if(item->get_Xml(xml.GetAddress())==S_OK&&xml.length())try{auto m=taskFromXml(static_cast<const wchar_t*>(xml));triggers=triggerSummary(m);author=m.author;
        SYSTEMTIME st{};if(swscanf(m.date.c_str(),L"%hu-%hu-%huT%hu:%hu:%hu",&st.wYear,&st.wMonth,&st.wDay,&st.wHour,&st.wMinute,&st.wSecond)>=5){DATE d=0;SystemTimeToVariantTime(&st,&d);created=listTime(d);}}
        catch(const Failure&){}
    item->get_NextRunTime(&next);item->get_LastRunTime(&last);item->get_LastTaskResult(&code);
    // a task that never ran shows the scheduler's epoch, 11/30/1999, as Windows 11 does
    return {leaf,row.value,triggers,listTime(next),last>0?listTime(last):listTime(36494.0),lastResult(DWORD(code)),author,created};}
// Last/next run from the task object, then the bounded history the Schedule service keeps for it (local only, newest first).
void appendTaskHistory(Rows& out,const Text& path,IRegisteredTask* item){
    struct Entry{ULONGLONG start,end;DWORD result,reserved;};
    DATE when=0;SYSTEMTIME st{},utc{};FILETIME ft{};Text detail;LONG code=0;
    // get_LastRunTime is local time; the labels here are UTC.
    if(item->get_LastTaskResult(&code)==S_OK&&item->get_LastRunTime(&when)==S_OK&&when>0&&VariantTimeToSystemTime(when,&st)&&TzSpecificLocalTimeToSystemTime(nullptr,&st,&utc))
        detail=L"Last run "+taskTime((SystemTimeToFileTime(&utc,&ft),ft))+L" ("+taskResult(static_cast<DWORD>(code))+L")";
    else detail=L"Never run";
    if(out.size()<limit)out.push_back({path,L"Last run",detail});
    Text key=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskState"+path;
    HKEY raw=nullptr;if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,key.c_str(),0,KEY_READ,&raw))return;Owner<HKEY,RegCloseKey> hk(raw);
    Entry list[16]{};DWORD size=sizeof(list),type=0;
    if(RegQueryValueExW(raw,L"History",nullptr,&type,reinterpret_cast<BYTE*>(list),&size)||type!=REG_BINARY)return;
    for(size_t i=size/sizeof(Entry);i-->0&&out.size()<limit;){
        FILETIME start{DWORD(list[i].start),DWORD(list[i].start>>32)};Text text=L"Started "+taskTime(start);
        if(list[i].end==~0ULL)text+=L", still running";
        else text+=L", ended "+taskTime(FILETIME{DWORD(list[i].end),DWORD(list[i].end>>32)})+L", "+taskResult(list[i].result);
        out.push_back({path,L"Run history",text});}
}
Rows tasks(const Target& t,const Cancel& stop){
    ComPtr<ITaskService> svc;checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)),L"Task Scheduler");
    _variant_t empty,server;if(!t.machine.empty())server=t.machine.c_str();
    checked(svc->Connect(server,empty,empty,empty),L"Connect Task Scheduler");ComPtr<ITaskFolder> root;
    checked(svc->GetFolder(_bstr_t(L"\\"),&root),L"Task root");
    std::vector<ComPtr<ITaskFolder>> pending{root};Rows out;size_t visited=0;
    while(!pending.empty()&&out.size()<limit&&visited++<limit){checkpoint(stop);auto folder=pending.back();pending.pop_back();
        ComPtr<IRegisteredTaskCollection> list;checked(folder->GetTasks(TASK_ENUM_HIDDEN,&list),L"Enumerate tasks");
        LONG n=0;checked(list->get_Count(&n),L"Task count");
        for(LONG i=1;i<=n&&out.size()<limit;++i){checkpoint(stop);ComPtr<IRegisteredTask> item;checked(list->get_Item(_variant_t(i),&item),L"Read task");
            _bstr_t path;checked(item->get_Path(path.GetAddress()),L"Task path");TASK_STATE state;checked(item->get_State(&state),L"Task state");
            const wchar_t* states[]={L"Unknown",L"Disabled",L"Queued",L"Ready",L"Running"};
            Row row{static_cast<const wchar_t*>(path),L"Scheduled task",state>=0&&state<=4?states[state]:L"Unknown"};row.cells=taskCells(row,item.Get());
            out.push_back(std::move(row));
            if(t.machine.empty())appendTaskHistory(out,static_cast<const wchar_t*>(path),item.Get());}
        ComPtr<ITaskFolderCollection> folders;checked(folder->GetFolders(0,&folders),L"Enumerate task folders");checked(folders->get_Count(&n),L"Folder count");
        for(LONG i=1;i<=n&&pending.size()<limit;++i){ComPtr<ITaskFolder> child;checked(folders->get_Item(_variant_t(i),&child),L"Read folder");
            _bstr_t folderPath;if(child->get_Path(folderPath.GetAddress())==S_OK)out.push_back({static_cast<const wchar_t*>(folderPath),L"Task folder",{}});pending.push_back(child);}
    }return out;
}
// Local Security Policy read tree. Each row's type is the navigation category (views.cpp)
// and cells carries the Policy / Scope / Security Setting columns (columnsFor(Module::Security)).
Row secRow(const wchar_t* category,Text name,Text setting){
    Row r;r.name=std::move(name);r.type=category;r.value=std::move(setting);r.cells={r.name,r.type,r.value};return r;}
// Account Policies: Password Policy (USER_MODALS_INFO_0) and Account Lockout Policy (level 3).
Rows accountPolicies(const Target& t){
    Rows out;auto hostStr=unc(t);const wchar_t* server=hostStr.empty()?nullptr:hostStr.c_str();
    auto days=[](DWORD secs)->Text{return(secs==TIMEQ_FOREVER)?Text(L"Never"):std::to_wstring(secs/86400)+L" days";};
    BYTE* d0=nullptr;DWORD e0=NetUserModalsGet(server,0,&d0);Owner<BYTE*,NetApiBufferFree> o0(d0);
    if(e0==NERR_Success){auto m=reinterpret_cast<USER_MODALS_INFO_0*>(d0);
        out.push_back(secRow(L"Password Policy",L"Enforce password history",std::to_wstring(m->usrmod0_password_hist_len)+L" passwords remembered"));
        out.push_back(secRow(L"Password Policy",L"Maximum password age",days(m->usrmod0_max_passwd_age)));
        out.push_back(secRow(L"Password Policy",L"Minimum password age",days(m->usrmod0_min_passwd_age)));
        out.push_back(secRow(L"Password Policy",L"Minimum password length",std::to_wstring(m->usrmod0_min_passwd_len)+L" characters"));}
    else out.push_back(secRow(L"Password Policy",L"Password policy",L"Unavailable: "+describe({L"NetUserModalsGet",e0,false})));
    BYTE* d3=nullptr;DWORD e3=NetUserModalsGet(server,3,&d3);Owner<BYTE*,NetApiBufferFree> o3(d3);
    auto mins=[](DWORD secs)->Text{return(secs==TIMEQ_FOREVER)?Text(L"Never"):std::to_wstring(secs/60)+L" minutes";};
    if(e3==NERR_Success){auto m=reinterpret_cast<USER_MODALS_INFO_3*>(d3);
        out.push_back(secRow(L"Account Lockout Policy",L"Account lockout threshold",m->usrmod3_lockout_threshold?std::to_wstring(m->usrmod3_lockout_threshold)+L" invalid logon attempts":L"0 (account will not lock out)"));
        out.push_back(secRow(L"Account Lockout Policy",L"Account lockout duration",mins(m->usrmod3_lockout_duration)));
        out.push_back(secRow(L"Account Lockout Policy",L"Reset account lockout counter after",mins(m->usrmod3_lockout_observation_window)));}
    else out.push_back(secRow(L"Account Lockout Policy",L"Account lockout policy",L"Unavailable: "+describe({L"NetUserModalsGet",e3,false})));
    return out;
}
// Local Policies > Audit Policy (read): LSA PolicyAuditEventsInformation.
Rows auditPolicy(const Target& t){
    LSA_OBJECT_ATTRIBUTES attr{};attr.Length=sizeof(attr);LSA_UNICODE_STRING host{};auto server=unc(t);host.Buffer=server.data();host.Length=USHORT(server.size()*sizeof(wchar_t));host.MaximumLength=host.Length;
    LSA_HANDLE h=nullptr;auto check=[](NTSTATUS s){if(s)throw Failure{L"Read LSA audit policy",LsaNtStatusToWinError(s),false};};
    check(LsaOpenPolicy(t.machine.empty()?nullptr:&host,&attr,POLICY_VIEW_AUDIT_INFORMATION,&h));Owner<LSA_HANDLE,LsaClose> policy(h);
    PVOID data=nullptr;check(LsaQueryInformationPolicy(h,PolicyAuditEventsInformation,&data));Owner<PVOID,LsaFreeMemory> owned(data);
    auto info=static_cast<POLICY_AUDIT_EVENTS_INFO*>(data);
    Rows out;out.push_back(secRow(L"Audit Policy",L"Auditing mode",info->AuditingMode?L"Enabled":L"Disabled"));
    const wchar_t* types[]={L"Audit system events",L"Audit logon events",L"Audit object access",L"Audit privilege use",L"Audit process tracking",L"Audit policy change",L"Audit account management",L"Audit directory service access",L"Audit account logon events"};
    for(ULONG i=0;i<info->MaximumAuditEventCount;++i){auto flags=info->EventAuditingOptions[i];
        out.push_back(secRow(L"Audit Policy",i<std::size(types)?types[i]:std::to_wstring(i),flags&1?(flags&2?L"Success, Failure":L"Success"):(flags&2?L"Failure":L"No auditing")));}
    return out;
}
// Local Policies > User Rights Assignment (read): the holders of each privilege/logon right.
Rows userRights(const Target& t){
    LSA_OBJECT_ATTRIBUTES attr{};attr.Length=sizeof(attr);LSA_UNICODE_STRING host{};auto server=unc(t);host.Buffer=server.data();host.Length=USHORT(server.size()*sizeof(wchar_t));host.MaximumLength=host.Length;
    LSA_HANDLE h=nullptr;NTSTATUS s=LsaOpenPolicy(t.machine.empty()?nullptr:&host,&attr,POLICY_VIEW_LOCAL_INFORMATION|POLICY_LOOKUP_NAMES,&h); // LsaEnumerateAccountsWithUserRight requires POLICY_LOOKUP_NAMES
    if(s)throw Failure{L"Open LSA policy for user rights",LsaNtStatusToWinError(s),false};
    Owner<LSA_HANDLE,LsaClose> policy(h);
    static const wchar_t* rights[]={L"SeInteractiveLogonRight",L"SeNetworkLogonRight",L"SeRemoteInteractiveLogonRight",L"SeBatchLogonRight",L"SeServiceLogonRight",
        L"SeDenyInteractiveLogonRight",L"SeDenyNetworkLogonRight",L"SeDenyRemoteInteractiveLogonRight",L"SeDenyBatchLogonRight",L"SeDenyServiceLogonRight",
        L"SeBackupPrivilege",L"SeRestorePrivilege",L"SeShutdownPrivilege",L"SeRemoteShutdownPrivilege",L"SeTakeOwnershipPrivilege",L"SeDebugPrivilege",
        L"SeSystemtimePrivilege",L"SeTimeZonePrivilege",L"SeSecurityPrivilege",L"SeLoadDriverPrivilege",L"SeManageVolumePrivilege",L"SeIncreaseQuotaPrivilege",
        L"SeAssignPrimaryTokenPrivilege",L"SeCreatePagefilePrivilege",L"SeChangeNotifyPrivilege",L"SeProfileSingleProcessPrivilege",L"SeSystemProfilePrivilege",
        L"SeCreateGlobalPrivilege",L"SeImpersonatePrivilege"};
    Rows out;
    for(auto name:rights){
        LSA_UNICODE_STRING right{};right.Length=USHORT(wcslen(name)*sizeof(wchar_t));right.MaximumLength=right.Length;right.Buffer=const_cast<PWSTR>(name);
        PVOID list=nullptr;ULONG count=0;NTSTATUS e=LsaEnumerateAccountsWithUserRight(h,&right,&list,&count);
        Text holders;
        if(!e&&list){Owner<PVOID,LsaFreeMemory> owned(list);auto items=static_cast<LSA_ENUMERATION_INFORMATION*>(list);
            for(ULONG i=0;i<count;++i){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE use{};
                if(!holders.empty())holders+=L", ";
                if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),items[i].Sid,acct,&a,dom,&b,&use))holders+=(*dom?Text(dom)+L"\\":Text{})+acct;
                else{LPWSTR sid=nullptr;if(ConvertSidToStringSidW(items[i].Sid,&sid)){holders+=sid;LocalFree(sid);}else holders+=L"(unresolved SID)";}}}
        out.push_back(secRow(L"User Rights Assignment",name,holders));
    }
    return out;
}
}
std::vector<Text> taskFolders(const Target& t){
    ComPtr<ITaskService> svc;checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&svc)),L"Task Scheduler");
    _variant_t empty,server;if(!t.machine.empty())server=t.machine.c_str();checked(svc->Connect(server,empty,empty,empty),L"Connect Task Scheduler");
    ComPtr<ITaskFolder> root;checked(svc->GetFolder(_bstr_t(L"\\"),&root),L"Task root");std::vector<Text> out;std::vector<ComPtr<ITaskFolder>> pending{root};
    while(!pending.empty()&&out.size()<limit){auto f=pending.back();pending.pop_back();ComPtr<ITaskFolderCollection> list;if(f->GetFolders(0,&list)!=S_OK)continue;
        LONG n=0;list->get_Count(&n);std::vector<ComPtr<ITaskFolder>> children;
        for(LONG i=1;i<=n;++i){ComPtr<ITaskFolder> c;if(list->get_Item(_variant_t(i),&c)!=S_OK)continue;_bstr_t p;if(c->get_Path(p.GetAddress())==S_OK)out.push_back(static_cast<const wchar_t*>(p));children.push_back(c);}
        for(auto it=children.rbegin();it!=children.rend();++it)pending.push_back(*it);}
    return out;}
// System Information's Windows 11 category tree: each page is one CIMV2 query (INFO-1 classes); a
// container page has no query. Fields a, b, c fill the Item, Category and Value columns.
const std::vector<InfoCategory>& infoCategories(){
    static const std::vector<InfoCategory> list={
        {L"hw",L"Hardware Resources",nullptr,nullptr,nullptr,nullptr,nullptr},
        {L"hw.dma",L"DMA",L"hw",L"SELECT Name,DMAChannel,Status FROM Win32_DMAChannel",L"Name",L"DMAChannel",L"Status"},
        {L"hw.io",L"I/O",L"hw",L"SELECT Name,StartingAddress,Status FROM Win32_PortResource",L"Name",L"StartingAddress",L"Status"},
        {L"hw.irq",L"IRQs",L"hw",L"SELECT Name,IRQNumber,Shareable FROM Win32_IRQResource",L"Name",L"IRQNumber",L"Shareable"},
        {L"hw.mem",L"Memory",L"hw",L"SELECT Name,StartingAddress,Status FROM Win32_DeviceMemoryAddress",L"Name",L"StartingAddress",L"Status"},
        {L"comp",L"Components",nullptr,nullptr,nullptr,nullptr,nullptr},
        {L"comp.display",L"Display",L"comp",L"SELECT Name,VideoProcessor,CurrentHorizontalResolution FROM Win32_VideoController",L"Name",L"VideoProcessor",L"CurrentHorizontalResolution"},
        {L"comp.sound",L"Sound Device",L"comp",L"SELECT Name,Manufacturer,Status FROM Win32_SoundDevice",L"Name",L"Manufacturer",L"Status"},
        {L"comp.input",L"Input",L"comp",nullptr,nullptr,nullptr,nullptr},
        {L"comp.input.kbd",L"Keyboard",L"comp.input",L"SELECT Name,Description,Layout FROM Win32_Keyboard",L"Name",L"Description",L"Layout"},
        {L"comp.input.mouse",L"Pointing Device",L"comp.input",L"SELECT Name,HardwareType,PNPDeviceID FROM Win32_PointingDevice",L"Name",L"HardwareType",L"PNPDeviceID"},
        {L"comp.network",L"Network Adapter",L"comp",L"SELECT Name,AdapterType,MACAddress FROM Win32_NetworkAdapter",L"Name",L"AdapterType",L"MACAddress"},
        {L"comp.storage",L"Storage",L"comp",nullptr,nullptr,nullptr,nullptr},
        {L"comp.storage.drives",L"Drives",L"comp.storage",L"SELECT DeviceID,FileSystem,Size FROM Win32_LogicalDisk",L"DeviceID",L"FileSystem",L"Size"},
        {L"comp.storage.disks",L"Disks",L"comp.storage",L"SELECT Model,InterfaceType,Size FROM Win32_DiskDrive",L"Model",L"InterfaceType",L"Size"},
        {L"comp.cdrom",L"CD-ROM",L"comp",L"SELECT Name,Drive,MediaLoaded FROM Win32_CDROMDrive",L"Name",L"Drive",L"MediaLoaded"},
        {L"comp.usb",L"USB",L"comp",L"SELECT Name,Manufacturer,PNPDeviceID FROM Win32_USBController",L"Name",L"Manufacturer",L"PNPDeviceID"},
        {L"sw",L"Software Environment",nullptr,nullptr,nullptr,nullptr,nullptr},
        {L"sw.drivers",L"System Drivers",L"sw",L"SELECT Name,State,PathName FROM Win32_SystemDriver",L"Name",L"State",L"PathName"},
        {L"sw.env",L"Environment Variables",L"sw",L"SELECT Name,UserName,VariableValue FROM Win32_Environment",L"Name",L"UserName",L"VariableValue"},
        {L"sw.tasks",L"Running Tasks",L"sw",L"SELECT Name,ProcessId,ExecutablePath FROM Win32_Process",L"Name",L"ProcessId",L"ExecutablePath"},
        {L"sw.services",L"Services",L"sw",L"SELECT Name,State,StartMode FROM Win32_Service",L"Name",L"State",L"StartMode"},
        {L"sw.startup",L"Startup Programs",L"sw",L"SELECT Name,Location,Command FROM Win32_StartupCommand",L"Name",L"Location",L"Command"},
    };
    return list;
}

// gpedit Administrative Templates: one row per ADMX policy, typed by its class+parent category so the
// navigation tree filters it under the right node; the value is the policy's current state read from the GPO.
Rows adminTemplates(const Target& t){
    auto defs=policyDefinitions();const AdmxBundle& bundle=*defs;
    Rows out;
    // A template that failed to load is reported as a row of its own (type "!" keeps it out of
    // every node); the templates that loaded are still shown.
    for(auto& e:bundle.errors){Row r{L"Template error: "+e.file,L"!",describe(Failure{e.where,e.code,e.hresult})};r.cells={r.name,L"Error",r.value,L""};out.push_back(r);}
    auto catDisplay=[&](const Text& id)->Text{const AdmxCategory* c=bundle.category(id);if(c&&!c->displayName.empty())return c->displayName;size_t colon=id.find(L':');return colon==Text::npos?id:id.substr(colon+1);};
    auto parentOf=[&](const Text& id)->Text{const AdmxCategory* c=bundle.category(id);return c?c->parent:Text{};};
    // A folder row opens the tree node whose category is its identity (double-click, Enter, Properties).
    auto folder=[&](const Text& where,const Text& name,const Text& target){Row r{name,where,L"folder"};r.cells={name,L"",L"",L""};
        r.identity.assign(reinterpret_cast<const BYTE*>(target.data()),reinterpret_cast<const BYTE*>(target.data()+target.size()));out.push_back(r);};
    Microsoft::WRL::ComPtr<IGroupPolicyObject> gpo;
    checked(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(gpo.GetAddressOf())),L"Create Group Policy object");
    checked(t.machine.empty()?gpo->OpenLocalMachineGPO(GPO_OPEN_LOAD_REGISTRY|GPO_OPEN_READ_ONLY):gpo->OpenRemoteMachineGPO(const_cast<LPWSTR>(t.machine.c_str()),GPO_OPEN_LOAD_REGISTRY|GPO_OPEN_READ_ONLY),L"Open Group Policy object");
    folder(L"root",L"Computer Configuration",L"M:cfg");folder(L"root",L"User Configuration",L"U:cfg"); // the root lists the two configuration folders, as Windows does
    struct Section{DWORD id;const wchar_t* prefix;bool machine;HKEY root=nullptr;std::map<Text,Text> comments;~Section(){if(root)RegCloseKey(root);}};
    Section sections[2]={{GPO_SECTION_MACHINE,L"M:",true},{GPO_SECTION_USER,L"U:",false}};
    for(auto& s:sections){
        checked(gpo->GetRegistryKey(s.id,&s.root),L"Open Group Policy section");
        wchar_t path[1024]{};if(gpo->GetFileSysPath(s.id,path,1024)==S_OK){try{s.comments=readPolicyComments(path);}catch(const Failure&){}}
        Text p=s.prefix;PolicyClass cls=s.machine?PolicyClass::Machine:PolicyClass::User;
        folder(p+L"cfg",L"Software Settings",p+L"software");folder(p+L"cfg",L"Windows Settings",p+L"windows");folder(p+L"cfg",L"Administrative Templates",p+L"templates");
        folder(p+L"windows",s.machine?L"Scripts (Startup/Shutdown)":L"Scripts (Logon/Logoff)",p+L"scripts");if(s.machine)folder(p+L"windows",L"Security Settings",L"security");
        for(auto name:{s.machine?L"Startup":L"Logon",s.machine?L"Shutdown":L"Logoff"}){Row r{name,p+L"scripts",L"script"};r.cells={name,L"",L"",L""};out.push_back(r);}
        std::set<Text> need;for(auto& pol:bundle.policies){if(!(pol.policyClass==cls||pol.policyClass==PolicyClass::Both))continue;Text c=pol.parentCategory;while(!c.empty()&&need.insert(c).second)c=parentOf(c);}
        for(auto& cn:need){Text par=parentOf(cn);folder(p+(par.empty()||!need.count(par)?Text(L"templates"):par),catDisplay(cn),p+cn);}
        folder(p+L"templates",L"All Settings",p+L"*");
        for(auto& pol:bundle.policies){
            if(!(pol.policyClass==cls||pol.policyClass==PolicyClass::Both))continue;
            Text name=policyDisplayName(pol);Text state;try{state=policyState(s.root,pol,false);}catch(const Failure& f){state=describe(f);}
            auto c=s.comments.find(pol.identity());Text comment=c==s.comments.end()?L"No":L"Yes";
            Row r{name,p+pol.parentCategory,policySupportedOn(bundle,pol)+L"\n"+pol.explainText};r.identity=policyIdentity(pol);
            r.cells={name,state,comment,policyPath(bundle,pol)};
            out.push_back(r);Row all=r;all.type=p+L"*";out.push_back(all); // the same setting under All Settings
        }
    }
    return out;
}
Rows inspect(Module m,const Target& t,const Cancel& stop){
    if(!validMachine(t.machine))throw Failure{L"Invalid computer name",ERROR_INVALID_NAME,false};
    checkpoint(stop);
    switch(m){
    case Module::Information:
        for(auto& c:infoCategories())if(t.channel==c.key)return c.query?wmi(t,L"ROOT\\CIMV2",c.query,c.a,c.b,c.c,stop):Rows{};
        if(t.machine.empty())return localSummary();return wmi(t,L"ROOT\\CIMV2",L"SELECT Caption,Version,CSName FROM Win32_OperatingSystem",L"CSName",L"Caption",L"Version",stop);
    case Module::Computer:{
        auto rows=wmi(t,L"ROOT\\CIMV2",L"SELECT Name,Manufacturer,Model FROM Win32_ComputerSystem",L"Name",L"Manufacturer",L"Model",stop);
        if(t.machine.empty())appendRegistrations(rows);return rows;}
    case Module::Configuration:{auto startup=wmi(t,L"ROOT\\CIMV2",L"SELECT Name,Location,Command FROM Win32_StartupCommand",L"Name",L"Location",L"Command",stop);if(t.machine.empty())appendBootRows(startup);for(auto& svc:services(t,stop)){if(startup.size()>=limit)break;startup.push_back({svc.name,L"Service startup",svc.type});}return startup;}
    case Module::Disks:{auto disks=wmi(t,L"ROOT\\CIMV2",L"SELECT DeviceID,Model,Size FROM Win32_DiskDrive",L"DeviceID",L"Model",L"Size",stop);auto parts=wmi(t,L"ROOT\\CIMV2",L"SELECT DeviceID,Type,Size FROM Win32_DiskPartition",L"DeviceID",L"Type",L"Size",stop);
        if(t.machine.empty()){auto offsets=wmi(t,L"ROOT\\CIMV2",L"SELECT DeviceID,StartingOffset,Size FROM Win32_DiskPartition",L"DeviceID",L"StartingOffset",L"Size",stop);
            for(auto& p:parts)for(auto& o:offsets)if(o.name==p.name){ULONGLONG v=_wcstoui64(o.type.c_str(),nullptr,10);p.identity.resize(sizeof(v));std::memcpy(p.identity.data(),&v,sizeof(v));break;}}
        auto count=std::min(parts.size(),limit-disks.size());disks.insert(disks.end(),parts.begin(),parts.begin()+count);
        if(disks.size()<limit&&t.machine.empty())appendVolumes(disks,stop);return disks;}
    case Module::Performance:
        // PDH has no remote machine path on Orosi yet; a remote target keeps the WMI processor view
        if(t.machine.empty())return perfSample();
        return wmi(t,L"ROOT\\CIMV2",L"SELECT Name,PercentProcessorTime,PercentIdleTime FROM Win32_PerfFormattedData_PerfOS_Processor",L"Name",L"PercentProcessorTime",L"PercentIdleTime",stop);
    case Module::Policy:return adminTemplates(t);
    case Module::Devices:return devices(t,stop);case Module::Events:return events(t,stop);case Module::Services:return services(t,stop);
    case Module::Certificates:return certificates(t,stop);case Module::Shares:case Module::Users:return net(t,m,stop);
    case Module::Tasks:return tasks(t,stop);
    case Module::Security:{
        Rows rows=accountPolicies(t);checkpoint(stop);
        try{auto audit=auditPolicy(t);rows.insert(rows.end(),audit.begin(),audit.end());}
        catch(const Failure& f){rows.push_back(secRow(L"Audit Policy",L"Audit policy",L"Unavailable: "+describe(f)));}
        checkpoint(stop);
        try{auto rights=userRights(t);rows.insert(rows.end(),rights.begin(),rights.end());}
        catch(const Failure& f){rows.push_back(secRow(L"User Rights Assignment",L"User rights assignment",L"Unavailable: "+describe(f)));}
        return rows;}
    }throw Failure{L"Unknown module",ERROR_NOT_SUPPORTED,false};
}
void changeService(const Target& t,const Text& name,bool start){
    Owner<SC_HANDLE,CloseServiceHandle> scm(OpenSCManagerW(remote(t),nullptr,SC_MANAGER_CONNECT));wincheck(scm.p!=nullptr,L"Connect to SCM");
    Owner<SC_HANDLE,CloseServiceHandle> service(OpenServiceW(scm.p,name.c_str(),start?SERVICE_START:SERVICE_STOP));wincheck(service.p!=nullptr,L"Open service");
    SERVICE_STATUS status{};wincheck((start?StartServiceW(service.p,0,nullptr):ControlService(service.p,SERVICE_CONTROL_STOP,&status))!=0,L"Service control request");
}
}