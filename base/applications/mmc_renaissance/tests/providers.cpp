#include "console.hpp"
#include "secpol.hpp"
#include "lusrmgr.hpp"
#include "msinfo.hpp"
#include <ntsecapi.h>
#include <lm.h>
#include <sddl.h>
#include <gpedit.h>
#include <wrl/client.h>
#include "admx.hpp"
#include <iostream>
#include <algorithm>
#include <set>
#include <taskschd.h>
#include <comdef.h>
#include <wrl/client.h>
#include <lm.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <initguid.h>
#include <msxml2.h>
// pdh.h typedefs HLOG, which lm.h (lmerrlog.h) already defines as a struct: keep the pdh alias out of the way
#define HLOG orosi_pdh_HLOG
#include <pdh.h>
#undef HLOG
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
        // msinfo: the Windows 11 tree, every page read back against the running system, .nfo and /report round trips
        if(argc==2&&Text(argv[1])==L"msinfo"){
            int failures=0;auto fail=[&](const Text& what){std::wcout<<L"FAIL "<<what<<L"\n";++failures;};
            // the 47 pages of Windows 11 26100 msinfo32, in its order (evidence/w11-26100-msinfo/report-structure.txt)
            const wchar_t* w11[]={L"System Summary",L"Hardware Resources",L"Conflicts/Sharing",L"DMA",L"Forced Hardware",L"I/O",L"IRQs",L"Memory",L"Components",L"Multimedia",
                L"Audio Codecs",L"Video Codecs",L"CD-ROM",L"Sound Device",L"Display",L"Infrared",L"Input",L"Keyboard",L"Pointing Device",L"Modem",L"Network",L"Adapter",L"Protocol",
                L"WinSock",L"Ports",L"Serial",L"Parallel",L"Storage",L"Drives",L"Disks",L"SCSI",L"IDE",L"Printing",L"Problem Devices",L"USB",L"Software Environment",L"System Drivers",
                L"Environment Variables",L"Print Jobs",L"Network Connections",L"Running Tasks",L"Loaded Modules",L"Services",L"Program Groups",L"Startup Programs",L"OLE Registration",
                L"Windows Error Reporting"};
            auto tree=msinfo::liveTree();
            if(tree.nodes.size()!=std::size(w11))fail(L"tree has "+std::to_wstring(tree.nodes.size())+L" pages, Windows 11 has 47");
            for(size_t i=0;i<tree.nodes.size()&&i<std::size(w11);++i)if(tree.nodes[i].title!=w11[i])fail(L"page "+std::to_wstring(i)+L" is "+tree.nodes[i].title+L", Windows 11: "+w11[i]);
            auto column=[&](const wchar_t* key){for(size_t i=0;i<msinfo::pages().size();++i)if(!wcscmp(msinfo::pages()[i].key,key))return msinfo::split(msinfo::pages()[i].columns);return std::vector<Text>{};};
            if(column(L"sw.drivers").size()!=11||column(L"sw.services").size()!=9||column(L"sw.tasks").size()!=10||column(L"sw.printjobs").size()!=18)fail(L"software page columns differ from Windows 11");
            msinfo::fillAll(tree,{},[]{return false;});
            auto page=[&](const wchar_t* key)->const msinfo::Node&{for(size_t i=0;i<msinfo::pages().size();++i)if(!wcscmp(msinfo::pages()[i].key,key))return tree.nodes[i];return tree.nodes[0];};
            auto has=[&](const msinfo::Node& n,const Text& text){for(auto& r:n.table.rows)for(auto& c:r)if(!_wcsicmp(c.c_str(),text.c_str()))return true;return false;};
            for(size_t i=0;i<tree.nodes.size();++i){auto& n=tree.nodes[i];std::wcout<<L"msinfo "<<n.title<<L": "<<(n.container?Text(L"container"):std::to_wstring(n.table.rows.size())+L" rows");
                if(!n.container&&!n.table.rows.empty())std::wcout<<L", first "<<n.table.rows[0][0];std::wcout<<L"\n";
                for(auto& r:n.table.rows)if(!r.empty()&&r[0].starts_with(L"Cannot collect information"))fail(n.title+L": "+r[0]);}
            for(auto key:{L"summary",L"hw.irq",L"hw.io",L"hw.mem",L"comp.display",L"comp.input.kbd",L"comp.storage.drives",L"comp.storage.disks",L"comp.net.protocol",L"comp.net.winsock",L"sw.drivers",L"sw.env",L"sw.tasks",L"sw.modules",L"sw.services"})
                if(page(key).table.rows.empty())fail(Text(key)+L" has no rows");
            if(!has(page(L"comp.storage.drives"),L"C:"))fail(L"no C: drive");
            if(!has(page(L"sw.tasks"),L"mmc_renaissance_provider_tests.exe"))fail(L"own process not in Running Tasks");
            if(!has(page(L"sw.env"),L"Path"))fail(L"no Path variable");
            if(!has(page(L"sw.modules"),L"ntdll"))fail(L"ntdll not in Loaded Modules");
            if(!has(page(L"comp.net.winsock"),L"File"))fail(L"WinSock has no File item");
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));GetComputerNameW(name,&length);
            if(!has(page(L"summary"),name))fail(L"computer name not in System Summary");
            for(auto item:{L"OS Name",L"Version",L"System Type",L"Processor",L"Windows Directory",L"Total Physical Memory",L"Page File Space"})if(!has(page(L"summary"),item))fail(Text(L"System Summary has no ")+item);
            // System Drivers and Services against the service control manager
            {   size_t drivers=0,services=0;SC_HANDLE m=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_ENUMERATE_SERVICE);DWORD need=0,count=0,resume=0;
                if(m){EnumServicesStatusExW(m,SC_ENUM_PROCESS_INFO,SERVICE_DRIVER,SERVICE_STATE_ALL,nullptr,0,&need,&count,&resume,nullptr);std::vector<BYTE> b(need+1024);resume=0;
                    if(EnumServicesStatusExW(m,SC_ENUM_PROCESS_INFO,SERVICE_DRIVER,SERVICE_STATE_ALL,b.data(),DWORD(b.size()),&need,&count,&resume,nullptr))drivers=count;
                    need=0;resume=0;EnumServicesStatusExW(m,SC_ENUM_PROCESS_INFO,SERVICE_WIN32,SERVICE_STATE_ALL,nullptr,0,&need,&count,&resume,nullptr);b.assign(need+1024,0);resume=0;
                    if(EnumServicesStatusExW(m,SC_ENUM_PROCESS_INFO,SERVICE_WIN32,SERVICE_STATE_ALL,b.data(),DWORD(b.size()),&need,&count,&resume,nullptr))services=count;CloseServiceHandle(m);}
                if(page(L"sw.drivers").table.rows.size()!=drivers)fail(L"System Drivers "+std::to_wstring(page(L"sw.drivers").table.rows.size())+L", SCM "+std::to_wstring(drivers));
                if(page(L"sw.services").table.rows.size()!=services)fail(L"Services "+std::to_wstring(page(L"sw.services").table.rows.size())+L", SCM "+std::to_wstring(services));}
            // .nfo: written as msinfo32 writes it, loaded by MSXML (nested Category elements), read back equal
            {   auto xml=msinfo::nfoXml(tree);wchar_t dir[MAX_PATH]{};GetTempPathW(MAX_PATH,dir);Text file=Text(dir)+L"orosi-msinfo-test.nfo";
                saveBytes(file,xml.data(),xml.size()*sizeof(wchar_t));
                Microsoft::WRL::ComPtr<IXMLDOMDocument> dom;VARIANT_BOOL ok=VARIANT_FALSE;
                checked(CoCreateInstance(CLSID_DOMDocument30,nullptr,CLSCTX_INPROC_SERVER,IID_IXMLDOMDocument,reinterpret_cast<void**>(dom.GetAddressOf())),L"MSXML DOMDocument");
                if(FAILED(dom->load(_variant_t(file.c_str()),&ok))||ok!=VARIANT_TRUE)fail(L"NFO is not well-formed XML (MSXML)");
                else{Microsoft::WRL::ComPtr<IXMLDOMNodeList> all,roots;long n=0,r=0;
                    if(SUCCEEDED(dom->selectNodes(_bstr_t(L"//Category"),&all)))all->get_length(&n);if(SUCCEEDED(dom->selectNodes(_bstr_t(L"/MsInfo/Category"),&roots)))roots->get_length(&r);
                    std::wcout<<L"msinfo nfo: "<<n<<L" categories, "<<r<<L" at the root\n";if(n!=47||r!=1)fail(L"NFO category nesting");
                    Microsoft::WRL::ComPtr<IXMLDOMNode> version;BSTR v=nullptr;
                    if(dom->selectSingleNode(_bstr_t(L"/MsInfo/Metadata/Version"),&version)!=S_OK||FAILED(version->get_text(&v))||!v||wcscmp(v,L"8.0"))fail(L"NFO metadata version");SysFreeString(v);}
                auto back=msinfo::readNfo(msinfo::fileText(file));DeleteFileW(file.c_str());
                bool same=back.nodes.size()==tree.nodes.size();
                for(size_t i=0;same&&i<tree.nodes.size();++i)same=back.nodes[i].title==tree.nodes[i].title&&back.nodes[i].parent==tree.nodes[i].parent&&back.nodes[i].table.rows==tree.nodes[i].table.rows
                    &&(tree.nodes[i].container||back.nodes[i].table.columns==tree.nodes[i].table.columns);
                if(!same)fail(L"NFO read back differs from the live pages");}
            // a Windows 11 .nfo fragment, including the malformed element msinfo32 26100 writes on IRQs
            {   Text w=L"<?xml version=\"1.0\"?>\r\n<MsInfo>\r\n<Metadata>\r\n<Version>8.0</Version>\r\n<CreationUTC>12/13/26 09:33:28</CreationUTC>\r\n</Metadata>\r\n"
                    L"<Category name=\"System Summary\">\r\n<Data>\r\n<Item><![CDATA[System Name]]></Item>\r\n<Value><![CDATA[W11REF]]></Value>\r\n</Data>\r\n"
                    L"<Category name=\"Hardware Resources\">\r\n<Category name=\"DMA\">\r\n<Data>\r\n<Resource></Resource>\r\n<Device></Device>\r\n<Status></Status>\r\n</Data>\r\n</Category>\r\n"
                    L"<Category name=\"IRQs\">\r\n<Data>\r\n<Resource><CDATA[IRQ 446]]></Resource>\r\n<Device><![CDATA[Microsoft ACPI-Compliant System]]></Device>\r\n<Status><![CDATA[OK]]></Status>\r\n</Data>\r\n"
                    L"<Data>\r\n<Resource><![CDATA[IRQ 1]]></Resource>\r\n<Device><![CDATA[Standard PS/2 Keyboard & more]]></Device>\r\n<Status><![CDATA[OK]]></Status>\r\n</Data>\r\n</Category>\r\n</Category>\r\n</Category>\r\n</MsInfo>\r\n";
                auto s=msinfo::readNfo(w);
                if(s.nodes.size()!=4||s.machine!=L"W11REF"||s.created!=L"12/13/26 09:33:28")fail(L"Windows NFO fragment: tree or metadata");
                else{if(!s.nodes[2].table.rows.empty()||s.nodes[2].table.columns.size()!=3)fail(L"Windows NFO fragment: empty DMA page");
                    auto& irq=s.nodes[3].table;if(irq.rows.size()!=2||irq.rows[0][0]!=L"IRQ 446"||irq.rows[1][1]!=L"Standard PS/2 Keyboard & more")fail(L"Windows NFO fragment: IRQ rows");}}
            // a crafted file nested far deeper than any Windows tree: the reader keeps 64 levels, the writers still run
            {   Text deep=L"<?xml version=\"1.0\"?><MsInfo>";for(int i=0;i<200;++i)deep+=L"<Category name=\"L"+std::to_wstring(i)+L"\">";
                deep+=L"<Data><Item><![CDATA[x]]></Item><Value><![CDATA[y]]></Value></Data>";for(int i=0;i<200;++i)deep+=L"</Category>";deep+=L"</MsInfo>";
                auto s=msinfo::readNfo(deep);auto text=msinfo::reportText(s,0);auto xml=msinfo::nfoXml(s);
                if(s.nodes.size()!=64||text.empty()||xml.empty())fail(L"Deep NFO: depth capped at 64 ("+std::to_wstring(s.nodes.size())+L" nodes)");
                else std::wcout<<L"msinfo deep nfo: 200 levels read as 64, report and nfo written\n";}
            // /report and File > Export: "[title]" sections in tree order; Export of one page carries its subtree only
            {   auto text=msinfo::reportText(tree,0);size_t at=0,sections=0;
                for(auto t:w11){auto p=text.find(L"["+Text(t)+L"]\r\n\r\n",at);if(p==Text::npos)break;at=p+1;++sections;}
                std::wcout<<L"msinfo report: "<<sections<<L" sections in order\n";if(sections!=47)fail(L"/report sections");
                if(text.find(L"System Information report written at: ")!=1)fail(L"/report header");
                auto hw=msinfo::reportText(tree,1);if(hw.find(L"[Memory]")==Text::npos||hw.find(L"[Components]")!=Text::npos||hw.find(L"[System Summary]")!=Text::npos)fail(L"Export of Hardware Resources subtree");}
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
            // independent reading: a separate PDH query of the same counter must agree with the console's
            {   PDH_HQUERY q{};PDH_HCOUNTER c{};PDH_FMT_COUNTERVALUE v{};
                if(PdhOpenQueryW(nullptr,0,&q)||PdhAddEnglishCounterW(q,L"\\Memory\\Available MBytes",0,&c)||PdhCollectQueryData(q)||PdhGetFormattedCounterValue(c,PDH_FMT_DOUBLE,nullptr,&v)){std::wcout<<L"FAIL independent PDH query\n";++failures;}
                else{rows=inspect(Module::Performance,{},[]{return false;});avail=find(L"Available MBytes");
                    std::wcout<<L"perfmon independent Available MBytes "<<v.doubleValue<<L" console "<<num(avail)<<L"\n";
                    if(num(avail)<v.doubleValue*0.9||num(avail)>v.doubleValue*1.1){std::wcout<<L"FAIL console and independent PDH disagree\n";++failures;}}
                if(q)PdhCloseQuery(q);}
            // the Add Counters contract: objects and their counters/instances, then add and remove through the session
            auto objects=perfObjects();std::wcout<<L"perfmon objects: "<<objects.size()<<L"\n";
            auto listed=[](const std::vector<Text>& v,const wchar_t* s){return std::any_of(v.begin(),v.end(),[&](const Text& x){return !_wcsicmp(x.c_str(),s);});};
            if(!listed(objects,L"Processor")||!listed(objects,L"Memory")){std::wcout<<L"FAIL Processor/Memory objects not enumerated\n";++failures;}
            std::vector<Text> counters,instances;perfObjectItems(L"Processor",counters,instances);
            std::wcout<<L"perfmon Processor: "<<counters.size()<<L" counters, "<<instances.size()<<L" instances\n";
            if(!listed(counters,L"% Processor Time")||!listed(instances,L"_Total")||!listed(instances,L"0")){std::wcout<<L"FAIL Processor items\n";++failures;}
            auto before=perfCounters();auto wanted=before;
            wanted.erase(std::remove_if(wanted.begin(),wanted.end(),[](const PerfCounter& c){return c.counter==L"Disk Bytes/sec";}),wanted.end());
            wanted.push_back({L"Processor",L"0",L"% Processor Time"});perfAssign(wanted);Sleep(1000);
            rows=inspect(Module::Performance,{},[]{return false;});bool cpu0=false,disk=false;
            for(auto& r:rows){if(r.name==L"% Processor Time"&&r.type==L"0"&&!r.value.empty())cpu0=true;if(r.name==L"Disk Bytes/sec")disk=true;}
            std::wcout<<L"perfmon after add/remove: "<<rows.size()<<L" counters\n";
            if(!cpu0||disk||rows.size()!=wanted.size()){std::wcout<<L"FAIL add/remove counters\n";++failures;}
            perfAssign(before);if(perfCounters().size()!=before.size()){std::wcout<<L"FAIL restore counters\n";++failures;}
            // a set with a counter PDH cannot add must fail as a whole and leave the session unchanged
            {   auto bad=before;bad.erase(bad.begin());bad.push_back({L"Processor",L"_Total",L"Orosi Test No Such Counter"});bool threw=false;
                try{perfAssign(bad);}catch(const Failure&){threw=true;}
                auto now=perfCounters();bool unchanged=now.size()==before.size();
                for(size_t i=0;unchanged&&i<now.size();++i)unchanged=now[i].counter==before[i].counter&&now[i].instance==before[i].instance;
                std::wcout<<L"perfmon failed assign: threw="<<threw<<L" unchanged="<<unchanged<<L"\n";
                if(!threw||!unchanged){std::wcout<<L"FAIL partial counter change\n";++failures;}}
            std::wcout<<(failures?L"PERFMON FAIL ":L"PERFMON PASS ")<<failures<<L"\n";CoUninitialize();return failures?31:0;
        }
        if(argc==2&&Text(argv[1])==L"gpedit-policy"){
            // Set an ADMX On/Off policy through the console editor path, then read the declared registry
            // value back INDEPENDENTLY from the GPO user hive (not via readSetting).
            auto defs=policyDefinitions();const AdmxBundle& bundle=*defs;
            auto pick=[&](const wchar_t* n)->const AdmxPolicy*{for(auto& p:bundle.policies)if(p.name==n)return &p;return nullptr;};
            const AdmxPolicy* flag=pick(L"GpTestUserFlag"),*both=pick(L"GpTestBothSwitch"),*str=pick(L"GpTestStringSwitch"),*note=pick(L"GpTestUserNote");
            if(!flag||!both||!str||!note)return 100;
            auto rowFor=[](const AdmxPolicy& p,const wchar_t* prefix){Row r{p.displayName.empty()?p.name:p.displayName,Text(prefix)+p.parentCategory,{}};r.identity=policyIdentity(p);return r;};
            // Independent reader: its own GPO object, the declared key and value name, RegGetValueW.
            // -1 absent, -2 error, else the DWORD value; readText returns the string or "<absent>".
            // The GPO object owns the scratch hive the section key lives in (its destructor deletes it),
            // so it must outlive the registry read: the caller keeps it.
            auto open=[](DWORD section,Microsoft::WRL::ComPtr<IGroupPolicyObject>& gpo,HKEY& root)->bool{root=nullptr;
                if(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(gpo.GetAddressOf())))return false;
                if(gpo->OpenLocalMachineGPO(GPO_OPEN_LOAD_REGISTRY|GPO_OPEN_READ_ONLY))return false;
                return gpo->GetRegistryKey(section,&root)==S_OK&&root;};
            auto readDword=[&](DWORD section,const AdmxPolicy& p)->int{Microsoft::WRL::ComPtr<IGroupPolicyObject> gpo;HKEY root;if(!open(section,gpo,root))return -2;
                DWORD data=0,sz=sizeof(data);LSTATUS e=RegGetValueW(root,p.key.c_str(),p.valueName.c_str(),RRF_RT_REG_DWORD,nullptr,&data,&sz);RegCloseKey(root);
                if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return -1;if(e)return -2;return int(data);};
            auto readText=[&](DWORD section,const AdmxPolicy& p,const Text& valueName)->Text{Microsoft::WRL::ComPtr<IGroupPolicyObject> gpo;HKEY root;if(!open(section,gpo,root))return L"<error>";
                wchar_t buf[512]{};DWORD sz=sizeof(buf);LSTATUS e=RegGetValueW(root,p.key.c_str(),valueName.c_str(),RRF_RT_REG_SZ,nullptr,buf,&sz);RegCloseKey(root);
                if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return L"<absent>";if(e)return L"<error>";return buf;};
            auto set=[&](const Row& r,const wchar_t* choice){writeSetting(Module::Policy,{},r,readSetting(Module::Policy,{},r),choice);};
            // 1. Explicit decimal values, User hive.
            Row uf=rowFor(*flag,L"U:");
            set(uf,L"Enabled");int en=readDword(GPO_SECTION_USER,*flag);
            set(uf,L"Disabled");int dis=readDword(GPO_SECTION_USER,*flag);
            set(uf,L"");int none=readDword(GPO_SECTION_USER,*flag);
            std::wcout<<L"UserFlag readback: enabled="<<en<<L" disabled="<<dis<<L" removed="<<none<<std::endl;
            if(en!=1)return 101;       // Enabled -> UserFlag=1
            if(dis!=0)return 102;      // Disabled -> UserFlag=0
            if(none!=-1)return 103;    // Not configured -> value removed
            // 2. class="Both" without declared values, edited under Computer Configuration: machine hive gets 1/0, user hive untouched.
            Row mb=rowFor(*both,L"M:");
            set(mb,L"Enabled");if(readDword(GPO_SECTION_MACHINE,*both)!=1||readDword(GPO_SECTION_USER,*both)!=-1)return 104;
            set(mb,L"Disabled");if(readDword(GPO_SECTION_MACHINE,*both)!=0)return 105;
            set(mb,L"");if(readDword(GPO_SECTION_MACHINE,*both)!=-1)return 106;
            // 3. String enabled value, delete when disabled.
            Row us=rowFor(*str,L"U:");
            set(us,L"Enabled");if(readText(GPO_SECTION_USER,*str,str->valueName)!=L"on")return 107;
            if(readSetting(Module::Policy,{},us)!=L"Enabled")return 108;
            set(us,L"Disabled");if(readText(GPO_SECTION_USER,*str,str->valueName)!=L"<absent>")return 109;
            // 4. Single text element (value editor): the entered text is stored verbatim, blank removes it.
            Row un=rowFor(*note,L"U:");
            set(un,L"hello policy");if(readText(GPO_SECTION_USER,*note,note->elements[0].valueName)!=L"hello policy")return 110;
            if(readSetting(Module::Policy,{},un)!=L"hello policy")return 111;
            set(un,L"");if(readText(GPO_SECTION_USER,*note,note->elements[0].valueName)!=L"<absent>")return 112;
            std::wcout<<L"gpedit-policy independent readback ok: decimal 1/0/removed, Both under Computer -> machine hive 1/0/removed, string on/deleted, text value stored/removed"<<std::endl;
            CoUninitialize();return 0;
        }
        if(argc!=1&&!((argc==2||argc==3)&&(Text(argv[1])==L"loopback"||Text(argv[1])==L"secpol-read"||Text(argv[1])==L"secpol-write"||Text(argv[1])==L"lusrmgr-write"||Text(argv[1])==L"lusrmgr-probe"||(argc==3&&Text(argv[1])==L"lusrmgr-sheet"))))return 23;
        if(argc==2&&Text(argv[1])==L"loopback"){
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));wincheck(GetComputerNameW(name,&length)!=0,L"Local computer name");Target target{name,false};
            auto svc=inspect(Module::Services,target,[]{return false;});
            if(svc.empty())return 11;
            std::wcout<<L"Named computer SCM returned "<<svc.size()<<L" services.\n";return 0;
        }
        if(argc>=2&&(Text(argv[1])==L"lusrmgr-probe"||Text(argv[1])==L"lusrmgr-sheet")){
            Text name=argc==3?argv[2]:L"Administrator";std::wcout<<L"probe: readUser "<<name<<std::endl;auto u=readUser({},name);
            std::wcout<<L"probe: full=["<<u.fullName<<L"] comment=["<<u.comment<<L"] flags="<<u.flags<<L" expired="<<u.mustChangePassword<<L" profile=["<<u.profile<<L"] script=["<<u.script<<L"] home=["<<u.homeDir<<L"] drive=["<<u.homeDrive<<L"]"<<std::endl;
            std::wcout<<L"probe: userGroups"<<std::endl;auto ug=userGroups({},name);for(auto& g:ug)std::wcout<<L"  member of "<<g<<std::endl;
            std::wcout<<L"probe: groupMembers Administrators"<<std::endl;for(auto& m:groupMembers({},L"Administrators"))std::wcout<<L"  "<<m.name<<L" sid bytes "<<m.sid.size()<<std::endl;
            std::wcout<<L"probe: groupComment Administrators ["<<groupComment({},L"Administrators")<<L"]"<<std::endl;
            if(Text(argv[1])==L"lusrmgr-sheet"){std::wcout<<L"probe: showUserProperties"<<std::endl;bool changed=showUserProperties(nullptr,{},name);std::wcout<<L"probe: sheet closed, changed="<<changed<<std::endl;
                std::wcout<<L"probe: showGroupProperties"<<std::endl;changed=showGroupProperties(nullptr,{},L"Administrators");std::wcout<<L"probe: group sheet closed, changed="<<changed<<std::endl;}
            std::wcout<<L"lusrmgr-probe ok"<<std::endl;CoUninitialize();return 0;
        }
        if(argc==2&&Text(argv[1])==L"lusrmgr-write"){
            // Orosi VM roundtrip for Local Users and Groups: the Windows 11 tree rows, then a disposable user and group
            // through the module's own calls, each step read back with an INDEPENDENT NetAPI call, and everything deleted.
            auto rows=inspect(Module::Users,{},[]{return false;});int users=0,groups=0,folders=0;
            for(auto& r:rows){if(r.value==L"folder")++folders;else if(r.type==L"User"){if(r.cells.size()!=3)return 70;++users;}else if(r.type==L"Group"){if(r.cells.size()!=2)return 70;++groups;}}
            if(folders!=2||!users||!groups)return 71;
            Text u=L"OrosiTstU"+std::to_wstring(GetTickCount()%100000),g=L"OrosiTstG"+std::to_wstring(GetTickCount()%100000);
            LocalUser nu;nu.name=u;nu.fullName=L"Orosi Test User";nu.comment=L"created by lusrmgr-write";nu.mustChangePassword=true;createUser({},nu,L"Tst#Pass1234x");std::wcout<<L"step: created "<<u<<std::endl;
            int rc=0;try{
                LPBYTE b=nullptr;if(NetUserGetInfo(nullptr,u.c_str(),3,&b))throw 72;auto i3=reinterpret_cast<USER_INFO_3*>(b);
                if(Text(i3->usri3_full_name)!=L"Orosi Test User"||Text(i3->usri3_comment)!=L"created by lusrmgr-write"||!i3->usri3_password_expired){std::wcout<<L"level 3: full=["<<(i3->usri3_full_name?i3->usri3_full_name:L"")<<L"] comment=["<<(i3->usri3_comment?i3->usri3_comment:L"")<<L"] expired="<<i3->usri3_password_expired<<std::endl;NetApiBufferFree(b);throw 73;}NetApiBufferFree(b);std::wcout<<L"step: level 3 ok"<<std::endl;
                auto before=readUser({},u);auto after=before;after.fullName=L"Renamed Full";after.flags|=UF_ACCOUNTDISABLE|UF_DONT_EXPIRE_PASSWD;after.mustChangePassword=false;after.profile=L"C:\\Profiles\\tst";after.script=L"logon.cmd";after.homeDrive=L"H:";after.homeDir=L"\\\\srv\\home";
                std::wcout<<L"step: readUser ok"<<std::endl;writeUser({},before,after);std::wcout<<L"step: writeUser ok"<<std::endl;auto back=readUser({},u);
                if(back.fullName!=L"Renamed Full"||!(back.flags&UF_ACCOUNTDISABLE)||!(back.flags&UF_DONT_EXPIRE_PASSWD)||back.mustChangePassword||back.profile!=L"C:\\Profiles\\tst"||back.script!=L"logon.cmd"||back.homeDrive!=L"H:"||back.homeDir!=L"\\\\srv\\home"){std::wcout<<L"user write/read mismatch: "<<back.fullName<<L" "<<back.flags<<L" "<<back.profile<<L" "<<back.script<<L" "<<back.homeDrive<<L" "<<back.homeDir<<L"\n";throw 74;}
                std::wcout<<L"step: user roundtrip ok"<<std::endl;createGroup({},g,L"test group",{});std::wcout<<L"step: group created"<<std::endl;if(groupComment({},g)!=L"test group")throw 75;setGroupComment({},g,L"test group 2");if(groupComment({},g)!=L"test group 2")throw 76;
                auto sid=accountSid({},u);addGroupMembers({},g,{sid});auto members=groupMembers({},g);if(members.size()!=1||members[0].name.find(u)==Text::npos)throw 77;
                std::wcout<<L"step: members ok"<<std::endl;auto ug=userGroups({},u);std::wcout<<L"step: userGroups ok"<<std::endl;if(std::find(ug.begin(),ug.end(),g)==ug.end())throw 78;
                LPBYTE mb=nullptr;DWORD n=0,total=0;DWORD_PTR res=0;if(NetLocalGroupGetMembers(nullptr,g.c_str(),3,&mb,65536,&n,&total,&res)!=NERR_Success||n!=1)throw 79;NetApiBufferFree(mb); // independent
                removeGroupMembers({},g,{sid});if(!groupMembers({},g).empty())throw 80;
                setPassword({},u,L"Other#Pass5678y");
                Text u2=u+L"r";renameAccount({},u,u2,false);if(NetUserGetInfo(nullptr,u2.c_str(),0,&b)){throw 81;}NetApiBufferFree(b);u=u2;
                Text g2=g+L"r";renameAccount({},g,g2,true);if(NetLocalGroupGetInfo(nullptr,g2.c_str(),0,&b)){throw 82;}NetApiBufferFree(b);g=g2;
            }catch(int code){rc=code;}catch(const Failure& f){std::wcout<<describe(f)<<L"\n";rc=83;}
            try{deleteAccount({},g,true);}catch(const Failure&){if(!rc)rc=84;}try{deleteAccount({},u,false);}catch(const Failure&){if(!rc)rc=85;}
            {LPBYTE b=nullptr;if(!NetUserGetInfo(nullptr,u.c_str(),0,&b)){NetApiBufferFree(b);if(!rc)rc=86;}if(!NetLocalGroupGetInfo(nullptr,g.c_str(),0,&b)){NetApiBufferFree(b);if(!rc)rc=87;}}
            if(rc){std::wcout<<L"lusrmgr-write failed rc="<<rc<<L"\n";return rc;}
            std::wcout<<L"lusrmgr-write ok: "<<users<<L" users, "<<groups<<L" groups; user create/properties/profile/password/rename/delete, group create/comment/members/rename/delete\n";
            CoUninitialize();return 0;
        }
        if(argc==2&&(Text(argv[1])==L"secpol-read"||Text(argv[1])==L"secpol-write")){
            // Orosi VM readback for the Local Security Policy table: the Windows 11 tree (8 password, 4 lockout,
            // 9 audit, 45 user rights, the Security Options), every leaf with a Security Setting, and the module's
            // values compared with INDEPENDENT OS reads (NetUserModalsGet / LsaEnumerate* called here, not
            // through the console's path). secpol-write adds write/read/restore roundtrips per storage.
            auto rows=inspect(Module::Security,{},[]{return false;});
            if(rows.empty())return 30;
            auto count=[&](const wchar_t* cat){int n=0;for(auto& r:rows)if(r.type==cat&&r.value!=L"folder")++n;return n;};
            if(count(L"Password Policy")!=8||count(L"Account Lockout Policy")!=4||count(L"Audit Policy")!=9||count(L"User Rights Assignment")!=45||count(L"Security Options")<80)return 31;
            int folders=0;for(auto& r:rows)if(r.value==L"folder")++folders;if(folders!=7)return 40;
            for(auto& r:rows){if(r.value==L"folder")continue;auto sp=findSecurityPolicy(r);if(r.cells.size()!=2||!sp)return 41;if(r.cells[1].empty()&&sp->kind!=SecKind::Right)return 41; /* a right nobody holds is blank, as on Windows */if(r.cells[1].rfind(L"Unavailable",0)==0){std::wcout<<L"unavailable: "<<r.name<<L" : "<<r.cells[1]<<L"\n";}}
            auto rowOf=[&](const wchar_t* cat,const wchar_t* name)->const Row*{for(auto& r:rows)if(r.type==cat&&r.name==name)return &r;return nullptr;};
            // Independent readback #1: minimum password length, straight from NetUserModalsGet(0).
            LPBYTE buf0=nullptr;if(NetUserModalsGet(nullptr,0,&buf0)!=NERR_Success||!buf0)return 33;
            DWORD trueMinLen=reinterpret_cast<USER_MODALS_INFO_0*>(buf0)->usrmod0_min_passwd_len;NetApiBufferFree(buf0);
            auto lenRow=rowOf(L"Password Policy",L"Minimum password length");if(!lenRow)return 34;
            if(lenRow->value!=std::to_wstring(trueMinLen)||lenRow->cells[1]!=std::to_wstring(trueMinLen)+L" characters")return 35;
            // Independent readback #2: SeChangeNotifyPrivilege holders, straight from LsaEnumerateAccountsWithUserRight.
            LSA_OBJECT_ATTRIBUTES oa{};oa.Length=sizeof(oa);LSA_HANDLE lsa=nullptr;
            if(LsaOpenPolicy(nullptr,&oa,POLICY_VIEW_LOCAL_INFORMATION|POLICY_LOOKUP_NAMES,&lsa))return 36;
            const wchar_t* rn=L"SeChangeNotifyPrivilege";LSA_UNICODE_STRING right{};right.Buffer=const_cast<PWSTR>(rn);right.Length=USHORT(wcslen(rn)*sizeof(wchar_t));right.MaximumLength=right.Length;
            PVOID listRaw=nullptr;ULONG count2=0;NTSTATUS es=LsaEnumerateAccountsWithUserRight(lsa,&right,&listRaw,&count2);auto list=static_cast<LSA_ENUMERATION_INFORMATION*>(listRaw);
            auto cnRow=rowOf(L"User Rights Assignment",L"Bypass traverse checking");int verdict=0;std::set<Text> osHolders,modHolders;
            if(!es&&list)for(ULONG i=0;i<count2;++i){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE su{};
                if(LookupAccountSidW(nullptr,list[i].Sid,acct,&a,dom,&b,&su))osHolders.insert((*dom?Text(dom)+L"\\":Text())+acct);
                else{LPWSTR sid=nullptr;if(ConvertSidToStringSidW(list[i].Sid,&sid)){osHolders.insert(sid);LocalFree(sid);}else osHolders.insert(L"(unresolved SID)");}}
            if(cnRow)for(size_t p=0;p<=cnRow->value.size();){size_t c=cnRow->value.find(L", ",p);Text it=cnRow->value.substr(p,c==Text::npos?Text::npos:c-p);if(!it.empty())modHolders.insert(it);if(c==Text::npos)break;p=c+2;}
            std::wcout<<L"DIAG SeChangeNotify es="<<es<<L" count="<<count2<<L" module=["<<(cnRow?cnRow->value:Text(L"<none>"))<<L"] os#="<<osHolders.size()<<L" mod#="<<modHolders.size()<<std::endl;
            if(!cnRow)verdict=37;else if(es&&count2==0&&!cnRow->value.empty())verdict=39;else if(osHolders!=modHolders)verdict=38;
            if(listRaw)LsaFreeMemory(listRaw);LsaClose(lsa);if(verdict)return verdict;
            // Independent readback #3: a registry option (DisableCAD) straight from the registry.
            auto cadRow=rowOf(L"Security Options",L"Interactive logon: Do not require CTRL+ALT+DEL");if(!cadRow)return 42;
            {HKEY k=nullptr;DWORD v=0,n=4,type=0;Text expect=L"Not Defined";
                if(!RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",0,KEY_QUERY_VALUE,&k)){if(!RegQueryValueExW(k,L"DisableCAD",nullptr,&type,reinterpret_cast<LPBYTE>(&v),&n)&&type==REG_DWORD)expect=v?L"Enabled":L"Disabled";RegCloseKey(k);}
                if(cadRow->cells[1]!=expect){std::wcout<<L"DisableCAD module=["<<cadRow->cells[1]<<L"] registry=["<<expect<<L"]\n";return 43;}}
            std::wcout<<L"secpol-read ok: "<<rows.size()<<L" rows, minlen="<<trueMinLen<<L" SeChangeNotify holders="<<count2<<L"\n";
            if(Text(argv[1])==L"secpol-read"){CoUninitialize();return 0;}
            // Roundtrips: write, independent read, restore. Each storage once.
            auto policy=[&](const wchar_t* cat,const wchar_t* name)->const SecPolicy*{auto r=rowOf(cat,name);return r?findSecurityPolicy(*r):nullptr;};
            auto roundtrip=[&](const wchar_t* cat,const wchar_t* name,const Text& next,int code,const Text& expect=Text())->int{auto p=policy(cat,name);if(!p)return code;Text before=readSecurityPolicy({},*p);
                writeSecurityPolicy({},*p,next);Text after=readSecurityPolicy({},*p);writeSecurityPolicy({},*p,before);Text restored=readSecurityPolicy({},*p);
                std::wcout<<name<<L": ["<<before<<L"] -> ["<<after<<L"] -> ["<<restored<<L"]\n";return after==(expect.empty()?next:expect)&&restored==before?0:code;};
            if(int c=roundtrip(L"Password Policy",L"Minimum password age",L"1",50))return c;                                       // NetUserModalsSet 1003
            {auto p=policy(L"Password Policy",L"Minimum password age");LPBYTE b=nullptr;writeSecurityPolicy({},*p,L"2");                 // independent: NetUserModalsGet sees 2 days
                if(NetUserModalsGet(nullptr,0,&b)!=NERR_Success||reinterpret_cast<USER_MODALS_INFO_0*>(b)->usrmod0_min_passwd_age!=2*86400){std::wcout<<L"min age independent read failed\n";return 51;}NetApiBufferFree(b);writeSecurityPolicy({},*p,L"0");}
            if(int c=roundtrip(L"Account Lockout Policy",L"Reset account lockout counter after",L"7",52))return c;                  // NetUserModalsSet 3
            if(int c=roundtrip(L"Password Policy",L"Password must meet complexity requirements",L"Enabled",53))return c;             // SAM PasswordProperties
            if(int c=roundtrip(L"Audit Policy",L"Audit policy change",L"Success, Failure",54))return c;                              // LsaSetInformationPolicy
            {auto p=policy(L"Audit Policy",L"Audit policy change");writeSecurityPolicy({},*p,L"Failure");LSA_HANDLE h2=nullptr;LSA_OBJECT_ATTRIBUTES oa2{};oa2.Length=sizeof(oa2);
                if(LsaOpenPolicy(nullptr,&oa2,POLICY_VIEW_AUDIT_INFORMATION,&h2))return 55;PVOID d=nullptr;if(LsaQueryInformationPolicy(h2,PolicyAuditEventsInformation,&d))return 55;
                auto info=static_cast<POLICY_AUDIT_EVENTS_INFO*>(d);bool ok=info->MaximumAuditEventCount>5&&info->EventAuditingOptions[5]==POLICY_AUDIT_EVENT_FAILURE;LsaFreeMemory(d);LsaClose(h2);
                writeSecurityPolicy({},*p,L"No auditing");if(!ok){std::wcout<<L"audit independent read failed\n";return 55;}}
            if(int c=roundtrip(L"User Rights Assignment",L"Deny log on as a batch job",L"S-1-5-32-546",56,L"BUILTIN\\Guests"))return c; // read back resolved;                 // LsaAddAccountRights / LsaRemoveAccountRights (BUILTIN\Guests)
            if(int c=roundtrip(L"Security Options",L"Interactive logon: Do not require CTRL+ALT+DEL",L"Enabled",58))return c;        // registry REG_DWORD toggle
            if(int c=roundtrip(L"Security Options",L"Network access: Sharing and security model for local accounts",L"1",59))return c; // registry choice
            if(int c=roundtrip(L"Security Options",L"Interactive logon: Message title for users attempting to log on",L"Orosi test title",60))return c; // REG_SZ
            if(int c=roundtrip(L"Security Options",L"Network access: Shares that can be accessed anonymously",L"ALPHA\nBETA",61))return c; // REG_MULTI_SZ
            if(int c=roundtrip(L"Security Options",L"Interactive logon: Machine inactivity limit",L"900",62))return c;               // registry number
            if(int c=roundtrip(L"Security Options",L"Accounts: Guest account status",L"Enabled",63))return c;                       // NetUserSetInfo 1008
            std::wcout<<L"secpol-write ok: modals, lockout, SAM flag, audit, rights, registry (toggle, choice, text, multi, number), account state\n";
            CoUninitialize();return 0;
        }
        if(catalog().size()!=14||!validMachine(L"lab-01.example.test")||validMachine(L"-bad")||validMachine(L"host/path")||quote(L"a b\\")!=L"\"a b\\\\\"")return 2;
        { // Event Viewer folder pages: the channel -> folder mapping and the summary rows (Name, Type, Number of Events, Size)
            if(eventChannelPath(L"Microsoft-Windows-TaskScheduler/Operational")!=std::vector<Text>{L"Microsoft",L"Windows",L"TaskScheduler",L"Operational"}||
               eventChannelPath(L"Microsoft-Office/Alerts")!=std::vector<Text>{L"Microsoft",L"Office",L"Alerts"}||eventChannelPath(L"OpenSSH/Admin")!=std::vector<Text>{L"OpenSSH",L"Admin"}||
               eventChannelPath(L"Plain")!=std::vector<Text>{L"Plain"})return 19;
            Target folder;folder.channel=L"@folder|Windows Logs";auto logs=inspect(Module::Events,folder,[]{return false;});
            if(logs.size()!=5||logs[0].cells.size()!=4||logs[0].cells[0]!=L"Application"||logs[0].type!=L"Event log"||logs[0].value!=L"Application"||logs[0].cells[2].empty())return 19;
            folder.channel=L"@folder";auto apps=inspect(Module::Events,folder,[]{return false;});std::wcout<<L"Applications and Services Logs : "<<apps.size()<<L" rows\n";
            for(auto& r:apps)if(r.cells.size()!=4||(r.type!=L"Event log"&&r.type!=L"Folder")||r.cells[0].empty()||r.value==L"System"||r.value==L"Application")return 19;
        }
        std::set<Module> ids;int actual=0;
        for(auto& s:catalog()){
            if(lookup(s.key)!=&s||!ids.insert(s.id).second)return 3;
            try{auto data=inspect(s.id,{},[]{return false;});std::wcout<<s.title<<L" : "<<data.size()<<L" rows\n";
                if((s.id==Module::Services||s.id==Module::Information||s.id==Module::Devices)&&data.empty())return 4;
                if(s.id==Module::Events&&!data.empty()&&eventDetails({},data.front()).find(L"EventRecordID")==Text::npos)return 14;
                if(s.id==Module::Services&&readSetting(s.id,{},data.front()).empty())return 15;
                if(s.id==Module::Certificates&&!data.empty()&&data.front().identity.size()!=20)return 16;
                if(s.id==Module::Security){for(auto& row:data)if(row.value!=L"folder"&&(row.cells.size()!=2||row.cells[1].empty()||!findSecurityPolicy(row)))return 17;}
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