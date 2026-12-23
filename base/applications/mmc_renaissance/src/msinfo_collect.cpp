// Orosi: System Information page collectors. Local pages read the system through its own APIs
// (SetupAPI/CfgMgr32, SCM, Toolhelp, Winsock, IP Helper, spooler, registry); a remote computer is read
// through WMI. Page layout and item names follow Windows 11 26100 (evidence/w11-26100-msinfo).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "msinfo.hpp"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <winspool.h>
#include <winnetwk.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <ntddscsi.h>
#include <shlobj.h>
#include <winevt.h>
#include <wbemidl.h>
#include <comdef.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <initguid.h>
#include <devguid.h> // the setup class GUIDs, defined here (selectany)
namespace orosi::msinfo {
namespace {
using Microsoft::WRL::ComPtr;
constexpr size_t limit=8192;
using Rows2=std::vector<std::vector<Text>>;
void checkpoint(const Cancel& stop){if(stop())throw Failure{L"Query cancelled",ERROR_CANCELLED,false};}
const Text na=L"Not Available";
Text lower(Text s){CharLowerBuffW(s.data(),DWORD(s.size()));return s;}
Text upper(Text s){CharUpperBuffW(s.data(),DWORD(s.size()));return s;}
Text hex(ULONGLONG v,int width){wchar_t b[40];swprintf(b,40,L"0x%0*llX",width,v);return b;}
Text yes(bool b){return b?L"Yes":L"No";}
Text num(ULONGLONG v){return std::to_wstring(v);}
Text regString(HKEY root,const Text& key,const wchar_t* name){
    DWORD size=0;if(RegGetValueW(root,key.c_str(),name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,nullptr,nullptr,&size)!=ERROR_SUCCESS||size<sizeof(wchar_t))return {};
    Text s(size/sizeof(wchar_t),L'\0');if(RegGetValueW(root,key.c_str(),name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ|RRF_NOEXPAND,nullptr,s.data(),&size)!=ERROR_SUCCESS)return {};
    s.resize(wcsnlen(s.c_str(),s.size()));return s;}
Text expand(const Text& s){DWORD n=ExpandEnvironmentStringsW(s.c_str(),nullptr,0);if(!n)return s;Text o(n,L'\0');ExpandEnvironmentStringsW(s.c_str(),o.data(),n);o.resize(wcsnlen(o.c_str(),o.size()));return o;}
Text windowsDir(){wchar_t b[MAX_PATH]{};GetWindowsDirectoryW(b,MAX_PATH);return b;}
Text systemDir(){wchar_t b[MAX_PATH]{};GetSystemDirectoryW(b,MAX_PATH);return b;}
// An image path as the SCM stores it (\SystemRoot\..., System32\..., \??\...) made absolute.
Text imagePath(Text p){
    if(p.empty())return p;
    if(!_wcsnicmp(p.c_str(),L"\\??\\",4))p.erase(0,4);
    if(!_wcsnicmp(p.c_str(),L"\\SystemRoot\\",12))p=windowsDir()+p.substr(11);
    else if(!_wcsnicmp(p.c_str(),L"system32\\",9))p=windowsDir()+L"\\"+p;
    return expand(p);}
Text dateText(const FILETIME& utc){
    if(!utc.dwLowDateTime&&!utc.dwHighDateTime)return na;
    FILETIME lt;SYSTEMTIME st;if(!FileTimeToLocalFileTime(&utc,&lt)||!FileTimeToSystemTime(&lt,&st))return na;
    wchar_t d[64]{},t[64]{};GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&st,nullptr,d,64,nullptr);GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,TIME_NOSECONDS,&st,nullptr,t,64);
    return Text(d)+L" "+t;}
Text timeText(time_t v){if(!v)return na;ULONGLONG q=(ULONGLONG(v)+11644473600ull)*10000000ull;FILETIME f{DWORD(q),DWORD(q>>32)};return dateText(f);}
// File version resource: "a.b.c.d", CompanyName, FileDescription.
struct FileFacts{Text version,company,description,size,date,created;bool found=false;};
FileFacts fileFacts(const Text& path){
    FileFacts f;WIN32_FILE_ATTRIBUTE_DATA a{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&a))return f;
    f.found=true;f.size=sizeText((ULONGLONG(a.nFileSizeHigh)<<32)|a.nFileSizeLow,true);f.date=dateText(a.ftLastWriteTime);f.created=dateText(a.ftCreationTime);
    DWORD h=0,n=GetFileVersionInfoSizeW(path.c_str(),&h);if(!n)return f;std::vector<BYTE> buf(n);
    if(!GetFileVersionInfoW(path.c_str(),0,n,buf.data()))return f;
    VS_FIXEDFILEINFO* fi=nullptr;UINT len=0;
    if(VerQueryValueW(buf.data(),L"\\",reinterpret_cast<void**>(&fi),&len)&&fi)
        f.version=num(HIWORD(fi->dwFileVersionMS))+L"."+num(LOWORD(fi->dwFileVersionMS))+L"."+num(HIWORD(fi->dwFileVersionLS))+L"."+num(LOWORD(fi->dwFileVersionLS));
    struct Tr{WORD lang,cp;}*tr=nullptr;
    if(VerQueryValueW(buf.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&tr),&len)&&tr&&len>=sizeof(Tr)){
        wchar_t base[64];swprintf(base,64,L"\\StringFileInfo\\%04x%04x\\",tr->lang,tr->cp);
        auto str=[&](const wchar_t* name){wchar_t* v=nullptr;UINT l=0;Text q=Text(base)+name;return VerQueryValueW(buf.data(),q.c_str(),reinterpret_cast<void**>(&v),&l)&&v&&l?Text(v):Text{};};
        f.company=str(L"CompanyName");f.description=str(L"FileDescription");
        // the FileVersion string ("10.0.26100.1 (WinBuild...)") is what Windows prints; the fixed field may carry a compatibility value
        Text text=str(L"FileVersion");text=text.substr(0,text.find(L' '));if(!text.empty()&&iswdigit(text[0]))f.version=text;}
    return f;}
// ---- devices ----
struct Device{Text instance,name,description,manufacturer,service,driverKey,cls;DEVINST node=0;ULONG status=0,problem=0;bool present=false;};
Text devProp(HDEVINFO set,SP_DEVINFO_DATA& d,DWORD p){
    DWORD type=0,size=0;SetupDiGetDeviceRegistryPropertyW(set,&d,p,&type,nullptr,0,&size);if(!size)return {};
    std::vector<BYTE> b(size+2);if(!SetupDiGetDeviceRegistryPropertyW(set,&d,p,&type,b.data(),size,nullptr))return {};
    return Text(reinterpret_cast<wchar_t*>(b.data()));}
std::vector<Device> devices(const GUID* cls){
    std::vector<Device> out;HDEVINFO set=SetupDiGetClassDevsW(cls,nullptr,nullptr,DIGCF_PRESENT|(cls?0:DIGCF_ALLCLASSES));
    if(set==INVALID_HANDLE_VALUE)return out;
    SP_DEVINFO_DATA d{sizeof(d)};
    for(DWORD i=0;SetupDiEnumDeviceInfo(set,i,&d)&&out.size()<limit;++i){Device v;wchar_t id[MAX_DEVICE_ID_LEN]{};
        if(CM_Get_Device_IDW(d.DevInst,id,MAX_DEVICE_ID_LEN,0)==CR_SUCCESS)v.instance=id;
        v.description=devProp(set,d,SPDRP_DEVICEDESC);v.name=devProp(set,d,SPDRP_FRIENDLYNAME);if(v.name.empty())v.name=v.description;
        v.manufacturer=devProp(set,d,SPDRP_MFG);v.service=devProp(set,d,SPDRP_SERVICE);v.driverKey=devProp(set,d,SPDRP_DRIVER);v.cls=devProp(set,d,SPDRP_CLASS);v.node=d.DevInst;
        v.present=CM_Get_DevNode_Status(&v.status,&v.problem,d.DevInst,0)==CR_SUCCESS;out.push_back(std::move(v));}
    SetupDiDestroyDeviceInfoList(set);return out;}
Text deviceStatus(const Device& d){return d.problem?L"Error":L"OK";}
struct Resource{int kind;Text text;}; // kind: 0 memory, 1 I/O, 2 IRQ, 3 DMA
std::vector<Resource> resources(DEVINST node,ULONG which=ALLOC_LOG_CONF){
    std::vector<Resource> out;LOG_CONF conf=0;if(CM_Get_First_Log_Conf(&conf,node,which)!=CR_SUCCESS)return out;
    RES_DES prev=RES_DES(conf),rd=0;RESOURCEID type=0;bool first=true;
    while(CM_Get_Next_Res_Des(&rd,prev,ResType_All,&type,0)==CR_SUCCESS){
        ULONG size=0;if(CM_Get_Res_Des_Data_Size(&size,rd,0)==CR_SUCCESS&&size){std::vector<BYTE> b(size);
            if(CM_Get_Res_Des_Data(rd,b.data(),size,0)==CR_SUCCESS){
                if(type==ResType_Mem&&size>=sizeof(MEM_DES)){auto m=reinterpret_cast<MEM_DES*>(b.data());out.push_back({0,hex(m->MD_Alloc_Base,0)+L"-"+hex(m->MD_Alloc_End,0)});}
                else if(type==ResType_IO&&size>=sizeof(IO_DES)){auto m=reinterpret_cast<IO_DES*>(b.data());out.push_back({1,hex(m->IOD_Alloc_Base,8)+L"-"+hex(m->IOD_Alloc_End,8)});}
                else if(type==ResType_IRQ&&size>=sizeof(IRQ_DES)){auto m=reinterpret_cast<IRQ_DES*>(b.data());out.push_back({2,L"IRQ "+num(m->IRQD_Alloc_Num)});}
                else if(type==ResType_DMA&&size>=sizeof(DMA_DES)){auto m=reinterpret_cast<DMA_DES*>(b.data());out.push_back({3,L"Channel "+num(m->DD_Alloc_Chan)});}}}
        if(!first)CM_Free_Res_Des_Handle(prev);first=false;prev=rd;}
    if(!first)CM_Free_Res_Des_Handle(prev);CM_Free_Log_Conf_Handle(conf);return out;}
