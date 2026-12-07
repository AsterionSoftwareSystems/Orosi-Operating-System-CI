// Orosi: System Configuration (msconfig.exe) as on Windows 11: General, Boot, Services, Startup, Tools.
#include "console.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <filesystem>
#include <algorithm>
#include <array>
namespace orosi {
namespace {
constexpr wchar_t State[]=L"SOFTWARE\\Microsoft\\Shared Tools\\MSConfig";
struct Svc{SC_HANDLE h;~Svc(){if(h)CloseServiceHandle(h);}};
struct Key{HKEY h{};~Key(){if(h)RegCloseKey(h);}};

// Services the diagnostic startup keeps running (the core platform, as Windows keeps its basic set).
bool essential(const Text& n){
    static const wchar_t* keep[]={L"RpcSs",L"RpcEptMapper",L"DcomLaunch",L"PlugPlay",L"EventLog",L"Power",L"LSM",L"SamSs",L"ProfSvc",L"Winmgmt",
        L"CryptSvc",L"Dhcp",L"Dnscache",L"nsi",L"BFE",L"MpsSvc",L"gpsvc",L"Schedule",L"Wcmsvc",L"BrokerInfrastructure",L"CoreMessagingRegistrar",L"SystemEventsBroker",L"LanmanWorkstation"};
    for(auto k:keep)if(!_wcsicmp(k,n.c_str()))return true;return false;
}
DWORD startType(SC_HANDLE scm,const Text& name){
    Svc s{OpenServiceW(scm,name.c_str(),SERVICE_QUERY_CONFIG)};if(!s.h)return DWORD(-1);DWORD n=0;QueryServiceConfigW(s.h,nullptr,0,&n);if(!n)return DWORD(-1);
    std::vector<BYTE> b(n);if(!QueryServiceConfigW(s.h,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data()),n,&n))return DWORD(-1);return reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data())->dwStartType;
}
void setStart(SC_HANDLE scm,const Text& name,DWORD type){
    Svc s{OpenServiceW(scm,name.c_str(),SERVICE_CHANGE_CONFIG)};wincheck(s.h!=nullptr,L"Open service for configuration");
    wincheck(ChangeServiceConfigW(s.h,SERVICE_NO_CHANGE,type,SERVICE_NO_CHANGE,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr)!=FALSE,L"Change service startup type");
}
Text today(){SYSTEMTIME t{};GetLocalTime(&t);wchar_t d[64]{};GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&t,nullptr,d,64,nullptr);return d;}
// msconfig records the startup type it replaced, so Normal startup (or re-checking the service) restores it.
void disableService(SC_HANDLE scm,const Text& name){
    DWORD original=startType(scm,name);if(original==DWORD(-1)||original==SERVICE_DISABLED)return;
    Key k;wincheck(RegCreateKeyExW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\services").c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&k.h,nullptr)==ERROR_SUCCESS,L"Record service state");
    RegSetValueExW(k.h,name.c_str(),0,REG_DWORD,reinterpret_cast<const BYTE*>(&original),sizeof(original));
    Key d;if(RegCreateKeyExW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\servicesdate").c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&d.h,nullptr)==ERROR_SUCCESS){auto s=today();RegSetValueExW(d.h,name.c_str(),0,REG_SZ,reinterpret_cast<const BYTE*>(s.c_str()),DWORD((s.size()+1)*sizeof(wchar_t)));}
    setStart(scm,name,SERVICE_DISABLED);
}
void restoreService(SC_HANDLE scm,const Text& name){
    DWORD original=SERVICE_DEMAND_START,size=sizeof(original);
    bool recorded=RegGetValueW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\services").c_str(),name.c_str(),RRF_RT_REG_DWORD,nullptr,&original,&size)==ERROR_SUCCESS;
    if(!recorded&&startType(scm,name)!=SERVICE_DISABLED)return;
    setStart(scm,name,original);
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\services").c_str(),name.c_str());RegDeleteKeyValueW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\servicesdate").c_str(),name.c_str());
}
std::vector<std::pair<Text,Text>> win32Services(SC_HANDLE scm){
    std::vector<std::pair<Text,Text>> out;DWORD resume=0;std::vector<BYTE> buf(256*1024);
    for(;;){DWORD needed=0,count=0;BOOL ok=EnumServicesStatusExW(scm,SC_ENUM_PROCESS_INFO,SERVICE_WIN32,SERVICE_STATE_ALL,buf.data(),DWORD(buf.size()),&needed,&count,&resume,nullptr);
        if(!ok&&GetLastError()!=ERROR_MORE_DATA)break;auto e=reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
        for(DWORD i=0;i<count;++i)out.push_back({e[i].lpServiceName,e[i].lpDisplayName});if(ok||!count)break;}
    return out;
}
// Startup items: the StartupApproved state Windows Task Manager and msconfig share (byte 0: 2 enabled, 3 disabled).
void setStartupItems(bool enable){
    for(HKEY root:{HKEY_LOCAL_MACHINE,HKEY_CURRENT_USER}){Key run;if(RegOpenKeyExW(root,L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",0,KEY_READ,&run.h)!=ERROR_SUCCESS)continue;
        Key approved;if(RegCreateKeyExW(root,L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",0,nullptr,0,KEY_SET_VALUE,nullptr,&approved.h,nullptr)!=ERROR_SUCCESS)continue;
        for(DWORD i=0;i<1024;++i){wchar_t name[256]{};DWORD n=256;if(RegEnumValueW(run.h,i,name,&n,nullptr,nullptr,nullptr,nullptr)!=ERROR_SUCCESS)break;
            BYTE v[12]{BYTE(enable?2:3)};if(!enable){FILETIME ft{};GetSystemTimeAsFileTime(&ft);memcpy(v+4,&ft,sizeof(ft));}RegSetValueExW(approved.h,name,0,REG_BINARY,v,sizeof(v));}}
}
DWORD stateValue(const wchar_t* name,DWORD fallback){DWORD v=fallback,s=sizeof(v);RegGetValueW(HKEY_LOCAL_MACHINE,State,name,RRF_RT_REG_DWORD,nullptr,&v,&s);return v;}
void setStateValue(const wchar_t* name,DWORD v){Key k;if(RegCreateKeyExW(HKEY_LOCAL_MACHINE,State,0,nullptr,0,KEY_SET_VALUE,nullptr,&k.h,nullptr)==ERROR_SUCCESS)RegSetValueExW(k.h,name,0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),sizeof(v));}

struct Sheet{bool restart=false;};
Sheet* sheetOf(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void bindSheet(HWND h,LPARAM l){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);}
void changed(HWND h){PropSheet_Changed(GetParent(h),h);}
bool applying(LPARAM l){return reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY;}
void report(HWND h,const Failure& f){MessageBoxW(h,describe(f).c_str(),L"System Configuration",MB_ICONERROR);}

INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bindSheet(h,l);DWORD mode=stateValue(L"StartupMode",0);
        CheckRadioButton(h,2001,2003,2001+std::min<DWORD>(mode,2));CheckDlgButton(h,2004,stateValue(L"LoadServices",1));CheckDlgButton(h,2005,stateValue(L"LoadStartup",1));
        CheckDlgButton(h,2006,BST_CHECKED);EnableWindow(GetDlgItem(h,2006),FALSE);
        for(int id:{2004,2005})EnableWindow(GetDlgItem(h,id),mode==2);return TRUE;}
    if(m==WM_COMMAND&&HIWORD(w)==BN_CLICKED){bool selective=IsDlgButtonChecked(h,2003)==BST_CHECKED;for(int id:{2004,2005})EnableWindow(GetDlgItem(h,id),selective);changed(h);return TRUE;}
    if(m==WM_NOTIFY&&applying(l)){
        try{DWORD mode=IsDlgButtonChecked(h,2002)?1:IsDlgButtonChecked(h,2003)?2:0;
            bool services=mode==0||(mode==2&&IsDlgButtonChecked(h,2004)),startup=mode==0||(mode==2&&IsDlgButtonChecked(h,2005));
            if(mode!=stateValue(L"StartupMode",0)||DWORD(services)!=stateValue(L"LoadServices",1)||DWORD(startup)!=stateValue(L"LoadStartup",1)){
                Svc scm{OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT|SC_MANAGER_ENUMERATE_SERVICE)};wincheck(scm.h!=nullptr,L"Open service manager");
                for(auto& [name,display]:win32Services(scm.h)){if(essential(name))continue;if(services)restoreService(scm.h,name);else if(startType(scm.h,name)==SERVICE_AUTO_START)disableService(scm.h,name);}
                setStartupItems(startup);setStateValue(L"StartupMode",mode);setStateValue(L"LoadServices",services);setStateValue(L"LoadStartup",startup);sheetOf(h)->restart=true;}
            SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
        catch(const Failure& f){report(h,f);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}
    return FALSE;
}

// Boot: FreeLoader's freeldr.ini, the Orosi boot manager (entries in [Operating Systems], options per entry section).
Text bootIni(){wchar_t dir[MAX_PATH]{};GetSystemWindowsDirectoryW(dir,MAX_PATH);return (std::filesystem::path(dir).root_path()/L"freeldr.ini").wstring();}
Text profile(const Text& file,const Text& section,const wchar_t* key){std::array<wchar_t,2048> b{};GetPrivateProfileStringW(section.c_str(),key,L"",b.data(),DWORD(b.size()),file.c_str());return b.data();}
struct BootPage{std::vector<std::pair<Text,Text>> entries;Text file;};
const std::pair<int,const wchar_t*> bootFlags[]={{2108,L"/NOGUIBOOT"},{2109,L"/BOOTLOG"},{2110,L"/BASEVIDEO"},{2111,L"/SOS"}};
bool hasOption(const Text& options,const Text& flag){Text o=L" "+options+L" ",f=flag;std::transform(o.begin(),o.end(),o.begin(),towupper);std::transform(f.begin(),f.end(),f.begin(),towupper);
    return o.find(L" "+f+L" ")!=Text::npos||o.find(L" "+f+L":")!=Text::npos;}
Text withoutOption(const Text& options,const wchar_t* prefix){Text out;size_t i=0;while(i<options.size()){auto j=options.find(L' ',i);if(j==Text::npos)j=options.size();Text t=options.substr(i,j-i);
        if(!t.empty()&&_wcsnicmp(t.c_str(),prefix,wcslen(prefix))){if(!out.empty())out+=L" ";out+=t;}i=j+1;}return out;}
void showBootEntry(HWND h,BootPage& p){
    int i=int(SendDlgItemMessageW(h,2101,LB_GETCURSEL,0,0));bool ok=i>=0&&size_t(i)<p.entries.size();Text options=ok?profile(p.file,p.entries[i].first,L"Options"):Text{};
    bool safe=hasOption(options,L"/SAFEBOOT");CheckDlgButton(h,2104,safe);
    CheckRadioButton(h,2105,2107,hasOption(options,L"/SAFEBOOT:NETWORK")?2107:hasOption(options,L"/SAFEBOOT:MINIMAL(ALTERNATESHELL)")?2106:2105);
    for(int id:{2105,2106,2107})EnableWindow(GetDlgItem(h,id),safe);
    for(auto& [id,flag]:bootFlags)CheckDlgButton(h,id,hasOption(options,flag));
}
void fillBoot(HWND h,BootPage& p){
    SendDlgItemMessageW(h,2101,LB_RESETCONTENT,0,0);p.entries.clear();Text def=profile(p.file,L"FREELOADER",L"DefaultOS");
    std::vector<wchar_t> s(32768);GetPrivateProfileSectionW(L"Operating Systems",s.data(),DWORD(s.size()),p.file.c_str());int select=0;
    for(auto e=s.data();*e;e+=wcslen(e)+1){Text entry=e;auto eq=entry.find(L'=');if(eq==Text::npos)continue;Text key=entry.substr(0,eq),title=entry.substr(eq+1);
        if(title.size()>1&&title.front()==L'"'&&title.back()==L'"')title=title.substr(1,title.size()-2);
        bool isDefault=!_wcsicmp(key.c_str(),def.c_str());Text label=title+L" ("+key+L")"+(isDefault?L" : Current OS; Default OS":L"");
        if(isDefault)select=int(p.entries.size());p.entries.push_back({key,title});SendDlgItemMessageW(h,2101,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));}
    SendDlgItemMessageW(h,2101,LB_SETCURSEL,select,0);SetDlgItemTextW(h,2103,profile(p.file,L"FREELOADER",L"TimeOut").c_str());showBootEntry(h,p);
}
INT_PTR CALLBACK bootPage(HWND h,UINT m,WPARAM w,LPARAM l){
    auto page=reinterpret_cast<BootPage*>(GetPropW(h,L"OrosiBoot"));
    if(m==WM_INITDIALOG){bindSheet(h,l);page=new BootPage{{},bootIni()};SetPropW(h,L"OrosiBoot",page);
        if(GetFileAttributesW(page->file.c_str())==INVALID_FILE_ATTRIBUTES){SetDlgItemTextW(h,2112,(L"No boot configuration found at "+page->file).c_str());return TRUE;}
        fillBoot(h,*page);SetDlgItemTextW(h,2112,(L"Boot configuration: "+page->file+L". Changes take effect at the next restart.").c_str());return TRUE;}
    if(m==WM_DESTROY){delete page;RemovePropW(h,L"OrosiBoot");return FALSE;}
    if(!page)return FALSE;
    if(m==WM_COMMAND){int id=LOWORD(w);
        if(id==2101&&HIWORD(w)==LBN_SELCHANGE){showBootEntry(h,*page);return TRUE;}
        if(id==2102){int i=int(SendDlgItemMessageW(h,2101,LB_GETCURSEL,0,0));if(i>=0&&size_t(i)<page->entries.size()){
                WritePrivateProfileStringW(L"FREELOADER",L"DefaultOS",page->entries[i].first.c_str(),page->file.c_str());fillBoot(h,*page);SendDlgItemMessageW(h,2101,LB_SETCURSEL,i,0);sheetOf(h)->restart=true;}return TRUE;}
        if(id==2104){bool safe=IsDlgButtonChecked(h,2104);for(int r:{2105,2106,2107})EnableWindow(GetDlgItem(h,r),safe);}
        if((id>=2104&&id<=2111)||(id==2103&&HIWORD(w)==EN_CHANGE))changed(h);return TRUE;}
    if(m==WM_NOTIFY&&applying(l)){
        int i=int(SendDlgItemMessageW(h,2101,LB_GETCURSEL,0,0));
        if(i>=0&&size_t(i)<page->entries.size()){auto& key=page->entries[i].first;Text before=profile(page->file,key,L"Options"),o=withoutOption(before,L"/SAFEBOOT");
            for(auto& [id,flag]:bootFlags)o=withoutOption(o,flag);
            if(IsDlgButtonChecked(h,2104))o+=IsDlgButtonChecked(h,2107)?L" /SAFEBOOT:NETWORK":IsDlgButtonChecked(h,2106)?L" /SAFEBOOT:MINIMAL(ALTERNATESHELL)":L" /SAFEBOOT:MINIMAL";
            for(auto& [id,flag]:bootFlags)if(IsDlgButtonChecked(h,id))o+=Text(L" ")+flag;
            if(!o.empty()&&o.front()==L' ')o.erase(0,1);
            if(o!=before){if(!WritePrivateProfileStringW(key.c_str(),L"Options",o.c_str(),page->file.c_str())){report(h,Failure{L"Write boot options",GetLastError(),false});SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);return TRUE;}sheetOf(h)->restart=true;}}
        wchar_t t[8]{};GetDlgItemTextW(h,2103,t,8);Text timeout=t;
        if(!timeout.empty()&&timeout!=profile(page->file,L"FREELOADER",L"TimeOut")){
            if(timeout.size()>3){MessageBoxW(h,L"The timeout must be between 0 and 999 seconds.",L"System Configuration",MB_ICONWARNING);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);return TRUE;}
            WritePrivateProfileStringW(L"FREELOADER",L"TimeOut",timeout.c_str(),page->file.c_str());sheetOf(h)->restart=true;}
        SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
    return FALSE;
}

