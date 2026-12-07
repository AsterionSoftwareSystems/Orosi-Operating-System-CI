#include "console.hpp"
#include <iostream>
#include <algorithm>
#include <set>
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
        if(argc!=1&&!(argc==2&&(Text(argv[1])==L"loopback"||Text(argv[1])==L"secpol-read")))return 23;
        if(argc==2&&Text(argv[1])==L"loopback"){
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));wincheck(GetComputerNameW(name,&length)!=0,L"Local computer name");Target target{name,false};
            auto svc=inspect(Module::Services,target,[]{return false;});
            if(svc.empty())return 11;
            std::wcout<<L"Named computer SCM returned "<<svc.size()<<L" services.\n";return 0;
        }
        if(argc==2&&Text(argv[1])==L"secpol-read"){
            // Orosi VM readback for the Local Security Policy read tree (secpol). Reads real LSA/SAM
            // state on the VM and checks invariants that only hold if the contracts returned live data.
            Target target{};
            auto rows=inspect(Module::Security,target,[]{return false;});
            if(rows.empty())return 30;
            auto hasType=[&](const Text& t){for(auto& r:rows)if(r.type==t)return true;return false;};
            // Every scope-tree leaf (views.cpp navigation) must have rows so its node is not empty.
            if(!hasType(L"Password Policy")||!hasType(L"Account Lockout Policy")||
               !hasType(L"Audit Policy")||!hasType(L"User Rights Assignment"))return 31;
            // Account Policies really came from NetUserModalsGet (not the "Unavailable" fallback).
            bool pwdLen=false;
            for(auto& r:rows)if(r.type==L"Password Policy"&&r.name==L"Minimum password length"&&!r.value.empty()&&r.value[0]>=L'0'&&r.value[0]<=L'9')pwdLen=true;
            if(!pwdLen)return 32;
            // User Rights Assignment: the full privilege/logon-right set is enumerated, and a right
            // that is always held on a default install resolves to real accounts (proves
            // LsaEnumerateAccountsWithUserRight + SID resolution worked end to end).
            int rights=0;bool changeNotify=false;
            for(auto& r:rows)if(r.type==L"User Rights Assignment"){++rights;if(r.name==L"SeChangeNotifyPrivilege"&&!r.value.empty())changeNotify=true;}
            if(rights!=29)return 33;
            if(!changeNotify)return 34;
            std::wcout<<L"secpol read tree: "<<rows.size()<<L" rows across 4 scope nodes; "<<rights<<L" user-right rows.\n";
            CoUninitialize();return 0;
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