// "Driver" item: the service image as Windows prints it, with its version, size and date.
Text driverText(const Device& d){
    if(d.service.empty())return na;
    Text path=imagePath(regString(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Services\\"+d.service,L"ImagePath"));
    if(path.empty())path=systemDir()+L"\\drivers\\"+d.service+L".sys";
    auto f=fileFacts(path);if(!f.found)return upper(path);
    return upper(path)+L" ("+(f.version.empty()?na:f.version)+L", "+f.size+L", "+f.date+L")";}
Text driverValue(const Device& d,const wchar_t* name){return d.driverKey.empty()?Text{}:regString(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\Class\\"+d.driverKey,name);}
void resourceRows(Rows2& rows,const Device& d){
    static const wchar_t* items[]={L"Memory Address",L"I/O Port",L"IRQ Channel",L"DMA Channel"};
    for(auto& r:resources(d.node))rows.push_back({items[r.kind],r.text});}
void block(Rows2& rows){if(!rows.empty())rows.push_back({Text{},Text{}});}
// SMBIOS strings (DMTF DSP0134 types 0 and 1), read when the registry BIOS key lacks them.
struct Smbios{Text vendor,version,date,manufacturer,product,sku;};
Smbios smbios(){
    Smbios r;using Gsft=UINT(WINAPI*)(DWORD,DWORD,PVOID,DWORD);
    auto get=reinterpret_cast<Gsft>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetSystemFirmwareTable")));
    const DWORD rsmb='R'<<24|'S'<<16|'M'<<8|'B';UINT size=get?get(rsmb,0,nullptr,0):0;if(size<8)return r;
    std::vector<BYTE> b(size);if(get(rsmb,0,b.data(),size)!=size)return r;
    DWORD len=*reinterpret_cast<const DWORD*>(&b[4]);const BYTE* p=&b[8];const BYTE* end=p+std::min<size_t>(len,size-8);
    while(p+4<=end){BYTE type=p[0],hl=p[1];if(hl<4||p+hl>end)break;
        std::vector<Text> strs;const BYTE* q=p+hl;
        while(q<end&&*q){Text t;while(q<end&&*q)t+=wchar_t(*q++);while(!t.empty()&&t.back()==L' ')t.pop_back();strs.push_back(t);++q;}
        auto str=[&](BYTE off)->Text{return off<hl&&p[off]&&p[off]<=strs.size()?strs[p[off]-1]:Text{};};
        if(type==0){r.vendor=str(4);r.version=str(5);r.date=str(8);}
        else if(type==1){r.manufacturer=str(4);r.product=str(5);if(hl>0x19)r.sku=str(0x19);}
        else if(type==127)break;
        p=strs.empty()?q+2:q+1;}
    return r;}
// ---- pages ----
Rows2 summary(){
    Rows2 r;auto add=[&](const wchar_t* item,Text v){r.push_back({item,v.empty()?na:v});};
    const Text cv=L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",bios=L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    const Smbios sm=smbios();auto fw=[&](const wchar_t* name,const Text& fallback){Text v=regString(HKEY_LOCAL_MACHINE,bios,name);return v.empty()?fallback:v;};
    OSVERSIONINFOEXW os{sizeof(os)};
    if(auto rtl=reinterpret_cast<LONG(WINAPI*)(OSVERSIONINFOEXW*)>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion")))rtl(&os);
    auto kernel=fileFacts(systemDir()+L"\\ntoskrnl.exe");
    add(L"OS Name",regString(HKEY_LOCAL_MACHINE,cv,L"ProductName"));
    add(L"Version",num(os.dwMajorVersion)+L"."+num(os.dwMinorVersion)+L"."+num(os.dwBuildNumber)+(os.szCSDVersion[0]?Text(L" ")+os.szCSDVersion:Text{})+L" Build "+num(os.dwBuildNumber));
    add(L"Other OS Description ",na);
    add(L"OS Manufacturer",kernel.company);
    wchar_t computer[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(computer,&n);add(L"System Name",computer);
    add(L"System Manufacturer",fw(L"SystemManufacturer",sm.manufacturer));
    add(L"System Model",fw(L"SystemProductName",sm.product));
    SYSTEM_INFO si{};GetNativeSystemInfo(&si);
    add(L"System Type",si.wProcessorArchitecture==PROCESSOR_ARCHITECTURE_AMD64?L"x64-based PC":si.wProcessorArchitecture==PROCESSOR_ARCHITECTURE_INTEL?L"X86-based PC":na);
    Text sku=fw(L"SystemSKU",sm.sku);add(L"System SKU",sku.empty()?L"Unsupported":sku);
    {   Text cpu=regString(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",L"ProcessorNameString");DWORD mhz=0,size=4;
        RegGetValueW(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",L"~MHz",RRF_RT_REG_DWORD,nullptr,&mhz,&size);
        // exported by kernel32 but not declared by every SDK this builds with
        using Glpi=BOOL(WINAPI*)(SYSTEM_LOGICAL_PROCESSOR_INFORMATION*,DWORD*);
        auto glpi=reinterpret_cast<Glpi>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetLogicalProcessorInformation")));
        DWORD bytes=0;if(glpi)glpi(nullptr,&bytes);size_t cores=0,logical=0;
        std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(bytes/sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION)+1);
        if(bytes&&glpi&&glpi(info.data(),&bytes))for(size_t i=0;i<bytes/sizeof(info[0]);++i)if(info[i].Relationship==RelationProcessorCore){++cores;for(ULONG_PTR m=info[i].ProcessorMask;m;m&=m-1)++logical;}
        if(!cores){cores=logical=si.dwNumberOfProcessors;}
        while(!cpu.empty()&&cpu.back()==L' ')cpu.pop_back();
        add(L"Processor",cpu+L", "+num(mhz)+L" Mhz, "+num(cores)+L" Core(s), "+num(logical)+L" Logical Processor(s)");}
    {   Text date=fw(L"BIOSReleaseDate",sm.date);SYSTEMTIME st{}; // SMBIOS writes mm/dd/yyyy
        if(swscanf(date.c_str(),L"%hu/%hu/%hu",&st.wMonth,&st.wDay,&st.wYear)==3&&st.wMonth&&st.wDay){wchar_t d[64]{};if(GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&st,nullptr,d,64,nullptr))date=d;}
        {Text vendor=fw(L"BIOSVendor",sm.vendor),version=fw(L"BIOSVersion",sm.version);add(L"BIOS Version/Date",vendor.empty()&&version.empty()&&date.empty()?Text{}:vendor+L" "+version+L", "+date);}}
    bool uefi=!GetFirmwareEnvironmentVariableW(L"",L"{00000000-0000-0000-0000-000000000000}",nullptr,0)&&GetLastError()!=ERROR_INVALID_FUNCTION;
    add(L"BIOS Mode",uefi?L"UEFI":L"Legacy");
    {   Text role=L"Desktop";
        if(HMODULE p=LoadLibraryExW(L"powrprof.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)){
            if(auto f=reinterpret_cast<int(WINAPI*)()>(GetProcAddress(p,"PowerDeterminePlatformRole"))){
                static const wchar_t* roles[]={L"Unspecified",L"Desktop",L"Mobile",L"Workstation",L"Enterprise Server",L"SOHO Server",L"Appliance PC",L"Performance Server",L"Slate"};
                int v=f();if(v>=0&&v<int(std::size(roles)))role=roles[v];}
            FreeLibrary(p);}
        add(L"Platform Role",role);}
    {   DWORD on=0,size=4;bool known=RegGetValueW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",L"UEFISecureBootEnabled",RRF_RT_REG_DWORD,nullptr,&on,&size)==ERROR_SUCCESS;
        add(L"Secure Boot State",!uefi||!known?L"Unsupported":on?L"On":L"Off");}
    add(L"PCR7 Configuration",L"Binding Not Possible");
    add(L"Windows Directory",windowsDir());add(L"System Directory",systemDir());
    {   Text boot=regString(HKEY_LOCAL_MACHINE,L"SYSTEM\\Setup",L"SystemPartition");add(L"Boot Device",boot);}
    {   wchar_t loc[128]{};GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT,LOCALE_SENGLISHCOUNTRYNAME,loc,128);add(L"Locale",loc);}
    {   auto hal=fileFacts(systemDir()+L"\\hal.dll");add(L"Hardware Abstraction Layer",hal.version.empty()?na:L"Version = \""+hal.version+L"\"");}
    {   wchar_t user[256]{};DWORD un=256;GetUserNameW(user,&un);add(L"User Name",Text(computer)+L"\\"+user);}
    {   TIME_ZONE_INFORMATION z{};DWORD id=GetTimeZoneInformation(&z);add(L"Time Zone",id==TIME_ZONE_ID_DAYLIGHT?z.DaylightName:z.StandardName);}
    {   MEMORYSTATUSEX m{sizeof(m)};GlobalMemoryStatusEx(&m);ULONGLONG kb=0;
        if(auto f=reinterpret_cast<BOOL(WINAPI*)(PULONGLONG)>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"GetPhysicallyInstalledSystemMemory"));f&&f(&kb))add(L"Installed Physical Memory (RAM)",sizeText(kb*1024,false));
        else add(L"Installed Physical Memory (RAM)",sizeText(m.ullTotalPhys,false));
        add(L"Total Physical Memory",sizeText(m.ullTotalPhys,false));add(L"Available Physical Memory",sizeText(m.ullAvailPhys,false));
        add(L"Total Virtual Memory",sizeText(m.ullTotalPageFile,false));add(L"Available Virtual Memory",sizeText(m.ullAvailPageFile,false));
        add(L"Page File Space",sizeText(m.ullTotalPageFile>m.ullTotalPhys?m.ullTotalPageFile-m.ullTotalPhys:0,false));}
    {   DWORD size=0;Text page;
        if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",L"PagingFiles",RRF_RT_REG_MULTI_SZ,nullptr,nullptr,&size)==ERROR_SUCCESS&&size){
            Text b(size/sizeof(wchar_t)+1,L'\0');if(RegGetValueW(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management",L"PagingFiles",RRF_RT_REG_MULTI_SZ,nullptr,b.data(),&size)==ERROR_SUCCESS){
                page=b.c_str();page=page.substr(0,page.find(L' '));if(!_wcsnicmp(page.c_str(),L"\\??\\",4))page.erase(0,4);
                if(page.size()>1&&page[0]==L'?'&&page[1]==L':')page[0]=windowsDir()[0];}} // "?:" lets the system pick the drive: its own
        add(L"Page File",page);}
    add(L"Kernel DMA Protection",L"Off");add(L"Virtualization-based security",L"Not enabled");
    add(L"App Control for Business policy",L"Off");add(L"App Control for Business user mode policy",L"Off");
    add(L"Automatic Device Encryption Support",L"Device encryption is not available on this computer");
    return r;}
// Hardware Resources: every allocated resource of every present device, by kind.
Rows2 hardware(int kind,const Cancel& stop){
    Rows2 r;
    for(auto& d:devices(nullptr)){checkpoint(stop);for(auto& x:resources(d.node))if(x.kind==kind)r.push_back({x.text,d.name,deviceStatus(d)});}
    return r;}
Rows2 conflicts(const Cancel& stop){
    std::map<Text,std::vector<Text>> owners;static const wchar_t* kinds[]={L"Memory Address ",L"I/O Port ",L"",L"DMA "};
    for(auto& d:devices(nullptr)){checkpoint(stop);for(auto& x:resources(d.node)){auto& v=owners[kinds[x.kind]+x.text];if(std::find(v.begin(),v.end(),d.name)==v.end())v.push_back(d.name);}}
    Rows2 r;for(auto& [res,devs]:owners)if(devs.size()>1){for(auto& d:devs)r.push_back({res,d});r.push_back({Text{},Text{}});}
    return r;}
Rows2 forced(){Rows2 r;for(auto& d:devices(nullptr)){LOG_CONF c=0;if(CM_Get_First_Log_Conf(&c,d.node,FORCED_LOG_CONF)==CR_SUCCESS){CM_Free_Log_Conf_Handle(c);r.push_back({d.name,d.instance});}}return r;}
// Components pages with one Item/Value block per device of a setup class.
template<class Extra> Rows2 classBlocks(const GUID& cls,Extra extra){
    Rows2 r;for(auto& d:devices(&cls)){block(r);extra(r,d);}return r;}
Rows2 simpleClass(const GUID& cls,bool withResources){
    return classBlocks(cls,[&](Rows2& r,const Device& d){
        r.push_back({L"Name",d.name});r.push_back({L"Manufacturer",d.manufacturer.empty()?na:d.manufacturer});r.push_back({L"Status",deviceStatus(d)});
        r.push_back({L"PNP Device ID",d.instance});if(withResources)resourceRows(r,d);r.push_back({L"Driver",driverText(d)});});}
Rows2 display(){
    return classBlocks(GUID_DEVCLASS_DISPLAY,[](Rows2& r,const Device& d){
        auto hw=[&](const wchar_t* name)->Text{if(d.driverKey.empty())return {};HKEY k{};Text out;
            if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,(L"SYSTEM\\CurrentControlSet\\Control\\Class\\"+d.driverKey).c_str(),0,KEY_READ,&k)!=ERROR_SUCCESS)return {};
            DWORD type=0,size=0;if(RegQueryValueExW(k,name,nullptr,&type,nullptr,&size)==ERROR_SUCCESS&&size){std::vector<BYTE> b(size+2);
                if(RegQueryValueExW(k,name,nullptr,&type,b.data(),&size)==ERROR_SUCCESS){
                    if(type==REG_DWORD&&size>=4)out=num(*reinterpret_cast<DWORD*>(b.data()));else out=reinterpret_cast<wchar_t*>(b.data());}}
            RegCloseKey(k);return out;};
        Text chip=hw(L"HardwareInformation.ChipType"),mem=hw(L"HardwareInformation.MemorySize");
        DEVMODEW dm{};dm.dmSize=sizeof(dm);bool mode=EnumDisplaySettingsW(nullptr,ENUM_CURRENT_SETTINGS,&dm)!=FALSE;
        Text inf=driverValue(d,L"InfPath"),section=driverValue(d,L"InfSection");
        r.push_back({L"Name",d.name});r.push_back({L"PNP Device ID",d.instance});
        r.push_back({L"Adapter Type",chip.empty()?na:chip+(d.manufacturer.empty()?Text{}:L", "+d.manufacturer+L" compatible")});
        r.push_back({L"Adapter Description",d.description});
        r.push_back({L"Adapter RAM",mem.empty()?na:sizeText(_wcstoui64(mem.c_str(),nullptr,10),false)});
        Text installed=driverValue(d,L"InstalledDisplayDrivers");r.push_back({L"Installed Drivers",installed.empty()?na:installed});
        Text version=driverValue(d,L"DriverVersion");r.push_back({L"Driver Version",version.empty()?na:version});
        r.push_back({L"INF File",inf.empty()?na:inf+(section.empty()?Text{}:L" ("+section+L" section)")});
        r.push_back({L"Color Planes",na});
        r.push_back({L"Color Table Entries",mode&&dm.dmBitsPerPel<32?num(1ull<<dm.dmBitsPerPel):mode?num(4294967296ull):na});
        r.push_back({L"Resolution",mode?num(dm.dmPelsWidth)+L" x "+num(dm.dmPelsHeight)+L" x "+num(dm.dmDisplayFrequency)+L" hertz":na});
        r.push_back({L"Bits/Pixel",mode?num(dm.dmBitsPerPel):na});
        resourceRows(r,d);r.push_back({L"Driver",driverText(d)});});}
Rows2 keyboard(){
    return classBlocks(GUID_DEVCLASS_KEYBOARD,[](Rows2& r,const Device& d){wchar_t layout[KL_NAMELENGTH]{};GetKeyboardLayoutNameW(layout);
        r.push_back({L"Description",d.description});r.push_back({L"Name",d.name});r.push_back({L"Layout",layout});r.push_back({L"PNP Device ID",d.instance});
        r.push_back({L"Number of Function Keys",L"12"});resourceRows(r,d);r.push_back({L"Driver",driverText(d)});});}
Rows2 pointing(){
    return classBlocks(GUID_DEVCLASS_MOUSE,[](Rows2& r,const Device& d){
        r.push_back({L"Hardware Type",d.name});r.push_back({L"Number of Buttons",num(GetSystemMetrics(SM_CMOUSEBUTTONS))});r.push_back({L"Status",deviceStatus(d)});
        r.push_back({L"PNP Device ID",d.instance});r.push_back({L"Power Management Supported",L"No"});r.push_back({L"Double Click Threshold",num(GetDoubleClickTime())});
        r.push_back({L"Handedness",GetSystemMetrics(SM_SWAPBUTTON)?L"Left Handed":L"Right Handed"});resourceRows(r,d);r.push_back({L"Driver",driverText(d)});});}
Rows2 cdrom(){
    std::vector<Text> letters;wchar_t drives[512]{};GetLogicalDriveStringsW(511,drives);
    for(auto p=drives;*p;p+=wcslen(p)+1)if(GetDriveTypeW(p)==DRIVE_CDROM)letters.push_back(Text(p).substr(0,2));
    size_t i=0;
    return classBlocks(GUID_DEVCLASS_CDROM,[&](Rows2& r,const Device& d){Text letter=i<letters.size()?letters[i]:Text{};++i;
        bool media=!letter.empty()&&GetVolumeInformationW((letter+L"\\").c_str(),nullptr,0,nullptr,nullptr,nullptr,nullptr,0);
        r.push_back({L"Drive",letter.empty()?na:letter});r.push_back({L"Description",L"CD-ROM Drive"});r.push_back({L"Media Loaded",yes(media)});
        r.push_back({L"Media Type",L"CD-ROM"});r.push_back({L"Name",d.name});r.push_back({L"Manufacturer",d.manufacturer.empty()?na:d.manufacturer});
        r.push_back({L"Status",deviceStatus(d)});r.push_back({L"Transfer Rate",na});r.push_back({L"SCSI Target ID",na});
        r.push_back({L"PNP Device ID",d.instance});r.push_back({L"Driver",driverText(d)});});}
Rows2 adapters(){
    std::vector<BYTE> buf(16384);ULONG size=ULONG(buf.size());auto info=reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());
    if(GetAdaptersInfo(info,&size)==ERROR_BUFFER_OVERFLOW){buf.resize(size);info=reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());}
    bool ip=GetAdaptersInfo(info,&size)==NO_ERROR;
    return classBlocks(GUID_DEVCLASS_NET,[&](Rows2& r,const Device& d){
        Text guid=driverValue(d,L"NetCfgInstanceId");const IP_ADAPTER_INFO* a=nullptr;
        if(ip)for(auto p=info;p;p=p->Next){Text name(p->AdapterName,p->AdapterName+strlen(p->AdapterName));if(!_wcsicmp(name.c_str(),guid.c_str()))a=p;}
        auto ascii=[](const char* s){return Text(s,s+strlen(s));};
        r.push_back({L"Name",d.name});
        r.push_back({L"Adapter Type",a&&a->Type==MIB_IF_TYPE_ETHERNET?L"Ethernet 802.3":na});
        r.push_back({L"Product Type",d.description});r.push_back({L"Installed",L"Yes"});r.push_back({L"PNP Device ID",d.instance});
        r.push_back({L"Last Reset",na});r.push_back({L"Index",a?num(a->Index):na});r.push_back({L"Service Name",d.service.empty()?na:d.service});
        if(a){Text addr,mask,gw;
            for(auto x=&a->IpAddressList;x;x=x->Next){if(!x->IpAddress.String[0])continue;if(!addr.empty()){addr+=L", ";mask+=L", ";}addr+=ascii(x->IpAddress.String);mask+=ascii(x->IpMask.String);}
            for(auto x=&a->GatewayList;x;x=x->Next){if(!x->IpAddress.String[0])continue;if(!gw.empty())gw+=L", ";gw+=ascii(x->IpAddress.String);}
            r.push_back({L"IP Address",addr.empty()||addr==L"0.0.0.0"?na:addr});r.push_back({L"IP Subnet",mask.empty()||mask==L"0.0.0.0"?na:mask});
            r.push_back({L"Default IP Gateway",gw.empty()||gw==L"0.0.0.0"?na:gw});r.push_back({L"DHCP Enabled",yes(a->DhcpEnabled)});
            if(a->DhcpEnabled){r.push_back({L"DHCP Server",ascii(a->DhcpServer.IpAddress.String)});r.push_back({L"DHCP Lease Expires",timeText(a->LeaseExpires)});r.push_back({L"DHCP Lease Obtained",timeText(a->LeaseObtained)});}
            Text mac;for(UINT i=0;i<a->AddressLength;++i){wchar_t b[4];swprintf(b,4,L"%02X",a->Address[i]);if(i)mac+=L":";mac+=b;}
            r.push_back({L"MAC Address",mac.empty()?na:mac});}
        else{r.push_back({L"IP Address",na});r.push_back({L"IP Subnet",na});r.push_back({L"Default IP Gateway",na});r.push_back({L"DHCP Enabled",L"No"});r.push_back({L"MAC Address",na});}
        r.push_back({L"Driver",driverText(d)});resourceRows(r,d);});}
