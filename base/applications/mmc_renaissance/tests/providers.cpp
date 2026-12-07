#include "console.hpp"
#include <iostream>
#include <algorithm>
#include <set>
#include <taskschd.h>
#include <comdef.h>
#include <wrl/client.h>
#include <lm.h>
using namespace orosi;
int wmain(int argc,wchar_t** argv){
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try{checked(init,L"COM");checked(CoInitializeSecurity(nullptr,-1,nullptr,nullptr,RPC_C_AUTHN_LEVEL_DEFAULT,RPC_C_IMP_LEVEL_IMPERSONATE,nullptr,EOAC_NONE,nullptr),L"COM security");
        if(argc==4&&Text(argv[1])==L"disposable-group"){
            Text name=argv[2],token=argv[3];
            if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=Text::npos||
               name!=L"OrosiTest"+token.substr(0,10))return 20;
            Row group{name,L"Group",{}};
            const Text updated=L"Verified-"+token;
            writeSetting(Module::Users,{},group,token,updated);
            if(readSetting(Module::Users,{},group)!=updated)return 21;
            try{writeSetting(Module::Users,{},group,token,token);return 22;}
            catch(const Failure& f){if(f.code!=ERROR_REVISION_MISMATCH)throw;}
            CoUninitialize();return 0;
        }
        if(argc==3&&Text(argv[1])==L"disposable-task"){
            Text token=argv[2];
            if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=Text::npos)return 30;
            Text folder=L"\\OrosiTest"+token.substr(0,10),path=folder+L"\\task";
            auto xml=[&](const Text& args){return Text(L"<?xml version=\"1.0\" encoding=\"UTF-16\"?><Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\"><Triggers/>"
                L"<Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId><LogonType>ServiceAccount</LogonType></Principal></Principals>"
                L"<Settings><Enabled>true</Enabled></Settings><Actions Context=\"Author\"><Exec><Command>%SystemRoot%\\System32\\cmd.exe</Command><Arguments>")+args+
                L"</Arguments></Exec></Actions></Task>";};
            auto listed=[&](const wchar_t* type,const Text& name){for(auto& r:inspect(Module::Tasks,{},[]{return false;}))if(r.type==type&&_wcsicmp(r.name.c_str(),name.c_str())==0)return true;return false;};
            auto raw=[&](const Text& taskPath){using Microsoft::WRL::ComPtr;ComPtr<ITaskService> s;ComPtr<ITaskFolder> f;ComPtr<IRegisteredTask> t;_variant_t none;
                if(FAILED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&s)))||FAILED(s->Connect(none,none,none,none)))return false;
                auto slash=taskPath.rfind(L'\\');if(FAILED(s->GetFolder(_bstr_t(taskPath.substr(0,slash).c_str()),&f)))return false;return SUCCEEDED(f->GetTask(_bstr_t(taskPath.substr(slash+1).c_str()),&t));};
            auto rawFolder=[&](const Text& folderPath){using Microsoft::WRL::ComPtr;ComPtr<ITaskService> s;ComPtr<ITaskFolder> f;_variant_t none;
                return SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&s)))&&SUCCEEDED(s->Connect(none,none,none,none))&&SUCCEEDED(s->GetFolder(_bstr_t(folderPath.c_str()),&f));};
            if(rawFolder(folder))return 39;
            createTaskFolder({},folder);
            if(!listed(L"Task folder",folder)||!rawFolder(folder))return 31;
            registerTask({},path,xml(L"/c exit 1"),false);
            if(!listed(L"Scheduled task",path)||taskDefinition({},path).find(L"exit 1")==Text::npos||!raw(path))return 32;
            try{registerTask({},path,xml(L"/c exit 2"),false);return 33;}catch(const Failure&){}
            registerTask({},path,xml(L"/c exit 2"),true);
            if(taskDefinition({},path).find(L"exit 2")==Text::npos)return 34;
            enableTask({},path,false);
            for(auto& r:inspect(Module::Tasks,{},[]{return false;}))if(r.type==L"Scheduled task"&&_wcsicmp(r.name.c_str(),path.c_str())==0&&r.value!=L"Disabled")return 35;
            try{deleteTaskFolder({},folder);return 36;}catch(const Failure&){}
            deleteTask({},path);
            if(listed(L"Scheduled task",path)||raw(path))return 37;
            deleteTaskFolder({},folder);
            if(listed(L"Task folder",folder)||rawFolder(folder))return 38;
            std::wcout<<L"Task create/update/disable/delete and folder create/delete read back.\n";
            CoUninitialize();return 0;
        }
        if(argc==3&&Text(argv[1])==L"nonadmin-task"){
            Text token=argv[2];
            if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=Text::npos)return 60;
            Text user=L"OrosiTU"+token.substr(0,10),password=L"Aa1!"+token.substr(0,16),path=L"\\OrosiTU"+token.substr(0,10);
            USER_INFO_1 info{};info.usri1_name=user.data();info.usri1_password=password.data();info.usri1_priv=USER_PRIV_USER;info.usri1_flags=UF_SCRIPT|UF_DONT_EXPIRE_PASSWD;DWORD bad=0;
            DWORD added=NetUserAdd(nullptr,1,reinterpret_cast<LPBYTE>(&info),&bad);if(added!=NERR_Success){std::wcerr<<L"NetUserAdd "<<added<<L"\n";return 61;}
            struct Drop{Text name;~Drop(){NetUserDel(nullptr,name.c_str());}} drop{user};
            LOCALGROUP_MEMBERS_INFO_3 member{user.data()};NetLocalGroupAddMembers(nullptr,L"Users",3,reinterpret_cast<LPBYTE>(&member),1);
            HANDLE logon=nullptr;if(!LogonUserW(user.c_str(),L".",password.c_str(),LOGON32_LOGON_INTERACTIVE,LOGON32_PROVIDER_DEFAULT,&logon)){std::wcerr<<L"LogonUser "<<GetLastError()<<L"\n";return 62;}
            if(!ImpersonateLoggedOnUser(logon)){CloseHandle(logon);return 63;}
            const Text xml=LR"(<?xml version="1.0" encoding="UTF-16"?><Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task"><Triggers/><Principals><Principal id="Author"><UserId>S-1-5-18</UserId><LogonType>ServiceAccount</LogonType></Principal></Principals><Settings><Enabled>true</Enabled></Settings><Actions Context="Author"><Exec><Command>cmd.exe</Command></Exec></Actions></Task>)";
            bool refused=false;DWORD code=0;
            try{registerTask({},path,xml,false);}catch(const Failure& f){refused=true;code=f.code;}
            RevertToSelf();CloseHandle(logon);
            if(!refused){try{deleteTask({},path);}catch(const Failure&){}return 64;}
            if(code!=ERROR_ACCESS_DENIED&&code!=DWORD(E_ACCESSDENIED)){std::wcerr<<L"refused with "<<std::hex<<code<<L"\n";return 65;}
            std::wcout<<L"Standard user was refused a SYSTEM principal task (access denied), nothing registered.\n";CoUninitialize();return 0;
        }
        if(argc!=1&&!(argc==2&&Text(argv[1])==L"loopback"))return 23;
        if(argc==2&&Text(argv[1])==L"loopback"){
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));wincheck(GetComputerNameW(name,&length)!=0,L"Local computer name");Target target{name,false};
            auto svc=inspect(Module::Services,target,[]{return false;});
            if(svc.empty())return 11;
            std::wcout<<L"Named computer SCM returned "<<svc.size()<<L" services.\n";return 0;
        }
        if(catalog().size()!=14||!validMachine(L"lab-01.example.test")||validMachine(L"-bad")||validMachine(L"host/path")||quote(L"a b\\")!=L"\"a b\\\\\"")return 2;
        std::set<Module> ids;int actual=0;
        for(auto& s:catalog()){
            if(lookup(s.key)!=&s||!ids.insert(s.id).second)return 3;
            try{auto data=inspect(s.id,{},[]{return false;});std::wcout<<s.title<<L" : "<<data.size()<<L" rows\n";
                if((s.id==Module::Services||s.id==Module::Information||s.id==Module::Devices)&&data.empty())return 4;
                if(s.id==Module::Events&&!data.empty()&&eventDetails({},data.front()).find(L"EventRecordID")==Text::npos)return 14;
                if(s.id==Module::Services&&readSetting(s.id,{},data.front()).empty())return 15;
                if(s.id==Module::Certificates&&!data.empty()&&data.front().identity.size()!=20)return 16;
                if(s.id==Module::Security){for(auto& row:data)if(!settingLabel(s.id,row).empty()&&readSetting(s.id,{},row).empty())return 17;}
                ++actual;
            }catch(const Failure& f){
                std::wcout<<s.title<<L" : "<<describe(f)<<L"\n";
                bool unavailable=f.code==ERROR_ACCESS_DENIED||f.code==DWORD(E_ACCESSDENIED)||f.code==0x80041003||f.code==0x8004100E||f.code==0x80041010||f.code==ERROR_SERVICE_DISABLED||f.code==ERROR_SERVICE_NOT_ACTIVE;
                if(!unavailable)return 5;
            }
        }
        auto channels=eventChannels({});if(std::find(channels.begin(),channels.end(),L"System")==channels.end())return 18;
        if(actual<6)return 6;
        auto descriptor=permissions(Module::Services,{},L"EventLog");
        if(descriptor.find(L"D:")==Text::npos)return 12;
        try{inspect(Module::Devices,{},[]{return true;});return 7;}catch(const Failure& f){if(f.code!=ERROR_CANCELLED)return 8;}
        try{readSetting(Module::Services,{},{L"Orosi.ManagementConsole.UnitTest.Nonexistent.Service",L"",L""});return 9;}catch(const Failure& f){if(f.code!=ERROR_SERVICE_DOES_NOT_EXIST&&f.code!=ERROR_ACCESS_DENIED)return 10;}
        CoUninitialize();return 0;
    }catch(const Failure& f){std::wcerr<<describe(f);return 1;}
}