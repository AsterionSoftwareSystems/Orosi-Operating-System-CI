// Orosi: the Windows 11 layout of each module (columns, navigation tree, event preview).
#include <objbase.h>
#include "console.hpp"
#include "certmgr.hpp"
#include "msinfo.hpp"
#include "event_views.hpp"
#include <winevt.h>
#include <sddl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <map>
#include <set>
#include <algorithm>
#include "admx.hpp"
namespace orosi {
namespace {
struct Handle{EVT_HANDLE p;~Handle(){if(p)EvtClose(p);}};
const Snapin* moduleSnapin(Module m){for(auto& s:catalog())if(s.id==m)return &s;return nullptr;}
Text local(const Target& t){return t.machine.empty()?L"Local":t.machine;}
}
Text localTime(const FILETIME& utc){
    SYSTEMTIME u{},l{};if(!FileTimeToSystemTime(&utc,&u)||!SystemTimeToTzSpecificLocalTime(nullptr,&u,&l))return {};
    wchar_t date[64]{},time[64]{};GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&l,nullptr,date,64,nullptr);GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,0,&l,nullptr,time,64);
    return Text(date)+L" "+time;
}
std::vector<const wchar_t*> columnsFor(Module m){
    switch(m){
    case Module::Events:return {L"Level",L"Date and Time",L"Source",L"Event ID",L"Task Category"};
    case Module::Services:return {L"Name",L"Description",L"Status",L"Startup Type",L"Log On As"};
    case Module::Devices:return {L"Device",L"Class",L"Device instance path"};
    case Module::Users:return {L"Name",L"Full Name",L"Description"};
    case Module::Tasks:return {L"Name",L"Status",L"Triggers",L"Next Run Time",L"Last Run Time",L"Last Run Result",L"Author",L"Created"};
    case Module::Shares:return {L"Share Name",L"Folder Path",L"Description"};
    case Module::Disks:return {L"Volume / disk",L"Type",L"Capacity / details"};
    case Module::Performance:return {L"Counter",L"Instance",L"Last",L"Average",L"Minimum",L"Maximum",L"Object"};
    case Module::Information:return {L"Item",L"Category",L"Value"};
    case Module::Configuration:return {L"Startup item / service",L"Location / type",L"Command / state"};
    case Module::Security:return {L"Policy",L"Security Setting"};
    case Module::Policy:return {L"Setting",L"State",L"Comment",L"Path"};
    case Module::Certificates:return {L"Issued To",L"Store / purpose",L"Expiration / issuer"};
    default:return {L"Name",L"Type",L"Description"};
    }
}
std::vector<Text> eventChannelPath(const Text& c){ // Microsoft-Windows-X/Y -> Microsoft, Windows, X, Y; Microsoft-X/Y -> Microsoft, X, Y; Other/Y -> Other, Y
    std::vector<Text> p;auto slash=c.find(L'/');Text head=c.substr(0,slash);
    if(!_wcsnicmp(head.c_str(),L"Microsoft-Windows-",18)&&head.size()>18)p={L"Microsoft",L"Windows",head.substr(18)};
    else if(!_wcsnicmp(head.c_str(),L"Microsoft-",10)&&head.size()>10)p={L"Microsoft",head.substr(10)};
    else p={head};
    while(slash!=Text::npos){auto next=c.find(L'/',slash+1);p.push_back(c.substr(slash+1,next==Text::npos?Text::npos:next-slash-1));slash=next;}
    return p;}