Rows2 protocols(){
    Rows2 r;WSADATA w{};if(WSAStartup(MAKEWORD(2,2),&w))return r;DWORD size=0;WSAEnumProtocolsW(nullptr,nullptr,&size);
    std::vector<BYTE> b(size?size:1);auto p=reinterpret_cast<WSAPROTOCOL_INFOW*>(b.data());int n=size?WSAEnumProtocolsW(nullptr,p,&size):0;
    for(int i=0;i<n&&n!=SOCKET_ERROR;++i){auto& x=p[i];DWORD f=x.dwServiceFlags1;block(r);
        r.push_back({L"Name",x.szProtocol});r.push_back({L"Connectionless Service",yes(f&XP1_CONNECTIONLESS)});r.push_back({L"Guarantees Delivery",yes(f&XP1_GUARANTEED_DELIVERY)});
        r.push_back({L"Guarantees Sequencing",yes(f&XP1_GUARANTEED_ORDER)});r.push_back({L"Maximum Address Size",num(DWORD(x.iMaxSockAddr))+L" bytes"});
        r.push_back({L"Maximum Message Size",num(x.dwMessageSize==0xFFFFFFFF?0:x.dwMessageSize)+L" bytes"});r.push_back({L"Message Oriented",yes(f&XP1_MESSAGE_ORIENTED)});
        r.push_back({L"Minimum Address Size",num(DWORD(x.iMinSockAddr))+L" bytes"});r.push_back({L"Pseudo Stream Oriented",yes(f&XP1_PSEUDO_STREAM)});
        r.push_back({L"Supports Broadcasting",yes(f&XP1_SUPPORT_BROADCAST)});r.push_back({L"Supports Connect Data",yes(f&XP1_CONNECT_DATA)});
        r.push_back({L"Supports Disconnect Data",yes(f&XP1_DISCONNECT_DATA)});r.push_back({L"Supports Encryption",yes(x.iSecurityScheme!=SECURITY_PROTOCOL_NONE)});
        r.push_back({L"Supports Expedited Data",yes(f&XP1_EXPEDITED_DATA)});r.push_back({L"Supports Graceful Closing",yes(f&XP1_GRACEFUL_CLOSE)});
        r.push_back({L"Supports Guaranteed Bandwidth",yes(f&XP1_QOS_SUPPORTED)});r.push_back({L"Supports Multicasting",yes(f&XP1_SUPPORT_MULTIPOINT)});}
    WSACleanup();return r;}
