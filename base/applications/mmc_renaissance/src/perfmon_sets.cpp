// Orosi: Performance Monitor's Data Collector Sets: the user-defined sets that the Performance Logs & Alerts
// service (base/services/pla) runs, their store, the "Create new Data Collector Set" wizard and the
// properties of a set and of its performance counter collector. Language: C++20.
//
// Store (written here by administrators, read by the service; see plasvc.c), which the service creates
// administrators-only: HKLM\SOFTWARE\Orosi\PLA\Sets\<name> with Description, Template, RootPath (REG_EXPAND_SZ),
// Duration, Run, Collector, Interval, Format and Counters (REG_MULTI_SZ); the service reports the state in
// HKLM\SOFTWARE\Orosi\PLA\Status\<name>: State, Output, Error, Reason.
#include "perfmon.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <cwchar>
namespace orosi::perfmon {
namespace {
constexpr DWORD RescanControl=128;
const wchar_t SetsPath[]=L"SOFTWARE\\Orosi\\PLA\\Sets";
const wchar_t StatusPath[]=L"SOFTWARE\\Orosi\\PLA\\Status";

struct Key{HKEY h{};~Key(){if(h)RegCloseKey(h);}};
bool openKey(const Text& path,REGSAM access,Key& k){return RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,access,&k.h)==ERROR_SUCCESS;}
Text regString(HKEY k,const wchar_t* value,const Text& fallback=Text()){
    DWORD type=0,size=0;if(RegQueryValueExW(k,value,nullptr,&type,nullptr,&size)||(type!=REG_SZ&&type!=REG_EXPAND_SZ))return fallback;
    Text v(size/sizeof(wchar_t)+1,L'\0');if(RegQueryValueExW(k,value,nullptr,&type,reinterpret_cast<BYTE*>(v.data()),&size))return fallback;
    v.resize(wcsnlen(v.c_str(),v.size()));return v;}
DWORD regDword(HKEY k,const wchar_t* value,DWORD fallback){DWORD d=0,size=sizeof(d),type=0;return RegQueryValueExW(k,value,nullptr,&type,reinterpret_cast<BYTE*>(&d),&size)||type!=REG_DWORD?fallback:d;}
void setString(HKEY k,const wchar_t* value,const Text& v,DWORD type=REG_SZ){
    if(LONG r=RegSetValueExW(k,value,0,type,reinterpret_cast<const BYTE*>(v.c_str()),DWORD((v.size()+1)*sizeof(wchar_t))))throw Failure{L"Save the data collector set",DWORD(r),false};}
void setDword(HKEY k,const wchar_t* value,DWORD v){
    if(LONG r=RegSetValueExW(k,value,0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),sizeof(v)))throw Failure{L"Save the data collector set",DWORD(r),false};}

struct Service{SC_HANDLE scm{},svc{};~Service(){if(svc)CloseServiceHandle(svc);if(scm)CloseServiceHandle(scm);}};
bool serviceRunning(){
    Service s;s.scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);if(!s.scm)return false;
    s.svc=OpenServiceW(s.scm,L"pla",SERVICE_QUERY_STATUS);if(!s.svc)return false;
    SERVICE_STATUS st{};return QueryServiceStatus(s.svc,&st)&&st.dwCurrentState==SERVICE_RUNNING;}
// Starts the service when it is stopped (the named set keeps its request) or asks the running one to rescan.
void contactService(const Text& startSet){
    Service s;s.scm=OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);wincheck(s.scm!=nullptr,L"Open the service control manager");
    s.svc=OpenServiceW(s.scm,L"pla",SERVICE_START|SERVICE_QUERY_STATUS|SERVICE_USER_DEFINED_CONTROL);wincheck(s.svc!=nullptr,L"Open the Performance Logs & Alerts service");
    SERVICE_STATUS st{};wincheck(QueryServiceStatus(s.svc,&st),L"Query the Performance Logs & Alerts service");
    if(st.dwCurrentState==SERVICE_RUNNING){wincheck(ControlService(s.svc,RescanControl,&st),L"Signal the Performance Logs & Alerts service");return;}
    if(st.dwCurrentState==SERVICE_STOPPED){const wchar_t* args[]={startSet.c_str()};
        wincheck(StartServiceW(s.svc,startSet.empty()?0:1,startSet.empty()?nullptr:args)||GetLastError()==ERROR_SERVICE_ALREADY_RUNNING,L"Start the Performance Logs & Alerts service");}
    for(int i=0;i<100;++i){if(!QueryServiceStatus(s.svc,&st)||st.dwCurrentState==SERVICE_RUNNING||st.dwCurrentState==SERVICE_STOPPED)break;Sleep(100);}
    if(st.dwCurrentState!=SERVICE_RUNNING)throw Failure{L"Start the Performance Logs & Alerts service",st.dwWin32ExitCode?st.dwWin32ExitCode:ERROR_SERVICE_REQUEST_TIMEOUT,false};
}

