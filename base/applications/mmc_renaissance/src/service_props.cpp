// Orosi: Services properties as on Windows 11: General, Log On, Recovery and Dependencies (no Security page, as on Windows 11).
// serviceDetail() has no UI so the VM readback tests read the same data. Language: C++.
#include "console.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <sddl.h>
#include <ntsecapi.h>
#include <lm.h>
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
struct DepNode{Text name;bool group=false,dependents=false,loaded=false;};
struct Sheet{Target target;ServiceDetail d;bool changed=false;std::vector<DepNode> nodes;DWORD rebootMinutes=1;Text rebootMessage;bool sendMessage=false,init=false;};
Sheet* sheet(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void bind(HWND h,LPARAM l){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);sheet(h)->init=true;}
// filling a page sends EN_CHANGE; only the user's edits enable Apply, as on Windows 11
void changed(HWND h){if(!sheet(h)->init)PropSheet_Changed(GetParent(h),h);}
void result(HWND h,bool ok){SetWindowLongPtrW(h,DWLP_MSGRESULT,ok?PSNRET_NOERROR:PSNRET_INVALID_NOCHANGEPAGE);}
void fail(HWND h,const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Services",MB_ICONERROR);}
Text itemText(HWND h,int id){int n=GetWindowTextLengthW(GetDlgItem(h,id));Text s(size_t(n)+1,L'\0');GetDlgItemTextW(h,id,s.data(),n+1);s.resize(size_t(n));return s;}
const wchar_t* stateText(DWORD s){switch(s){case SERVICE_RUNNING:return L"Running";case SERVICE_STOPPED:return L"Stopped";case SERVICE_PAUSED:return L"Paused";
    case SERVICE_START_PENDING:return L"Starting";case SERVICE_STOP_PENDING:return L"Stopping";case SERVICE_PAUSE_PENDING:return L"Pausing";default:return L"Resuming";}}
void showState(HWND h){auto& d=sheet(h)->d;SetDlgItemTextW(h,4006,stateText(d.state));bool stopped=d.state==SERVICE_STOPPED,pausable=(d.accepted&SERVICE_ACCEPT_PAUSE_CONTINUE)!=0;
    bool startable=stopped&&d.config.startType!=SERVICE_DISABLED;EnableWindow(GetDlgItem(h,4010),startable);EnableWindow(GetDlgItem(h,4011),!stopped&&(d.accepted&SERVICE_ACCEPT_STOP));
    EnableWindow(GetDlgItem(h,4012),d.state==SERVICE_RUNNING&&pausable);EnableWindow(GetDlgItem(h,4013),d.state==SERVICE_PAUSED&&pausable);
    EnableWindow(GetDlgItem(h,4014),startable);EnableWindow(GetDlgItem(h,4015),startable);}
// combo order: Automatic (Delayed Start), Automatic, Manual, Disabled
int startIndex(const ServiceConfig& c){return c.startType==SERVICE_AUTO_START?(c.delayed?0:1):c.startType==SERVICE_DEMAND_START?2:c.startType==SERVICE_DISABLED?3:-1;}
INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& d=sheet(h)->d;SetDlgItemTextW(h,4001,d.name.c_str());SetDlgItemTextW(h,4002,d.displayName.c_str());
        SetDlgItemTextW(h,4003,d.description.c_str());SetDlgItemTextW(h,4004,d.path.c_str());
        for(auto s:{L"Automatic (Delayed Start)",L"Automatic",L"Manual",L"Disabled"})SendDlgItemMessageW(h,4005,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(h,4005,CB_SETCURSEL,startIndex(d.config),0);showState(h);sheet(h)->init=false;return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==4005&&HIWORD(w)==CBN_SELCHANGE){changed(h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)>=4010&&LOWORD(w)<=4013){auto& s=*sheet(h);ServiceOp op=LOWORD(w)==4010?ServiceOp::Start:LOWORD(w)==4011?ServiceOp::Stop:LOWORD(w)==4012?ServiceOp::Pause:ServiceOp::Resume;
        DWORD want=op==ServiceOp::Stop?SERVICE_STOPPED:op==ServiceOp::Pause?SERVICE_PAUSED:SERVICE_RUNNING;
        try{HCURSOR c=SetCursor(LoadCursorW(nullptr,IDC_WAIT));if(op==ServiceOp::Start)startServiceWithParameters(s.target,s.d.name,itemText(h,4015));else controlService(s.target,s.d.name,op);
            waitServiceState(s.target,s.d.name,want,30000);SetCursor(c);s.d=serviceDetail(s.target,s.d.name);s.changed=true;}
        catch(const Failure& f){fail(h,f);}showState(h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);int i=int(SendDlgItemMessageW(h,4005,CB_GETCURSEL,0,0));
        if(i>=0&&i!=startIndex(s.d.config)){try{setServiceStartup(s.target,s.d.name,i<=1?SERVICE_AUTO_START:i==2?SERVICE_DEMAND_START:SERVICE_DISABLED,i==0);s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;}
            catch(const Failure& f){fail(h,f);result(h,false);return TRUE;}}
        result(h,true);return TRUE;}
    return FALSE;
}
bool isSystem(const Text& a){return a.empty()||!_wcsicmp(a.c_str(),L"LocalSystem");}
const wchar_t passwordMask[]=L"***************";
bool builtinAccount(const Text& a){for(auto x:{L"NT AUTHORITY\\LocalService",L"NT AUTHORITY\\NetworkService",L"NT AUTHORITY\\LOCAL SERVICE",L"NT AUTHORITY\\NETWORK SERVICE"})if(!_wcsicmp(a.c_str(),x))return true;return false;}
// Windows grants the Log On As A Service right to the account chosen on this page and says so.
void grantServiceLogon(HWND h,const Text& account,const Text& machine){
    BYTE sid[SECURITY_MAX_SID_SIZE];DWORD n=sizeof(sid),dn=0;SID_NAME_USE use;Text name=account.rfind(L".\\",0)==0?account.substr(2):account;
    LookupAccountNameW(machine.empty()?nullptr:machine.c_str(),name.c_str(),sid,&n,nullptr,&dn,&use);Text domain(dn,L'\0');n=sizeof(sid);
    if(!LookupAccountNameW(machine.empty()?nullptr:machine.c_str(),name.c_str(),sid,&n,domain.data(),&dn,&use))return;
    LSA_OBJECT_ATTRIBUTES oa{};LSA_HANDLE policy=nullptr;Text host=machine.empty()?Text{}:L"\\\\"+machine;LSA_UNICODE_STRING sys{USHORT(host.size()*2),USHORT(host.size()*2),host.data()};
    auto refused=[&](NTSTATUS st){fail(h,Failure{L"The account "+account+L" could not be granted the Log On As A Service right",LsaNtStatusToWinError(st),false});};
    if(NTSTATUS st=LsaOpenPolicy(machine.empty()?nullptr:&sys,&oa,POLICY_LOOKUP_NAMES|POLICY_CREATE_ACCOUNT,&policy)){refused(st);return;}
    Text right=SE_SERVICE_LOGON_NAME;LSA_UNICODE_STRING r{USHORT(right.size()*2),USHORT(right.size()*2),right.data()};PLSA_UNICODE_STRING have=nullptr;ULONG count=0;bool had=false;
    if(!LsaEnumerateAccountRights(policy,sid,&have,&count)){for(ULONG i=0;i<count;++i)had|=!_wcsnicmp(have[i].Buffer,right.c_str(),have[i].Length/2)&&have[i].Length/2==right.size();LsaFreeMemory(have);}
    if(!had){if(NTSTATUS st=LsaAddAccountRights(policy,sid,&r,1))refused(st);
        else{Text text=L"The account "+account+L" has been granted the Log On As A Service right.";MessageBoxW(h,text.c_str(),L"Services",MB_ICONINFORMATION);}}
    LsaClose(policy);
}
// Object picker (objsel.dll) has no dialog on Orosi yet: pick from the local users and the built-in service accounts.
INT_PTR CALLBACK selectUserProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);HWND list=GetDlgItem(h,4601);
        for(auto x:{L"NT AUTHORITY\\LocalService",L"NT AUTHORITY\\NetworkService"})SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(x));
        LPBYTE buf=nullptr;DWORD read=0,total=0,resume=0;
        if(NetUserEnum(nullptr,0,FILTER_NORMAL_ACCOUNT,&buf,MAX_PREFERRED_LENGTH,&read,&total,&resume)==NERR_Success&&buf){auto u=reinterpret_cast<USER_INFO_0*>(buf);
            for(DWORD i=0;i<read;++i){Text x=Text(L".\\")+u[i].usri0_name;SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(x.c_str()));}NetApiBufferFree(buf);}
        SendMessageW(list,LB_SETCURSEL,0,0);return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||(LOWORD(w)==4601&&HIWORD(w)==LBN_DBLCLK))){HWND list=GetDlgItem(h,4601);int i=int(SendMessageW(list,LB_GETCURSEL,0,0));
        if(i>=0){auto out=reinterpret_cast<Text*>(GetWindowLongPtrW(h,DWLP_USER));int n=int(SendMessageW(list,LB_GETTEXTLEN,i,0));out->assign(size_t(n)+1,L'\0');
            SendMessageW(list,LB_GETTEXT,i,reinterpret_cast<LPARAM>(out->data()));out->resize(size_t(n));}EndDialog(h,i>=0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,0);return TRUE;}
    return FALSE;
}
void logOnEnable(HWND h){bool other=IsDlgButtonChecked(h,4102)==BST_CHECKED;for(int e:{4103,4104,4105,4107,4108,4109})EnableWindow(GetDlgItem(h,e),other);EnableWindow(GetDlgItem(h,4106),!other);}
INT_PTR CALLBACK logOnPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& c=sheet(h)->d.config;bool system=isSystem(c.account);CheckRadioButton(h,4101,4102,system?4101:4102);
        if(system)CheckDlgButton(h,4106,c.interactive?BST_CHECKED:BST_UNCHECKED);else{SetDlgItemTextW(h,4103,c.account.c_str());SetDlgItemTextW(h,4104,passwordMask);SetDlgItemTextW(h,4105,passwordMask);}
        logOnEnable(h);sheet(h)->init=false;return TRUE;}
    if(m==WM_COMMAND){int id=LOWORD(w);
        if(id==4101||id==4102||id==4106){logOnEnable(h);changed(h);}
        else if(id==4107){Text picked;if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(49),h,selectUserProc,reinterpret_cast<LPARAM>(&picked))>0){SetDlgItemTextW(h,4103,picked.c_str());
            if(builtinAccount(picked)){SetDlgItemTextW(h,4104,L"");SetDlgItemTextW(h,4105,L"");}changed(h);}}
        else if(id>=4103&&id<=4105&&HIWORD(w)==EN_CHANGE)changed(h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);Text acc=itemText(h,4103),p1=itemText(h,4104),p2=itemText(h,4105);
        bool other=IsDlgButtonChecked(h,4102)==BST_CHECKED,interactive=!other&&IsDlgButtonChecked(h,4106)==BST_CHECKED;Text account=other?acc:Text(L"LocalSystem");
        auto wipe=[&]{SecureZeroMemory(p1.data(),p1.size()*2);SecureZeroMemory(p2.data(),p2.size()*2);};
        if(other&&acc.empty()){MessageBoxW(h,L"You must specify an account name.",L"Services",MB_ICONWARNING);wipe();result(h,false);return TRUE;}
        if(other&&p1!=p2){MessageBoxW(h,L"The password and confirmation password that you typed do not match.",L"Services",MB_ICONWARNING);wipe();result(h,false);return TRUE;}
        bool newPassword=other&&p1!=passwordMask,accountChanged=_wcsicmp(account.c_str(),s.d.config.account.c_str())!=0,flagChanged=!other&&interactive!=s.d.config.interactive;
        if(accountChanged||newPassword||flagChanged){
            try{setServiceAccount(s.target,s.d.name,account,newPassword?p1:Text{},other?0:int(interactive));s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;
                if(other&&!builtinAccount(account)&&(accountChanged||newPassword))grantServiceLogon(h,account,s.target.machine);}
            catch(const Failure& f){fail(h,f);wipe();result(h,false);return TRUE;}}
        wipe();result(h,true);return TRUE;}
    return FALSE;
}
// combo order: Take No Action, Restart the Service, Run a Program, Restart the Computer
const SC_ACTION_TYPE actionOf[]={SC_ACTION_NONE,SC_ACTION_RESTART,SC_ACTION_RUN_COMMAND,SC_ACTION_REBOOT};
SC_ACTION_TYPE chosen(HWND h,int k){int i=int(SendDlgItemMessageW(h,4201+k,CB_GETCURSEL,0,0));return actionOf[i<0?0:i];}
void recoveryEnable(HWND h){bool restart=false,run=false,reboot=false;for(int k=0;k<3;++k){auto a=chosen(h,k);restart|=a==SC_ACTION_RESTART;run|=a==SC_ACTION_RUN_COMMAND;reboot|=a==SC_ACTION_REBOOT;}
    for(int e:{4205,4208,4209})EnableWindow(GetDlgItem(h,e),restart);EnableWindow(GetDlgItem(h,4211),reboot);for(int e:{4206,4212,4213,4214,4215,4216,4217})EnableWindow(GetDlgItem(h,e),run);}