Rows2 winsock(){Rows2 r;for(auto name:{L"ws2_32.dll",L"wsock32.dll"}){Text path=lower(systemDir()+L"\\"+name);auto f=fileFacts(path);if(!f.found)continue;
        r.push_back({L"File",path});r.push_back({L"Size",f.size});r.push_back({L"Version",f.version.empty()?na:f.version});}return r;}
Rows2 ports(bool serial){
    Rows2 r;
    for(auto& d:devices(&GUID_DEVCLASS_PORTS)){Text port;
        {HKEY key{};if(CM_Open_DevNode_Key(d.node,KEY_READ,0,RegDisposition_OpenExisting,&key,CM_REGISTRY_HARDWARE)==CR_SUCCESS){
            wchar_t b[64]{};DWORD size=sizeof(b);if(RegQueryValueExW(key,L"PortName",nullptr,nullptr,reinterpret_cast<BYTE*>(b),&size)==ERROR_SUCCESS)port=b;RegCloseKey(key);}}
        bool com=!_wcsnicmp(port.c_str(),L"COM",3),lpt=!_wcsnicmp(port.c_str(),L"LPT",3);
        if(serial?!com:!lpt)continue;block(r);
        r.push_back({L"Name",d.name});
        if(!serial){r.push_back({L"PNP Device ID",d.instance});resourceRows(r,d);r.push_back({L"Driver",driverText(d)});continue;}
        r.push_back({L"Status",deviceStatus(d)});r.push_back({L"PNP Device ID",d.instance});
        HANDLE h=CreateFileW((L"\\\\.\\"+port).c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        COMMPROP p{};DCB c{};c.DCBlength=sizeof(c);bool ok=h!=INVALID_HANDLE_VALUE&&GetCommProperties(h,&p)&&GetCommState(h,&c);
        if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);
        if(ok){DWORD s=p.dwSettableParams,cap=p.dwProvCapabilities;static const wchar_t* flow[]={L"Disable",L"Enable",L"Handshake",L"Toggle"};static const wchar_t* parity[]={L"None",L"Odd",L"Even",L"Mark",L"Space"};
            static const wchar_t* stops[]={L"1",L"1.5",L"2"};
            std::pair<const wchar_t*,Text> items[]={{L"Maximum Input Buffer Size",num(p.dwMaxRxQueue)},{L"Maximum Output Buffer Size",num(p.dwMaxTxQueue)},
                {L"Settable Baud Rate",yes(s&SP_BAUD)},{L"Settable Data Bits",yes(s&SP_DATABITS)},{L"Settable Flow Control",yes(s&SP_HANDSHAKING)},{L"Settable Parity",yes(s&SP_PARITY)},
                {L"Settable Parity Check",yes(s&SP_PARITY_CHECK)},{L"Settable Stop Bits",yes(s&SP_STOPBITS)},{L"Settable RLSD",yes(s&SP_RLSD)},{L"Supports RLSD",yes(cap&PCF_RLSD)},
                {L"Supports 16 Bit Mode",yes(cap&PCF_16BITMODE)},{L"Supports Special Characters",yes(cap&PCF_SPECIALCHARS)},{L"Baud Rate",num(c.BaudRate)},{L"Bits/Byte",num(c.ByteSize)},
                {L"Stop Bits",c.StopBits<3?stops[c.StopBits]:num(c.StopBits)},{L"Parity",c.Parity<5?parity[c.Parity]:num(c.Parity)},{L"Busy",L"No"},
                {L"Abort Read/Write on Error",yes(c.fAbortOnError)},{L"Binary Mode Enabled",yes(c.fBinary)},{L"Continue XMit on XOff",yes(c.fTXContinueOnXoff)},
                {L"CTS Outflow Control",yes(c.fOutxCtsFlow)},{L"Discard NULL Bytes",yes(c.fNull)},{L"DSR Outflow Control",yes(c.fOutxDsrFlow)},{L"DSR Sensitivity",yes(c.fDsrSensitivity)},
                {L"DTR Flow Control Type",flow[c.fDtrControl&3]},{L"EOF Character",num(BYTE(c.EofChar))},{L"Error Replace Character",num(BYTE(c.ErrorChar))},
                {L"Error Replacement Enabled",yes(c.fErrorChar)},{L"Event Character",num(BYTE(c.EvtChar))},{L"Parity Check Enabled",yes(c.fParity)},
                {L"RTS Flow Control Type",flow[c.fRtsControl&3]},{L"XOff Character",num(BYTE(c.XoffChar))},{L"XOffXMit Threshold",num(c.XoffLim)},{L"XOn Character",num(BYTE(c.XonChar))},
                {L"XOnXMit Threshold",num(c.XonLim)},{L"XOnXOff InFlow Control",yes(c.fInX)},{L"XOnXOff OutFlow Control",yes(c.fOutX)}};
            for(auto& [k,v]:items)r.push_back({k,v});}
        else r.push_back({L"Busy",L"Yes"});
        resourceRows(r,d);r.push_back({L"Driver",driverText(d)});}
    return r;}
Rows2 drives(){
    Rows2 r;wchar_t list[512]{};GetLogicalDriveStringsW(511,list);
    for(auto p=list;*p;p+=wcslen(p)+1){UINT t=GetDriveTypeW(p);block(r);Text letter=Text(p).substr(0,2);
        const wchar_t* desc=t==DRIVE_FIXED?L"Local Fixed Disk":t==DRIVE_CDROM?L"CD-ROM Disc":t==DRIVE_REMOVABLE?L"Removable Disk":t==DRIVE_REMOTE?L"Network Connection":t==DRIVE_RAMDISK?L"RAM Disk":L"Unknown";
        r.push_back({L"Drive",letter});r.push_back({L"Description",desc});
        wchar_t name[MAX_PATH+1]{},fs[MAX_PATH+1]{};DWORD serial=0,flags=0;
        if(!GetVolumeInformationW(p,name,MAX_PATH+1,&serial,nullptr,&flags,fs,MAX_PATH+1))continue;
        ULARGE_INTEGER total{},free{};GetDiskFreeSpaceExW(p,nullptr,&total,&free);wchar_t sn[16];swprintf(sn,16,L"%08X",serial);
        r.push_back({L"Compressed",yes(flags&FILE_VOLUME_IS_COMPRESSED)});r.push_back({L"File System",fs});r.push_back({L"Size",sizeText(total.QuadPart,true)});
        r.push_back({L"Free Space",sizeText(free.QuadPart,true)});r.push_back({L"Volume Name",name});r.push_back({L"Volume Serial Number",sn});}
    return r;}