// The templates Windows 11 offers; the Orosi sets collect their performance counters.
struct Template{const wchar_t* name;const wchar_t* description;int interval;int duration;std::vector<const wchar_t*> counters;};
const std::vector<Template>& templates(){
    static const std::vector<Template> list={
        {L"Basic",L"Create a basic Data Collector Set. You can edit this later by viewing its properties.",15,0,
            {L"\\Processor(_Total)\\% Processor Time",L"\\Processor(_Total)\\% User Time",L"\\Processor(_Total)\\% Privileged Time",L"\\Processor(_Total)\\Interrupts/sec",
             L"\\Memory\\Available MBytes",L"\\Memory\\% Committed Bytes In Use"}},
        {L"System Diagnostics",L"Generate a report detailing the status of local hardware resources, system response times, and processes on the local computer, along with system information and configuration data.",1,60,
            {L"\\Processor(_Total)\\% Processor Time",L"\\Memory\\Available MBytes",L"\\Memory\\Pages/sec",L"\\Memory\\% Committed Bytes In Use",
             L"\\PhysicalDisk(_Total)\\% Disk Time",L"\\PhysicalDisk(_Total)\\Avg. Disk Queue Length",L"\\LogicalDisk(_Total)\\% Free Space"}},
        {L"System Performance",L"Generate a report detailing the status of local hardware resources, system response times, and processes on the local computer. Use this information to identify possible causes of performance issues.",1,60,
            {L"\\Processor(_Total)\\% Processor Time",L"\\Processor(_Total)\\% Privileged Time",L"\\Processor(_Total)\\% User Time",L"\\Memory\\Available MBytes",
             L"\\Memory\\Page Faults/sec",L"\\Memory\\Pages/sec",L"\\PhysicalDisk(_Total)\\% Disk Time",L"\\PhysicalDisk(_Total)\\Disk Bytes/sec",
             L"\\LogicalDisk(_Total)\\% Free Space",L"\\LogicalDisk(_Total)\\Free Megabytes"}}};
    return list;
}

const wchar_t* unitNames[]={L"Seconds",L"Minutes",L"Hours"};
const int unitSeconds[]={1,60,3600};
void fillUnits(HWND combo,int seconds,HWND edit){
    for(auto u:unitNames)SendMessageW(combo,CB_ADDSTRING,0,LPARAM(u));
    int unit=seconds&&seconds%3600==0?2:(seconds&&seconds%60==0?1:0);SendMessageW(combo,CB_SETCURSEL,unit,0);
    SetWindowTextW(edit,std::to_wstring(seconds/unitSeconds[unit]).c_str());}
int readSeconds(HWND edit,HWND combo){
    wchar_t t[16]{};GetWindowTextW(edit,t,16);int unit=int(SendMessageW(combo,CB_GETCURSEL,0,0));if(unit<0||unit>2)unit=0;
    return int(std::wcstol(t,nullptr,10))*unitSeconds[unit];}

