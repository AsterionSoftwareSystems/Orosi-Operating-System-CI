#include "console.hpp"
#include <ntsecapi.h>
#include <lm.h>
#include <sddl.h>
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
            // /nfo: write the document as msinfo32 does, parse it back, compare with the live pages
            {   wchar_t dir[MAX_PATH]{};GetTempPathW(MAX_PATH,dir);Text file=Text(dir)+L"orosi-msinfo-test.nfo";
                auto docs=infoDocuments({},[]{return false;});saveBytes(file,docs.xml.data(),docs.xml.size()*sizeof(wchar_t));
                // structure through MSXML's DOM: Category elements under MsInfo, their Data rows, Display's first Item
                std::vector<std::pair<Text,size_t>> pages;Text displayItem;
                {   Microsoft::WRL::ComPtr<IXMLDOMDocument> dom;VARIANT_BOOL ok=VARIANT_FALSE;
                    checked(CoCreateInstance(CLSID_DOMDocument30,nullptr,CLSCTX_INPROC_SERVER,IID_IXMLDOMDocument,reinterpret_cast<void**>(dom.GetAddressOf())),L"MSXML DOMDocument");
                    _variant_t path(file.c_str());
                    if(FAILED(dom->load(path,&ok))||ok!=VARIANT_TRUE){std::wcout<<L"FAIL NFO is not well-formed XML (MSXML)\n";++failures;}
                    else{Microsoft::WRL::ComPtr<IXMLDOMNodeList> cats;long n=0;
                        if(SUCCEEDED(dom->selectNodes(_bstr_t(L"/MsInfo/Category"),&cats))&&SUCCEEDED(cats->get_length(&n)))
                            for(long i=0;i<n&&i<1000;++i){Microsoft::WRL::ComPtr<IXMLDOMNode> cat;Microsoft::WRL::ComPtr<IXMLDOMElement> el;Microsoft::WRL::ComPtr<IXMLDOMNodeList> data;
                                if(FAILED(cats->get_item(i,&cat))||FAILED(cat.As(&el)))continue;
                                _variant_t name;el->getAttribute(_bstr_t(L"name"),&name);long rows=0;
                                if(SUCCEEDED(cat->selectNodes(_bstr_t(L"Data"),&data)))data->get_length(&rows);
                                Text title=name.vt==VT_BSTR&&name.bstrVal?name.bstrVal:L"";pages.push_back({title,size_t(rows)});
                                if(title==L"Display"){Microsoft::WRL::ComPtr<IXMLDOMNode> item;BSTR text=nullptr;
                                    if(cat->selectSingleNode(_bstr_t(L"Data/Item"),&item)==S_OK&&SUCCEEDED(item->get_text(&text))){displayItem=text?text:L"";SysFreeString(text);}}}}
                }
                // platform probe: XmlLite on the same file (Orosi xmllite rejected valid UTF-16 NFOs, filed separately)
                {   Microsoft::WRL::ComPtr<IStream> stream;Microsoft::WRL::ComPtr<IXmlReader> reader;XmlNodeType node;HRESULT hr=E_FAIL;
                    if(SUCCEEDED(SHCreateStreamOnFileW(file.c_str(),STGM_READ,&stream))&&SUCCEEDED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr))&&SUCCEEDED(reader->SetInput(stream.Get())))
                        while((hr=reader->Read(&node))==S_OK){}
                    if(FAILED(hr)){UINT line=0,column=0;if(reader){reader->GetLineNumber(&line);reader->GetLinePosition(&column);}
                        std::wcout<<L"WARN platform xmllite rejects the NFO: 0x"<<std::hex<<hr<<std::dec<<L" at line "<<line<<L" column "<<column<<L" ("<<docs.xml.size()<<L" chars)\n";}
                    else std::wcout<<L"msinfo nfo: xmllite reads it too\n";
                }
                DeleteFileW(file.c_str());
                size_t expected=1+infoCategories().size();
                std::wcout<<L"msinfo nfo: "<<pages.size()<<L" categories (expected "<<expected<<L")\n";
                if(pages.size()!=expected||pages.empty()||pages.front().first!=L"System Summary"||pages.front().second==0){std::wcout<<L"FAIL NFO category list\n";++failures;}
                for(size_t i=0;i<infoCategories().size()&&i+1<pages.size();++i){auto& c=infoCategories()[i];
                    if(pages[i+1].first!=c.title){std::wcout<<L"FAIL NFO category "<<i+1<<L" is "<<pages[i+1].first<<L", expected "<<c.title<<L"\n";++failures;continue;}
                    if(!c.query)continue;Target page;page.channel=c.key;
                    if(!wcscmp(c.key,L"comp.display")||!wcscmp(c.key,L"hw.irq")||!wcscmp(c.key,L"comp.storage.disks")){   // stable pages: exact row counts
                        auto rows=inspect(Module::Information,page,[]{return false;});
                        if(rows.size()!=pages[i+1].second){std::wcout<<L"FAIL NFO "<<c.title<<L" has "<<pages[i+1].second<<L" rows, live "<<rows.size()<<L"\n";++failures;}
                        if(!wcscmp(c.key,L"comp.display")&&!rows.empty()&&rows.front().name!=displayItem){std::wcout<<L"FAIL NFO Display item "<<displayItem<<L"\n";++failures;}}
                }
                // /report: every page header "[title]" followed by a blank line, in tree order
                size_t at=0,sections=0;std::vector<Text> titles{L"System Summary"};for(auto& c:infoCategories())titles.push_back(c.title);
                for(auto& t:titles){auto p=docs.text.find(L"["+t+L"]\r\n\r\n",at);if(p==Text::npos)break;at=p+1;++sections;}
                std::wcout<<L"msinfo report: "<<sections<<L" sections in order\n";if(sections!=expected){std::wcout<<L"FAIL /report sections\n";++failures;}
                // provider values the NFO writer had to replace: report them (a provider defect), the NFO stays valid
                for(auto& c:infoCategories()){if(!c.query)continue;Target page;page.channel=c.key;
                    for(auto& r:inspect(Module::Information,page,[]{return false;}))for(auto* f:{&r.name,&r.type,&r.value})
                        for(size_t i=0;i<f->size();++i){wchar_t ch=(*f)[i];bool pair=ch>=0xD800&&ch<=0xDBFF&&i+1<f->size()&&(*f)[i+1]>=0xDC00&&(*f)[i+1]<=0xDFFF;
                            if(pair){++i;continue;}
                            if(!xmlChar(ch)){std::wcout<<L"WARN "<<c.title<<L" row "<<r.name.substr(0,40)<<L" has U+"<<std::hex<<unsigned(ch)<<std::dec<<L" at "<<i<<L" of "<<f->size()<<L"\n";break;}}}
            }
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
        if(argc!=1&&!(argc==2&&(Text(argv[1])==L"loopback"||Text(argv[1])==L"secpol-read")))return 23;
        if(argc==2&&Text(argv[1])==L"loopback"){
            wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD length=DWORD(std::size(name));wincheck(GetComputerNameW(name,&length)!=0,L"Local computer name");Target target{name,false};
            auto svc=inspect(Module::Services,target,[]{return false;});
            if(svc.empty())return 11;
            std::wcout<<L"Named computer SCM returned "<<svc.size()<<L" services.\n";return 0;
        }
        if(argc==2&&Text(argv[1])==L"secpol-read"){
            // Orosi VM readback for the Local Security Policy read tree. Beyond structure, it compares
            // the module's values with INDEPENDENT OS reads (NetUserModalsGet / LsaEnumerate* called
            // here, not through the console's inspect path) per Dwight's acceptance rule.
            auto rows=inspect(Module::Security,{},[]{return false;});
            if(rows.empty())return 30;
            auto hasType=[&](const Text& t){for(auto& r:rows)if(r.type==t)return true;return false;};
            if(!hasType(L"Password Policy")||!hasType(L"Account Lockout Policy")||
               !hasType(L"Audit Policy")||!hasType(L"User Rights Assignment"))return 31;
            auto moduleValue=[&](const wchar_t* type,const wchar_t* name)->const Text*{for(auto& r:rows)if(r.type==type&&r.name==name)return &r.value;return nullptr;};
            int rightsRows=0;for(auto& r:rows)if(r.type==L"User Rights Assignment")++rightsRows;
            if(rightsRows!=29)return 32;
            // Independent readback #1: minimum password length, straight from NetUserModalsGet(0).
            LPBYTE buf0=nullptr;if(NetUserModalsGet(nullptr,0,&buf0)!=NERR_Success||!buf0)return 33;
            DWORD trueMinLen=reinterpret_cast<USER_MODALS_INFO_0*>(buf0)->usrmod0_min_passwd_len;NetApiBufferFree(buf0);
            const Text* lenCell=moduleValue(L"Password Policy",L"Minimum password length");
            if(!lenCell)return 34;
            unsigned shown=0;for(wchar_t c:*lenCell){if(c<L'0'||c>L'9')break;shown=shown*10+unsigned(c-L'0');}
            if(shown!=trueMinLen)return 35;
            // Independent readback #2: SeChangeNotifyPrivilege holders, straight from LsaEnumerateAccountsWithUserRight.
            LSA_OBJECT_ATTRIBUTES oa{};oa.Length=sizeof(oa);LSA_HANDLE lsa=nullptr;
            if(LsaOpenPolicy(nullptr,&oa,POLICY_VIEW_LOCAL_INFORMATION|POLICY_LOOKUP_NAMES,&lsa))return 36;
            const wchar_t* rn=L"SeChangeNotifyPrivilege";LSA_UNICODE_STRING right{};right.Buffer=const_cast<PWSTR>(rn);right.Length=USHORT(wcslen(rn)*sizeof(wchar_t));right.MaximumLength=right.Length;
            PVOID listRaw=nullptr;ULONG count=0;NTSTATUS es=LsaEnumerateAccountsWithUserRight(lsa,&right,&listRaw,&count); // Orosi ntsecapi.h: 3rd arg is PVOID*
            auto list=static_cast<LSA_ENUMERATION_INFORMATION*>(listRaw);
            const Text* cnCell=moduleValue(L"User Rights Assignment",L"SeChangeNotifyPrivilege");
            int verdict=0;
            std::set<Text> osHolders,modHolders; // compare the module cell to a set built independently, same format
            if(!es&&list)for(ULONG i=0;i<count;++i){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE su{};
                if(LookupAccountSidW(nullptr,list[i].Sid,acct,&a,dom,&b,&su))osHolders.insert((*dom?Text(dom)+L"\\":Text())+acct);
                else{LPWSTR sid=nullptr;if(ConvertSidToStringSidW(list[i].Sid,&sid)){osHolders.insert(sid);LocalFree(sid);}else osHolders.insert(L"(unresolved SID)");}}
            if(cnCell)for(size_t p=0;p<=cnCell->size();){size_t c=cnCell->find(L", ",p);Text it=cnCell->substr(p,c==Text::npos?Text::npos:c-p);if(!it.empty())modHolders.insert(it);if(c==Text::npos)break;p=c+2;}
            std::wcout<<L"DIAG SeChangeNotify es="<<es<<L" count="<<count<<L" module=["<<(cnCell?*cnCell:Text(L"<none>"))<<L"] os#="<<osHolders.size()<<L" mod#="<<modHolders.size()<<std::endl;
            if(!cnCell)verdict=37;
            else if(es&&count==0&&!cnCell->empty())verdict=39;
            else if(osHolders!=modHolders)verdict=38;
            if(listRaw)LsaFreeMemory(listRaw);LsaClose(lsa);
            if(verdict)return verdict;
            std::wcout<<L"secpol-read independent readback ok: minlen="<<trueMinLen<<L" SeChangeNotify holders="<<count<<L"\n";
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