// Services: every Win32 service with its manufacturer; unchecked = disabled by msconfig (restorable).
Text manufacturer(const Text& service){
    Text key=L"SYSTEM\\CurrentControlSet\\Services\\"+service;wchar_t path[MAX_PATH*2]{};DWORD n=sizeof(path);
    if(RegGetValueW(HKEY_LOCAL_MACHINE,(key+L"\\Parameters").c_str(),L"ServiceDll",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,path,&n)!=ERROR_SUCCESS){n=sizeof(path);
        if(RegGetValueW(HKEY_LOCAL_MACHINE,key.c_str(),L"ImagePath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,path,&n)!=ERROR_SUCCESS)return {};}
    Text p=path;if(!p.empty()&&p[0]==L'"'){auto e=p.find(L'"',1);p=p.substr(1,e==Text::npos?Text::npos:e-1);}else{auto e=p.find(L".exe ");if(e==Text::npos)e=p.find(L".EXE ");if(e!=Text::npos)p=p.substr(0,e+4);}
    if(!_wcsnicmp(p.c_str(),L"\\SystemRoot\\",12))p=L"%SystemRoot%\\"+p.substr(12);
    wchar_t full[MAX_PATH*2]{};ExpandEnvironmentStringsW(p.c_str(),full,MAX_PATH*2);DWORD handle=0,size=GetFileVersionInfoSizeW(full,&handle);if(!size)return {};
    std::vector<BYTE> info(size);if(!GetFileVersionInfoW(full,0,size,info.data()))return {};
    struct Lang{WORD l,c;}*lang=nullptr;UINT len=0;if(!VerQueryValueW(info.data(),L"\\VarFileInfo\\Translation",reinterpret_cast<void**>(&lang),&len)||len<sizeof(Lang))return {};
    wchar_t q[64]{};swprintf_s(q,L"\\StringFileInfo\\%04x%04x\\CompanyName",lang->l,lang->c);LPWSTR company=nullptr;
    return VerQueryValueW(info.data(),q,reinterpret_cast<void**>(&company),&len)&&company?Text(company):Text{};
}
struct ServiceRow{Text name,display,maker,status,date;bool enabled;};
struct ServicesPage{std::vector<ServiceRow> rows;bool loading=false;};
void fillServices(HWND h,ServicesPage& p){
    HWND list=GetDlgItem(h,2201);p.loading=true;ListView_DeleteAllItems(list);bool hide=IsDlgButtonChecked(h,2202);int row=0;
    for(size_t i=0;i<p.rows.size();++i){auto& r=p.rows[i];if(hide&&r.maker.find(L"Microsoft")!=Text::npos)continue;
        LVITEMW it{LVIF_TEXT|LVIF_PARAM};it.iItem=row++;it.pszText=const_cast<LPWSTR>(r.display.c_str());it.lParam=LPARAM(i);int at=ListView_InsertItem(list,&it);
        ListView_SetItemText(list,at,1,const_cast<LPWSTR>(r.maker.c_str()));ListView_SetItemText(list,at,2,const_cast<LPWSTR>(r.status.c_str()));ListView_SetItemText(list,at,3,const_cast<LPWSTR>(r.date.c_str()));
        ListView_SetCheckState(list,at,r.enabled);}
    p.loading=false;
}
INT_PTR CALLBACK servicesPage(HWND h,UINT m,WPARAM w,LPARAM l){
    auto page=reinterpret_cast<ServicesPage*>(GetPropW(h,L"OrosiServices"));
    if(m==WM_INITDIALOG){bindSheet(h,l);page=new ServicesPage;SetPropW(h,L"OrosiServices",page);HWND list=GetDlgItem(h,2201);
        ListView_SetExtendedListViewStyle(list,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);
        const wchar_t* cols[]={L"Service",L"Manufacturer",L"Status",L"Date Disabled"};int widths[]={190,150,70,90};
        for(int i=0;i<4;++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(cols[i]);c.cx=widths[i];ListView_InsertColumn(list,i,&c);}
        Svc scm{OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT|SC_MANAGER_ENUMERATE_SERVICE)};
        if(scm.h){std::vector<BYTE> buf(256*1024);DWORD needed=0,count=0,resume=0;
            if(EnumServicesStatusExW(scm.h,SC_ENUM_PROCESS_INFO,SERVICE_WIN32,SERVICE_STATE_ALL,buf.data(),DWORD(buf.size()),&needed,&count,&resume,nullptr)||GetLastError()==ERROR_MORE_DATA){
                auto e=reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
                for(DWORD i=0;i<count;++i){ServiceRow r{e[i].lpServiceName,e[i].lpDisplayName,manufacturer(e[i].lpServiceName),
                        e[i].ServiceStatusProcess.dwCurrentState==SERVICE_RUNNING?L"Running":L"Stopped",{},startType(scm.h,e[i].lpServiceName)!=SERVICE_DISABLED};
                    wchar_t d[64]{};DWORD n=sizeof(d);if(RegGetValueW(HKEY_LOCAL_MACHINE,(Text(State)+L"\\servicesdate").c_str(),r.name.c_str(),RRF_RT_REG_SZ,nullptr,d,&n)==ERROR_SUCCESS)r.date=d;
                    page->rows.push_back(std::move(r));}}}
        std::sort(page->rows.begin(),page->rows.end(),[](auto& a,auto& b){return _wcsicmp(a.display.c_str(),b.display.c_str())<0;});
        fillServices(h,*page);return TRUE;}
    if(m==WM_DESTROY){delete page;RemovePropW(h,L"OrosiServices");return FALSE;}
    if(!page)return FALSE;
    if(m==WM_COMMAND&&HIWORD(w)==BN_CLICKED){int id=LOWORD(w);HWND list=GetDlgItem(h,2201);
        if(id==2202){fillServices(h,*page);return TRUE;}
        if(id==2203||id==2204){for(int i=0;i<ListView_GetItemCount(list);++i)ListView_SetCheckState(list,i,id==2203);changed(h);return TRUE;}}
    if(m==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);
        if(n->idFrom==2201&&n->code==LVN_ITEMCHANGED&&!page->loading){auto c=reinterpret_cast<NMLISTVIEW*>(l);if((c->uChanged&LVIF_STATE)&&((c->uNewState^c->uOldState)&LVIS_STATEIMAGEMASK))changed(h);return TRUE;}
        if(n->code==PSN_APPLY){HWND list=GetDlgItem(h,2201);
            try{Svc scm{OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT)};wincheck(scm.h!=nullptr,L"Open service manager");
                for(int i=0;i<ListView_GetItemCount(list);++i){LVITEMW it{LVIF_PARAM};it.iItem=i;ListView_GetItem(list,&it);auto& r=page->rows[size_t(it.lParam)];bool on=ListView_GetCheckState(list,i)!=FALSE;
                    if(on==r.enabled)continue;if(on)restoreService(scm.h,r.name);else disableService(scm.h,r.name);r.enabled=on;sheetOf(h)->restart=true;}
                if(sheetOf(h)->restart)setStateValue(L"StartupMode",2);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){report(h,f);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}}
    return FALSE;
}
INT_PTR CALLBACK startupPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bindSheet(h,l);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==2301){ShellExecuteW(h,L"open",L"taskmgr.exe",L"/0 /startup",nullptr,SW_SHOWNORMAL);return TRUE;}
    return FALSE;
}
struct Tool{const wchar_t* name;const wchar_t* description;const wchar_t* program;const wchar_t* args;};
const Tool tools[]={
    {L"About Windows",L"Display Windows version information.",L"winver.exe",L""},
    {L"Change UAC Settings",L"Change User Account Control settings.",L"UserAccountControlSettings.exe",L""},
    {L"Security and Maintenance",L"View alerts and messages about your computer.",L"control.exe",L"wscui.cpl"},
    {L"Computer Management",L"View and configure system settings and components.",L"mmc.exe",L"compmgmt.msc"},
    {L"System Information",L"View advanced information about hardware and software settings.",L"msinfo32.exe",L""},
    {L"Event Viewer",L"View monitoring and troubleshooting messages.",L"eventvwr.exe",L""},
    {L"Programs",L"Launch, add or remove programs and Windows components.",L"control.exe",L"appwiz.cpl"},
    {L"System Properties",L"View basic information about your computer system settings.",L"control.exe",L"sysdm.cpl"},
    {L"Internet Options",L"View Internet Properties.",L"control.exe",L"inetcpl.cpl"},
    {L"Internet Protocol Configuration",L"View and configure network address settings.",L"cmd.exe",L"/k ipconfig.exe"},
    {L"Performance Monitor",L"Monitor the performance of local or remote computers.",L"perfmon.exe",L""},
    {L"Resource Monitor",L"Monitor the performance and resource usage of the local computer.",L"resmon.exe",L""},
    {L"Task Manager",L"View details about programs and processes running on your computer.",L"taskmgr.exe",L""},
    {L"Command Prompt",L"Open a command prompt window.",L"cmd.exe",L""},
    {L"Registry Editor",L"Make changes to the Windows registry.",L"regedit.exe",L""},
    {L"Remote Assistance",L"Receive help from (or offer help to) a friend over the Internet.",L"msra.exe",L""},
    {L"System Restore",L"Restore your computer system to an earlier state.",L"rstrui.exe",L""}};