INT_PTR CALLBACK rebootOptionsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);auto& s=*reinterpret_cast<Sheet*>(l);SetDlgItemInt(h,4501,s.rebootMinutes,FALSE);
        CheckDlgButton(h,4502,s.sendMessage?BST_CHECKED:BST_UNCHECKED);SetDlgItemTextW(h,4503,s.rebootMessage.c_str());EnableWindow(GetDlgItem(h,4503),s.sendMessage);
        SendDlgItemMessageW(h,4501,EM_SETSEL,0,-1);SetFocus(GetDlgItem(h,4501));return FALSE;}
    if(m==WM_COMMAND&&LOWORD(w)==4502){EnableWindow(GetDlgItem(h,4503),IsDlgButtonChecked(h,4502)==BST_CHECKED);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){auto& s=*reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));BOOL ok=FALSE;s.rebootMinutes=GetDlgItemInt(h,4501,&ok,FALSE);
        s.sendMessage=IsDlgButtonChecked(h,4502)==BST_CHECKED;s.rebootMessage=itemText(h,4503);EndDialog(h,1);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,0);return TRUE;}
    return FALSE;
}
INT_PTR CALLBACK recoveryPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& s=*sheet(h);auto& r=s.d.config.recovery;DWORD restartMs=0,rebootMs=0;
        for(int k=0;k<3;++k){for(auto t:{L"Take No Action",L"Restart the Service",L"Run a Program",L"Restart the Computer"})SendDlgItemMessageW(h,4201+k,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(t));
            SC_ACTION_TYPE a=size_t(k)<r.count?r.actions[k]:SC_ACTION_NONE;int i=0;for(int j=0;j<4;++j)if(actionOf[j]==a)i=j;SendDlgItemMessageW(h,4201+k,CB_SETCURSEL,i,0);
            if(a==SC_ACTION_RESTART&&!restartMs)restartMs=r.delayMs[k];if(a==SC_ACTION_REBOOT&&!rebootMs)rebootMs=r.delayMs[k];}
        SetDlgItemInt(h,4204,r.resetSeconds/86400,FALSE);SetDlgItemInt(h,4205,restartMs/60000,FALSE);
        s.rebootMinutes=rebootMs?rebootMs/60000:1;s.rebootMessage=r.rebootMessage;s.sendMessage=!r.rebootMessage.empty();
        Text program,parameters;bool failCount=false;splitRecoveryCommand(r.command,program,parameters,failCount);SetDlgItemTextW(h,4206,program.c_str());SetDlgItemTextW(h,4216,parameters.c_str());
        CheckDlgButton(h,4217,failCount?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,4210,r.onNonCrashFailures?BST_CHECKED:BST_UNCHECKED);recoveryEnable(h);sheet(h)->init=false;return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==4207&&(reinterpret_cast<NMHDR*>(l)->code==NM_CLICK||reinterpret_cast<NMHDR*>(l)->code==NM_RETURN)){
        MessageBoxW(h,L"Choose what the computer does when this service stops unexpectedly: restart the service after the number of minutes you enter, run a program, "
            L"or restart the computer. The fail count goes back to zero after the number of days you enter. Select \"Enable actions for stops with errors\" "
            L"to also run these actions when the service stops itself with an error.",L"Recovery",MB_ICONINFORMATION);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==4211){if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(44),h,rebootOptionsProc,reinterpret_cast<LPARAM>(sheet(h)))>0)changed(h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==4214){wchar_t file[MAX_PATH]{};Text cur=itemText(h,4206);wcsncpy(file,cur.c_str(),MAX_PATH-1);OPENFILENAMEW o{sizeof(o)};o.hwndOwner=h;o.lpstrFile=file;o.nMaxFile=MAX_PATH;
        o.lpstrFilter=L"Programs (*.exe;*.com;*.cmd;*.bat)\0*.exe;*.com;*.cmd;*.bat\0All Files (*.*)\0*.*\0";o.Flags=OFN_FILEMUSTEXIST|OFN_HIDEREADONLY;
        if(GetOpenFileNameW(&o)){SetDlgItemTextW(h,4206,file);changed(h);}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)>=4201&&LOWORD(w)<=4203&&HIWORD(w)==CBN_SELCHANGE){recoveryEnable(h);changed(h);return TRUE;}
    if(m==WM_COMMAND&&(HIWORD(w)==EN_CHANGE||LOWORD(w)==4210||LOWORD(w)==4217)){changed(h);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& s=*sheet(h);ServiceRecovery r;BOOL ok=FALSE;
        DWORD days=GetDlgItemInt(h,4204,&ok,FALSE),minutes=GetDlgItemInt(h,4205,&ok,FALSE);
        auto& o=s.d.config.recovery;auto oldAction=[&](int k){return size_t(k)<o.count?o.actions[k]:SC_ACTION_NONE;};
        for(int k=0;k<3;++k){r.actions[k]=chosen(h,k);
            // a run-program slot keeps its own delay while unchanged; restart and reboot take the delays this page shows
            r.delayMs[k]=r.actions[k]==SC_ACTION_NONE?0:r.actions[k]==SC_ACTION_RESTART?minutes*60000:r.actions[k]==SC_ACTION_REBOOT?s.rebootMinutes*60000:oldAction(k)==r.actions[k]?o.delayMs[k]:minutes*60000;}
        r.count=3;r.resetSeconds=days*86400;r.command=joinRecoveryCommand(itemText(h,4206),itemText(h,4216),IsDlgButtonChecked(h,4217)==BST_CHECKED);
        r.rebootMessage=s.sendMessage?s.rebootMessage:Text{};r.onNonCrashFailures=IsDlgButtonChecked(h,4210)==BST_CHECKED;
        bool same=o.resetSeconds==r.resetSeconds&&o.command==r.command&&o.rebootMessage==r.rebootMessage&&o.onNonCrashFailures==r.onNonCrashFailures;
        for(int k=0;k<3&&same;++k)same=oldAction(k)==r.actions[k]&&(r.actions[k]==SC_ACTION_NONE||o.delayMs[k]==r.delayMs[k]);
        if(!same){try{setServiceRecovery(s.target,s.d.name,r);s.d.config=readServiceConfig(s.target,s.d.name);s.changed=true;}catch(const Failure& f){fail(h,f);result(h,false);return TRUE;}}
        result(h,true);return TRUE;}
    return FALSE;
}
// Dependencies: both trees expand on demand, services by display name and load order groups by name
std::vector<std::pair<Text,bool>> dependsOnOf(const Target& t,const Text& name){
    std::vector<std::pair<Text,bool>> r;Text h=host(t);Sc m{OpenSCManagerW(t.machine.empty()?nullptr:h.c_str(),nullptr,SC_MANAGER_CONNECT)};if(!m.h)return r;
    Sc s{OpenServiceW(m.h,name.c_str(),SERVICE_QUERY_CONFIG)};if(!s.h)return r;DWORD n=0;QueryServiceConfigW(s.h,nullptr,0,&n);if(!n)return r;std::vector<BYTE> b(n);
    if(!QueryServiceConfigW(s.h,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data()),n,&n))return r;auto q=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(b.data());
    if(q->lpDependencies)for(auto p=q->lpDependencies;*p;p+=wcslen(p)+1)r.push_back(*p==SC_GROUP_IDENTIFIERW?std::pair<Text,bool>{p+1,true}:std::pair<Text,bool>{p,false});return r;
}
std::vector<Text> dependentsOf(const Target& t,const Text& name){
    std::vector<Text> r;Text h=host(t);Sc m{OpenSCManagerW(t.machine.empty()?nullptr:h.c_str(),nullptr,SC_MANAGER_CONNECT)};if(!m.h)return r;
    Sc s{OpenServiceW(m.h,name.c_str(),SERVICE_ENUMERATE_DEPENDENTS)};if(!s.h)return r;DWORD need=0,count=0;EnumDependentServicesW(s.h,SERVICE_STATE_ALL,nullptr,0,&need,&count);if(!need)return r;
    std::vector<BYTE> x(need);if(!EnumDependentServicesW(s.h,SERVICE_STATE_ALL,reinterpret_cast<ENUM_SERVICE_STATUSW*>(x.data()),need,&need,&count))return r;
    auto e=reinterpret_cast<ENUM_SERVICE_STATUSW*>(x.data());
    // EnumDependentServices lists indirect dependents too; the tree shows the direct ones and expands from there
    for(DWORD i=0;i<count;++i)for(auto& d:dependsOnOf(t,e[i].lpServiceName))if(!d.second&&!_wcsicmp(d.first.c_str(),name.c_str())){r.push_back(e[i].lpServiceName);break;}
    return r;
}
Text displayNameOf(const Target& t,const Text& name){Text h=host(t);Sc m{OpenSCManagerW(t.machine.empty()?nullptr:h.c_str(),nullptr,SC_MANAGER_CONNECT)};if(!m.h)return name;
    wchar_t buf[256]{};DWORD n=256;return GetServiceDisplayNameW(m.h,name.c_str(),buf,&n)?Text(buf):name;}