// Add Counters reused for a set: the chosen counters as paths, local ones without the computer.
void addCounters(HWND owner,std::vector<Text>& counters){
    Chart picked;picked.settings.allowDuplicates=false;
    if(!addCountersDialog(owner,picked))return;
    Text local=localMachine();
    for(auto& s:picked.series){Text p=s.path();if(!_wcsicmp(s.machine.c_str(),local.c_str()))p=p.substr(s.machine.size());
        bool dup=false;for(auto& c:counters)if(!_wcsicmp(c.c_str(),p.c_str()))dup=true;if(!dup)counters.push_back(p);}
}
void fillCounters(HWND list,const std::vector<Text>& counters){
    SendMessageW(list,LB_RESETCONTENT,0,0);int wide=0;HDC dc=GetDC(list);auto old=SelectObject(dc,HFONT(SendMessageW(list,WM_GETFONT,0,0)));
    for(auto& c:counters){SendMessageW(list,LB_ADDSTRING,0,LPARAM(c.c_str()));SIZE sz{};GetTextExtentPoint32W(dc,c.c_str(),int(c.size()),&sz);wide=std::max<int>(wide,sz.cx+8);}
    SelectObject(dc,old);ReleaseDC(list,dc);SendMessageW(list,LB_SETHORIZONTALEXTENT,wide,0);
    EnableWindow(GetDlgItem(GetParent(list),GetDlgCtrlID(list)+2),FALSE);}   // Remove waits for a selection
// Remove (the list's id + 2) follows the selection of the counter list
void selectionChanged(HWND list){EnableWindow(GetDlgItem(GetParent(list),GetDlgCtrlID(list)+2),SendMessageW(list,LB_GETSELCOUNT,0,0)>0);}
void removeSelected(HWND list,std::vector<Text>& counters){
    int n=int(SendMessageW(list,LB_GETSELCOUNT,0,0));if(n<=0)return;std::vector<int> rows(size_t(n),0);SendMessageW(list,LB_GETSELITEMS,n,LPARAM(rows.data()));
    std::sort(rows.rbegin(),rows.rend());for(int r:rows)if(size_t(r)<counters.size())counters.erase(counters.begin()+r);fillCounters(list,counters);}
bool browseFolder(HWND owner,Text& path){
    BROWSEINFOW bi{};bi.hwndOwner=owner;bi.lpszTitle=L"Select the root directory for the data collector set.";bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id=SHBrowseForFolderW(&bi);if(!id)return false;wchar_t p[MAX_PATH]{};bool ok=SHGetPathFromIDListW(id,p);CoTaskMemFree(id);if(ok)path=p;return ok;}
void boldTitle(HWND page,int id,HFONT& bold){
    if(!bold){LOGFONTW lf{};GetObjectW(HFONT(SendMessageW(page,WM_GETFONT,0,0)),sizeof(lf),&lf);lf.lfHeight=lf.lfHeight*3/2;bold=CreateFontIndirectW(&lf);}
    SendDlgItemMessageW(page,id,WM_SETFONT,WPARAM(bold),FALSE);}
void msgResult(HWND h,LONG_PTR v){SetWindowLongPtrW(h,DWLP_MSGRESULT,v);}

// ---------------------------------------------------------------------------------------------------------
// The wizard.
enum WizId{WName=10601,WTemplate=10602,WManual=10603,WTemplates=10701,WTemplateText=10702,WLogs=10801,WCounterLog=10802,
    WCounters=10901,WAdd=10902,WRemove=10903,WInterval=10904,WUnits=10905,WRoot=15001,WBrowse=15002,WOpenProps=15102,WStartNow=15103,WSaveClose=15104};
struct Wizard{CollectorSet& set;int& action;bool fromTemplate=true;int templateIndex=0;std::vector<Text> counters;int interval=15;Text root;bool rootTouched=false;bool finished=false;HFONT bold{};};
int pageOf(HWND h){for(int id:{WName,WTemplates,WLogs,WCounters,WRoot,WOpenProps})if(GetDlgItem(h,id))return id;return 0;}