INT_PTR CALLBACK toolsPage(HWND h,UINT m,WPARAM w,LPARAM l){
    HWND list=GetDlgItem(h,2401);
    if(m==WM_INITDIALOG){bindSheet(h,l);ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);
        LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(L"Tool Name");c.cx=170;ListView_InsertColumn(list,0,&c);c.pszText=const_cast<LPWSTR>(L"Description");c.cx=330;ListView_InsertColumn(list,1,&c);
        for(int i=0;i<int(std::size(tools));++i){LVITEMW it{LVIF_TEXT};it.iItem=i;it.pszText=const_cast<LPWSTR>(tools[i].name);ListView_InsertItem(list,&it);ListView_SetItemText(list,i,1,const_cast<LPWSTR>(tools[i].description));}
        ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);return TRUE;}
    auto chosen=[&]{int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);return i>=0&&i<int(std::size(tools))?&tools[i]:nullptr;};
    if(m==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);
        if(n->idFrom==2401&&n->code==LVN_ITEMCHANGED){if(auto t=chosen()){wchar_t sys[MAX_PATH]{};GetSystemDirectoryW(sys,MAX_PATH);
                SetDlgItemTextW(h,2402,(Text(sys)+L"\\"+t->program+(*t->args?Text(L" ")+t->args:Text{})).c_str());}return TRUE;}
        if(n->idFrom==2401&&n->code==NM_DBLCLK){SendMessageW(h,WM_COMMAND,2403,0);return TRUE;}}
    if(m==WM_COMMAND&&LOWORD(w)==2403){if(auto t=chosen())ShellExecuteW(h,L"open",t->program,*t->args?t->args:nullptr,nullptr,SW_SHOWNORMAL);return TRUE;}
    return FALSE;
}
void offerRestart(){
    if(MessageBoxW(nullptr,L"You may need to restart your computer to apply these changes.\n\nRestart now? Choose No to exit without restart.",L"System Configuration",MB_YESNO|MB_ICONINFORMATION|MB_DEFBUTTON2)!=IDYES)return;
    HANDLE token=nullptr;if(OpenProcessToken(GetCurrentProcess(),TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY,&token)){TOKEN_PRIVILEGES tp{1};LookupPrivilegeValueW(nullptr,SE_SHUTDOWN_NAME,&tp.Privileges[0].Luid);
        tp.Privileges[0].Attributes=SE_PRIVILEGE_ENABLED;AdjustTokenPrivileges(token,FALSE,&tp,0,nullptr,nullptr);CloseHandle(token);}
    ExitWindowsEx(EWX_REBOOT,SHTDN_REASON_MAJOR_OPERATINGSYSTEM|SHTDN_REASON_MINOR_RECONFIG|SHTDN_REASON_FLAG_PLANNED);
}
}
int showConfiguration(){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_LISTVIEW_CLASSES|ICC_STANDARD_CLASSES};InitCommonControlsEx(&cc);
    Sheet sheet;DLGPROC procs[]={generalPage,bootPage,servicesPage,startupPage,toolsPage};PROPSHEETPAGEW pages[5]{};
    for(int i=0;i<5;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(20+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&sheet);}
    PROPSHEETHEADERW h{sizeof(h)};h.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP|PSH_USEHICON;h.hInstance=GetModuleHandleW(nullptr);h.hIcon=LoadIconW(h.hInstance,MAKEINTRESOURCEW(1));
    h.pszCaption=L"System Configuration";h.nPages=5;h.ppsp=pages;
    PropertySheetW(&h);if(sheet.restart)offerRestart();return 0;
}
}