void addDep(HWND tree,HTREEITEM parent,Sheet& s,const Text& name,bool group,bool dependents){
    s.nodes.push_back({name,group,dependents,false});Text label=group?name:displayNameOf(s.target,name);
    TVINSERTSTRUCTW ins{parent,TVI_LAST};ins.item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_CHILDREN;ins.item.pszText=label.data();ins.item.lParam=LPARAM(s.nodes.size()-1);ins.item.cChildren=group?0:1;
    SendMessageW(tree,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&ins));
}
void fillDeps(HWND tree,HTREEITEM parent,Sheet& s,const Text& name,bool dependents){
    if(dependents){for(auto& x:dependentsOf(s.target,name))addDep(tree,parent,s,x,false,true);}else for(auto& x:dependsOnOf(s.target,name))addDep(tree,parent,s,x.first,x.second,false);
}
INT_PTR CALLBACK dependenciesPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& s=*sheet(h);SetDlgItemTextW(h,4303,s.d.displayName.c_str());
        for(int k=0;k<2;++k){HWND tree=GetDlgItem(h,4301+k);fillDeps(tree,TVI_ROOT,s,s.d.name,k==1);
            if(!TreeView_GetCount(tree)){TVINSERTSTRUCTW ins{TVI_ROOT,TVI_LAST};ins.item.mask=TVIF_TEXT|TVIF_PARAM;ins.item.pszText=const_cast<wchar_t*>(L"<No Dependencies>");ins.item.lParam=-1;
                SendMessageW(tree,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&ins));EnableWindow(tree,FALSE);EnableWindow(GetWindow(tree,GW_HWNDPREV),FALSE);}}
        sheet(h)->init=false;return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==TVN_ITEMEXPANDINGW){auto x=reinterpret_cast<NMTREEVIEWW*>(l);auto& s=*sheet(h);LPARAM i=x->itemNew.lParam;
        if(i>=0&&size_t(i)<s.nodes.size()&&!s.nodes[i].loaded&&!s.nodes[i].group){s.nodes[i].loaded=true;Text name=s.nodes[i].name;bool down=s.nodes[i].dependents;
            fillDeps(x->hdr.hwndFrom,x->itemNew.hItem,s,name,down);
            if(!TreeView_GetChild(x->hdr.hwndFrom,x->itemNew.hItem)){TVITEMW it{TVIF_CHILDREN};it.hItem=x->itemNew.hItem;it.cChildren=0;SendMessageW(x->hdr.hwndFrom,TVM_SETITEMW,0,reinterpret_cast<LPARAM>(&it));}}
        SetWindowLongPtrW(h,DWLP_MSGRESULT,FALSE);return TRUE;}
    return FALSE;
}
}
bool showServiceProperties(HWND owner,const Target& t,const Text& name){
    Sheet s{t,serviceDetail(t,name)};DLGPROC procs[]={generalPage,logOnPage,recoveryPage,dependenciesPage};PROPSHEETPAGEW pages[4]{};
    for(int i=0;i<4;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(40+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&s);}
    Text caption=s.d.displayName+L" Properties ("+(t.machine.empty()?Text(L"Local Computer"):t.machine)+L")";
    PROPSHEETHEADERW hd{sizeof(hd)};hd.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);hd.pszCaption=caption.c_str();hd.nPages=4;hd.ppsp=pages;
    PropertySheetW(&hd);return s.changed;
}
}