INT_PTR CALLBACK wizardProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto* z=reinterpret_cast<Wizard*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){z=reinterpret_cast<Wizard*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(z));
        boldTitle(h,GetDlgItem(h,10600)?10600:GetDlgItem(h,10700)?10700:GetDlgItem(h,10800)?10800:GetDlgItem(h,10900)?10900:GetDlgItem(h,15000)?15000:15100,z->bold);
        switch(pageOf(h)){
        case WName:SetDlgItemTextW(h,WName,L"New Data Collector Set");CheckRadioButton(h,WTemplate,WManual,WTemplate);break;
        case WTemplates:for(auto& t:templates())SendDlgItemMessageW(h,WTemplates,LB_ADDSTRING,0,LPARAM(t.name));
            SendDlgItemMessageW(h,WTemplates,LB_SETCURSEL,0,0);SetDlgItemTextW(h,WTemplateText,templates()[0].description);break;
        case WLogs:CheckRadioButton(h,WLogs,WLogs,WLogs);break;
        case WCounters:fillUnits(GetDlgItem(h,WUnits),z->interval,GetDlgItem(h,WInterval));break;
        case WOpenProps:CheckRadioButton(h,WOpenProps,WSaveClose,WSaveClose);break;
        }
        return TRUE;}
    if(!z)return FALSE;
    if(m==WM_CTLCOLORSTATIC&&GetDlgCtrlID(HWND(l))%100==0){   // the page heading, in the Windows 11 instruction blue
        HDC dc=HDC(w);SetTextColor(dc,RGB(0,51,153));SetBkMode(dc,TRANSPARENT);return INT_PTR(GetSysColorBrush(COLOR_3DFACE));}
    if(m==WM_COMMAND){
        switch(LOWORD(w)){
        case WTemplates:if(HIWORD(w)==LBN_SELCHANGE){int i=int(SendDlgItemMessageW(h,WTemplates,LB_GETCURSEL,0,0));if(i>=0&&size_t(i)<templates().size())SetDlgItemTextW(h,WTemplateText,templates()[size_t(i)].description);}return TRUE;
        case WAdd:addCounters(GetParent(h),z->counters);fillCounters(GetDlgItem(h,WCounters),z->counters);return TRUE;
        case WRemove:removeSelected(GetDlgItem(h,WCounters),z->counters);return TRUE;
        case WCounters:if(HIWORD(w)==LBN_SELCHANGE)selectionChanged(GetDlgItem(h,WCounters));return TRUE;
        case WBrowse:{Text p;if(browseFolder(GetParent(h),p)){SetDlgItemTextW(h,WRoot,p.c_str());z->rootTouched=true;}return TRUE;}
        case WRoot:if(HIWORD(w)==EN_CHANGE&&IsWindowVisible(h))z->rootTouched=true;return TRUE;
        }
        return FALSE;}
    if(m!=WM_NOTIFY)return FALSE;
    auto* n=reinterpret_cast<NMHDR*>(l);int page=pageOf(h);
    // reads and checks the page being left (Next or Finish); false keeps the page
    auto warn=[&](const wchar_t* text){MessageBoxW(GetParent(h),text,L"Data Collector Set",MB_ICONWARNING);return false;};
    auto capture=[&](bool finishing)->bool{
        if(page==WName){
            wchar_t name[256]{};GetDlgItemTextW(h,WName,name,256);Text t=name;
            if(!validSetName(t))return warn(L"The name is not valid. A data collector set name cannot be empty or contain \\ / : * ? \" < > |.");
            CollectorSet existing;if(loadCollectorSet(t,existing))return warn(L"A data collector set with this name already exists.");
            z->set.name=t;z->fromTemplate=IsDlgButtonChecked(h,WTemplate)==BST_CHECKED;}
        else if(page==WTemplates){int i=int(SendDlgItemMessageW(h,WTemplates,LB_GETCURSEL,0,0));z->templateIndex=i<0?0:i;}
        else if(page==WLogs){if(IsDlgButtonChecked(h,WCounterLog)!=BST_CHECKED)return warn(L"Select the data to include.");
            if(finishing&&z->counters.empty())return warn(L"Add at least one performance counter.");}
        else if(page==WCounters){
            if(z->counters.empty())return warn(L"Add at least one performance counter.");
            int s=readSeconds(GetDlgItem(h,WInterval),GetDlgItem(h,WUnits));if(s<=0)return warn(L"The sample interval must be at least one second.");
            z->interval=s;}
        else if(page==WRoot){wchar_t p[MAX_PATH]{};GetDlgItemTextW(h,WRoot,p,MAX_PATH);if(!*p)return warn(L"Enter the root directory.");z->root=p;}
        else if(page==WOpenProps)z->action=IsDlgButtonChecked(h,WStartNow)==BST_CHECKED?1:(IsDlgButtonChecked(h,WOpenProps)==BST_CHECKED?0:2);
        return true;};
    switch(n->code){
    case PSN_SETACTIVE:
        if(page==WRoot&&!z->rootTouched)SetDlgItemTextW(h,WRoot,defaultSetRoot(z->set.name).c_str());
        if(page==WCounters)fillCounters(GetDlgItem(h,WCounters),z->counters);
        // as on Windows 11: Finish is offered from the second page on
        PropSheet_SetWizButtons(GetParent(h),page==WName?PSWIZB_NEXT|PSWIZB_DISABLEDFINISH:(page==WOpenProps?PSWIZB_BACK|PSWIZB_FINISH:PSWIZB_BACK|PSWIZB_NEXT|PSWIZB_FINISH));
        msgResult(h,0);return TRUE;
    case PSN_WIZNEXT:
        if(!capture(false)){msgResult(h,-1);return TRUE;}
        msgResult(h,page==WName?(z->fromTemplate?107:108):page==WLogs?109:page==WRoot?151:150);return TRUE;
    case PSN_WIZBACK:{
        int back=page==WTemplates||page==WLogs?106:page==WCounters?108:page==WRoot?(z->fromTemplate?107:109):page==WOpenProps?150:0;
        msgResult(h,back);return TRUE;}
    case PSN_WIZFINISH:{
        if(!capture(true)){msgResult(h,TRUE);return TRUE;}  // nonzero keeps the wizard open
        auto& s=z->set;s.root=z->root.empty()?defaultSetRoot(s.name):z->root;
        if(z->fromTemplate){auto& t=templates()[size_t(std::clamp<int>(z->templateIndex,0,int(templates().size())-1))];
            s.templateName=t.name;s.interval=t.interval;s.duration=t.duration;s.counters.assign(t.counters.begin(),t.counters.end());}
        else{s.templateName.clear();s.interval=z->interval;s.duration=0;s.counters=z->counters;}
        z->finished=true;msgResult(h,0);return TRUE;}
    }
    return FALSE;
}