Rows2 disks(){
    Rows2 r;
    for(DWORD n=0;n<64;++n){Text path=L"\\\\.\\PhysicalDrive"+num(n);
        HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
        if(h==INVALID_HANDLE_VALUE)h=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
        if(h==INVALID_HANDLE_VALUE)continue;
        DWORD got=0;BYTE geo[256]{};bool hasGeo=DeviceIoControl(h,IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,nullptr,0,geo,sizeof(geo),&got,nullptr)!=FALSE;
        auto g=reinterpret_cast<DISK_GEOMETRY_EX*>(geo);
        STORAGE_PROPERTY_QUERY q{StorageDeviceProperty,PropertyStandardQuery};BYTE desc[1024]{};Text model;
        if(DeviceIoControl(h,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),desc,sizeof(desc),&got,nullptr)){auto s=reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(desc);
            auto part=[&](DWORD off){if(!off||off>=got)return Text{};const char* c=reinterpret_cast<const char*>(desc+off);Text t(c,c+strnlen(c,got-off));while(!t.empty()&&t.back()==L' ')t.pop_back();while(!t.empty()&&t.front()==L' ')t.erase(0,1);return t;};
            Text v=part(s->VendorIdOffset),p=part(s->ProductIdOffset);model=v.empty()?p:v+L" "+p;}
        SCSI_ADDRESS sa{};bool scsi=DeviceIoControl(h,IOCTL_SCSI_GET_ADDRESS,nullptr,0,&sa,sizeof(sa),&got,nullptr)!=FALSE;
        std::vector<BYTE> lay(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+127*sizeof(PARTITION_INFORMATION_EX));auto L=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(lay.data());
        bool layout=DeviceIoControl(h,IOCTL_DISK_GET_DRIVE_LAYOUT_EX,nullptr,0,lay.data(),DWORD(lay.size()),&got,nullptr)!=FALSE;
        CloseHandle(h);block(r);
        std::vector<const PARTITION_INFORMATION_EX*> parts;
        if(layout)for(DWORD i=0;i<L->PartitionCount;++i){auto& e=L->PartitionEntry[i];if(e.PartitionLength.QuadPart&&(e.PartitionStyle!=PARTITION_STYLE_MBR||(e.Mbr.PartitionType&&!IsContainerPartition(e.Mbr.PartitionType))))parts.push_back(&e);}
        r.push_back({L"Description",L"Disk drive"});r.push_back({L"Manufacturer",L"(Standard disk drives)"});r.push_back({L"Model",model.empty()?na:model});
        if(hasGeo){auto& d=g->Geometry;ULONGLONG tracks=ULONGLONG(d.Cylinders.QuadPart)*d.TracksPerCylinder;
            r.push_back({L"Bytes/Sector",num(d.BytesPerSector)});r.push_back({L"Media Loaded",L"Yes"});r.push_back({L"Media Type",d.MediaType==RemovableMedia?L"Removable Media":L"Fixed hard disk"});
            r.push_back({L"Partitions",layout?num(parts.size()):na});
            r.push_back({L"SCSI Bus",scsi?num(sa.PathId):na});r.push_back({L"SCSI Logical Unit",scsi?num(sa.Lun):na});r.push_back({L"SCSI Port",scsi?num(sa.PortNumber):na});r.push_back({L"SCSI Target ID",scsi?num(sa.TargetId):na});
            r.push_back({L"Sectors/Track",num(d.SectorsPerTrack)});r.push_back({L"Size",sizeText(ULONGLONG(g->DiskSize.QuadPart),true)});
            r.push_back({L"Total Cylinders",grouped(ULONGLONG(d.Cylinders.QuadPart))});r.push_back({L"Total Sectors",grouped(tracks*d.SectorsPerTrack)});
            r.push_back({L"Total Tracks",grouped(tracks)});r.push_back({L"Tracks/Cylinder",num(d.TracksPerCylinder)});}
        else r.push_back({L"Media Loaded",L"No"});
        for(size_t i=0;i<parts.size();++i){r.push_back({L"Partition",L"Disk #"+num(n)+L", Partition #"+num(i)});
            r.push_back({L"Partition Size",sizeText(ULONGLONG(parts[i]->PartitionLength.QuadPart),true)});
            r.push_back({L"Partition Starting Offset",grouped(ULONGLONG(parts[i]->StartingOffset.QuadPart))+L" bytes"});}}
    return r;}
Rows2 problems(){Rows2 r;for(auto& d:devices(nullptr))if(d.problem)r.push_back({d.description.empty()?na:d.name,d.instance,deviceStatusText(true,false,d.problem)});return r;}
Rows2 usb(){Rows2 r;for(auto& d:devices(&GUID_DEVCLASS_USB))r.push_back({d.name,d.instance});return r;}
Rows2 codecs(bool audio){
    Rows2 r;HKEY k{};if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32",0,KEY_READ,&k)!=ERROR_SUCCESS)return r;
    std::set<Text> seen;
    for(DWORD i=0;;++i){wchar_t name[256];DWORD nl=256,type=0;wchar_t data[MAX_PATH]{};DWORD size=sizeof(data)-sizeof(wchar_t);
        LONG e=RegEnumValueW(k,i,name,&nl,nullptr,&type,reinterpret_cast<BYTE*>(data),&size);if(e==ERROR_NO_MORE_ITEMS)break;if(e!=ERROR_SUCCESS||type!=REG_SZ)continue;
        if(_wcsnicmp(name,audio?L"msacm.":L"vidc.",audio?6:5))continue;
        Text file=data,path=wcschr(data,L'\\')?expand(file):systemDir()+L"\\"+upper(file);if(!seen.insert(lower(path)).second)continue;
        auto f=fileFacts(path);if(!f.found)continue;
        r.push_back({lower(path),f.company,f.description,L"OK",path,f.version,f.size,f.created});}
    RegCloseKey(k);return r;}
// ---- software ----
const wchar_t* serviceType(DWORD t){return t&SERVICE_KERNEL_DRIVER?L"Kernel Driver":t&SERVICE_FILE_SYSTEM_DRIVER?L"File System Driver":t&SERVICE_WIN32_SHARE_PROCESS?L"Share Process":t&SERVICE_WIN32_OWN_PROCESS?L"Own Process":L"Unknown";}
const wchar_t* startMode(DWORD s){static const wchar_t* m[]={L"Boot",L"System",L"Auto",L"Manual",L"Disabled"};return s<5?m[s]:L"Unknown";}
const wchar_t* stateName(DWORD s){switch(s){case SERVICE_RUNNING:return L"Running";case SERVICE_STOPPED:return L"Stopped";case SERVICE_PAUSED:return L"Paused";
    case SERVICE_START_PENDING:return L"Start Pending";case SERVICE_STOP_PENDING:return L"Stop Pending";case SERVICE_PAUSE_PENDING:return L"Pause Pending";default:return L"Continue Pending";}}
const wchar_t* errorControl(DWORD e){static const wchar_t* m[]={L"Ignore",L"Normal",L"Severe",L"Critical"};return e<4?m[e]:L"Unknown";}
Rows2 services(bool drivers,const Cancel& stop){
    Rows2 r;SC_HANDLE m=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_ENUMERATE_SERVICE);if(!m)throw Failure{L"Open service control manager",GetLastError(),false};
    DWORD need=0,count=0,resume=0;std::vector<BYTE> buf(256*1024);
    EnumServicesStatusExW(m,SC_ENUM_PROCESS_INFO,drivers?SERVICE_DRIVER:SERVICE_WIN32,SERVICE_STATE_ALL,buf.data(),DWORD(buf.size()),&need,&count,&resume,nullptr);
    auto e=reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
    std::vector<ENUM_SERVICE_STATUS_PROCESSW*> list;for(DWORD i=0;i<count;++i)list.push_back(&e[i]);
    std::sort(list.begin(),list.end(),[&](auto a,auto b){return lstrcmpiW(drivers?a->lpServiceName:a->lpDisplayName,drivers?b->lpServiceName:b->lpDisplayName)<0;});
    for(auto s:list){checkpoint(stop);auto& st=s->ServiceStatusProcess;
        QUERY_SERVICE_CONFIGW* c=nullptr;std::vector<BYTE> cb(8192);SC_HANDLE h=OpenServiceW(m,s->lpServiceName,SERVICE_QUERY_CONFIG);DWORD n=0;
        if(h&&QueryServiceConfigW(h,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cb.data()),DWORD(cb.size()),&n))c=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cb.data());if(h)CloseServiceHandle(h);
        Text path=c&&c->lpBinaryPathName?lower(imagePath(c->lpBinaryPathName)):na;
        if(drivers)r.push_back({lower(s->lpServiceName),s->lpDisplayName,path,serviceType(st.dwServiceType),yes(st.dwCurrentState==SERVICE_RUNNING),c?startMode(c->dwStartType):na,
            stateName(st.dwCurrentState),L"OK",c?errorControl(c->dwErrorControl):na,yes(st.dwControlsAccepted&SERVICE_ACCEPT_PAUSE_CONTINUE),yes(st.dwControlsAccepted&SERVICE_ACCEPT_STOP)});
        else r.push_back({s->lpDisplayName,s->lpServiceName,stateName(st.dwCurrentState),c?startMode(c->dwStartType):na,serviceType(st.dwServiceType),path,
            c?errorControl(c->dwErrorControl):na,c&&c->lpServiceStartName?c->lpServiceStartName:na,c?num(c->dwTagId):na});}
    CloseServiceHandle(m);return r;}
