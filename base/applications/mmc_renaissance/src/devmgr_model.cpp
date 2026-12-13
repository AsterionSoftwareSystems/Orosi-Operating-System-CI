// Orosi: Device Manager model: the Windows 11 views of the device tree and the driver operations behind
// the Driver tab and the Action menu (setupapi class installer calls). Language: C++20.
#include "devmgr.hpp"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <algorithm>
#include <map>
#include <set>
namespace orosi::devmgr {
namespace {
struct DevSet{HDEVINFO h=INVALID_HANDLE_VALUE;~DevSet(){if(h!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(h);}};
Text prop(HDEVINFO h,SP_DEVINFO_DATA& d,DWORD key){DWORD type=0,size=0;SetupDiGetDeviceRegistryPropertyW(h,&d,key,&type,nullptr,0,&size);if(!size)return {};
    std::vector<BYTE> b(size+4);if(!SetupDiGetDeviceRegistryPropertyW(h,&d,key,&type,b.data(),size,nullptr))return {};return Text(reinterpret_cast<wchar_t*>(b.data()));}
Text nodeText(DEVINST d,ULONG p){wchar_t b[512]{};ULONG n=sizeof(b)-sizeof(wchar_t);return CM_Get_DevNode_Registry_PropertyW(d,p,nullptr,b,&n,0)==CR_SUCCESS?Text(b):Text{};}
Text nodeLabel(DEVINST d){Text s=nodeText(d,CM_DRP_FRIENDLYNAME);if(s.empty())s=nodeText(d,CM_DRP_DEVICEDESC);if(s.empty()){wchar_t id[MAX_DEVICE_ID_LEN]{};CM_Get_Device_IDW(d,id,MAX_DEVICE_ID_LEN,0);s=id;}return s;}
GUID nodeClass(DEVINST d){GUID g{};Text s=nodeText(d,CM_DRP_CLASSGUID);if(!s.empty())CLSIDFromString(s.c_str(),&g);return g;}
Text driverValue(const Text& driverKey,const wchar_t* name){if(driverKey.empty())return {};wchar_t b[512]{};DWORD n=sizeof(b)-2;
    return RegGetValueW(HKEY_LOCAL_MACHINE,(L"SYSTEM\\CurrentControlSet\\Control\\Class\\"+driverKey).c_str(),name,RRF_RT_REG_SZ,nullptr,b,&n)==ERROR_SUCCESS?Text(b):Text{};}
struct Dev{Text instance,label,cls,classDesc,driverKey;GUID classGuid{};DEVINST node=0;bool present=false,disabled=false,problem=false;};
std::vector<Dev> devices(bool showHidden){
    std::vector<Dev> out;DevSet set;set.h=SetupDiGetClassDevsW(nullptr,nullptr,nullptr,DIGCF_ALLCLASSES|(showHidden?0:DIGCF_PRESENT));if(set.h==INVALID_HANDLE_VALUE)return out;
    for(DWORD i=0;i<8192;++i){SP_DEVINFO_DATA d{sizeof(d)};if(!SetupDiEnumDeviceInfo(set.h,i,&d))break;Dev v;wchar_t id[MAX_DEVICE_ID_LEN]{};
        if(CM_Get_Device_IDW(d.DevInst,id,MAX_DEVICE_ID_LEN,0)!=CR_SUCCESS)continue;v.instance=id;v.node=d.DevInst;v.classGuid=d.ClassGuid;
        v.label=prop(set.h,d,SPDRP_FRIENDLYNAME);if(v.label.empty())v.label=prop(set.h,d,SPDRP_DEVICEDESC);if(v.label.empty())v.label=id;
        v.cls=prop(set.h,d,SPDRP_CLASS);v.driverKey=prop(set.h,d,SPDRP_DRIVER);wchar_t desc[256]{};
        if(SetupDiGetClassDescriptionW(&d.ClassGuid,desc,256,nullptr)&&*desc)v.classDesc=desc;else v.classDesc=v.cls.empty()?L"Other devices":v.cls;
        ULONG st=0,pr=0;v.present=CM_Get_DevNode_Status(&st,&pr,d.DevInst,0)==CR_SUCCESS;v.disabled=pr==CM_PROB_DISABLED;v.problem=v.present&&pr&&!v.disabled;
        if(v.present&&(st&DN_NO_SHOW_IN_DM)&&!showHidden)continue;
        if(v.cls.empty()&&!v.present)continue;
        out.push_back(std::move(v));}
    std::sort(out.begin(),out.end(),[](auto& a,auto& b){return _wcsicmp(a.label.c_str(),b.label.c_str())<0;});return out;}
bool less(const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;}
Text computerName(){wchar_t c[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(c,&n);return c;}
const GUID computerClass={0x4d36e966,0xe325,0x11ce,{0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};
int add(std::vector<Item>& v,Text label,int parent,int kind,const Dev* d=nullptr,GUID g={}){Item i;i.label=std::move(label);i.parent=parent;i.kind=kind;i.classGuid=g;
    if(d){i.instance=d->instance;i.classGuid=d->classGuid;i.hidden=!d->present;i.disabled=d->disabled;i.problem=d->problem;}v.push_back(std::move(i));return int(v.size()-1);}
struct Range{int kind;ULONGLONG start,end;Text device;const Dev* dev;};
std::vector<Range> ranges(const std::vector<Dev>& devs){
    std::vector<Range> out;
    for(auto& d:devs){if(!d.present)continue;LOG_CONF conf=0;if(CM_Get_First_Log_Conf(&conf,d.node,ALLOC_LOG_CONF)!=CR_SUCCESS)continue;
        RES_DES prev=RES_DES(conf),rd=0;RESOURCEID type=0;bool first=true;
        while(CM_Get_Next_Res_Des(&rd,prev,ResType_All,&type,0)==CR_SUCCESS){ULONG size=0;
            if(CM_Get_Res_Des_Data_Size(&size,rd,0)==CR_SUCCESS&&size){std::vector<BYTE> b(size);if(CM_Get_Res_Des_Data(rd,b.data(),size,0)==CR_SUCCESS){
                if(type==ResType_DMA)out.push_back({0,reinterpret_cast<DMA_DES*>(b.data())->DD_Alloc_Chan,reinterpret_cast<DMA_DES*>(b.data())->DD_Alloc_Chan,d.label,&d});
                else if(type==ResType_IO)out.push_back({1,reinterpret_cast<IO_DES*>(b.data())->IOD_Alloc_Base,reinterpret_cast<IO_DES*>(b.data())->IOD_Alloc_End,d.label,&d});
                else if(type==ResType_IRQ)out.push_back({2,reinterpret_cast<IRQ_DES*>(b.data())->IRQD_Alloc_Num,reinterpret_cast<IRQ_DES*>(b.data())->IRQD_Alloc_Num,d.label,&d});
                else if(type==ResType_Mem)out.push_back({3,reinterpret_cast<MEM_DES*>(b.data())->MD_Alloc_Base,reinterpret_cast<MEM_DES*>(b.data())->MD_Alloc_End,d.label,&d});}}
            if(!first)CM_Free_Res_Des_Handle(prev);first=false;prev=rd;}
        if(!first)CM_Free_Res_Des_Handle(prev);CM_Free_Log_Conf_Handle(conf);}
    std::sort(out.begin(),out.end(),[](auto& a,auto& b){return a.kind!=b.kind?a.kind<b.kind:a.start!=b.start?a.start<b.start:a.end>b.end;});return out;}
Text rangeLabel(const Range& r){wchar_t b[96];
    if(r.kind==0)swprintf(b,96,L"[%02llu] ",r.start);else if(r.kind==2)swprintf(b,96,L"(ISA) 0x%08llX (%02llu) ",r.start,r.start);
    else if(r.kind==1)swprintf(b,96,L"[%08llX - %08llX] ",r.start,r.end);else swprintf(b,96,L"[%08llX - %08llX] ",r.start,r.end);return b+r.device;}
Text infName(const Dev& d){Text inf=driverValue(d.driverKey,L"InfPath");return inf.empty()?Text(L"(no driver)"):inf;}
}
std::vector<Item> build(View view,bool showHidden){
    std::vector<Item> v;auto devs=devices(showHidden);int root=add(v,computerName(),-1,0,nullptr,computerClass);
    switch(view){
    case View::ByType:case View::DriversByType:{
        std::map<Text,std::vector<const Dev*>,decltype(&less)> groups(&less);for(auto& d:devs)groups[d.classDesc].push_back(&d);
        for(auto& [desc,list]:groups){int g=add(v,desc,root,1,nullptr,list.front()->classGuid);
            if(view==View::ByType){for(auto d:list)add(v,d->label,g,2,d);continue;}
            std::map<Text,std::vector<const Dev*>,decltype(&less)> infs(&less);for(auto d:list)infs[infName(*d)].push_back(d);
            for(auto& [inf,ds]:infs){int n=add(v,inf,g,3);v[size_t(n)].classGuid=ds.front()->classGuid;for(auto d:ds)add(v,d->label,n,2,d);}}
        break;}
    case View::ByConnection:{
        DEVINST top=0;if(CM_Locate_DevNodeW(&top,nullptr,CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS)break;
        {wchar_t id[MAX_DEVICE_ID_LEN]{};if(CM_Get_Device_IDW(top,id,MAX_DEVICE_ID_LEN,0)==CR_SUCCESS)v[size_t(root)].instance=id;} // the computer item is the root devnode
        std::map<DEVINST,const Dev*> byNode;for(auto& d:devs)byNode[d.node]=&d;
        std::vector<std::pair<DEVINST,int>> work{{top,root}};
        while(!work.empty()&&v.size()<8192){auto [n,parent]=work.back();work.pop_back();DEVINST c=0;std::vector<std::pair<DEVINST,int>> kids;
            for(bool ok=CM_Get_Child(&c,n,0)==CR_SUCCESS;ok;ok=CM_Get_Sibling(&c,c,0)==CR_SUCCESS){auto it=byNode.find(c);
                ULONG st=0,pr=0;if(it==byNode.end()&&!showHidden&&CM_Get_DevNode_Status(&st,&pr,c,0)==CR_SUCCESS&&(st&DN_NO_SHOW_IN_DM)){kids.push_back({c,parent});continue;} // hidden: its children hang from the nearest shown node
                int k=it!=byNode.end()?add(v,it->second->label,parent,2,it->second):add(v,nodeLabel(c),parent,2,nullptr,nodeClass(c));
                if(it==byNode.end()){wchar_t id[MAX_DEVICE_ID_LEN]{};CM_Get_Device_IDW(c,id,MAX_DEVICE_ID_LEN,0);v[size_t(k)].instance=id;}
                kids.push_back({c,k});}
            work.insert(work.end(),kids.rbegin(),kids.rend());}
        break;}
    case View::ByContainer:{ // devices grouped by the physical container that holds them (its first device names it)
        std::map<Text,std::vector<const Dev*>> groups;
        for(auto& d:devs){wchar_t b[64]{};ULONG n=sizeof(b)-sizeof(wchar_t);Text id=CM_Get_DevNode_Registry_PropertyW(d.node,CM_DRP_BASE_CONTAINERID,nullptr,b,&n,0)==CR_SUCCESS?Text(b):Text{};
            groups[id.empty()?computerName():id].push_back(&d);}
        std::vector<std::pair<Text,std::vector<const Dev*>>> sorted(groups.begin(),groups.end());
        for(auto& [id,list]:sorted){int g=add(v,id==computerName()?computerName():list.front()->label,root,1,nullptr,list.front()->classGuid);for(auto d:list)add(v,d->label,g,2,d);}
        break;}
    case View::ByDriver:case View::DriversByDevice:{
        if(view==View::DriversByDevice){for(auto& d:devs){int n=add(v,d.label,root,2,&d);int f=add(v,infName(d),n,3);v[size_t(f)].classGuid=d.classGuid;}break;}
        std::map<Text,std::vector<const Dev*>,decltype(&less)> infs(&less);for(auto& d:devs)infs[infName(d)].push_back(&d);
        for(auto& [inf,list]:infs){int g=add(v,inf,root,3,nullptr,list.front()->classGuid);for(auto d:list)add(v,d->label,g,2,d);}
        break;}
    case View::ResourcesByType:case View::ResourcesByConnection:{
        static const wchar_t* names[]={L"Direct memory access (DMA)",L"Input/output (IO)",L"Interrupt request (IRQ)",L"Memory"};
        auto rs=ranges(devs);
        for(int k=0;k<4;++k){int g=add(v,names[k],root,1);std::vector<std::pair<ULONGLONG,int>> stack; // (end, item) of the enclosing ranges
            for(auto& r:rs){if(r.kind!=k)continue;int parent=g;
                if(view==View::ResourcesByConnection){while(!stack.empty()&&r.start>stack.back().first)stack.pop_back();if(!stack.empty())parent=stack.back().second;}
                int n=add(v,rangeLabel(r),parent,4,r.dev);v[size_t(n)].kind=4;if(view==View::ResourcesByConnection&&k!=0&&k!=2)stack.push_back({r.end,n});}}
        break;}}
    return v;}
// ---- drivers ----
namespace {
struct Selected{DevSet set;SP_DEVINFO_DATA d{sizeof(SP_DEVINFO_DATA)};};
void open(Selected& s,const Text& instance){s.set.h=SetupDiCreateDeviceInfoList(nullptr,nullptr);wincheck(s.set.h!=INVALID_HANDLE_VALUE,L"Open device information set");
    wincheck(SetupDiOpenDeviceInfoW(s.set.h,instance.c_str(),nullptr,0,&s.d)!=FALSE,L"Select device instance");}
bool restartNeeded(Selected& s){SP_DEVINSTALL_PARAMS_W p{sizeof(p)};return SetupDiGetDeviceInstallParamsW(s.set.h,&s.d,&p)&&(p.Flags&(DI_NEEDREBOOT|DI_NEEDRESTART));}
Text infDir(){wchar_t b[MAX_PATH]{};GetWindowsDirectoryW(b,MAX_PATH);return Text(b)+L"\\inf";}
std::vector<Text> folders(const Text& root,bool recurse){std::vector<Text> out{root};if(!recurse)return out;
    for(size_t i=0;i<out.size()&&out.size()<512;++i){WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW((out[i]+L"\\*").c_str(),&f);if(h==INVALID_HANDLE_VALUE)continue;
        do if((f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&wcscmp(f.cFileName,L".")&&wcscmp(f.cFileName,L".."))out.push_back(out[i]+L"\\"+f.cFileName);while(FindNextFileW(h,&f));FindClose(h);}
    return out;}
// Builds the compatible (or class) driver list of the device from INFs in the folders.
void driverList(Selected& s,const std::vector<Text>& dirs,DWORD type){
    bool first=true;for(auto& dir:dirs){SP_DEVINSTALL_PARAMS_W p{sizeof(p)};wincheck(SetupDiGetDeviceInstallParamsW(s.set.h,&s.d,&p)!=FALSE,L"Device install parameters");
        lstrcpynW(p.DriverPath,dir.c_str(),MAX_PATH);p.Flags&=~DI_ENUMSINGLEINF;p.FlagsEx|=DI_FLAGSEX_ALLOWEXCLUDEDDRVS|(first?0:DI_FLAGSEX_APPENDDRIVERLIST);
        SetupDiSetDeviceInstallParamsW(s.set.h,&s.d,&p);SetupDiBuildDriverInfoList(s.set.h,&s.d,type);first=false;}}
DriverChoice choiceOf(Selected& s,SP_DRVINFO_DATA_W& di){
    DriverChoice c;c.description=di.Description;c.manufacturer=di.MfgName;c.provider=di.ProviderName;
    ULARGE_INTEGER v;v.QuadPart=di.DriverVersion;c.version=std::to_wstring(HIWORD(v.HighPart))+L"."+std::to_wstring(LOWORD(v.HighPart))+L"."+std::to_wstring(HIWORD(v.LowPart))+L"."+std::to_wstring(LOWORD(v.LowPart));
    SYSTEMTIME st{};if(FileTimeToSystemTime(&di.DriverDate,&st)){c.date=std::to_wstring(st.wMonth)+L"/"+std::to_wstring(st.wDay)+L"/"+std::to_wstring(st.wYear);}
    DWORD need=0;SetupDiGetDriverInfoDetailW(s.set.h,&s.d,&di,nullptr,0,&need);if(need){std::vector<BYTE> b(need);auto det=reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(b.data());det->cbSize=sizeof(SP_DRVINFO_DETAIL_DATA_W);
        if(SetupDiGetDriverInfoDetailW(s.set.h,&s.d,&di,det,need,nullptr)){c.inf=det->InfFileName;c.section=det->SectionName;}}
    return c;}
const wchar_t* rollbackKey=L"SOFTWARE\\Orosi\\DeviceManager\\PreviousDrivers";
Text keyName(Text instance){for(auto& c:instance)if(c==L'\\')c=L'#';return instance;}
// The driver now installed, remembered before a new one replaces it (Roll Back Driver reinstalls it).
void remember(Selected& s,const Text& instance){
    Text drv=prop(s.set.h,s.d,SPDRP_DRIVER);Text inf=driverValue(drv,L"InfPath"),section=driverValue(drv,L"InfSection"),version=driverValue(drv,L"DriverVersion");if(inf.empty())return;
    HKEY k{};if(RegCreateKeyExW(HKEY_LOCAL_MACHINE,(Text(rollbackKey)+L"\\"+keyName(instance)).c_str(),0,nullptr,0,KEY_WRITE,nullptr,&k,nullptr)!=ERROR_SUCCESS)return;
    for(auto [n,val]:{std::pair{L"InfPath",&inf},std::pair{L"InfSection",&section},std::pair{L"DriverVersion",&version}})RegSetValueExW(k,n,0,REG_SZ,reinterpret_cast<const BYTE*>(val->c_str()),DWORD((val->size()+1)*sizeof(wchar_t)));
    RegCloseKey(k);}
void install(Selected& s,bool* restart){
    wincheck(SetupDiCallClassInstaller(DIF_INSTALLDEVICE,s.set.h,&s.d)!=FALSE,L"Install driver");if(restart)*restart=restartNeeded(s);}
}
std::vector<DriverChoice> availableDrivers(const Text& instance,const Text& folder,bool recurse,bool compatibleOnly){
    Selected s;open(s,instance);DWORD type=compatibleOnly?SPDIT_COMPATDRIVER:SPDIT_CLASSDRIVER;driverList(s,folders(folder.empty()?infDir():folder,recurse),type);
    std::vector<DriverChoice> out;for(DWORD i=0;i<4096;++i){SP_DRVINFO_DATA_W di{sizeof(di)};if(!SetupDiEnumDriverInfoW(s.set.h,&s.d,type,i,&di))break;out.push_back(choiceOf(s,di));}
    return out;}
Update updateDriver(const Text& instance,const Text& folder,bool recurse,const DriverChoice* choice,bool* restart){
    Selected s;open(s,instance);
    auto dirs=folders(folder.empty()?infDir():folder,recurse);driverList(s,dirs,SPDIT_COMPATDRIVER);if(choice)driverList(s,dirs,SPDIT_CLASSDRIVER);
    SP_DRVINFO_DATA_W picked{sizeof(picked)};bool found=false;
    if(choice){for(DWORD t:{DWORD(SPDIT_COMPATDRIVER),DWORD(SPDIT_CLASSDRIVER)})for(DWORD i=0;!found&&i<4096;++i){SP_DRVINFO_DATA_W di{sizeof(di)};if(!SetupDiEnumDriverInfoW(s.set.h,&s.d,t,i,&di))break;
            auto c=choiceOf(s,di);if(!_wcsicmp(c.inf.c_str(),choice->inf.c_str())&&!_wcsicmp(c.section.c_str(),choice->section.c_str())&&c.description==choice->description){picked=di;found=true;}}
        if(!found)return Update::NoneFound;wincheck(SetupDiSetSelectedDriverW(s.set.h,&s.d,&picked)!=FALSE,L"Select driver");}
    else{SP_DRVINFO_DATA_W any{sizeof(any)};if(!SetupDiEnumDriverInfoW(s.set.h,&s.d,SPDIT_COMPATDRIVER,0,&any))return Update::NoneFound;
        wincheck(SetupDiCallClassInstaller(DIF_SELECTBESTCOMPATDRV,s.set.h,&s.d)!=FALSE,L"Select the best driver");
        wincheck(SetupDiGetSelectedDriverW(s.set.h,&s.d,&picked)!=FALSE,L"Selected driver");
        auto best=choiceOf(s,picked);Text drv=prop(s.set.h,s.d,SPDRP_DRIVER);
        // the installed driver is from the same INF section at the same version: nothing newer
        Text curInf=driverValue(drv,L"InfPath"),curSection=driverValue(drv,L"InfSection"),curVersion=driverValue(drv,L"DriverVersion");
        Text bestInf=best.inf.substr(best.inf.find_last_of(L"\\/")+1);
        if(!curInf.empty()&&!_wcsicmp(curSection.c_str(),best.section.c_str())&&curVersion==best.version&&(!_wcsicmp(curInf.c_str(),bestInf.c_str())||folder.empty()))return Update::AlreadyBest;}
    remember(s,instance);install(s,restart);return Update::Installed;}
bool canRollBack(const Text& instance){HKEY k{};if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,(Text(rollbackKey)+L"\\"+keyName(instance)).c_str(),0,KEY_READ,&k)!=ERROR_SUCCESS)return false;RegCloseKey(k);return true;}
void rollBack(const Text& instance,bool* restart){
    Text key=Text(rollbackKey)+L"\\"+keyName(instance);wchar_t inf[MAX_PATH]{},section[256]{};DWORD n=sizeof(inf),m=sizeof(section);
    if(RegGetValueW(HKEY_LOCAL_MACHINE,key.c_str(),L"InfPath",RRF_RT_REG_SZ,nullptr,inf,&n)!=ERROR_SUCCESS)throw Failure{L"No previous driver recorded for this device",ERROR_NOT_FOUND,false};
    RegGetValueW(HKEY_LOCAL_MACHINE,key.c_str(),L"InfSection",RRF_RT_REG_SZ,nullptr,section,&m);
    Selected s;open(s,instance);SP_DEVINSTALL_PARAMS_W p{sizeof(p)};SetupDiGetDeviceInstallParamsW(s.set.h,&s.d,&p);
    Text path=wcschr(inf,L'\\')?Text(inf):infDir()+L"\\"+inf;lstrcpynW(p.DriverPath,path.c_str(),MAX_PATH);p.Flags|=DI_ENUMSINGLEINF;p.FlagsEx|=DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    SetupDiSetDeviceInstallParamsW(s.set.h,&s.d,&p);
    // the compatible list first: its entries carry the matching device ID the install records
    for(DWORD type:{DWORD(SPDIT_COMPATDRIVER),DWORD(SPDIT_CLASSDRIVER)}){SetupDiBuildDriverInfoList(s.set.h,&s.d,type);
        for(DWORD i=0;i<4096;++i){SP_DRVINFO_DATA_W di{sizeof(di)};if(!SetupDiEnumDriverInfoW(s.set.h,&s.d,type,i,&di))break;auto c=choiceOf(s,di);
            if(!*section||!_wcsicmp(c.section.c_str(),section)){wincheck(SetupDiSetSelectedDriverW(s.set.h,&s.d,&di)!=FALSE,L"Select previous driver");install(s,restart);
                RegDeleteKeyW(HKEY_LOCAL_MACHINE,key.c_str());return;}}}
    throw Failure{L"The previous driver package is no longer available",ERROR_FILE_NOT_FOUND,false};}
std::vector<Text> addDrivers(const Text& folder,bool recurse){
    std::vector<Text> staged;
    for(auto& dir:folders(folder,recurse)){WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW((dir+L"\\*.inf").c_str(),&f);if(h==INVALID_HANDLE_VALUE)continue;
        do{wchar_t dest[MAX_PATH]{};PWSTR part=nullptr;
            if(SetupCopyOEMInfW((dir+L"\\"+f.cFileName).c_str(),nullptr,SPOST_PATH,0,dest,MAX_PATH,nullptr,&part)||GetLastError()==ERROR_FILE_EXISTS)staged.push_back(part?part:dest);}
        while(FindNextFileW(h,&f));FindClose(h);}
    return staged;}
void uninstall(const Text& instance,bool removeDriver,bool* restart){
    Selected s;open(s,instance);Text inf=driverValue(prop(s.set.h,s.d,SPDRP_DRIVER),L"InfPath");
    SP_REMOVEDEVICE_PARAMS rm{};rm.ClassInstallHeader.cbSize=sizeof(SP_CLASSINSTALL_HEADER);rm.ClassInstallHeader.InstallFunction=DIF_REMOVE;rm.Scope=DI_REMOVEDEVICE_GLOBAL;
    wincheck(SetupDiSetClassInstallParamsW(s.set.h,&s.d,&rm.ClassInstallHeader,sizeof(rm))!=FALSE,L"Set device removal parameters");
    wincheck(SetupDiCallClassInstaller(DIF_REMOVE,s.set.h,&s.d)!=FALSE,L"Uninstall device");if(restart)*restart=restartNeeded(s);
    // "Attempt to remove the driver for this device": only third-party packages (oemNN.inf) leave the driver store
    if(removeDriver&&!_wcsnicmp(inf.c_str(),L"oem",3))wincheck(SetupUninstallOEMInfW(inf.c_str(),SUOI_FORCEDELETE,nullptr)!=FALSE,L"Remove driver package");}
std::vector<DriverFile> driverFiles(const Text& instance){
    Selected s;open(s,instance);std::vector<Text> services;Text svc=prop(s.set.h,s.d,SPDRP_SERVICE);if(!svc.empty())services.push_back(svc);
    for(DWORD key:{DWORD(SPDRP_UPPERFILTERS),DWORD(SPDRP_LOWERFILTERS)}){DWORD type=0,size=0;SetupDiGetDeviceRegistryPropertyW(s.set.h,&s.d,key,&type,nullptr,0,&size);if(!size)continue;
        std::vector<BYTE> b(size+4);if(SetupDiGetDeviceRegistryPropertyW(s.set.h,&s.d,key,&type,b.data(),size,nullptr))for(auto p=reinterpret_cast<wchar_t*>(b.data());*p;p+=wcslen(p)+1)services.push_back(p);}
    wchar_t win[MAX_PATH]{};GetWindowsDirectoryW(win,MAX_PATH);std::vector<DriverFile> out;std::set<Text> seen;
    for(auto& name:services){wchar_t img[MAX_PATH]{};DWORD n=sizeof(img);
        Text path=RegGetValueW(HKEY_LOCAL_MACHINE,(L"SYSTEM\\CurrentControlSet\\Services\\"+name).c_str(),L"ImagePath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,nullptr,img,&n)==ERROR_SUCCESS?Text(img):Text(L"System32\\drivers\\")+name+L".sys";
        if(!_wcsnicmp(path.c_str(),L"\\SystemRoot\\",12))path=Text(win)+path.substr(11);else if(!_wcsnicmp(path.c_str(),L"System32\\",9))path=Text(win)+L"\\"+path;
        wchar_t full[MAX_PATH]{};ExpandEnvironmentStringsW(path.c_str(),full,MAX_PATH);path=full;Text low=path;CharLowerBuffW(low.data(),DWORD(low.size()));if(!seen.insert(low).second)continue;
        DriverFile f;f.path=path;f.signer=L"Not digitally signed";DWORD h=0,size=GetFileVersionInfoSizeW(path.c_str(),&h);
        if(size){std::vector<BYTE> b(size);if(GetFileVersionInfoW(path.c_str(),0,size,b.data())){struct Tr{WORD l,c;}*tr=nullptr;UINT len=0;
            if(VerQueryValueW(b.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&tr),&len)&&tr&&len>=sizeof(Tr)){wchar_t base[64];swprintf(base,64,L"\\StringFileInfo\\%04x%04x\\",tr->l,tr->c);
                auto str=[&](const wchar_t* k){wchar_t* v=nullptr;UINT l=0;Text q=Text(base)+k;return VerQueryValueW(b.data(),q.c_str(),reinterpret_cast<void**>(&v),&l)&&v&&l?Text(v):Text{};};
                f.provider=str(L"CompanyName");f.version=str(L"FileVersion");f.copyright=str(L"LegalCopyright");}}}
        if(f.provider.empty())f.provider=L"Not available";if(f.version.empty())f.version=L"Not available";if(f.copyright.empty())f.copyright=L"Not available";
        out.push_back(std::move(f));}
    return out;}
Text driverSigner(const Text& instance){auto files=driverFiles(instance);return files.empty()?Text(L"Not available"):files.front().signer;}
}