// ---------------------------------------------------------------------------------------------------------
// Set and collector properties.
enum PropId{PName=15201,PDescription=15202,PTemplate=15203,PRoot=15301,PRootBrowse=15302,PExample=15303,PDurationOn=15401,PDuration=15402,PDurationUnits=15403,
    CCounters=15501,CAdd=15502,CRemove=15503,CFormat=15504,CInterval=15505,CUnits=15506};
struct SetSheet{CollectorSet edit;bool applied=false;};
void changed(HWND page){if(IsWindowVisible(page))PropSheet_Changed(GetParent(page),page);}
Text exampleDir(const Text& root){wchar_t e[MAX_PATH]{};ExpandEnvironmentStringsW(root.c_str(),e,MAX_PATH);wchar_t c[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(c,&n);
    SYSTEMTIME t{};GetLocalTime(&t);wchar_t tail[64];swprintf(tail,64,L"\\%ls_%04u%02u%02u-000001",c,unsigned(t.wYear),unsigned(t.wMonth),unsigned(t.wDay));return Text(e)+tail;}

INT_PTR CALLBACK setPageProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto* p=reinterpret_cast<SetSheet*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){p=reinterpret_cast<SetSheet*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(p));auto& s=p->edit;
        if(GetDlgItem(h,PName)){SetDlgItemTextW(h,PName,s.name.c_str());SetDlgItemTextW(h,PDescription,s.description.c_str());SetDlgItemTextW(h,PTemplate,L"SYSTEM");}   // Run As: the service runs every set as LocalSystem
        if(GetDlgItem(h,PRoot)){SetDlgItemTextW(h,PRoot,s.root.c_str());SetDlgItemTextW(h,PExample,exampleDir(s.root).c_str());}
        if(GetDlgItem(h,PDurationOn)){CheckDlgButton(h,PDurationOn,s.duration?BST_CHECKED:BST_UNCHECKED);fillUnits(GetDlgItem(h,PDurationUnits),s.duration?s.duration:60,GetDlgItem(h,PDuration));
            EnableWindow(GetDlgItem(h,PDuration),s.duration!=0);EnableWindow(GetDlgItem(h,PDurationUnits),s.duration!=0);}
        if(GetDlgItem(h,CCounters)){fillCounters(GetDlgItem(h,CCounters),s.counters);
            SendDlgItemMessageW(h,CFormat,CB_ADDSTRING,0,LPARAM(L"Comma Separated"));SendDlgItemMessageW(h,CFormat,CB_ADDSTRING,0,LPARAM(L"Tab Separated"));
            SendDlgItemMessageW(h,CFormat,CB_SETCURSEL,s.tsv?1:0,0);fillUnits(GetDlgItem(h,CUnits),s.interval,GetDlgItem(h,CInterval));}
        return TRUE;}
    if(!p)return FALSE;
    auto& s=p->edit;
    if(m==WM_COMMAND){int code=HIWORD(w);
        switch(LOWORD(w)){
        case PDescription:case PRoot:case PDuration:case CInterval:if(code==EN_CHANGE){changed(h);if(LOWORD(w)==PRoot){wchar_t r[MAX_PATH]{};GetDlgItemTextW(h,PRoot,r,MAX_PATH);SetDlgItemTextW(h,PExample,exampleDir(r).c_str());}}return TRUE;
        case PDurationUnits:case CFormat:case CUnits:if(code==CBN_SELCHANGE)changed(h);return TRUE;
        case PDurationOn:{bool on=IsDlgButtonChecked(h,PDurationOn)==BST_CHECKED;EnableWindow(GetDlgItem(h,PDuration),on);EnableWindow(GetDlgItem(h,PDurationUnits),on);changed(h);return TRUE;}
        case PRootBrowse:{Text f;if(browseFolder(GetParent(h),f))SetDlgItemTextW(h,PRoot,f.c_str());return TRUE;}
        case CAdd:addCounters(GetParent(h),s.counters);fillCounters(GetDlgItem(h,CCounters),s.counters);changed(h);return TRUE;
        case CRemove:removeSelected(GetDlgItem(h,CCounters),s.counters);changed(h);return TRUE;
        case CCounters:if(code==LBN_SELCHANGE)selectionChanged(GetDlgItem(h,CCounters));return TRUE;
        }
        return FALSE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_KILLACTIVE){
        if(GetDlgItem(h,CCounters)&&(s.counters.empty()||readSeconds(GetDlgItem(h,CInterval),GetDlgItem(h,CUnits))<=0)){
            MessageBoxW(GetParent(h),s.counters.empty()?L"Add at least one performance counter.":L"The sample interval must be at least one second.",L"Data Collector Set",MB_ICONWARNING);msgResult(h,TRUE);return TRUE;}
        msgResult(h,FALSE);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){
        if(GetDlgItem(h,PDescription)){Text d(4096,L'\0');d.resize(GetDlgItemTextW(h,PDescription,d.data(),4096));s.description=d;}
        if(GetDlgItem(h,PRoot)){wchar_t r[MAX_PATH]{};GetDlgItemTextW(h,PRoot,r,MAX_PATH);if(*r)s.root=r;}
        if(GetDlgItem(h,PDurationOn))s.duration=IsDlgButtonChecked(h,PDurationOn)==BST_CHECKED?std::max(1,readSeconds(GetDlgItem(h,PDuration),GetDlgItem(h,PDurationUnits))):0;
        if(GetDlgItem(h,CCounters)){s.tsv=SendDlgItemMessageW(h,CFormat,CB_GETCURSEL,0,0)==1;s.interval=std::max(1,readSeconds(GetDlgItem(h,CInterval),GetDlgItem(h,CUnits)));}
        p->applied=true;msgResult(h,PSNRET_NOERROR);return TRUE;}
    return FALSE;
}
bool sheet(HWND owner,CollectorSet& set,std::initializer_list<int> ids,const Text& caption){
    SetSheet p{set};std::vector<PROPSHEETPAGEW> pages;
    for(int id:ids){PROPSHEETPAGEW pg{};pg.dwSize=sizeof(pg);pg.hInstance=GetModuleHandleW(nullptr);pg.pszTemplate=MAKEINTRESOURCEW(id);pg.pfnDlgProc=setPageProc;pg.lParam=LPARAM(&p);pages.push_back(pg);}
    PROPSHEETHEADERW sh{};sh.dwSize=sizeof(sh);sh.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP|PSH_USECALLBACK;sh.pfnCallback=centeredSheet;sh.hwndParent=owner;sh.hInstance=GetModuleHandleW(nullptr);
    sh.pszCaption=caption.c_str();sh.nPages=UINT(pages.size());sh.ppsp=pages.data();PropertySheetW(&sh);
    if(p.applied)set=p.edit;return p.applied;
}
}