Text userName(){wchar_t computer[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(computer,&n);wchar_t u[256]{};DWORD un=256;GetUserNameW(u,&un);return Text(computer)+L"\\"+u;}
Rows2 environment(){
    Rows2 r;auto read=[&](HKEY root,const wchar_t* key,const Text& owner){HKEY k{};if(RegOpenKeyExW(root,key,0,KEY_READ,&k)!=ERROR_SUCCESS)return;
        for(DWORD i=0;;++i){wchar_t name[512];DWORD nl=512,type=0,size=0;LONG e=RegEnumValueW(k,i,name,&nl,nullptr,&type,nullptr,&size);if(e==ERROR_NO_MORE_ITEMS)break;if(e!=ERROR_SUCCESS)continue;
            std::vector<BYTE> b(size+4);nl=512;if(RegEnumValueW(k,i,name,&nl,nullptr,&type,b.data(),&size)!=ERROR_SUCCESS||(type!=REG_SZ&&type!=REG_EXPAND_SZ))continue;
            r.push_back({name,reinterpret_cast<wchar_t*>(b.data()),owner});}
        RegCloseKey(k);};
    read(HKEY_LOCAL_MACHINE,L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment",L"<SYSTEM>");read(HKEY_CURRENT_USER,L"Environment",userName());return r;}
Rows2 tasks(bool modules,const Cancel& stop){
    Rows2 r;HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);if(snap==INVALID_HANDLE_VALUE)throw Failure{L"Process snapshot",GetLastError(),false};
    PROCESSENTRY32W pe{sizeof(pe)};std::set<Text> seen;
    for(BOOL ok=Process32FirstW(snap,&pe);ok&&r.size()<limit;ok=Process32NextW(snap,&pe)){checkpoint(stop);
        if(modules){if(!pe.th32ProcessID)continue;HANDLE ms=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE,pe.th32ProcessID);if(ms==INVALID_HANDLE_VALUE)continue;
            MODULEENTRY32W me{sizeof(me)};
            for(BOOL m=Module32FirstW(ms,&me);m&&r.size()<limit;m=Module32NextW(ms,&me)){Text path=lower(me.szExePath);if(!seen.insert(path).second)continue;
                auto f=fileFacts(me.szExePath);Text name=lower(me.szModule);auto dot=name.rfind(L'.');if(dot!=Text::npos)name.resize(dot);
                r.push_back({name,f.version.empty()?na:f.version,f.found?f.size:na,f.found?f.date:na,f.company.empty()?na:f.company,path});}
            CloseHandle(ms);continue;}
        Text path=na,ws1=na,ws2=na,start=na,version=na,size=na,date=na;
        if(HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pe.th32ProcessID)){wchar_t b[MAX_PATH*2]{};DWORD n=MAX_PATH*2;
            if(QueryFullProcessImageNameW(p,0,b,&n)){path=lower(b);auto f=fileFacts(b);if(f.found){version=f.version.empty()?na:f.version;size=f.size;date=f.date;}}
            FILETIME c,e,k,u;if(GetProcessTimes(p,&c,&e,&k,&u))start=dateText(c);CloseHandle(p);}
        if(HANDLE p=OpenProcess(PROCESS_QUERY_INFORMATION,FALSE,pe.th32ProcessID)){SIZE_T lo=0,hi=0;if(GetProcessWorkingSetSize(p,&lo,&hi)){ws1=num(lo);ws2=num(hi);}CloseHandle(p);}
        r.push_back({lower(pe.szExeFile),path,num(pe.th32ProcessID),num(DWORD(pe.pcPriClassBase)),ws1,ws2,start,version,size,date});}
    CloseHandle(snap);return r;}
Rows2 printers(bool jobs){
    Rows2 r;DWORD need=0,count=0;EnumPrintersW(PRINTER_ENUM_LOCAL|PRINTER_ENUM_CONNECTIONS,nullptr,2,nullptr,0,&need,&count);if(!need)return r;
    std::vector<BYTE> b(need);if(!EnumPrintersW(PRINTER_ENUM_LOCAL|PRINTER_ENUM_CONNECTIONS,nullptr,2,b.data(),need,&need,&count))return r;
    auto p=reinterpret_cast<PRINTER_INFO_2W*>(b.data());auto s=[](const wchar_t* v){return v?Text(v):Text{};};
    for(DWORD i=0;i<count;++i){
        if(!jobs){r.push_back({s(p[i].pPrinterName),s(p[i].pDriverName),s(p[i].pPortName),s(p[i].pServerName)});continue;}
        HANDLE h{};if(!OpenPrinterW(p[i].pPrinterName,&h,nullptr))continue;DWORD jn=0,jc=0;EnumJobsW(h,0,256,2,nullptr,0,&jn,&jc);
        std::vector<BYTE> jb(jn?jn:1);if(jn&&EnumJobsW(h,0,256,2,jb.data(),jn,&jn,&jc)){auto j=reinterpret_cast<JOB_INFO_2W*>(jb.data());
            for(DWORD k=0;k<jc;++k){auto& x=j[k];FILETIME ft{};SystemTimeToFileTime(&x.Submitted,&ft);
                auto minutes=[](DWORD m){return m?num(m/60)+L":"+(m%60<10?L"0":L"")+num(m%60):Text{};};
                r.push_back({s(x.pDocument),num(x.Size),s(x.pUserName),s(x.pNotifyName),s(x.pStatus),dateText(ft),minutes(x.StartTime),minutes(x.UntilTime),num(x.Time/1000)+L" s",
                    num(x.PagesPrinted),num(x.JobId),num(x.Priority),s(x.pParameters),s(x.pDriverName),s(x.pPrintProcessor),s(x.pPrinterName),s(x.pDatatype),s(x.pPrinterName)+L", "+num(x.JobId)});}}
        ClosePrinter(h);}
    return r;}
Rows2 connections(){
    Rows2 r;HANDLE e{};if(WNetOpenEnumW(RESOURCE_CONNECTED,RESOURCETYPE_ANY,0,nullptr,&e)!=NO_ERROR)return r;std::vector<BYTE> b(16384);
    for(;;){DWORD count=DWORD(-1),size=DWORD(b.size());if(WNetEnumResourceW(e,&count,b.data(),&size)!=NO_ERROR)break;auto n=reinterpret_cast<NETRESOURCEW*>(b.data());
        for(DWORD i=0;i<count;++i){Text local=n[i].lpLocalName?n[i].lpLocalName:L"",remote=n[i].lpRemoteName?n[i].lpRemoteName:L"";wchar_t user[256]{};DWORD ul=256;
            WNetGetUserW(local.empty()?remote.c_str():local.c_str(),user,&ul);
            r.push_back({local,remote,n[i].dwType==RESOURCETYPE_PRINT?L"Print":L"Disk",L"OK",user});}}
    WNetCloseEnum(e);return r;}
