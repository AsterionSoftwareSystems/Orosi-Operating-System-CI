// Orosi: Services properties as on Windows 11 (General, Log On, Recovery, Dependencies) plus a read-only Security page.
// serviceDetail() has no UI so the VM readback tests read the same data. Language: C++.
#include "console.hpp"
#include <commctrl.h>
#include <sddl.h>
namespace orosi {
namespace {
struct Sc{SC_HANDLE h;~Sc(){if(h)CloseServiceHandle(h);}};
Text host(const Target& t){return t.machine.empty()?Text{}:L"\\\\"+t.machine;}
Text account(PSID sid,const Text& machine){wchar_t name[256]{},domain[256]{};DWORD n=256,dn=256;SID_NAME_USE use;
    if(LookupAccountSidW(machine.empty()?nullptr:machine.c_str(),sid,name,&n,domain,&dn,&use))return *domain?Text(domain)+L"\\"+name:Text(name);
    LPWSTR text=nullptr;if(!ConvertSidToStringSidW(sid,&text))return {};Text r=text;LocalFree(text);return r;}
void readSecurity(SC_HANDLE s,ServiceDetail& d,const Text& machine){
    DWORD n=0;SECURITY_INFORMATION what=OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION;QueryServiceObjectSecurity(s,what,nullptr,0,&n);if(!n)return;
    std::vector<BYTE> b(n);auto sd=PSECURITY_DESCRIPTOR(b.data());if(!QueryServiceObjectSecurity(s,what,sd,n,&n))return;
    LPWSTR text=nullptr;if(ConvertSecurityDescriptorToStringSecurityDescriptorW(sd,SDDL_REVISION_1,what,&text,nullptr)){d.sddl=text;LocalFree(text);}
    PSID owner=nullptr;BOOL def=FALSE;if(GetSecurityDescriptorOwner(sd,&owner,&def)&&owner)d.owner=account(owner,machine);
    BOOL present=FALSE;PACL dacl=nullptr;if(!GetSecurityDescriptorDacl(sd,&present,&dacl,&def)||!present||!dacl)return;
    for(DWORD i=0;i<dacl->AceCount;++i){ACE_HEADER* a=nullptr;if(!GetAce(dacl,i,reinterpret_cast<void**>(&a)))continue;
        if(a->AceType!=ACCESS_ALLOWED_ACE_TYPE&&a->AceType!=ACCESS_DENIED_ACE_TYPE)continue;auto x=reinterpret_cast<ACCESS_ALLOWED_ACE*>(a);PSID sid=&x->SidStart;
        ServiceAce e;e.allow=a->AceType==ACCESS_ALLOWED_ACE_TYPE;e.mask=x->Mask;e.account=account(sid,machine);if(ConvertSidToStringSidW(sid,&text)){e.sid=text;LocalFree(text);}d.aces.push_back(e);}}
}
Text serviceRights(DWORD m){
    if((m&SERVICE_ALL_ACCESS)==SERVICE_ALL_ACCESS||(m&GENERIC_ALL))return L"Full control";
    Text r;auto add=[&](bool on,const wchar_t* what){if(on)r+=(r.empty()?L"":L", ")+Text(what);};
    add((m&(SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_ENUMERATE_DEPENDENTS|SERVICE_INTERROGATE))||(m&GENERIC_READ),L"Read");
    add((m&(SERVICE_START|SERVICE_STOP|SERVICE_PAUSE_CONTINUE))!=0,L"Start, stop and pause");
    add((m&(SERVICE_CHANGE_CONFIG|WRITE_DAC|WRITE_OWNER))||(m&GENERIC_WRITE),L"Write");add((m&DELETE)!=0,L"Delete");
    add((m&SERVICE_USER_DEFINED_CONTROL)!=0,L"User-defined control");return r.empty()?L"Special permissions":r;}
ServiceDetail serviceDetail(const Target& t,const Text& name){
    ServiceDetail d;d.name=name;d.config=readServiceConfig(t,name);Text h=host(t);
    Sc m{OpenSCManagerW(t.machine.empty()?nullptr:h.c_str(),nullptr,SC_MANAGER_CONNECT)};wincheck(m.h!=nullptr,L"Connect to SCM");
    Sc s{OpenServiceW(m.h,name.c_str(),SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_ENUMERATE_DEPENDENTS)};if(!s.h)throw Failure{L"Open service "+name,GetLastError(),false};
    DWORD n=0;QueryServiceConfigW(s.h,nullptr,0,&n);std::vector<BYTE> b(n?n:1);
    if(n&&QueryServiceConfigW(s.h,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data()),n,&n)){auto q=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data());
        d.displayName=q->lpDisplayName?q->lpDisplayName:L"";d.path=q->lpBinaryPathName?q->lpBinaryPathName:L"";
        if(q->lpDependencies)for(auto p=q->lpDependencies;*p;p+=wcslen(p)+1)d.dependsOn.push_back(*p==SC_GROUP_IDENTIFIERW?Text(p+1)+L" (group)":Text(p));}
    n=0;QueryServiceConfig2W(s.h,SERVICE_CONFIG_DESCRIPTION,nullptr,0,&n);
    if(n){std::vector<BYTE> x(n);if(QueryServiceConfig2W(s.h,SERVICE_CONFIG_DESCRIPTION,x.data(),n,&n)){auto p=reinterpret_cast<SERVICE_DESCRIPTIONW*>(x.data())->lpDescription;if(p)d.description=p;}}
    SERVICE_STATUS_PROCESS st{};if(QueryServiceStatusEx(s.h,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&st),sizeof(st),&n)){d.state=st.dwCurrentState;d.accepted=st.dwControlsAccepted;}
    DWORD need=0,count=0;EnumDependentServicesW(s.h,SERVICE_STATE_ALL,nullptr,0,&need,&count);
    if(need){std::vector<BYTE> x(need);if(EnumDependentServicesW(s.h,SERVICE_STATE_ALL,reinterpret_cast<ENUM_SERVICE_STATUSW*>(x.data()),need,&need,&count)){
        auto e=reinterpret_cast<ENUM_SERVICE_STATUSW*>(x.data());for(DWORD i=0;i<count;++i)d.dependents.push_back(e[i].lpServiceName);}}
    Sc r{OpenServiceW(m.h,name.c_str(),READ_CONTROL)};if(r.h)readSecurity(r.h,d,h); // Security page: absent without READ_CONTROL
    return d;
}
namespace {
struct Sheet{Target target;ServiceDetail d;bool changed=false;};
Sheet* sheet(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void bind(HWND h,LPARAM l){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);}
void result(HWND h,bool ok){SetWindowLongPtrW(h,DWLP_MSGRESULT,ok?PSNRET_NOERROR:PSNRET_INVALID_NOCHANGEPAGE);}
void fail(HWND h,const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Services",MB_ICONERROR);}
const wchar_t* stateText(DWORD s){switch(s){case SERVICE_RUNNING:return L"Running";case SERVICE_STOPPED:return L"Stopped";case SERVICE_PAUSED:return L"Paused";
    case SERVICE_START_PENDING:return L"Starting";case SERVICE_STOP_PENDING:return L"Stopping";case SERVICE_PAUSE_PENDING:return L"Pausing";default:return L"Resuming";}}
void showState(HWND h){auto& d=sheet(h)->d;SetDlgItemTextW(h,4006,stateText(d.state));bool stopped=d.state==SERVICE_STOPPED,pausable=(d.accepted&SERVICE_ACCEPT_PAUSE_CONTINUE)!=0;
    EnableWindow(GetDlgItem(h,4010),stopped&&d.config.startType!=SERVICE_DISABLED);EnableWindow(GetDlgItem(h,4011),!stopped&&(d.accepted&SERVICE_ACCEPT_STOP));
    EnableWindow(GetDlgItem(h,4012),d.state==SERVICE_RUNNING&&pausable);EnableWindow(GetDlgItem(h,4013),d.state==SERVICE_PAUSED&&pausable);}
// combo order: Automatic (Delayed Start), Automatic, Manual, Disabled
int startIndex(const ServiceConfig& c){return c.startType==SERVICE_AUTO_START?(c.delayed?0:1):c.startType==SERVICE_DEMAND_START?2:c.startType==SERVICE_DISABLED?3:-1;}
INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& d=sheet(h)->d;SetDlgItemTextW(h,4001,d.name.c_str());SetDlgItemTextW(h,4002,d.displayName.c_str());
        SetDlgItemTextW(h,4003,d.description.c_str());SetDlgItemTextW(h,4004,d.path.c_str());
        for(auto s:{L"Automatic (Delayed Start)",L"Automatic",L"Manual",L"Disabled"})SendDlgItemMessageW(h,4005,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(h,4005,CB_SETCURSEL,startIndex(d.config),0);showState(h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==4005&&HIWORD(w)==CBN_SELCHANGE){PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)>=4010&&LOWORD(w)<=4013){auto& s=*sheet(h);ServiceOp op=LOWORD(w)==4010?ServiceOp::Start:LOWORD(w)==4011?ServiceOp::Stop:LOWORD(w)==4012?ServiceOp::Pause:ServiceOp::Resume;
        DWORD want=op==ServiceOp::Stop?SERVICE_STOPPED:op==ServiceOp::Pause?SERVICE_PAUSED:SERVICE_RUNNING;
        try{HCURSOR c=SetCursor(LoadCursorW(nullptr,IDC_WAIT));controlService(s.target,s.d.name,op);waitServiceState(s.target,s.d.name,want,30000);SetCursor(c);s.d=serviceDetail(s.target,s.d.name);s.changed=true;}
        catch(const Failure& f){fail(h,f);}showState(h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);int i=int(SendDlgItemMessageW(h,4005,CB_GETCURSEL,0,0));
        if(i>=0&&i!=startIndex(s.d.config)){try{setServiceStartup(s.target,s.d.name,i<=1?SERVICE_AUTO_START:i==2?SERVICE_DEMAND_START:SERVICE_DISABLED,i==0);s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;}
            catch(const Failure& f){fail(h,f);result(h,false);return TRUE;}}
        result(h,true);return TRUE;}
    return FALSE;
}
bool isSystem(const Text& a){return a.empty()||!_wcsicmp(a.c_str(),L"LocalSystem");}
INT_PTR CALLBACK logOnPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& a=sheet(h)->d.config.account;CheckRadioButton(h,4101,4102,isSystem(a)?4101:4102);if(!isSystem(a))SetDlgItemTextW(h,4103,a.c_str());
        for(int id:{4103,4104,4105})EnableWindow(GetDlgItem(h,id),!isSystem(a));return TRUE;}
    if(m==WM_COMMAND){int id=LOWORD(w);if(id==4101||id==4102){bool other=IsDlgButtonChecked(h,4102)==BST_CHECKED;for(int e:{4103,4104,4105})EnableWindow(GetDlgItem(h,e),other);PropSheet_Changed(GetParent(h),h);}
        else if(id>=4103&&id<=4105&&HIWORD(w)==EN_CHANGE)PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);wchar_t acc[256]{},p1[256]{},p2[256]{};
        bool other=IsDlgButtonChecked(h,4102)==BST_CHECKED;GetDlgItemTextW(h,4103,acc,256);GetDlgItemTextW(h,4104,p1,256);GetDlgItemTextW(h,4105,p2,256);
        Text account=other?Text(acc):Text(L"LocalSystem");
        if(other&&wcscmp(p1,p2)){MessageBoxW(h,L"The password and confirmation password that you typed do not match.",L"Services",MB_ICONWARNING);SecureZeroMemory(p1,sizeof(p1));SecureZeroMemory(p2,sizeof(p2));result(h,false);return TRUE;}
        if(_wcsicmp(account.c_str(),s.d.config.account.c_str())||(other&&*p1)){
            try{setServiceAccount(s.target,s.d.name,account,other?Text(p1):Text{});s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;}catch(const Failure& f){fail(h,f);SecureZeroMemory(p1,sizeof(p1));SecureZeroMemory(p2,sizeof(p2));result(h,false);return TRUE;}}
        SecureZeroMemory(p1,sizeof(p1));SecureZeroMemory(p2,sizeof(p2));result(h,true);return TRUE;}
    return FALSE;
}
// combo order: Take No Action, Restart the Service, Run a Program, Restart the Computer
const SC_ACTION_TYPE actionOf[]={SC_ACTION_NONE,SC_ACTION_RESTART,SC_ACTION_RUN_COMMAND,SC_ACTION_REBOOT};
INT_PTR CALLBACK recoveryPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& r=sheet(h)->d.config.recovery;DWORD restartMs=0;
        for(int k=0;k<3;++k){for(auto s:{L"Take No Action",L"Restart the Service",L"Run a Program",L"Restart the Computer"})SendDlgItemMessageW(h,4201+k,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
            SC_ACTION_TYPE a=size_t(k)<r.count?r.actions[k]:SC_ACTION_NONE;int i=0;for(int j=0;j<4;++j)if(actionOf[j]==a)i=j;SendDlgItemMessageW(h,4201+k,CB_SETCURSEL,i,0);
            if(a==SC_ACTION_RESTART&&!restartMs)restartMs=r.delayMs[k];}
        SetDlgItemInt(h,4204,r.resetSeconds/86400,FALSE);SetDlgItemInt(h,4205,(restartMs?restartMs:60000)/60000,FALSE);SetDlgItemTextW(h,4206,r.command.c_str());return TRUE;}
    if(m==WM_COMMAND&&(HIWORD(w)==CBN_SELCHANGE||HIWORD(w)==EN_CHANGE)){PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);ServiceRecovery r;BOOL ok=FALSE;
        DWORD days=GetDlgItemInt(h,4204,&ok,FALSE),minutes=GetDlgItemInt(h,4205,&ok,FALSE);wchar_t cmd[1024]{};GetDlgItemTextW(h,4206,cmd,1024);
        auto& o=s.d.config.recovery;auto oldAction=[&](int k){return size_t(k)<o.count?o.actions[k]:SC_ACTION_NONE;};
        for(int k=0;k<3;++k){int i=int(SendDlgItemMessageW(h,4201+k,CB_GETCURSEL,0,0));r.actions[k]=actionOf[i<0?0:i];
            // the minutes box is the restart delay; run-program and reboot slots keep their own delay while unchanged
            r.delayMs[k]=r.actions[k]==SC_ACTION_NONE?0:r.actions[k]!=SC_ACTION_RESTART&&oldAction(k)==r.actions[k]?o.delayMs[k]:minutes*60000;}
        r.count=3;r.resetSeconds=days*86400;r.command=cmd;
        bool same=o.resetSeconds==r.resetSeconds&&o.command==r.command;for(int k=0;k<3&&same;++k)same=oldAction(k)==r.actions[k]&&(r.actions[k]==SC_ACTION_NONE||o.delayMs[k]==r.delayMs[k]);
        if(!same){try{setServiceRecovery(s.target,s.d.name,r);s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;}catch(const Failure& f){fail(h,f);result(h,false);return TRUE;}}
        result(h,true);return TRUE;}
    return FALSE;
}
INT_PTR CALLBACK dependenciesPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& d=sheet(h)->d;
        for(auto& x:d.dependsOn)SendDlgItemMessageW(h,4301,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(x.c_str()));
        for(auto& x:d.dependents)SendDlgItemMessageW(h,4302,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(x.c_str()));
        if(d.dependsOn.empty())SendDlgItemMessageW(h,4301,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"<No Dependencies>"));
        if(d.dependents.empty())SendDlgItemMessageW(h,4302,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"<No Dependencies>"));return TRUE;}
    return FALSE;
}
INT_PTR CALLBACK securityPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& d=sheet(h)->d;SetDlgItemTextW(h,4401,d.owner.empty()?L"Unavailable (no read permission)":d.owner.c_str());
        HWND v=GetDlgItem(h,4402);ListView_SetExtendedListViewStyle(v,LVS_EX_FULLROWSELECT);
        const wchar_t* heads[]={L"Group or user",L"Type",L"Permissions"};int widths[]={150,50,170};
        for(int i=0;i<3;++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<wchar_t*>(heads[i]);c.cx=widths[i];ListView_InsertColumn(v,i,&c);}
        for(size_t i=0;i<d.aces.size();++i){auto& a=d.aces[i];Text rights=serviceRights(a.mask);LVITEMW it{LVIF_TEXT};it.iItem=int(i);it.pszText=const_cast<wchar_t*>(a.account.c_str());ListView_InsertItem(v,&it);
            ListView_SetItemText(v,int(i),1,const_cast<wchar_t*>(a.allow?L"Allow":L"Deny"));ListView_SetItemText(v,int(i),2,const_cast<wchar_t*>(rights.c_str()));}
        SetDlgItemTextW(h,4403,d.sddl.c_str());return TRUE;}
    return FALSE;
}
}
bool showServiceProperties(HWND owner,const Target& t,const Text& name){
    Sheet s{t,serviceDetail(t,name)};DLGPROC procs[]={generalPage,logOnPage,recoveryPage,dependenciesPage,securityPage};PROPSHEETPAGEW pages[5]{};
    for(int i=0;i<5;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(40+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&s);}
    Text caption=s.d.displayName+L" Properties ("+(t.machine.empty()?Text(L"Local Computer"):t.machine)+L")";
    PROPSHEETHEADERW hd{sizeof(hd)};hd.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);hd.pszCaption=caption.c_str();hd.nPages=5;hd.ppsp=pages;
    PropertySheetW(&hd);return s.changed;
}
}