// ---------------------------------------------------------------------------------------------------------
bool validSetName(const Text& name){
    if(name.empty()||name.size()>200||name.back()==L'.'||name.back()==L' '||name.front()==L' ')return false;
    return name.find_first_of(L"\\/:*?\"<>|")==Text::npos;}
Text defaultSetRoot(const Text& name){return L"%systemdrive%\\PerfLogs\\Admin\\"+name;}
Text expandedRoot(const CollectorSet& set){wchar_t e[MAX_PATH]{};if(!ExpandEnvironmentStringsW(set.root.c_str(),e,MAX_PATH))return set.root;return e;}

std::vector<Text> collectorSets(){
    std::vector<Text> names;Key k;if(!openKey(SetsPath,KEY_ENUMERATE_SUB_KEYS,k))return names;
    wchar_t name[256];for(DWORD i=0,len=256;!RegEnumKeyExW(k.h,i,name,&len,nullptr,nullptr,nullptr,nullptr);++i,len=256)names.emplace_back(name);
    std::sort(names.begin(),names.end(),[](const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;});return names;}

bool loadCollectorSet(const Text& name,CollectorSet& set){
    Key k;if(!validSetName(name)||!openKey(Text(SetsPath)+L"\\"+name,KEY_QUERY_VALUE,k))return false;
    set=CollectorSet{};set.name=name;set.description=regString(k.h,L"Description");set.templateName=regString(k.h,L"Template");
    set.root=regString(k.h,L"RootPath",defaultSetRoot(name));set.duration=int(regDword(k.h,L"Duration",0));
    set.collector=regString(k.h,L"Collector",L"DataCollector01");set.interval=std::max(1,int(regDword(k.h,L"Interval",15)));
    set.tsv=!_wcsicmp(regString(k.h,L"Format",L"CSV").c_str(),L"TSV");
    DWORD type=0,size=0;if(!RegQueryValueExW(k.h,L"Counters",nullptr,&type,nullptr,&size)&&type==REG_MULTI_SZ&&size){
        std::vector<wchar_t> list(size/sizeof(wchar_t)+2,L'\0');
        if(!RegQueryValueExW(k.h,L"Counters",nullptr,&type,reinterpret_cast<BYTE*>(list.data()),&size))
            for(const wchar_t* p=list.data();*p;p+=wcslen(p)+1)set.counters.emplace_back(p);}
    return true;}