Rows2 programGroups(){
    Rows2 r;auto walk=[&](int csidl,const Text& owner){wchar_t root[MAX_PATH]{};if(FAILED(SHGetFolderPathW(nullptr,csidl,nullptr,0,root)))return;
        Text base=root;Text top=L"Start Menu";std::vector<Text> stack{L""};
        while(!stack.empty()&&r.size()<limit){Text rel=stack.back();stack.pop_back();Text group=top+(rel.empty()?Text{}:L"\\"+rel);
            r.push_back({group,owner+L":"+group,owner});
            WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW((base+(rel.empty()?Text{}:L"\\"+rel)+L"\\*").c_str(),&f);if(h==INVALID_HANDLE_VALUE)continue;std::vector<Text> subs;
            do if((f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&wcscmp(f.cFileName,L".")&&wcscmp(f.cFileName,L".."))subs.push_back(rel.empty()?Text(f.cFileName):rel+L"\\"+f.cFileName);while(FindNextFileW(h,&f));
            FindClose(h);std::sort(subs.rbegin(),subs.rend());for(auto& s:subs)stack.push_back(s);}};
    walk(CSIDL_COMMON_STARTMENU,L"Default");walk(CSIDL_STARTMENU,userName());return r;}
Rows2 startup(){
    Rows2 r;auto run=[&](HKEY root,const wchar_t* key,const Text& owner,const Text& where){HKEY k{};if(RegOpenKeyExW(root,key,0,KEY_READ,&k)!=ERROR_SUCCESS)return;
        for(DWORD i=0;;++i){wchar_t name[512];DWORD nl=512,type=0,size=0;LONG e=RegEnumValueW(k,i,name,&nl,nullptr,&type,nullptr,&size);if(e==ERROR_NO_MORE_ITEMS)break;if(e!=ERROR_SUCCESS)continue;
            std::vector<BYTE> b(size+4);nl=512;if(RegEnumValueW(k,i,name,&nl,nullptr,&type,b.data(),&size)!=ERROR_SUCCESS||(type!=REG_SZ&&type!=REG_EXPAND_SZ))continue;
            r.push_back({name,reinterpret_cast<wchar_t*>(b.data()),owner,where});}
        RegCloseKey(k);};
    run(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",L"Public",L"HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
    run(HKEY_LOCAL_MACHINE,L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run",L"Public",L"HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run");
    run(HKEY_CURRENT_USER,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",userName(),L"HKU\\"+userName()+L"\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run");
    auto folder=[&](int csidl,const Text& owner,const Text& where){wchar_t root[MAX_PATH]{};if(FAILED(SHGetFolderPathW(nullptr,csidl,nullptr,0,root)))return;
        WIN32_FIND_DATAW f;HANDLE h=FindFirstFileW((Text(root)+L"\\*").c_str(),&f);if(h==INVALID_HANDLE_VALUE)return;
        do{if(f.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_HIDDEN))continue;Text n=f.cFileName;auto dot=n.rfind(L'.');Text prog=dot==Text::npos?n:n.substr(0,dot);
            r.push_back({prog,n,owner,where});}while(FindNextFileW(h,&f));FindClose(h);};
    folder(CSIDL_COMMON_STARTUP,L"Public",L"Common Startup");folder(CSIDL_STARTUP,userName(),L"Startup");return r;}
Rows2 ole(){
    Rows2 r;for(DWORD i=0;r.size()<limit;++i){wchar_t name[256];DWORD nl=256;if(RegEnumKeyExW(HKEY_CLASSES_ROOT,i,name,&nl,nullptr,nullptr,nullptr,nullptr)!=ERROR_SUCCESS)break;
        if(name[0]==L'.'||name[0]==L'*')continue;Text key=name;HKEY k{};
        if(RegOpenKeyExW(HKEY_CLASSES_ROOT,(key+L"\\protocol\\StdFileEditing").c_str(),0,KEY_READ,&k)!=ERROR_SUCCESS)continue;RegCloseKey(k);
        Text object=regString(HKEY_CLASSES_ROOT,key,nullptr),server=regString(HKEY_CLASSES_ROOT,key+L"\\protocol\\StdFileEditing\\server",nullptr);
        r.push_back({object.empty()?key:object,server.empty()?na:server});}
    return r;}
Rows2 errorReports(const Cancel& stop){
    Rows2 r;EVT_HANDLE q=EvtQuery(nullptr,L"Application",L"*[System[Provider[@Name='Application Error' or @Name='Application Hang' or @Name='Windows Error Reporting']]]",EvtQueryChannelPath|EvtQueryReverseDirection);
    if(!q)return r;EVT_HANDLE ctx=EvtCreateRenderContext(0,nullptr,EvtRenderContextSystem);
    for(;r.size()<512;){EVT_HANDLE ev[16];DWORD got=0;if(!EvtNext(q,16,ev,1000,0,&got)||!got)break;
        for(DWORD i=0;i<got;++i){checkpoint(stop);DWORD used=0,props=0;std::vector<BYTE> b(4096);
            if(ctx&&EvtRender(ctx,ev[i],EvtRenderEventValues,DWORD(b.size()),b.data(),&used,&props)){auto v=reinterpret_cast<EVT_VARIANT*>(b.data());
                Text provider=v[EvtSystemProviderName].Type==EvtVarTypeString&&v[EvtSystemProviderName].StringVal?v[EvtSystemProviderName].StringVal:L"";
                FILETIME ft{};ULONGLONG t=v[EvtSystemTimeCreated].FileTimeVal;ft.dwLowDateTime=DWORD(t);ft.dwHighDateTime=DWORD(t>>32);
                Text message;EVT_HANDLE meta=EvtOpenPublisherMetadata(nullptr,provider.c_str(),nullptr,0,0);DWORD n=0;
                if(meta){EvtFormatMessage(meta,ev[i],0,0,nullptr,EvtFormatMessageEvent,0,nullptr,&n);
                    if(n){Text m(n,L'\0');if(EvtFormatMessage(meta,ev[i],0,0,nullptr,EvtFormatMessageEvent,n,m.data(),&n))message=m.c_str();}EvtClose(meta);}
                Text details;for(wchar_t c:message){if(c==L'\r')details+=L"&#x000d;";else if(c==L'\n')details+=L"&#x000a;";else details+=c;}
                r.push_back({dateText(ft),provider,details.empty()?na:details});}
            EvtClose(ev[i]);}}
    if(ctx)EvtClose(ctx);EvtClose(q);return r;}
// ---- remote computer: the same pages through CIMV2 ----
struct Variant{VARIANT v;Variant(){VariantInit(&v);}~Variant(){VariantClear(&v);}};
struct Remote{const wchar_t* key;const wchar_t* wql;const wchar_t* fields;}; // fields: tab separated, one per column (or per item of an Item/Value page)
const Remote remotes[]={
    {L"summary",L"SELECT Caption,Version,Manufacturer,CSName,WindowsDirectory,SystemDirectory,BootDevice,TotalVisibleMemorySize,FreePhysicalMemory FROM Win32_OperatingSystem",L"Caption\tVersion\tManufacturer\tCSName\tWindowsDirectory\tSystemDirectory\tBootDevice\tTotalVisibleMemorySize\tFreePhysicalMemory"},
    {L"hw.dma",L"SELECT DMAChannel,Name,Status FROM Win32_DMAChannel",L"DMAChannel\tName\tStatus"},
    {L"hw.io",L"SELECT Name,Caption,Status FROM Win32_PortResource",L"Name\tCaption\tStatus"},
    {L"hw.irq",L"SELECT IRQNumber,Name,Status FROM Win32_IRQResource",L"IRQNumber\tName\tStatus"},
    {L"hw.mem",L"SELECT Name,Caption,Status FROM Win32_DeviceMemoryAddress",L"Name\tCaption\tStatus"},
    {L"comp.cdrom",L"SELECT Drive,Name,Manufacturer,Status,PNPDeviceID FROM Win32_CDROMDrive",L"Drive\tName\tManufacturer\tStatus\tPNPDeviceID"},
    {L"comp.sound",L"SELECT Name,Manufacturer,Status,PNPDeviceID FROM Win32_SoundDevice",L"Name\tManufacturer\tStatus\tPNPDeviceID"},
    {L"comp.display",L"SELECT Name,PNPDeviceID,VideoProcessor,AdapterRAM,DriverVersion,CurrentHorizontalResolution,CurrentVerticalResolution,CurrentBitsPerPixel FROM Win32_VideoController",L"Name\tPNPDeviceID\tVideoProcessor\tAdapterRAM\tDriverVersion\tCurrentHorizontalResolution\tCurrentVerticalResolution\tCurrentBitsPerPixel"},
    {L"comp.input.kbd",L"SELECT Description,Name,Layout,PNPDeviceID,NumberOfFunctionKeys FROM Win32_Keyboard",L"Description\tName\tLayout\tPNPDeviceID\tNumberOfFunctionKeys"},
    {L"comp.input.mouse",L"SELECT Name,NumberOfButtons,Status,PNPDeviceID FROM Win32_PointingDevice",L"Name\tNumberOfButtons\tStatus\tPNPDeviceID"},
    {L"comp.net.adapter",L"SELECT Name,AdapterType,PNPDeviceID,ServiceName,MACAddress FROM Win32_NetworkAdapter",L"Name\tAdapterType\tPNPDeviceID\tServiceName\tMACAddress"},
    {L"comp.ports.serial",L"SELECT Name,Status,PNPDeviceID FROM Win32_SerialPort",L"Name\tStatus\tPNPDeviceID"},
    {L"comp.ports.parallel",L"SELECT Name,PNPDeviceID FROM Win32_ParallelPort",L"Name\tPNPDeviceID"},
    {L"comp.storage.drives",L"SELECT DeviceID,Description,FileSystem,Size,FreeSpace,VolumeName,VolumeSerialNumber FROM Win32_LogicalDisk",L"DeviceID\tDescription\tFileSystem\tSize\tFreeSpace\tVolumeName\tVolumeSerialNumber"},
    {L"comp.storage.disks",L"SELECT Description,Manufacturer,Model,BytesPerSector,MediaType,Partitions,Size FROM Win32_DiskDrive",L"Description\tManufacturer\tModel\tBytesPerSector\tMediaType\tPartitions\tSize"},
    {L"comp.storage.scsi",L"SELECT Name,Manufacturer,Status,PNPDeviceID FROM Win32_SCSIController",L"Name\tManufacturer\tStatus\tPNPDeviceID"},
    {L"comp.storage.ide",L"SELECT Name,Manufacturer,Status,PNPDeviceID FROM Win32_IDEController",L"Name\tManufacturer\tStatus\tPNPDeviceID"},
    {L"comp.printing",L"SELECT Name,DriverName,PortName,ServerName FROM Win32_Printer",L"Name\tDriverName\tPortName\tServerName"},
    {L"comp.problem",L"SELECT Name,PNPDeviceID,ConfigManagerErrorCode FROM Win32_PnPEntity WHERE ConfigManagerErrorCode<>0",L"Name\tPNPDeviceID\tConfigManagerErrorCode"},
    {L"comp.usb",L"SELECT Name,PNPDeviceID FROM Win32_USBController",L"Name\tPNPDeviceID"},
    {L"sw.drivers",L"SELECT Name,Description,PathName,ServiceType,Started,StartMode,State,Status,ErrorControl,AcceptPause,AcceptStop FROM Win32_SystemDriver",L"Name\tDescription\tPathName\tServiceType\tStarted\tStartMode\tState\tStatus\tErrorControl\tAcceptPause\tAcceptStop"},
    {L"sw.env",L"SELECT Name,VariableValue,UserName FROM Win32_Environment",L"Name\tVariableValue\tUserName"},
    {L"sw.printjobs",L"SELECT Document,Size,Owner,Notify,Status FROM Win32_PrintJob",L"Document\tSize\tOwner\tNotify\tStatus"},
    {L"sw.netconn",L"SELECT LocalName,RemoteName,ResourceType,Status,UserName FROM Win32_NetworkConnection",L"LocalName\tRemoteName\tResourceType\tStatus\tUserName"},
    {L"sw.tasks",L"SELECT Name,ExecutablePath,ProcessId,Priority,MinimumWorkingSetSize,MaximumWorkingSetSize FROM Win32_Process",L"Name\tExecutablePath\tProcessId\tPriority\tMinimumWorkingSetSize\tMaximumWorkingSetSize"},
    {L"sw.services",L"SELECT DisplayName,Name,State,StartMode,ServiceType,PathName,ErrorControl,StartName,TagId FROM Win32_Service",L"DisplayName\tName\tState\tStartMode\tServiceType\tPathName\tErrorControl\tStartName\tTagId"},
    {L"sw.groups",L"SELECT GroupName,Name,UserName FROM Win32_ProgramGroup",L"GroupName\tName\tUserName"},
    {L"sw.startup",L"SELECT Name,Command,User,Location FROM Win32_StartupCommand",L"Name\tCommand\tUser\tLocation"},
};
Table remoteTable(const Page& page,const Target& t,const Cancel& stop){
    Table out;out.columns=split(page.columns);const Remote* q=nullptr;for(auto& r:remotes)if(!wcscmp(r.key,page.key))q=&r;
    if(!q){out.rows.push_back(std::vector<Text>(out.columns.size()));out.rows.back()[0]=L"Not available on a remote computer";return out;}
    ComPtr<IWbemLocator> locator;checked(CoCreateInstance(CLSID_WbemLocator,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&locator)),L"WMI locator");
    Text path=L"\\\\"+t.machine+L"\\ROOT\\CIMV2";ComPtr<IWbemServices> svc;
    checked(locator->ConnectServer(_bstr_t(path.c_str()),nullptr,nullptr,nullptr,WBEM_FLAG_CONNECT_USE_MAX_WAIT,nullptr,nullptr,&svc),path.c_str());
    auto secure=[](IUnknown* o){checked(CoSetProxyBlanket(o,RPC_C_AUTHN_DEFAULT,RPC_C_AUTHZ_DEFAULT,COLE_DEFAULT_PRINCIPAL,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IMPERSONATE,nullptr,EOAC_NONE),L"WMI proxy security");};
    secure(svc.Get());ComPtr<IEnumWbemClassObject> e;checked(svc->ExecQuery(_bstr_t(L"WQL"),_bstr_t(q->wql),WBEM_FLAG_FORWARD_ONLY|WBEM_FLAG_RETURN_IMMEDIATELY,nullptr,&e),L"WMI query");secure(e.Get());
    auto fields=split(q->fields);bool items=out.columns.size()==2&&out.columns[0]==L"Item";auto end=std::chrono::steady_clock::now()+std::chrono::seconds(25);
    for(;out.rows.size()<limit;){checkpoint(stop);if(std::chrono::steady_clock::now()>end)throw Failure{L"WMI enumeration",ERROR_TIMEOUT,false};
        ComPtr<IWbemClassObject> o;ULONG n=0;HRESULT hr=e->Next(500,1,&o,&n);checked(hr,L"WMI enumeration");if(!n){if(hr==WBEM_S_TIMEDOUT)continue;break;}
        std::vector<Text> values;for(auto& f:fields){Variant v,s;Text text=na;
            if(SUCCEEDED(o->Get(f.c_str(),0,&v.v,nullptr,nullptr))&&v.v.vt!=VT_EMPTY&&v.v.vt!=VT_NULL&&SUCCEEDED(VariantChangeType(&s.v,&v.v,0,VT_BSTR))&&s.v.bstrVal)text=s.v.bstrVal;values.push_back(text);}
        if(items){block(out.rows);for(size_t i=0;i<fields.size();++i)out.rows.push_back({fields[i],values[i]});}
        else{values.resize(out.columns.size(),na);out.rows.push_back(std::move(values));}}
    return out;}
}
// ---- the Windows 11 tree ----
const std::vector<Page>& pages(){
    static const wchar_t* iv=L"Item\tValue";static const wchar_t* res=L"Resource\tDevice\tStatus";static const wchar_t* codec=L"CODEC\tManufacturer\tDescription\tStatus\tFile\tVersion\tSize\tCreation Date";
    static const std::vector<Page> list={
        {L"summary",L"System Summary",nullptr,iv},
        {L"hw",L"Hardware Resources",L"summary",nullptr},
        {L"hw.conflicts",L"Conflicts/Sharing",L"hw",L"Resource\tDevice"},{L"hw.dma",L"DMA",L"hw",res},{L"hw.forced",L"Forced Hardware",L"hw",L"Device\tPNP Device ID"},
        {L"hw.io",L"I/O",L"hw",res},{L"hw.irq",L"IRQs",L"hw",res},{L"hw.mem",L"Memory",L"hw",res},
        {L"comp",L"Components",L"summary",nullptr},
        {L"comp.mm",L"Multimedia",L"comp",nullptr},{L"comp.mm.audio",L"Audio Codecs",L"comp.mm",codec},{L"comp.mm.video",L"Video Codecs",L"comp.mm",codec},
        {L"comp.cdrom",L"CD-ROM",L"comp",iv},{L"comp.sound",L"Sound Device",L"comp",iv},{L"comp.display",L"Display",L"comp",iv},{L"comp.infrared",L"Infrared",L"comp",iv},
        {L"comp.input",L"Input",L"comp",nullptr},{L"comp.input.kbd",L"Keyboard",L"comp.input",iv},{L"comp.input.mouse",L"Pointing Device",L"comp.input",iv},
        {L"comp.modem",L"Modem",L"comp",iv},
        {L"comp.net",L"Network",L"comp",nullptr},{L"comp.net.adapter",L"Adapter",L"comp.net",iv},{L"comp.net.protocol",L"Protocol",L"comp.net",iv},{L"comp.net.winsock",L"WinSock",L"comp.net",iv},
        {L"comp.ports",L"Ports",L"comp",nullptr},{L"comp.ports.serial",L"Serial",L"comp.ports",iv},{L"comp.ports.parallel",L"Parallel",L"comp.ports",iv},
        {L"comp.storage",L"Storage",L"comp",nullptr},{L"comp.storage.drives",L"Drives",L"comp.storage",iv},{L"comp.storage.disks",L"Disks",L"comp.storage",iv},
        {L"comp.storage.scsi",L"SCSI",L"comp.storage",iv},{L"comp.storage.ide",L"IDE",L"comp.storage",iv},
        {L"comp.printing",L"Printing",L"comp",L"Name\tDriver\tPort Name\tServer Name"},
        {L"comp.problem",L"Problem Devices",L"comp",L"Device\tPNP Device ID\tError Code"},
        {L"comp.usb",L"USB",L"comp",L"Device\tPNP Device ID"},
        {L"sw",L"Software Environment",L"summary",nullptr},
        {L"sw.drivers",L"System Drivers",L"sw",L"Name\tDescription\tFile\tType\tStarted\tStart Mode\tState\tStatus\tError Control\tAccept Pause\tAccept Stop"},
        {L"sw.env",L"Environment Variables",L"sw",L"Variable\tValue\tUser Name"},
        {L"sw.printjobs",L"Print Jobs",L"sw",L"Document\tSize\tOwner\tNotify\tStatus\tTime Submitted\tStart Time\tUntil Time\tElapsed Time\tPages Printed\tJob ID\tPriority\tParameters\tDriver\tPrint Processor\tHost Print Queue\tData Type\tName"},
        {L"sw.netconn",L"Network Connections",L"sw",L"Local Name\tRemote Name\tType\tStatus\tUser Name"},
        {L"sw.tasks",L"Running Tasks",L"sw",L"Name\tPath\tProcess ID\tPriority\tMin Working Set\tMax Working Set\tStart Time\tVersion\tSize\tFile Date"},
        {L"sw.modules",L"Loaded Modules",L"sw",L"Name\tVersion\tSize\tFile Date\tManufacturer\tPath"},
        {L"sw.services",L"Services",L"sw",L"Display Name\tName\tState\tStart Mode\tService Type\tPath\tError Control\tStart Name\tTag ID"},
        {L"sw.groups",L"Program Groups",L"sw",L"Group Name\tName\tUser Name"},
        {L"sw.startup",L"Startup Programs",L"sw",L"Program\tCommand\tUser Name\tLocation"},
        {L"sw.ole",L"OLE Registration",L"sw",L"Object\tLocal Server"},
        {L"sw.wer",L"Windows Error Reporting",L"sw",L"Time\tType\tDetails"},
    };
    return list;}
std::vector<Text> split(const wchar_t* columns){std::vector<Text> out;if(!columns)return out;Text s=columns;size_t at=0;
    for(;;){auto tab=s.find(L'\t',at);out.push_back(s.substr(at,tab-at));if(tab==Text::npos)break;at=tab+1;}return out;}
Text grouped(ULONGLONG v){Text d=num(v),o;for(size_t i=0;i<d.size();++i){if(i&&(d.size()-i)%3==0)o+=L',';o+=d[i];}return o;}
Text sizeText(ULONGLONG bytes,bool exact){
    static const wchar_t* units[]={L"KB",L"MB",L"GB",L"TB",L"PB"};
    if(bytes<1024)return num(bytes)+L" bytes";double v=double(bytes);int u=-1;while(v>=1024&&u<4){v/=1024;++u;}
    wchar_t b[64];swprintf(b,64,L"%.2f %ls",v,units[u]);return exact?Text(b)+L" ("+grouped(bytes)+L" bytes)":Text(b);}
Table collect(size_t index,const Target& t,const Cancel& stop){
    auto& page=pages().at(index);Table out;out.columns=split(page.columns);if(!page.columns)return out;
    checkpoint(stop);
    if(!t.machine.empty())return remoteTable(page,t,stop);
    Text k=page.key;Rows2 r;
    if(k==L"summary")r=summary();
    else if(k==L"hw.conflicts")r=conflicts(stop);else if(k==L"hw.dma")r=hardware(3,stop);else if(k==L"hw.forced")r=forced();
    else if(k==L"hw.io")r=hardware(1,stop);else if(k==L"hw.irq")r=hardware(2,stop);else if(k==L"hw.mem")r=hardware(0,stop);
    else if(k==L"comp.mm.audio")r=codecs(true);else if(k==L"comp.mm.video")r=codecs(false);
    else if(k==L"comp.cdrom")r=cdrom();else if(k==L"comp.sound")r=simpleClass(GUID_DEVCLASS_MEDIA,true);else if(k==L"comp.display")r=display();
    else if(k==L"comp.infrared")r=simpleClass(GUID_DEVCLASS_INFRARED,true);else if(k==L"comp.input.kbd")r=keyboard();else if(k==L"comp.input.mouse")r=pointing();
    else if(k==L"comp.modem")r=simpleClass(GUID_DEVCLASS_MODEM,true);else if(k==L"comp.net.adapter")r=adapters();else if(k==L"comp.net.protocol")r=protocols();
    else if(k==L"comp.net.winsock")r=winsock();else if(k==L"comp.ports.serial")r=ports(true);else if(k==L"comp.ports.parallel")r=ports(false);
    else if(k==L"comp.storage.drives")r=drives();else if(k==L"comp.storage.disks")r=disks();
    else if(k==L"comp.storage.scsi")r=simpleClass(GUID_DEVCLASS_SCSIADAPTER,false);else if(k==L"comp.storage.ide")r=simpleClass(GUID_DEVCLASS_HDC,true);
    else if(k==L"comp.printing")r=printers(false);else if(k==L"comp.problem")r=problems();else if(k==L"comp.usb")r=usb();
    else if(k==L"sw.drivers")r=services(true,stop);else if(k==L"sw.env")r=environment();else if(k==L"sw.printjobs")r=printers(true);
    else if(k==L"sw.netconn")r=connections();else if(k==L"sw.tasks")r=tasks(false,stop);else if(k==L"sw.modules")r=tasks(true,stop);
    else if(k==L"sw.services")r=services(false,stop);else if(k==L"sw.groups")r=programGroups();else if(k==L"sw.startup")r=startup();
    else if(k==L"sw.ole")r=ole();else if(k==L"sw.wer")r=errorReports(stop);
    for(auto& row:r)row.resize(out.columns.size());
    out.rows=std::move(r);return out;}
Snapshot liveTree(){
    Snapshot s;wchar_t computer[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(computer,&n);s.machine=computer;
    auto& list=pages();for(size_t i=0;i<list.size();++i){Node node;node.title=list[i].title;node.container=!list[i].columns;
        for(size_t j=0;j<i;++j)if(list[i].parent&&!wcscmp(list[j].key,list[i].parent))node.parent=int(j);
        if(node.container){node.loaded=true;}s.nodes.push_back(std::move(node));}
    return s;}
void fill(Snapshot& s,size_t node,const Target& t,const Cancel& stop){
    if(node>=s.nodes.size()||s.nodes[node].loaded)return;
    try{s.nodes[node].table=collect(node,t,stop);}
    catch(const Failure& f){if(f.code==ERROR_CANCELLED)throw;auto& n=s.nodes[node];n.table.columns=split(pages()[node].columns);
        n.table.rows.assign(1,std::vector<Text>(n.table.columns.size()));n.table.rows[0][0]=L"Cannot collect information: "+describe(f);}
    s.nodes[node].loaded=true;}
void fillAll(Snapshot& s,const Target& t,const Cancel& stop){if(!t.machine.empty())s.machine=t.machine;for(size_t i=0;i<s.nodes.size();++i)fill(s,i,t,stop);}
}