std::vector<NavNode> navigation(const Snapin& entry,const Target& t){
    std::vector<NavNode> nav;auto add=[&](Module m,Text title,int parent,Text channel={}){auto s=moduleSnapin(m);nav.push_back({s?s:&entry,std::move(title),std::move(channel),parent});return int(nav.size()-1);};
    if(entry.id==Module::Computer){ // the Windows 11 tree; a hosted module brings its own subtree (Event Viewer logs, task folders, Users and Groups, device classes)
        int root=add(Module::Computer,L"Computer Management ("+local(t)+L")",-1);
        int tools=add(Module::Computer,L"System Tools",root);
        auto host=[&](Module m,const wchar_t* title,int under){int node=add(m,title,under);auto s=moduleSnapin(m);if(!s)return node;std::vector<NavNode> sub;try{sub=navigation(*s,t);}catch(const Failure&){return node;}
            if(sub.empty())return node;{auto& top=nav[size_t(node)];top.channel=sub[0].channel;top.file=sub[0].file;top.category=sub[0].category;top.classGuid=sub[0].classGuid;top.view=sub[0].view;top.viewFile=sub[0].viewFile;}
            std::vector<int> map(sub.size(),node);for(size_t i=1;i<sub.size();++i){auto n=sub[i];n.parent=sub[i].parent<0?node:map[size_t(sub[i].parent)];nav.push_back(std::move(n));map[i]=int(nav.size()-1);}return node;};
        host(Module::Tasks,L"Task Scheduler",tools);host(Module::Events,L"Event Viewer",tools);host(Module::Shares,L"Shared Folders",tools);
        host(Module::Users,L"Local Users and Groups",tools);host(Module::Performance,L"Performance",tools);host(Module::Devices,L"Device Manager",tools);
        int storage=add(Module::Computer,L"Storage",root);host(Module::Disks,L"Disk Management",storage);
        int apps=add(Module::Computer,L"Services and Applications",root);host(Module::Services,L"Services",apps);add(Module::Computer,L"WMI Control",apps);nav.back().category=L"wmi";
        return nav;
    }
    if(entry.id==Module::Events){
        int root=add(Module::Events,L"Event Viewer ("+local(t)+L")",-1,t.logFile?Text{}:Text(L"@overview"));if(!t.logFile)nav.back().category=L"Overview";
        int custom=add(Module::Events,L"Custom Views",root);
        auto addView=[&](const CustomView& v){add(Module::Events,v.name,custom);nav.back().view=v.queryList;nav.back().viewFile=v.file;};
        {CustomView admin;admin.name=L"Administrative Events";admin.queryList=AdministrativeEventsPending;addView(admin);nav[custom].view=admin.queryList;}
        if(t.machine.empty())try{for(auto& v:customViews())addView(v);}catch(const Failure&){}
        int logs=add(Module::Events,L"Windows Logs",root,L"@folder|Windows Logs"); // folder nodes list their logs (Name, Type, Number of Events, Size), as on Windows
        for(auto c:{L"Application",L"Security",L"Setup",L"System",L"ForwardedEvents"})add(Module::Events,wcscmp(c,L"ForwardedEvents")?c:L"Forwarded Events",logs,c);
        int apps=add(Module::Events,L"Applications and Services Logs",root,L"@folder");
        if(t.logFile){int saved=add(Module::Events,L"Saved Logs",root,L"System");auto name=t.channel.substr(t.channel.find_last_of(L"\\/")+1);
            add(Module::Events,name,saved,t.channel);nav.back().file=true;}
        try{ // Applications and Services Logs > Microsoft > Windows > TaskScheduler > Operational, as in Event Viewer on Windows
            auto channels=eventChannels(t);
            std::sort(channels.begin(),channels.end(),[](const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;});
            std::map<Text,int> folders;size_t n=0;
            for(auto& c:channels){
                if(c==L"Application"||c==L"Security"||c==L"Setup"||c==L"System"||c==L"ForwardedEvents")continue;
                if(++n>4096)break;
                int parent=apps;Text key;auto parts=eventChannelPath(c);
                for(size_t i=0;i<parts.size();++i){
                    key+=L"|"+parts[i];Text lower=key;for(auto& ch:lower)ch=towlower(ch);
                    auto found=folders.find(lower);
                    if(found==folders.end()){
                        bool leaf=i+1==parts.size();
                        parent=add(Module::Events,parts[i],parent,leaf?c:L"@folder"+key); // a folder shows the summary list of its contents
                        folders[lower]=parent;
                    }
                    else{
                        parent=found->second;
                        if(i+1==parts.size())nav[size_t(parent)].channel=c; // a channel that is also a folder
                    }
                }
            }}
        catch(const Failure&){} // the classic logs stay reachable without channel enumeration
        return nav;
    }
    if(entry.id==Module::Tasks){ // Task Scheduler (Local) > Task Scheduler Library > folders, as on Windows 11
        int root=add(Module::Tasks,L"Task Scheduler ("+local(t)+L")",-1);nav[root].category=L"folder:\\";
        int lib=add(Module::Tasks,L"Task Scheduler Library",root);nav[lib].category=L"folder:\\";
        std::vector<std::pair<Text,int>> index{{L"\\",lib}};
        try{for(auto& f:taskFolders(t)){auto s=f.rfind(L'\\');Text parent=s?f.substr(0,s):Text(L"\\");int p=lib;for(auto& x:index)if(!_wcsicmp(x.first.c_str(),parent.c_str()))p=x.second;
            int n=add(Module::Tasks,f.substr(s+1),p);nav[n].category=L"folder:"+f;index.push_back({f,n});}}catch(const Failure&){}
        return nav;
    }
    if(entry.id==Module::Information){
        std::vector<std::pair<const wchar_t*,int>> index; // the msinfo32 tree (msinfo::pages, preorder)
        for(auto& c:msinfo::pages()){int parent=-1;for(auto& p:index)if(c.parent&&!wcscmp(p.first,c.parent))parent=p.second;
            index.push_back({c.key,add(Module::Information,c.title,parent,c.key)});}
        return nav;
    }
    if(entry.id==Module::Devices){ // Device Manager: the computer, then one node per device class present
        wchar_t computer[MAX_COMPUTERNAME_LENGTH+1]{};DWORD size=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(computer,&size);
        int root=add(Module::Devices,t.machine.empty()?Text(computer):t.machine,-1);
        static const GUID computerClass={0x4d36e966,0xe325,0x11ce,{0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};nav[root].classGuid=computerClass; // GUID_DEVCLASS_COMPUTER
        auto classOf=[](DEVINST d){wchar_t b[64]{};ULONG n=sizeof(b)-sizeof(wchar_t);GUID g{};
            if(CM_Get_DevNode_Registry_PropertyW(d,CM_DRP_CLASSGUID,nullptr,b,&n,0)==CR_SUCCESS)CLSIDFromString(b,&g);return g;};
        DEVINST top=0;wchar_t id[MAX_DEVICE_ID_LEN]{};
        if(t.byConnection&&t.machine.empty()&&CM_Locate_DevNodeW(&top,nullptr,CM_LOCATE_DEVNODE_NORMAL)==CR_SUCCESS&&CM_Get_Device_IDW(top,id,MAX_DEVICE_ID_LEN,0)==CR_SUCCESS){
            nav[root].category=id; // View > Devices by connection: the devnode tree, each node lists its children
            auto label=[](DEVINST d,const wchar_t* fallback){wchar_t b[256]{};ULONG n=sizeof(b)-sizeof(wchar_t);
                if(CM_Get_DevNode_Registry_PropertyW(d,CM_DRP_FRIENDLYNAME,nullptr,b,&n,0)==CR_SUCCESS&&*b)return Text(b);n=sizeof(b)-sizeof(wchar_t);
                if(CM_Get_DevNode_Registry_PropertyW(d,CM_DRP_DEVICEDESC,nullptr,b,&n,0)==CR_SUCCESS&&*b)return Text(b);return Text(fallback);};
            std::vector<std::pair<DEVINST,int>> work{{top,root}};
            while(!work.empty()&&nav.size()<4096){auto [d,parent]=work.back();work.pop_back();DEVINST c=0;std::vector<std::pair<DEVINST,int>> kids;
                for(bool ok=CM_Get_Child(&c,d,0)==CR_SUCCESS;ok;ok=CM_Get_Sibling(&c,c,0)==CR_SUCCESS){
                    wchar_t cid[MAX_DEVICE_ID_LEN]{};if(CM_Get_Device_IDW(c,cid,MAX_DEVICE_ID_LEN,0)!=CR_SUCCESS)continue;
                    int n=add(Module::Devices,label(c,cid),parent);nav[n].category=cid;nav[n].classGuid=classOf(c);kids.push_back({c,n});}
                work.insert(work.end(),kids.rbegin(),kids.rend());}
            return nav;}
        Text host=t.machine.empty()?Text{}:L"\\\\"+t.machine;auto machine=t.machine.empty()?nullptr:host.c_str();
        HDEVINFO h=SetupDiGetClassDevsExW(nullptr,nullptr,nullptr,DIGCF_ALLCLASSES|(t.hiddenDevices?0:DIGCF_PRESENT),nullptr,machine,nullptr);
        if(h!=INVALID_HANDLE_VALUE){std::map<Text,std::pair<Text,GUID>,bool(*)(const Text&,const Text&)> classes([](const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;});
            for(DWORD i=0;i<4096;++i){SP_DEVINFO_DATA d{sizeof(d)};if(!SetupDiEnumDeviceInfo(h,i,&d))break;
                wchar_t name[MAX_CLASS_NAME_LEN]{},desc[256]{};DWORD type=0;
                if(!SetupDiGetDeviceRegistryPropertyW(h,&d,SPDRP_CLASS,&type,reinterpret_cast<BYTE*>(name),sizeof(name)-sizeof(wchar_t),nullptr)||type!=REG_SZ||!*name)continue;
                if(classes.count(name))continue;
                if(!SetupDiGetClassDescriptionExW(&d.ClassGuid,desc,256,nullptr,machine,nullptr)||!*desc)wcscpy_s(desc,name);classes[name]={desc,d.ClassGuid};}
            SetupDiDestroyDeviceInfoList(h);
            std::vector<std::pair<Text,std::pair<Text,GUID>>> sorted(classes.begin(),classes.end());
            std::sort(sorted.begin(),sorted.end(),[](auto& a,auto& b){return _wcsicmp(a.second.first.c_str(),b.second.first.c_str())<0;});
            for(auto& [name,info]:sorted){add(Module::Devices,info.first,root);nav.back().category=name;nav.back().classGuid=info.second;}}
        return nav;
    }
    if(entry.id==Module::Users){ // Local Users and Groups, the Windows 11 tree: Users and Groups under the root
        int root=add(Module::Users,L"Local Users and Groups ("+local(t)+L")",-1);nav.back().category=L"root";
        add(Module::Users,L"Users",root);nav.back().category=L"User";
        add(Module::Users,L"Groups",root);nav.back().category=L"Group";
        return nav;
    }
    if(entry.id==Module::Security){ // Local Security Policy, the Windows 11 tree: Account Policies and Local Policies (folder nodes list their children)
        int root=add(Module::Security,t.machine.empty()?Text(L"Security Settings"):L"Security Settings ("+t.machine+L")",-1);nav.back().category=L"root";
        int account=add(Module::Security,L"Account Policies",root);nav.back().category=L"Account Policies";
        add(Module::Security,L"Password Policy",account);nav.back().category=L"Password Policy";
        add(Module::Security,L"Account Lockout Policy",account);nav.back().category=L"Account Lockout Policy";
        int localPolicies=add(Module::Security,L"Local Policies",root);nav.back().category=L"Local Policies";
        add(Module::Security,L"Audit Policy",localPolicies);nav.back().category=L"Audit Policy";
        add(Module::Security,L"User Rights Assignment",localPolicies);nav.back().category=L"User Rights Assignment";
        add(Module::Security,L"Security Options",localPolicies);nav.back().category=L"Security Options";
        return nav;
    }
    if(entry.id==Module::Policy){ // gpedit: Local Computer Policy > Computer/User Configuration > Software Settings | Windows Settings | Administrative Templates
        int root=add(Module::Policy,L"Local Computer Policy",-1);nav.back().category=L"root";
        std::shared_ptr<const AdmxBundle> defs;try{defs=policyDefinitions();}catch(const Failure&){}const AdmxBundle* bundle=defs.get();
        auto display=[&](const Text& id)->Text{const AdmxCategory* c=bundle?bundle->category(id):nullptr;if(c&&!c->displayName.empty())return c->displayName;size_t colon=id.find(L':');return colon==Text::npos?id:id.substr(colon+1);};
        auto parentOf=[&](const Text& id)->Text{const AdmxCategory* c=bundle?bundle->category(id):nullptr;return c?c->parent:Text{};};
        const Snapin* security=moduleSnapin(Module::Security);
        // Both configuration roots always exist (as in Windows), each with Software Settings, Windows Settings and Administrative Templates.
        for(auto cp:{std::pair<PolicyClass,const wchar_t*>{PolicyClass::Machine,L"Computer Configuration"},std::pair<PolicyClass,const wchar_t*>{PolicyClass::User,L"User Configuration"}}){
            Text prefix=cp.first==PolicyClass::Machine?L"M:":L"U:";
            int cfg=add(Module::Policy,cp.second,root);nav.back().category=prefix+L"cfg";
            add(Module::Policy,L"Software Settings",cfg);nav.back().category=prefix+L"software";
            int ws=add(Module::Policy,L"Windows Settings",cfg);nav.back().category=prefix+L"windows";
            add(Module::Policy,cp.first==PolicyClass::Machine?L"Scripts (Startup/Shutdown)":L"Scripts (Logon/Logoff)",ws);nav.back().category=prefix+L"scripts";
            if(security&&cp.first==PolicyClass::Machine){ // Security Settings: the Local Security Policy tree inside the editor, as on Windows
                auto sec=navigation(*security,t);
                if(!sec.empty()){int base=int(nav.size());nav.push_back({security,L"Security Settings",{},ws});nav.back().category=sec[0].category;
                    for(size_t k=1;k<sec.size();++k){NavNode n=sec[k];n.parent=n.parent==0?base:base+n.parent;nav.push_back(n);}}}
            int tmpl=add(Module::Policy,L"Administrative Templates",cfg);nav.back().category=prefix+L"templates";
            std::set<Text> need; // categories referenced by this class's policies, plus every ancestor
            if(bundle)for(auto& p:bundle->policies){if(!(p.policyClass==cp.first||p.policyClass==PolicyClass::Both))continue;
                Text c=p.parentCategory;while(!c.empty()&&need.insert(c).second)c=parentOf(c);}
            std::map<Text,int> nodeOf;std::set<Text> done;bool progress=true;
            while(progress&&done.size()<need.size()){progress=false;
                for(auto& cn:need){if(done.count(cn))continue;Text par=parentOf(cn);
                    int parentIdx=par.empty()?tmpl:(nodeOf.count(par)?nodeOf[par]:-100);
                    if(parentIdx==-100)continue; // parent category not placed yet
                    int idx=add(Module::Policy,display(cn),parentIdx);nav.back().category=prefix+cn;nodeOf[cn]=idx;done.insert(cn);progress=true;}}
            // A category whose parent chain never resolves (cycle or unknown parent) still gets a node, at the top.
            for(auto& cn:need){if(done.count(cn))continue;add(Module::Policy,display(cn),tmpl);nav.back().category=prefix+cn;}
            add(Module::Policy,L"All Settings",tmpl);nav.back().category=prefix+L"*";
        }
        return nav;
    }
    if(entry.id==Module::Certificates){ // Windows 11: Certificates - Current User > logical stores > Certificates / Certificate Revocation List when the store has them
        int root=add(Module::Certificates,t.machineCertificates?L"Certificates - Local Computer":L"Certificates - Current User",-1);nav[size_t(root)].category=L"root";
        for(auto& s:certmgr::stores(t.machineCertificates)){int node=add(Module::Certificates,s.title,root);nav[size_t(node)].category=Text(L"store:")+s.system;unsigned k=certmgr::contents(t,s.system);
            if(k&1){add(Module::Certificates,L"Certificates",node);nav.back().category=s.system;}
            if(k&2){add(Module::Certificates,L"Certificate Revocation List",node);nav.back().category=Text(L"crl:")+s.system;}}
        return nav;}
    Text title=entry.title;
    if(entry.id==Module::Certificates)title=t.machineCertificates?L"Certificates - Local Computer":L"Certificates - Current User";
    else if(entry.id!=Module::Information&&entry.id!=Module::Configuration)title+=L" ("+local(t)+L")";
    nav.push_back({&entry,title,{},-1});return nav;
}
Text eventGeneral(const Target& t,const Row& row){
    if(row.identity.size()<sizeof(ULONGLONG)||(row.identity.size()-sizeof(ULONGLONG))%sizeof(wchar_t))return {};
    ULONGLONG id=0;memcpy(&id,row.identity.data(),sizeof(id));auto query=L"*[System[EventRecordID="+std::to_wstring(id)+L"]]";
    Text channel=t.channel;bool viewRow=row.identity.size()>sizeof(ULONGLONG);
    if(viewRow)channel.assign(reinterpret_cast<const wchar_t*>(row.identity.data()+sizeof(ULONGLONG)),(row.identity.size()-sizeof(ULONGLONG))/sizeof(wchar_t));
    Handle server{nullptr};
    if(!t.machine.empty()){EVT_RPC_LOGIN login{};login.Server=const_cast<LPWSTR>(t.machine.c_str());login.Flags=EvtRpcLoginAuthDefault;server.p=EvtOpenSession(EvtRpcLogin,&login,0,0);wincheck(server.p!=nullptr,L"Connect to event service");}
    Handle q{EvtQuery(server.p,channel.c_str(),query.c_str(),t.logFile&&!viewRow?EvtQueryFilePath:EvtQueryChannelPath)};wincheck(q.p!=nullptr,L"Query selected event");
    Handle event{};DWORD count=0;wincheck(EvtNext(q.p,1,&event.p,3000,0,&count)!=FALSE,L"Retrieve selected event");
    Text message;
    if(Handle meta{EvtOpenPublisherMetadata(server.p,row.name.c_str(),nullptr,0,0)};meta.p){
        DWORD n=0;EvtFormatMessage(meta.p,event.p,0,0,nullptr,EvtFormatMessageEvent,0,nullptr,&n);
        if(GetLastError()==ERROR_INSUFFICIENT_BUFFER&&n&&n<(1u<<20)){message.assign(n,L'\0');
            if(EvtFormatMessage(meta.p,event.p,0,0,nullptr,EvtFormatMessageEvent,n,message.data(),&n))message.resize(wcslen(message.c_str()));else message.clear();}
    }
    if(message.empty()){
        auto& c=row.cells;message=L"The description for Event ID "+(c.size()>3?c[3]:Text{})+L" from source "+row.name+L" cannot be found.";
        Handle user{EvtCreateRenderContext(0,nullptr,EvtRenderContextUser)};DWORD bytes=0,n=0;
        if(user.p&&!EvtRender(user.p,event.p,EvtRenderEventValues,0,nullptr,&bytes,&n)&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&bytes<(1u<<20)){
            std::vector<BYTE> buf(bytes);if(EvtRender(user.p,event.p,EvtRenderEventValues,bytes,buf.data(),&bytes,&n)){
                auto v=reinterpret_cast<EVT_VARIANT*>(buf.data());Text data;
                for(DWORD i=0;i<n;++i){if(v[i].Type==EvtVarTypeString&&v[i].StringVal)data+=Text(L"\r\n")+v[i].StringVal;
                    else if(v[i].Type==EvtVarTypeUInt32)data+=L"\r\n"+std::to_wstring(v[i].UInt32Val);else if(v[i].Type==EvtVarTypeUInt16)data+=L"\r\n"+std::to_wstring(v[i].UInt16Val);}
                if(!data.empty())message+=L"\r\n\r\nThe following information was included with the event:\r\n"+data;}}
    }
    Text computer,user;
    Handle sys{EvtCreateRenderContext(0,nullptr,EvtRenderContextSystem)};DWORD bytes=0,n=0;
    if(sys.p&&!EvtRender(sys.p,event.p,EvtRenderEventValues,0,nullptr,&bytes,&n)&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&bytes<(4u<<20)){
        std::vector<BYTE> buf(bytes);if(EvtRender(sys.p,event.p,EvtRenderEventValues,bytes,buf.data(),&bytes,&n)&&n>EvtSystemUserID){auto v=reinterpret_cast<EVT_VARIANT*>(buf.data());
            if(v[EvtSystemComputer].Type==EvtVarTypeString&&v[EvtSystemComputer].StringVal)computer=v[EvtSystemComputer].StringVal;
            if(v[EvtSystemUserID].Type==EvtVarTypeSid&&v[EvtSystemUserID].SidVal){wchar_t name[256]{},domain[256]{};DWORD a=256,b=256;SID_NAME_USE use{};
                if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),v[EvtSystemUserID].SidVal,name,&a,domain,&b,&use))user=(*domain?Text(domain)+L"\\":Text{})+name;
                else{LPWSTR s=nullptr;if(ConvertSidToStringSidW(v[EvtSystemUserID].SidVal,&s)){user=s;LocalFree(s);}}}}}
    auto& c=row.cells;auto cell=[&](size_t i){return i<c.size()?c[i]:Text{};};
    return message+L"\r\n\r\nLog Name:\t"+channel+L"\r\nSource:\t\t"+row.name+L"\r\nLogged:\t\t"+cell(1)+L"\r\nEvent ID:\t"+cell(3)+L"\r\nTask Category:\t"+cell(4)+
        L"\r\nLevel:\t\t"+cell(0)+L"\r\nUser:\t\t"+(user.empty()?L"N/A":user)+L"\r\nComputer:\t"+computer;
}
}