void saveCollectorSet(const CollectorSet& set){
    if(!validSetName(set.name))throw Failure{L"Save the data collector set",ERROR_INVALID_NAME,false};
    { Key sets;if(!openKey(SetsPath,KEY_CREATE_SUB_KEY,sets))contactService(Text()); }   // the service creates the store with its access rights
    Key sets;if(!openKey(SetsPath,KEY_CREATE_SUB_KEY,sets))throw Failure{L"Open the data collector set store",ERROR_ACCESS_DENIED,false};
    Key k;if(LONG r=RegCreateKeyExW(sets.h,set.name.c_str(),0,nullptr,0,KEY_SET_VALUE|KEY_QUERY_VALUE,nullptr,&k.h,nullptr))throw Failure{L"Save the data collector set",DWORD(r),false};
    setString(k.h,L"Description",set.description);setString(k.h,L"Template",set.templateName);setString(k.h,L"RootPath",set.root,REG_EXPAND_SZ);
    setDword(k.h,L"Duration",DWORD(set.duration));setString(k.h,L"Collector",set.collector);setDword(k.h,L"Interval",DWORD(set.interval));
    setString(k.h,L"Format",set.tsv?L"TSV":L"CSV");
    Text multi;for(auto& c:set.counters){multi+=c;multi.push_back(L'\0');}multi.push_back(L'\0');
    if(LONG r=RegSetValueExW(k.h,L"Counters",0,REG_MULTI_SZ,reinterpret_cast<const BYTE*>(multi.data()),DWORD(multi.size()*sizeof(wchar_t))))throw Failure{L"Save the data collector set",DWORD(r),false};
    if(regDword(k.h,L"Run",MAXDWORD)==MAXDWORD)setDword(k.h,L"Run",0);
}

