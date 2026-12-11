#include "console.hpp"
#include <ntsecapi.h>
#include <lm.h>
#include <sddl.h>
#include <gpedit.h>
#include <wrl/client.h>
#include "admx.hpp"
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