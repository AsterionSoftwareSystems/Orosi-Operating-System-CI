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
        // msinfo: read back every System Information page and check it against the running system
        if(argc==2&&Text(argv[1])==L"msinfo"){
            auto has=[](const Rows& rows,const Text& text){for(auto& r:rows)if(!_wcsicmp(r.name.c_str(),text.c_str())||!_wcsicmp(r.type.c_str(),text.c_str())||!_wcsicmp(r.value.c_str(),text.c_str()))return true;return false;};
            const wchar_t* required[]={L"hw.irq",L"hw.io",L"hw.mem",L"comp.display",L"comp.input.kbd",L"comp.storage.drives",L"comp.storage.disks",L"sw.drivers",L"sw.env",L"sw.tasks",L"sw.services"};
            Target target;int failures=0;
            for(auto& c:infoCategories()){if(!c.query)continue;target.channel=c.key;
                auto rows=inspect(Module::Information,target,[]{return false;});
                std::wcout<<L"msinfo "<<c.key<<L" ("<<c.title<<L") : "<<rows.size()<<L" rows";
                if(!rows.empty())std::wcout<<L" first: "<<rows.front().name<<L" | "<<rows.front().type<<L" | "<<rows.front().value;
                std::wcout<<L"\n";
                for(auto key:required)if(!wcscmp(key,c.key)&&rows.empty()){std::wcout<<L"FAIL "<<c.key<<L" has no rows\n";++failures;}
                if(!wcscmp(c.key,L"comp.storage.drives")&&!has(rows,L"C:")){std::wcout<<L"FAIL no C: drive\n";++failures;}
                if(!wcscmp(c.key,L"sw.tasks")&&!has(rows,L"mmc_renaissance_provider_tests.exe")){std::wcout<<L"FAIL own process not listed\n";++failures;}
                if(!wcscmp(c.key,L"sw.env")&&!has(rows,L"Path")){std::wcout<<L"FAIL no Path variable\n";++failures;}
            }
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));GetComputerNameW(name,&length);
            target.channel=L"summary";auto summary=inspect(Module::Information,target,[]{return false;});bool named=false;
            for(auto& r:summary)if(r.value.find(name)!=Text::npos||r.name.find(name)!=Text::npos)named=true;
            if(!named){std::wcout<<L"FAIL computer name not in System Summary\n";++failures;}
            std::wcout<<(failures?L"MSINFO FAIL ":L"MSINFO PASS ")<<failures<<L"\n";CoUninitialize();return failures?30:0;
        }
        // perfmon: three live samples through the console's PDH session, checked against the kernel's own figures
        if(argc==2&&Text(argv[1])==L"perfmon"){
            Rows rows;for(int i=0;i<3;++i){rows=inspect(Module::Performance,{},[]{return false;});if(i<2)Sleep(1000);}
            int failures=0;auto find=[&](const Text& counter)->const Row*{for(auto& r:rows)if(r.name==counter)return &r;return nullptr;};
            for(auto& r:rows){std::wcout<<L"perfmon "<<r.name<<L" ("<<r.type<<L") last="<<r.value;
                if(r.cells.size()>=6)std::wcout<<L" avg="<<r.cells[3]<<L" min="<<r.cells[4]<<L" max="<<r.cells[5];std::wcout<<L"\n";}
            MEMORYSTATUSEX mem{sizeof(mem)};GlobalMemoryStatusEx(&mem);double availMB=double(mem.ullAvailPhys)/1048576.0;
            auto cpu=find(L"% Processor Time"),avail=find(L"Available MBytes"),commit=find(L"% Committed Bytes In Use");
            auto num=[](const Row* r){return r&&!r->value.empty()?wcstod(r->value.c_str(),nullptr):-1.0;};
            if(num(cpu)<0||num(cpu)>100){std::wcout<<L"FAIL processor time out of range\n";++failures;}
            if(num(avail)<=0||num(avail)<availMB*0.5||num(avail)>availMB*1.5){std::wcout<<L"FAIL Available MBytes "<<num(avail)<<L" vs kernel "<<availMB<<L"\n";++failures;}
            if(num(commit)<=0||num(commit)>100){std::wcout<<L"FAIL committed bytes percentage\n";++failures;}
            if(cpu&&(cpu->cells.size()<6||cpu->cells[3].empty())){std::wcout<<L"FAIL no running statistics\n";++failures;}
            std::wcout<<(failures?L"PERFMON FAIL ":L"PERFMON PASS ")<<failures<<L"\n";CoUninitialize();return failures?31:0;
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