void deleteCollectorSet(const Text& name){
    if(collectorSetState(name).running)runCollectorSet(name,false);
    Key sets;if(!openKey(SetsPath,DELETE|KEY_ENUMERATE_SUB_KEYS,sets))throw Failure{L"Delete the data collector set",ERROR_ACCESS_DENIED,false};
    LONG r=RegDeleteKeyW(sets.h,name.c_str());if(r&&r!=ERROR_FILE_NOT_FOUND)throw Failure{L"Delete the data collector set",DWORD(r),false};
    Key status;if(openKey(StatusPath,DELETE|KEY_ENUMERATE_SUB_KEYS,status))RegDeleteKeyW(status.h,name.c_str());
}

SetState collectorSetState(const Text& name){
    SetState st;Key k;if(!openKey(Text(StatusPath)+L"\\"+name,KEY_QUERY_VALUE,k))return st;
    st.output=regString(k.h,L"Output");st.error=regDword(k.h,L"Error",0);
    st.running=!_wcsicmp(regString(k.h,L"State").c_str(),L"Running")&&serviceRunning();
    return st;}

void runCollectorSet(const Text& name,bool run){
    { Key k;if(!openKey(Text(SetsPath)+L"\\"+name,KEY_SET_VALUE,k))throw Failure{run?L"Start the data collector set":L"Stop the data collector set",ERROR_ACCESS_DENIED,false};
      setDword(k.h,L"Run",run?1:0); }
    if(run||serviceRunning())contactService(run?name:Text());
    // the service answers at once; wait briefly for the state it reports
    for(int i=0;i<30;++i){if(collectorSetState(name).running==run)break;Sleep(100);}
}

std::vector<Text> collectorSetRuns(const CollectorSet& set){
    std::vector<Text> runs;Text root=expandedRoot(set);WIN32_FIND_DATAW f{};HANDLE s=FindFirstFileW((root+L"\\*").c_str(),&f);if(s==INVALID_HANDLE_VALUE)return runs;
    do{if(!(f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||!wcscmp(f.cFileName,L".")||!wcscmp(f.cFileName,L".."))continue;runs.push_back(root+L"\\"+f.cFileName);}while(FindNextFileW(s,&f));
    FindClose(s);std::sort(runs.begin(),runs.end());return runs;}

Text runLogFile(const Text& folder){
    for(auto pattern:{L"\\*.csv",L"\\*.tsv"}){WIN32_FIND_DATAW f{};HANDLE s=FindFirstFileW((folder+pattern).c_str(),&f);
        if(s!=INVALID_HANDLE_VALUE){FindClose(s);return folder+L"\\"+f.cFileName;}}
    return Text();}

bool newCollectorSetWizard(HWND owner,CollectorSet& set,int& action){
    Wizard z{set,action};
    std::vector<PROPSHEETPAGEW> pages;
    for(int id:{106,107,108,109,150,151}){PROPSHEETPAGEW pg{};pg.dwSize=sizeof(pg);pg.hInstance=GetModuleHandleW(nullptr);pg.pszTemplate=MAKEINTRESOURCEW(id);pg.pfnDlgProc=wizardProc;pg.lParam=LPARAM(&z);pages.push_back(pg);}
    PROPSHEETHEADERW sh{};sh.dwSize=sizeof(sh);sh.dwFlags=PSH_PROPSHEETPAGE|PSH_WIZARD|PSH_WIZARDHASFINISH|PSH_NOCONTEXTHELP|PSH_USECALLBACK;sh.pfnCallback=centeredSheet;sh.hwndParent=owner;sh.hInstance=GetModuleHandleW(nullptr);
    sh.pszCaption=L"Create new Data Collector Set";sh.nPages=UINT(pages.size());sh.ppsp=pages.data();
    PropertySheetW(&sh);if(z.bold)DeleteObject(z.bold);return z.finished;
}
bool collectorSetProperties(HWND owner,CollectorSet& set){return sheet(owner,set,{152,153,154},set.name+L" Properties");}
bool collectorProperties(HWND owner,CollectorSet& set){return sheet(owner,set,{155},set.collector+L" Properties");}
}
