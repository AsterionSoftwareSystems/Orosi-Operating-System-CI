// Orosi: Task Scheduler Create Task and task Properties (General, Triggers, Actions, Conditions, Settings) with New
// Trigger and New Action, as on Windows 11. The dialog edits a TaskModel (task_model.cpp). Language: C++.
#include "console.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <lm.h>
#include <taskschd.h>
#include <winevt.h>
#include <wrl/client.h>
#include <comdef.h>
namespace orosi {
namespace {
Text itemText(HWND h,int id){int n=GetWindowTextLengthW(GetDlgItem(h,id));Text s(size_t(n)+1,L'\0');GetDlgItemTextW(h,id,s.data(),n+1);s.resize(size_t(n));return s;}
bool checked(HWND h,int id){return IsDlgButtonChecked(h,id)==BST_CHECKED;}
void check(HWND h,int id,bool on){CheckDlgButton(h,id,on?BST_CHECKED:BST_UNCHECKED);}
void enable(HWND h,std::initializer_list<int> ids,bool on){for(int id:ids)EnableWindow(GetDlgItem(h,id),on);}
// Durations: the dialogs show "10 minutes", "1 hour", "3 days"; the XML holds PT10M, PT1H, P3D.
Text durationText(const Text& iso){
    if(iso.empty())return {};long long secs=0,n=0;bool time=false;
    for(wchar_t c:iso){if(c==L'T')time=true;else if(iswdigit(c))n=n*10+(c-L'0');else{long long u=c==L'D'?86400:c==L'H'?3600:c==L'M'?(time?60:2592000):c==L'S'?1:c==L'W'?604800:c==L'Y'?31536000:0;secs+=n*u;n=0;}}
    auto say=[](long long v,const wchar_t* unit){return std::to_wstring(v)+L" "+unit+(v==1?L"":L"s");};
    if(secs&&secs%86400==0)return say(secs/86400,L"day");if(secs&&secs%3600==0)return say(secs/3600,L"hour");if(secs%60==0)return say(secs/60,L"minute");return say(secs,L"second");
}
Text durationIso(const Text& text){
    long long v=_wtoi64(text.c_str());if(v<=0)return {};Text t=text;for(auto& c:t)c=wchar_t(towlower(c));
    if(t.find(L"day")!=Text::npos)return L"P"+std::to_wstring(v)+L"D";if(t.find(L"hour")!=Text::npos)return L"PT"+std::to_wstring(v)+L"H";
    if(t.find(L"second")!=Text::npos)return L"PT"+std::to_wstring(v)+L"S";return L"PT"+std::to_wstring(v)+L"M";
}
void durations(HWND h,int id,std::initializer_list<const wchar_t*> items,const Text& iso,const wchar_t* fallback){
    for(auto s:items)SendDlgItemMessageW(h,id,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));Text v=iso.empty()?Text(fallback):durationText(iso);SetDlgItemTextW(h,id,v.c_str());}
// Times: "2027-01-02T03:04:05" (local) or with a trailing Z when synchronized across time zones
bool parseTime(const Text& s,SYSTEMTIME& st,bool& utc){st={};utc=!s.empty()&&s.back()==L'Z';
    return swscanf(s.c_str(),L"%hu-%hu-%huT%hu:%hu:%hu",&st.wYear,&st.wMonth,&st.wDay,&st.wHour,&st.wMinute,&st.wSecond)>=5;}
Text formatTime(const SYSTEMTIME& st,bool utc){wchar_t b[40];swprintf(b,40,L"%04u-%02u-%02uT%02u:%02u:%02u%ls",st.wYear,st.wMonth,st.wDay,st.wHour,st.wMinute,st.wSecond,utc?L"Z":L"");return b;}
Text displayTime(const Text& s){SYSTEMTIME st;bool utc;if(!parseTime(s,st,utc))return s;if(utc){SYSTEMTIME l;SystemTimeToTzSpecificLocalTime(nullptr,&st,&l);st=l;}
    wchar_t d[64]{},t[64]{};GetDateFormatW(LOCALE_USER_DEFAULT,DATE_SHORTDATE,&st,nullptr,d,64);GetTimeFormatW(LOCALE_USER_DEFAULT,0,&st,nullptr,t,64);return Text(t)+L" on "+d;}
const wchar_t* dayNames[]={L"Sunday",L"Monday",L"Tuesday",L"Wednesday",L"Thursday",L"Friday",L"Saturday"};
const wchar_t* monthNames[]={L"January",L"February",L"March",L"April",L"May",L"June",L"July",L"August",L"September",L"October",L"November",L"December"};
Text triggerName(const TaskTrigger& t){if(!t.supported)return t.source;switch(t.kind){case TaskTrigger::Once:return L"One time";case TaskTrigger::Daily:return L"Daily";case TaskTrigger::Weekly:return L"Weekly";
    case TaskTrigger::Monthly:return L"Monthly";case TaskTrigger::Logon:return L"At log on";case TaskTrigger::Boot:return L"At startup";default:return L"On idle";}}
Text triggerDetails(const TaskTrigger& t){
    Text d;switch(t.kind){
    case TaskTrigger::Once:d=L"At "+displayTime(t.start);break;
    case TaskTrigger::Daily:d=L"At "+displayTime(t.start).substr(0,displayTime(t.start).find(L" on "))+(t.interval>1?L" every "+std::to_wstring(t.interval)+L" days":Text(L" every day"));break;
    case TaskTrigger::Weekly:{Text days;for(int i=0;i<7;++i)if(t.days&(1u<<i))days+=(days.empty()?L"":L", ")+Text(dayNames[i]);
        d=L"At "+displayTime(t.start).substr(0,displayTime(t.start).find(L" on "))+L" every "+days+L" of "+(t.interval>1?L"every "+std::to_wstring(t.interval)+L" weeks":Text(L"every week"));break;}
    case TaskTrigger::Monthly:{Text days;for(int i=0;i<31;++i)if(t.days&(1u<<i))days+=(days.empty()?L"":L", ")+std::to_wstring(i+1);if(t.lastDay)days+=(days.empty()?L"":L", ")+Text(L"Last");
        Text months;int n=0;for(int i=0;i<12;++i)if(t.months&(1u<<i)){months+=(months.empty()?L"":L", ")+Text(monthNames[i]);++n;}
        d=L"At "+displayTime(t.start).substr(0,displayTime(t.start).find(L" on "))+L" on day "+days+L" of "+(n==12?Text(L"every month"):months);break;}
    case TaskTrigger::Logon:d=L"At log on of any user";break;case TaskTrigger::Boot:d=L"At system startup";break;default:d=L"When computer is idle";}
    if(!t.repeatInterval.empty())d+=L" - After triggered, repeat every "+durationText(t.repeatInterval)+(t.repeatDuration.empty()?Text(L" indefinitely"):L" for a duration of "+durationText(t.repeatDuration))+L".";
    if(!t.end.empty())d+=L" Trigger expires at "+displayTime(t.end)+L".";return d;
}
struct Dialog{Target target;Text path;TaskModel m;bool creating=true,saved=false,init=false;HWND triggers=nullptr,actions=nullptr;int compat=0;};
Dialog* dlg(HWND h){return reinterpret_cast<Dialog*>(GetWindowLongPtrW(h,DWLP_USER));}
void bindPage(HWND h,LPARAM l){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);}
void columns(HWND v,std::initializer_list<std::pair<const wchar_t*,int>> cols){ListView_SetExtendedListViewStyle(v,LVS_EX_FULLROWSELECT);int i=0;
    for(auto& c:cols){LVCOLUMNW lc{LVCF_TEXT|LVCF_WIDTH};lc.pszText=const_cast<wchar_t*>(c.first);lc.cx=c.second;ListView_InsertColumn(v,i++,&lc);}}
void row(HWND v,int i,std::initializer_list<Text> cells){int k=0;for(auto& c:cells){if(!k){LVITEMW it{LVIF_TEXT};it.iItem=i;it.pszText=const_cast<wchar_t*>(c.c_str());ListView_InsertItem(v,&it);}
    else ListView_SetItemText(v,i,k,const_cast<wchar_t*>(c.c_str()));++k;}}
bool isServiceAccount(const Text& u){for(auto x:{L"SYSTEM",L"NT AUTHORITY\\SYSTEM",L"LOCAL SERVICE",L"NT AUTHORITY\\LOCAL SERVICE",L"NETWORK SERVICE",L"NT AUTHORITY\\NETWORK SERVICE",L"S-1-5-18",L"S-1-5-19",L"S-1-5-20"})if(!_wcsicmp(u.c_str(),x))return true;return false;}
Text currentUser(){wchar_t name[256]{},domain[256]{};DWORD n=256,dn=256;SID_NAME_USE use;BYTE sid[SECURITY_MAX_SID_SIZE];DWORD sn=sizeof(sid);HANDLE tok=nullptr;
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&tok)){BYTE buf[256];DWORD got=0;if(GetTokenInformation(tok,TokenUser,buf,sizeof(buf),&got)&&LookupAccountSidW(nullptr,reinterpret_cast<TOKEN_USER*>(buf)->User.Sid,name,&n,domain,&dn,&use)){CloseHandle(tok);return Text(domain)+L"\\"+name;}CloseHandle(tok);}
    (void)sid;(void)sn;return {};}
INT_PTR CALLBACK selectAccountProc(HWND x,UINT m2,WPARAM w2,LPARAM l2){
            if(m2==WM_INITDIALOG){SetWindowLongPtrW(x,DWLP_USER,l2);HWND list=GetDlgItem(x,5701);for(auto a:{L"SYSTEM",L"LOCAL SERVICE",L"NETWORK SERVICE"})SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(a));
                LPBYTE buf=nullptr;DWORD read=0,total=0,resume=0;wchar_t host[MAX_COMPUTERNAME_LENGTH+1]{};DWORD hn=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(host,&hn);
                if(NetUserEnum(nullptr,0,FILTER_NORMAL_ACCOUNT,&buf,MAX_PREFERRED_LENGTH,&read,&total,&resume)==NERR_Success&&buf){auto u=reinterpret_cast<USER_INFO_0*>(buf);
                    for(DWORD i=0;i<read;++i){Text n=Text(host)+L"\\"+u[i].usri0_name;SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(n.c_str()));}NetApiBufferFree(buf);}
                SendMessageW(list,LB_SETCURSEL,0,0);return TRUE;}
            if(m2==WM_COMMAND&&(LOWORD(w2)==IDOK||(LOWORD(w2)==5701&&HIWORD(w2)==LBN_DBLCLK))){HWND list=GetDlgItem(x,5701);int i=int(SendMessageW(list,LB_GETCURSEL,0,0));
                if(i>=0){auto out=reinterpret_cast<Text*>(GetWindowLongPtrW(x,DWLP_USER));int n=int(SendMessageW(list,LB_GETTEXTLEN,i,0));out->assign(size_t(n)+1,L'\0');
                    SendMessageW(list,LB_GETTEXT,i,reinterpret_cast<LPARAM>(out->data()));out->resize(size_t(n));}EndDialog(x,i>=0);return TRUE;}
            if(m2==WM_COMMAND&&LOWORD(w2)==IDCANCEL){EndDialog(x,0);return TRUE;}return FALSE;}
struct Ask{Text user,password;};
INT_PTR CALLBACK passwordProc(HWND x,UINT m2,WPARAM w2,LPARAM l2){
                if(m2==WM_INITDIALOG){SetWindowLongPtrW(x,DWLP_USER,l2);SetDlgItemTextW(x,5801,reinterpret_cast<Ask*>(l2)->user.c_str());return TRUE;}
                if(m2==WM_COMMAND&&LOWORD(w2)==IDOK){auto a=reinterpret_cast<Ask*>(GetWindowLongPtrW(x,DWLP_USER));int n=GetWindowTextLengthW(GetDlgItem(x,5802));a->password.assign(size_t(n)+1,L'\0');
                    GetDlgItemTextW(x,5802,a->password.data(),n+1);a->password.resize(size_t(n));EndDialog(x,1);return TRUE;}
                if(m2==WM_COMMAND&&LOWORD(w2)==IDCANCEL){EndDialog(x,0);return TRUE;}return FALSE;}
// ---- General ----
INT_PTR CALLBACK generalPage(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bindPage(h,l);auto& d=*dlg(h);auto slash=d.path.rfind(L'\\');Text leaf=slash==Text::npos?d.path:d.path.substr(slash+1),folder=slash==Text::npos||!slash?Text(L"\\"):d.path.substr(0,slash);
        SetDlgItemTextW(h,5001,leaf.c_str());SendDlgItemMessageW(h,5001,EM_SETREADONLY,!d.creating,0);SetDlgItemTextW(h,5002,folder.c_str());SetDlgItemTextW(h,5003,d.m.author.c_str());
        SetDlgItemTextW(h,5004,d.m.description.c_str());SetDlgItemTextW(h,5005,d.m.userId.c_str());
        bool background=d.m.logonType==TASK_LOGON_PASSWORD||d.m.logonType==TASK_LOGON_S4U||d.m.logonType==TASK_LOGON_SERVICE_ACCOUNT;
        CheckRadioButton(h,5007,5008,background?5008:5007);check(h,5009,d.m.logonType==TASK_LOGON_S4U);check(h,5010,d.m.highest);check(h,5011,d.m.hidden);
        for(auto s:{L"Windows Vista™, Windows Server™ 2008",L"Windows® 7, Windows Server™ 2008 R2",L"Windows 10"})SendDlgItemMessageW(h,5012,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(h,5012,CB_SETCURSEL,d.compat,0);EnableWindow(GetDlgItem(h,5009),background&&!isServiceAccount(d.m.userId));
        enable(h,{5007,5008},!isServiceAccount(d.m.userId));return TRUE;}
    if(msg==WM_COMMAND&&(LOWORD(w)==5007||LOWORD(w)==5008)){EnableWindow(GetDlgItem(h,5009),checked(h,5008));return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==5006){Text picked;
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(57),h,selectAccountProc,reinterpret_cast<LPARAM>(&picked))>0){
            SetDlgItemTextW(h,5005,picked.c_str());bool svc=isServiceAccount(picked);if(svc)CheckRadioButton(h,5007,5008,5008);enable(h,{5007,5008},!svc);EnableWindow(GetDlgItem(h,5009),!svc&&checked(h,5008));}
        return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_KILLACTIVE){if(dlg(h)->creating&&itemText(h,5001).find_first_not_of(L" ")==Text::npos){
            MessageBoxW(h,L"You must specify a name for the task.",L"Task Scheduler",MB_ICONWARNING);SetWindowLongPtrW(h,DWLP_MSGRESULT,TRUE);return TRUE;}SetWindowLongPtrW(h,DWLP_MSGRESULT,FALSE);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& d=*dlg(h);
        if(d.creating){Text leaf=itemText(h,5001);Text folder=itemText(h,5002);d.path=(folder==L"\\"?Text(L"\\"):folder+L"\\")+leaf;}
        d.m.description=itemText(h,5004);d.m.userId=itemText(h,5005);d.m.highest=checked(h,5010);d.m.hidden=checked(h,5011);d.compat=int(SendDlgItemMessageW(h,5012,CB_GETCURSEL,0,0));
        d.m.logonType=isServiceAccount(d.m.userId)?TASK_LOGON_SERVICE_ACCOUNT:!checked(h,5008)?TASK_LOGON_INTERACTIVE_TOKEN:checked(h,5009)?TASK_LOGON_S4U:TASK_LOGON_PASSWORD;
        SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
    return FALSE;
}
// ---- New Trigger ----
struct TriggerEdit{TaskTrigger t;bool isNew=true;};
void triggerShow(HWND h){int kind=int(SendDlgItemMessageW(h,5501,CB_GETCURSEL,0,0));bool schedule=kind==0;int r=checked(h,5504)?1:checked(h,5505)?2:checked(h,5506)?3:0;
    for(int id:{5502,5503,5504,5505,5506,5507,5508,5509,5510})ShowWindow(GetDlgItem(h,id),schedule?SW_SHOW:SW_HIDE);
    for(int id:{5511,5512,5513})ShowWindow(GetDlgItem(h,id),schedule&&(r==1||r==2)?SW_SHOW:SW_HIDE);SetDlgItemTextW(h,5513,r==2?L"weeks on:":L"days");
    for(int id=5520;id<=5526;++id)ShowWindow(GetDlgItem(h,id),schedule&&r==2?SW_SHOW:SW_HIDE);for(int id:{5530,5531,5532,5533})ShowWindow(GetDlgItem(h,id),schedule&&r==3?SW_SHOW:SW_HIDE);
    SetDlgItemTextW(h,5540,schedule?L"Delay task for up &to (random delay):":L"Delay task &for:");
    enable(h,{5541},checked(h,5540));enable(h,{5543,5544,5545,5546},checked(h,5542));enable(h,{5548},checked(h,5547));EnableWindow(GetDlgItem(h,5549),kind!=3);enable(h,{5550,5551},kind!=3&&checked(h,5549));}
void setPicker(HWND h,int date,int time,const Text& iso){SYSTEMTIME st;bool utc;if(!parseTime(iso,st,utc))GetLocalTime(&st);else if(utc){SYSTEMTIME l;SystemTimeToTzSpecificLocalTime(nullptr,&st,&l);st=l;}
    DateTime_SetSystemtime(GetDlgItem(h,date),GDT_VALID,&st);DateTime_SetSystemtime(GetDlgItem(h,time),GDT_VALID,&st);}
Text getPicker(HWND h,int date,int time,bool utc){SYSTEMTIME d{},t{};DateTime_GetSystemtime(GetDlgItem(h,date),&d);DateTime_GetSystemtime(GetDlgItem(h,time),&t);d.wHour=t.wHour;d.wMinute=t.wMinute;d.wSecond=t.wSecond;d.wMilliseconds=0;
    if(utc){SYSTEMTIME u;TzSpecificLocalTimeToSystemTime(nullptr,&d,&u);d=u;}return formatTime(d,utc);}
INT_PTR CALLBACK triggerProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);auto& e=*reinterpret_cast<TriggerEdit*>(l);auto& t=e.t;SetWindowTextW(h,e.isNew?L"New Trigger":L"Edit Trigger");
        for(auto s:{L"On a schedule",L"At log on",L"At startup",L"On idle"})SendDlgItemMessageW(h,5501,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        int kind=t.kind==TaskTrigger::Logon?1:t.kind==TaskTrigger::Boot?2:t.kind==TaskTrigger::Idle?3:0;SendDlgItemMessageW(h,5501,CB_SETCURSEL,kind,0);
        CheckRadioButton(h,5503,5506,t.kind==TaskTrigger::Daily?5504:t.kind==TaskTrigger::Weekly?5505:t.kind==TaskTrigger::Monthly?5506:5503);
        setPicker(h,5508,5509,t.start);check(h,5510,!t.start.empty()&&t.start.back()==L'Z');SetDlgItemInt(h,5512,t.interval>0?t.interval:1,FALSE);
        for(int i=0;i<7;++i)check(h,5520+i,t.kind==TaskTrigger::Weekly&&(t.days&(1u<<i)));
        for(int i=0;i<12;++i){SendDlgItemMessageW(h,5531,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(monthNames[i]));if(t.kind==TaskTrigger::Monthly&&(t.months&(1u<<i)))SendDlgItemMessageW(h,5531,LB_SETSEL,TRUE,i);}
        for(int i=0;i<31;++i){Text s=std::to_wstring(i+1);SendDlgItemMessageW(h,5533,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));if(t.kind==TaskTrigger::Monthly&&(t.days&(1u<<i)))SendDlgItemMessageW(h,5533,LB_SETSEL,TRUE,i);}
        SendDlgItemMessageW(h,5533,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Last"));if(t.lastDay)SendDlgItemMessageW(h,5533,LB_SETSEL,TRUE,31);
        check(h,5540,!t.delay.empty());durations(h,5541,{L"30 seconds",L"1 minute",L"30 minutes",L"1 hour",L"8 hours",L"1 day"},t.delay,L"1 hour");
        check(h,5542,!t.repeatInterval.empty());durations(h,5543,{L"5 minutes",L"10 minutes",L"15 minutes",L"30 minutes",L"1 hour"},t.repeatInterval,L"1 hour");
        SendDlgItemMessageW(h,5545,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Indefinitely"));durations(h,5545,{L"15 minutes",L"30 minutes",L"1 hour",L"12 hours",L"1 day"},t.repeatDuration,L"1 day");
        if(!t.repeatInterval.empty()&&t.repeatDuration.empty())SetDlgItemTextW(h,5545,L"Indefinitely");check(h,5546,t.stopAtDurationEnd);
        check(h,5547,!t.executionLimit.empty());durations(h,5548,{L"30 minutes",L"1 hour",L"2 hours",L"4 hours",L"8 hours",L"12 hours",L"1 day",L"3 days"},t.executionLimit,L"3 days");
        check(h,5549,!t.end.empty());{Text end=t.end;if(end.empty()){SYSTEMTIME st;GetLocalTime(&st);st.wYear++;end=formatTime(st,false);}setPicker(h,5550,5551,end);}check(h,5552,t.enabled);
        triggerShow(h);return TRUE;}
    if(msg==WM_COMMAND&&((LOWORD(w)==5501&&HIWORD(w)==CBN_SELCHANGE)||(LOWORD(w)>=5503&&LOWORD(w)<=5506)||LOWORD(w)==5540||LOWORD(w)==5542||LOWORD(w)==5547||LOWORD(w)==5549)){triggerShow(h);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDOK){auto& e=*reinterpret_cast<TriggerEdit*>(GetWindowLongPtrW(h,DWLP_USER));TaskTrigger t;t.source=e.t.source;
        int kind=int(SendDlgItemMessageW(h,5501,CB_GETCURSEL,0,0));t.kind=kind==1?TaskTrigger::Logon:kind==2?TaskTrigger::Boot:kind==3?TaskTrigger::Idle:
            checked(h,5504)?TaskTrigger::Daily:checked(h,5505)?TaskTrigger::Weekly:checked(h,5506)?TaskTrigger::Monthly:TaskTrigger::Once;
        if(kind==0)t.start=getPicker(h,5508,5509,checked(h,5510));BOOL ok=FALSE;t.interval=int(GetDlgItemInt(h,5512,&ok,FALSE));if(t.interval<1)t.interval=1;
        if(t.kind==TaskTrigger::Weekly){for(int i=0;i<7;++i)if(checked(h,5520+i))t.days|=1u<<i;if(!t.days){MessageBoxW(h,L"Select at least one day of the week.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}}
        if(t.kind==TaskTrigger::Monthly){for(int i=0;i<12;++i)if(SendDlgItemMessageW(h,5531,LB_GETSEL,i,0)>0)t.months|=1u<<i;for(int i=0;i<31;++i)if(SendDlgItemMessageW(h,5533,LB_GETSEL,i,0)>0)t.days|=1u<<i;
            t.lastDay=SendDlgItemMessageW(h,5533,LB_GETSEL,31,0)>0;if(!t.months||(!t.days&&!t.lastDay)){MessageBoxW(h,L"Select at least one month and one day.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}}
        if(checked(h,5540))t.delay=durationIso(itemText(h,5541));if(checked(h,5542)){t.repeatInterval=durationIso(itemText(h,5543));Text d=itemText(h,5545);
            t.repeatDuration=_wcsicmp(d.c_str(),L"Indefinitely")?durationIso(d):Text{};t.stopAtDurationEnd=checked(h,5546);}
        if(checked(h,5547))t.executionLimit=durationIso(itemText(h,5548));if(checked(h,5549)&&kind!=3)t.end=getPicker(h,5550,5551,checked(h,5510));t.enabled=checked(h,5552);
        t.userId=e.t.userId;e.t=t;EndDialog(h,1);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,0);return TRUE;}
    return FALSE;
}
void fillTriggers(Dialog& d){ListView_DeleteAllItems(d.triggers);for(size_t i=0;i<d.m.triggers.size();++i){auto& t=d.m.triggers[i];row(d.triggers,int(i),{triggerName(t),t.supported?triggerDetails(t):Text(L"(edit the XML to change this trigger)"),t.enabled?L"Enabled":L"Disabled"});}}
INT_PTR CALLBACK triggersPage(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bindPage(h,l);auto& d=*dlg(h);d.triggers=GetDlgItem(h,5101);columns(d.triggers,{{L"Trigger",100},{L"Details",380},{L"Status",70}});fillTriggers(d);enable(h,{5103,5104},false);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==5101&&reinterpret_cast<NMHDR*>(l)->code==LVN_ITEMCHANGED){enable(h,{5103,5104},ListView_GetNextItem(dlg(h)->triggers,-1,LVNI_SELECTED)>=0);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==5101&&reinterpret_cast<NMHDR*>(l)->code==NM_DBLCLK){SendMessageW(h,WM_COMMAND,5103,0);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)>=5102&&LOWORD(w)<=5104){auto& d=*dlg(h);int i=ListView_GetNextItem(d.triggers,-1,LVNI_SELECTED);
        if(LOWORD(w)==5104){if(i>=0){d.m.triggers.erase(d.m.triggers.begin()+i);fillTriggers(d);}return TRUE;}
        if(LOWORD(w)==5103&&(i<0||!d.m.triggers[size_t(i)].supported))return TRUE;
        TriggerEdit e;e.isNew=LOWORD(w)==5102;if(!e.isNew)e.t=d.m.triggers[size_t(i)];
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(55),h,triggerProc,reinterpret_cast<LPARAM>(&e))>0){if(e.isNew)d.m.triggers.push_back(e.t);else d.m.triggers[size_t(i)]=e.t;fillTriggers(d);}
        return TRUE;}
    return FALSE;
}
// ---- New Action ----
INT_PTR CALLBACK actionProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);auto& a=*reinterpret_cast<TaskAction*>(l);SetWindowTextW(h,a.path.empty()?L"New Action":L"Edit Action");
        for(auto s:{L"Start a program",L"Send an e-mail (deprecated)",L"Display a message (deprecated)"})SendDlgItemMessageW(h,5601,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(h,5601,CB_SETCURSEL,0,0);SetDlgItemTextW(h,5602,a.path.c_str());SetDlgItemTextW(h,5604,a.args.c_str());SetDlgItemTextW(h,5605,a.workdir.c_str());
        EnableWindow(GetDlgItem(h,IDOK),!a.path.empty());return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==5602&&HIWORD(w)==EN_CHANGE){EnableWindow(GetDlgItem(h,IDOK),GetWindowTextLengthW(GetDlgItem(h,5602))>0);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==5603){wchar_t file[MAX_PATH]{};OPENFILENAMEW o{sizeof(o)};o.hwndOwner=h;o.lpstrFile=file;o.nMaxFile=MAX_PATH;
        o.lpstrFilter=L"All Files (*.*)\0*.*\0";o.Flags=OFN_FILEMUSTEXIST|OFN_HIDEREADONLY;if(GetOpenFileNameW(&o))SetDlgItemTextW(h,5602,file);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDOK){if(SendDlgItemMessageW(h,5601,CB_GETCURSEL,0,0)!=0){
            MessageBoxW(h,L"This feature is no longer supported. Use Start a program with a program that sends the e-mail or shows the message.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}
        auto& a=*reinterpret_cast<TaskAction*>(GetWindowLongPtrW(h,DWLP_USER));Text p=itemText(h,5602);
        if(p.size()>1&&p.front()==L'"'&&p.back()==L'"')p=p.substr(1,p.size()-2);a={p,itemText(h,5604),itemText(h,5605)};EndDialog(h,1);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,0);return TRUE;}
    return FALSE;
}
void fillActions(Dialog& d){ListView_DeleteAllItems(d.actions);for(size_t i=0;i<d.m.actions.size();++i){auto& a=d.m.actions[i];
    Text det=a.path.find(L' ')!=Text::npos?L"\""+a.path+L"\"":a.path;if(!a.args.empty())det+=L" "+a.args;row(d.actions,int(i),{L"Start a program",det});}}
INT_PTR CALLBACK actionsPage(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bindPage(h,l);auto& d=*dlg(h);d.actions=GetDlgItem(h,5201);columns(d.actions,{{L"Action",110},{L"Details",400}});fillActions(d);enable(h,{5203,5204,5205,5206},false);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==5201&&reinterpret_cast<NMHDR*>(l)->code==LVN_ITEMCHANGED){auto& d=*dlg(h);int i=ListView_GetNextItem(d.actions,-1,LVNI_SELECTED);
        enable(h,{5203,5204},i>=0);EnableWindow(GetDlgItem(h,5205),i>0);EnableWindow(GetDlgItem(h,5206),i>=0&&size_t(i)+1<d.m.actions.size());return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==5201&&reinterpret_cast<NMHDR*>(l)->code==NM_DBLCLK){SendMessageW(h,WM_COMMAND,5203,0);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)>=5202&&LOWORD(w)<=5206){auto& d=*dlg(h);int i=ListView_GetNextItem(d.actions,-1,LVNI_SELECTED);int id=LOWORD(w);
        if(id==5204){if(i>=0){d.m.actions.erase(d.m.actions.begin()+i);fillActions(d);}return TRUE;}
        if(id==5205||id==5206){int j=id==5205?i-1:i+1;if(i<0||j<0||size_t(j)>=d.m.actions.size())return TRUE;std::swap(d.m.actions[size_t(i)],d.m.actions[size_t(j)]);fillActions(d);
            ListView_SetItemState(d.actions,j,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);return TRUE;}
        if(id==5203&&i<0)return TRUE;TaskAction a;if(id==5203)a=d.m.actions[size_t(i)];
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(56),h,actionProc,reinterpret_cast<LPARAM>(&a))>0){if(id==5202)d.m.actions.push_back(a);else d.m.actions[size_t(i)]=a;fillActions(d);}
        return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_KILLACTIVE){SetWindowLongPtrW(h,DWLP_MSGRESULT,FALSE);return TRUE;}
    return FALSE;
}
// ---- Conditions ----
void conditionsEnable(HWND h){bool idle=checked(h,5301);enable(h,{5302,5303,5304,5305},idle);EnableWindow(GetDlgItem(h,5306),idle&&checked(h,5305));
    EnableWindow(GetDlgItem(h,5308),checked(h,5307));EnableWindow(GetDlgItem(h,5311),checked(h,5310));}
INT_PTR CALLBACK conditionsPage(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bindPage(h,l);auto& m=dlg(h)->m;check(h,5301,m.onlyIfIdle);durations(h,5302,{L"1 minute",L"5 minutes",L"10 minutes",L"15 minutes",L"30 minutes",L"1 hour"},m.idleDuration,L"10 minutes");
        durations(h,5304,{L"Do not wait",L"5 minutes",L"10 minutes",L"15 minutes",L"30 minutes",L"1 hour",L"2 hours"},m.idleWait,L"1 hour");check(h,5305,m.stopOnIdleEnd);check(h,5306,m.restartOnIdle);
        check(h,5307,m.disallowOnBatteries);check(h,5308,m.stopOnBatteries);check(h,5309,m.wakeToRun);check(h,5310,m.onlyIfNetwork);
        SendDlgItemMessageW(h,5311,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Any connection"));SendDlgItemMessageW(h,5311,CB_SETCURSEL,0,0);conditionsEnable(h);return TRUE;}
    if(msg==WM_COMMAND&&(LOWORD(w)==5301||LOWORD(w)==5305||LOWORD(w)==5307||LOWORD(w)==5310)){conditionsEnable(h);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& m=dlg(h)->m;m.onlyIfIdle=checked(h,5301);
        if(Text v=durationIso(itemText(h,5302));!v.empty())m.idleDuration=v;Text wait=itemText(h,5304);m.idleWait=_wcsicmp(wait.c_str(),L"Do not wait")?durationIso(wait):Text(L"PT0S");if(m.idleWait.empty())m.idleWait=L"PT1H";
        m.stopOnIdleEnd=checked(h,5305);m.restartOnIdle=checked(h,5306);m.disallowOnBatteries=checked(h,5307);m.stopOnBatteries=checked(h,5308);m.wakeToRun=checked(h,5309);m.onlyIfNetwork=checked(h,5310);
        SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
    return FALSE;
}
// ---- Settings ----
const wchar_t* policies[]={L"IgnoreNew",L"Parallel",L"Queue",L"StopExisting"};
void settingsEnable(HWND h){bool r=checked(h,5403);enable(h,{5404,5405,5406,5407},r);EnableWindow(GetDlgItem(h,5409),checked(h,5408));EnableWindow(GetDlgItem(h,5412),checked(h,5411));}
INT_PTR CALLBACK settingsPage(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bindPage(h,l);auto& m=dlg(h)->m;check(h,5401,m.allowDemandStart);check(h,5402,m.startWhenAvailable);check(h,5403,m.restartCount>0);
        durations(h,5404,{L"1 minute",L"5 minutes",L"10 minutes",L"15 minutes",L"30 minutes",L"1 hour",L"2 hours"},m.restartInterval,L"1 minute");SetDlgItemInt(h,5406,m.restartCount>0?m.restartCount:3,FALSE);
        bool limit=!m.executionLimit.empty()&&m.executionLimit!=L"PT0S";check(h,5408,limit);durations(h,5409,{L"1 hour",L"2 hours",L"4 hours",L"8 hours",L"12 hours",L"1 day",L"3 days"},limit?m.executionLimit:Text{},L"3 days");
        check(h,5410,m.allowHardTerminate);check(h,5411,!m.deleteExpiredAfter.empty());SendDlgItemMessageW(h,5412,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Immediately"));
        durations(h,5412,{L"30 days",L"90 days",L"180 days",L"365 days"},m.deleteExpiredAfter==L"PT0S"?Text{}:m.deleteExpiredAfter,L"30 days");if(m.deleteExpiredAfter==L"PT0S")SetDlgItemTextW(h,5412,L"Immediately");
        for(auto s:{L"Do not start a new instance",L"Run a new instance in parallel",L"Queue a new instance",L"Stop the existing instance"})SendDlgItemMessageW(h,5413,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        int p=0;for(int i=0;i<4;++i)if(m.multipleInstances==policies[i])p=i;SendDlgItemMessageW(h,5413,CB_SETCURSEL,p,0);settingsEnable(h);return TRUE;}
    if(msg==WM_COMMAND&&(LOWORD(w)==5403||LOWORD(w)==5408||LOWORD(w)==5411)){settingsEnable(h);return TRUE;}
    if(msg==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){auto& m=dlg(h)->m;m.allowDemandStart=checked(h,5401);m.startWhenAvailable=checked(h,5402);BOOL ok=FALSE;
        if(checked(h,5403)){m.restartInterval=durationIso(itemText(h,5404));m.restartCount=int(GetDlgItemInt(h,5406,&ok,FALSE));}else m.restartCount=0;
        m.executionLimit=checked(h,5408)?durationIso(itemText(h,5409)):Text(L"PT0S");m.allowHardTerminate=checked(h,5410);
        Text del=itemText(h,5412);m.deleteExpiredAfter=!checked(h,5411)?Text{}:!_wcsicmp(del.c_str(),L"Immediately")?Text(L"PT0S"):durationIso(del);
        int p=int(SendDlgItemMessageW(h,5413,CB_GETCURSEL,0,0));m.multipleInstances=policies[p<0?0:p];
        // the last page to apply registers the task, once every page has stored its part
        auto& d=*dlg(h);if(d.m.actions.empty()&&!d.m.otherActions){MessageBoxW(h,L"You must specify at least one action for the task.",L"Task Scheduler",MB_ICONWARNING);
            SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);return TRUE;}
        Text password;if(d.m.logonType==TASK_LOGON_PASSWORD){
            Ask ask{d.m.userId,{}};
            if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(58),h,passwordProc,reinterpret_cast<LPARAM>(&ask))<=0){
                SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);return TRUE;}
            password=ask.password;SecureZeroMemory(ask.password.data(),ask.password.size()*2);}
        if(d.creating&&d.m.author.empty())d.m.author=currentUser();
        try{registerTaskAs(d.target,d.path,taskToXml(d.m),!d.creating,d.m.userId,password,d.m.logonType);d.saved=true;SecureZeroMemory(password.data(),password.size()*2);}
        catch(const Failure& f){SecureZeroMemory(password.data(),password.size()*2);MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);
            SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);return TRUE;}
        SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
    return FALSE;
}
}
void exportTask(HWND owner,const Target& t,const Text& path){
    Text xml=taskDefinition(t,path),leaf=path.substr(path.rfind(L'\\')+1);wchar_t file[MAX_PATH]{};wcsncpy(file,(leaf+L".xml").c_str(),MAX_PATH-1);
    OPENFILENAMEW o{sizeof(o)};o.hwndOwner=owner;o.lpstrFile=file;o.nMaxFile=MAX_PATH;o.lpstrFilter=L"XML (*.xml)\0*.xml\0All Files (*.*)\0*.*\0";o.lpstrDefExt=L"xml";
    o.Flags=OFN_OVERWRITEPROMPT|OFN_HIDEREADONLY|OFN_NOCHANGEDIR;if(!GetSaveFileNameW(&o))return;
    HANDLE f=CreateFileW(file,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(f!=INVALID_HANDLE_VALUE,L"Create the export file");
    const WCHAR bom=0xFEFF;DWORD n=0;BOOL ok=WriteFile(f,&bom,sizeof(bom),&n,nullptr)&&WriteFile(f,xml.data(),DWORD(xml.size()*sizeof(wchar_t)),&n,nullptr);DWORD e=GetLastError();CloseHandle(f);
    if(!ok){SetLastError(e);wincheck(false,L"Write the export file");}
}
namespace {
Microsoft::WRL::ComPtr<ITaskService> scheduler(const Target& t){Microsoft::WRL::ComPtr<ITaskService> s;
    orosi::checked(CoCreateInstance(CLSID_TaskScheduler,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&s)),L"Task Scheduler");
    _variant_t server,empty;if(!t.machine.empty())server=t.machine.c_str();orosi::checked(s->Connect(server,empty,empty,empty),L"Connect to scheduler");return s;}
}
std::vector<RunningTask> runningTasks(const Target& t){
    std::vector<RunningTask> out;Microsoft::WRL::ComPtr<IRunningTaskCollection> list;orosi::checked(scheduler(t)->GetRunningTasks(TASK_ENUM_HIDDEN,&list),L"Read running tasks");
    LONG n=0;list->get_Count(&n);
    for(LONG i=1;i<=n;++i){Microsoft::WRL::ComPtr<IRunningTask> r;if(list->get_Item(_variant_t(i),&r)!=S_OK)continue;RunningTask x;_bstr_t s;
        if(r->get_Name(s.GetAddress())==S_OK&&s.length())x.name=static_cast<const wchar_t*>(s);if(r->get_Path(s.GetAddress())==S_OK&&s.length())x.path=static_cast<const wchar_t*>(s);
        if(r->get_CurrentAction(s.GetAddress())==S_OK&&s.length())x.action=static_cast<const wchar_t*>(s);
        // Run Duration: from the instance's start in the task's last run time, when the scheduler reports it
        Microsoft::WRL::ComPtr<IRegisteredTask> reg;DATE last=0;SYSTEMTIME now{};GetLocalTime(&now);DATE dnow=0;SystemTimeToVariantTime(&now,&dnow);
        Text leaf=x.path.substr(x.path.rfind(L'\\')+1),folder=x.path.rfind(L'\\')?x.path.substr(0,x.path.rfind(L'\\')):Text(L"\\");
        Microsoft::WRL::ComPtr<ITaskFolder> f;
        if(scheduler(t)->GetFolder(_bstr_t(folder.c_str()),&f)==S_OK&&f->GetTask(_bstr_t(leaf.c_str()),&reg)==S_OK&&reg->get_LastRunTime(&last)==S_OK&&last>0&&dnow>last){
            long secs=long((dnow-last)*86400+0.5);wchar_t b[32];swprintf(b,32,L"%ld:%02ld:%02ld",secs/3600,secs/60%60,secs%60);x.duration=b;}
        out.push_back(x);}
    return out;
}
void endRunningTask(const Target& t,const Text& path){
    Microsoft::WRL::ComPtr<IRunningTaskCollection> list;orosi::checked(scheduler(t)->GetRunningTasks(TASK_ENUM_HIDDEN,&list),L"Read running tasks");LONG n=0;list->get_Count(&n);
    for(LONG i=1;i<=n;++i){Microsoft::WRL::ComPtr<IRunningTask> r;_bstr_t s;if(list->get_Item(_variant_t(i),&r)==S_OK&&r->get_Path(s.GetAddress())==S_OK&&s.length()&&!_wcsicmp(s,path.c_str()))
        orosi::checked(r->Stop(),L"End running task");}
}
namespace {
struct Running{Target t;std::vector<RunningTask> list;};
void fillRunning(HWND h,Running& r){HWND v=GetDlgItem(h,5901);ListView_DeleteAllItems(v);try{r.list=runningTasks(r.t);}catch(const Failure& f){r.list.clear();MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}
    for(size_t i=0;i<r.list.size();++i)row(v,int(i),{r.list[i].name,r.list[i].duration,r.list[i].action});
    Text count=L"Number of running tasks: "+std::to_wstring(r.list.size());SetDlgItemTextW(h,5904,count.c_str());EnableWindow(GetDlgItem(h,5903),FALSE);}
INT_PTR CALLBACK runningProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);columns(GetDlgItem(h,5901),{{L"Name",160},{L"Run Duration",90},{L"Current Action",200}});fillRunning(h,*reinterpret_cast<Running*>(l));return TRUE;}
    auto r=reinterpret_cast<Running*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->idFrom==5901&&reinterpret_cast<NMHDR*>(l)->code==LVN_ITEMCHANGED){EnableWindow(GetDlgItem(h,5903),ListView_GetNextItem(GetDlgItem(h,5901),-1,LVNI_SELECTED)>=0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==5902){fillRunning(h,*r);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==5903){int i=ListView_GetNextItem(GetDlgItem(h,5901),-1,LVNI_SELECTED);if(i<0||size_t(i)>=r->list.size())return TRUE;
        Text q=L"Do you want to end all instances of this task?";if(MessageBoxW(h,q.c_str(),L"Task Scheduler",MB_YESNO|MB_ICONQUESTION)!=IDYES)return TRUE;
        try{endRunningTask(r->t,r->list[size_t(i)].path);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}fillRunning(h,*r);return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(h,0);return TRUE;}
    return FALSE;
}
}
void showRunningTasks(HWND owner,const Target& t){Running r{t,{}};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(59),owner,runningProc,reinterpret_cast<LPARAM>(&r));}
Text triggerSummary(const TaskModel& m){if(m.triggers.size()>1)return L"Multiple triggers defined";if(m.triggers.empty())return {};
    auto& t=m.triggers[0];return t.supported?triggerDetails(t):triggerName(t);}
bool showTaskDialog(HWND owner,const Target& t,const Text& path,bool create){
    INITCOMMONCONTROLSEX icc{sizeof(icc),ICC_DATE_CLASSES|ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&icc);
    Dialog d;d.target=t;d.creating=create;d.path=path;
    if(create){d.m.userId=currentUser();d.m.author=d.m.userId;d.m.startWhenAvailable=false;}
    else d.m=taskFromXml(taskDefinition(t,path));
    DLGPROC procs[]={generalPage,triggersPage,actionsPage,conditionsPage,settingsPage};PROPSHEETPAGEW pages[5]{};
    for(int i=0;i<5;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].dwFlags=PSP_PREMATURE;pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(50+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&d);}
    Text leaf=path.substr(path.rfind(L'\\')+1),caption=create?Text(L"Create Task"):leaf+L" Properties ("+(t.machine.empty()?Text(L"Local Computer"):t.machine)+L")";
    PROPSHEETHEADERW hd{sizeof(hd)};hd.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP|PSH_NOAPPLYNOW;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);
    hd.pszCaption=caption.c_str();hd.nPages=5;hd.ppsp=pages;PropertySheetW(&hd);return d.saved;
}
namespace {
// ---- Create Basic Task Wizard: one window, a step list on the left, the page's controls on the right ----
enum WizPage{PName,PTrigger,PSchedule,PAction,PProgram,PFinish};
struct Wizard{Target target;Text folder;int page=PName;HFONT title=nullptr;bool saved=false;Text path;};
const int nameIds[]={6510,6511,6512,6513,6514},triggerIds[]={6520,6521,6522,6523,6524,6525,6526,6527},
    scheduleIds[]={6530,6531,6532,6533,6534,6535,6536,6540,6541,6542,6543,6544,6545,6546,6547,6548,6549,6550},actionIds[]={6560,6561,6562,6563},
    programIds[]={6570,6571,6572,6573,6574,6575,6576},finishIds[]={6580,6581,6582,6583,6584,6585,6586,6587,6588,6589};
int wizTrigger(HWND h){for(int i=0;i<7;++i)if(checked(h,6521+i))return i;return 0;} // Daily, Weekly, Monthly, One time, startup, log on, event
const wchar_t* triggerWords[]={L"Daily",L"Weekly",L"Monthly",L"One Time",L"When the computer starts",L"When I log on",L"When an Event Is Logged"};
bool hasSchedule(HWND h){return wizTrigger(h)<4;}
TaskModel wizModel(HWND h){TaskModel m;m.description=itemText(h,6514);m.userId=currentUser();m.author=m.userId;TaskTrigger t;int k=wizTrigger(h);
    t.kind=k==0?TaskTrigger::Daily:k==1?TaskTrigger::Weekly:k==2?TaskTrigger::Monthly:k==3?TaskTrigger::Once:k==4?TaskTrigger::Boot:TaskTrigger::Logon;
    if(k<4)t.start=getPicker(h,6531,6532,checked(h,6533));BOOL ok=FALSE;t.interval=int(GetDlgItemInt(h,6535,&ok,FALSE));if(t.interval<1)t.interval=1;
    if(k==1)for(int i=0;i<7;++i)if(checked(h,6540+i))t.days|=1u<<i;
    if(k==2){for(int i=0;i<12;++i)if(SendDlgItemMessageW(h,6548,LB_GETSEL,i,0)>0)t.months|=1u<<i;for(int i=0;i<31;++i)if(SendDlgItemMessageW(h,6550,LB_GETSEL,i,0)>0)t.days|=1u<<i;
        t.lastDay=SendDlgItemMessageW(h,6550,LB_GETSEL,31,0)>0;}
    m.triggers={t};Text p=itemText(h,6571);if(p.size()>1&&p.front()==L'"'&&p.back()==L'"')p=p.substr(1,p.size()-2);m.actions={{p,itemText(h,6574),itemText(h,6576)}};return m;}
void wizShow(HWND h,Wizard& w){
    auto show=[&](const int* ids,size_t n,bool on){for(size_t i=0;i<n;++i)ShowWindow(GetDlgItem(h,ids[i]),on?SW_SHOW:SW_HIDE);};
    show(nameIds,_countof(nameIds),w.page==PName);show(triggerIds,_countof(triggerIds),w.page==PTrigger);show(actionIds,_countof(actionIds),w.page==PAction);
    show(programIds,_countof(programIds),w.page==PProgram);show(finishIds,_countof(finishIds),w.page==PFinish);show(scheduleIds,_countof(scheduleIds),false);
    int k=wizTrigger(h);
    if(w.page==PSchedule){for(int id:{6530,6531,6532,6533})ShowWindow(GetDlgItem(h,id),SW_SHOW);
        for(int id:{6534,6535,6536})ShowWindow(GetDlgItem(h,id),k<2?SW_SHOW:SW_HIDE);SetDlgItemTextW(h,6536,k==1?L"weeks on:":L"days");
        for(int id=6540;id<=6546;++id)ShowWindow(GetDlgItem(h,id),k==1?SW_SHOW:SW_HIDE);for(int id:{6547,6548,6549,6550})ShowWindow(GetDlgItem(h,id),k==2?SW_SHOW:SW_HIDE);}
    const wchar_t* titles[]={L"Create a Basic Task",L"Task Trigger",triggerWords[k],L"Action",L"Start a Program",L"Summary"};SetDlgItemTextW(h,6502,titles[w.page]);
    HWND steps=GetDlgItem(h,6503);SendMessageW(steps,LB_RESETCONTENT,0,0);std::vector<std::pair<Text,int>> list{{L"Create a Basic Task",PName},{L"Trigger",PTrigger}};
    if(w.page>PTrigger&&hasSchedule(h))list.push_back({Text(L"    ")+triggerWords[k],PSchedule});list.push_back({L"Action",PAction});
    if(w.page>PAction)list.push_back({L"    Start a Program",PProgram});list.push_back({L"Finish",PFinish});
    for(size_t i=0;i<list.size();++i){SendMessageW(steps,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(list[i].first.c_str()));if(list[i].second==w.page)SendMessageW(steps,LB_SETCURSEL,i,0);}
    EnableWindow(GetDlgItem(h,6591),w.page!=PName);SetDlgItemTextW(h,6592,w.page==PFinish?L"&Finish":L"&Next >");
    EnableWindow(GetDlgItem(h,6592),w.page==PName?GetWindowTextLengthW(GetDlgItem(h,6512))>0:w.page==PProgram?GetWindowTextLengthW(GetDlgItem(h,6571))>0:true);
    if(w.page==PFinish){auto m=wizModel(h);SetDlgItemTextW(h,6581,itemText(h,6512).c_str());SetDlgItemTextW(h,6583,m.description.c_str());
        Text trig=Text(triggerWords[k])+L"; "+triggerDetails(m.triggers[0]);SetDlgItemTextW(h,6585,trig.c_str());Text act=L"Start a program; "+m.actions[0].path+(m.actions[0].args.empty()?Text{}:L" "+m.actions[0].args);
        SetDlgItemTextW(h,6587,act.c_str());}
}
INT_PTR CALLBACK wizardProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,lp);auto& w=*reinterpret_cast<Wizard*>(lp);
        LOGFONTW lf{};GetObjectW(reinterpret_cast<HFONT>(SendMessageW(h,WM_GETFONT,0,0)),sizeof(lf),&lf);lf.lfHeight=lf.lfHeight*3/2;w.title=CreateFontIndirectW(&lf);
        SendDlgItemMessageW(h,6502,WM_SETFONT,reinterpret_cast<WPARAM>(w.title),FALSE);RECT unit{0,0,0,11};MapDialogRect(h,&unit);SendDlgItemMessageW(h,6503,LB_SETITEMHEIGHT,0,unit.bottom);CheckRadioButton(h,6521,6527,6521);CheckRadioButton(h,6561,6563,6561);
        setPicker(h,6531,6532,{});SetDlgItemInt(h,6535,1,FALSE);
        for(int i=0;i<12;++i)SendDlgItemMessageW(h,6548,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(monthNames[i]));
        for(int i=0;i<31;++i){Text s=std::to_wstring(i+1);SendDlgItemMessageW(h,6550,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));}SendDlgItemMessageW(h,6550,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Last"));
        wizShow(h,w);SetFocus(GetDlgItem(h,6512));return FALSE;}
    auto pw=reinterpret_cast<Wizard*>(GetWindowLongPtrW(h,DWLP_USER));if(!pw)return FALSE;auto& w=*pw;
    // the step list sits on the dialog face, as on Windows 11; only the current step is highlighted
    if(msg==WM_CTLCOLORLISTBOX&&reinterpret_cast<HWND>(lp)==GetDlgItem(h,6503)){SetBkColor(reinterpret_cast<HDC>(wp),GetSysColor(COLOR_BTNFACE));return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));}
    if(msg==WM_COMMAND&&LOWORD(wp)==6503&&HIWORD(wp)==LBN_SELCHANGE){wizShow(h,w);return TRUE;}
    if(msg==WM_CTLCOLORSTATIC&&(reinterpret_cast<HWND>(lp)==GetDlgItem(h,6502)||reinterpret_cast<HWND>(lp)==GetDlgItem(h,6501))){SetBkColor(reinterpret_cast<HDC>(wp),GetSysColor(COLOR_WINDOW));return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_WINDOW));}
    if(msg==WM_COMMAND&&(LOWORD(wp)==6512||LOWORD(wp)==6571)&&HIWORD(wp)==EN_CHANGE){wizShow(h,w);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(wp)==6572){wchar_t file[MAX_PATH]{};OPENFILENAMEW o{sizeof(o)};o.hwndOwner=h;o.lpstrFile=file;o.nMaxFile=MAX_PATH;
        o.lpstrFilter=L"All Files (*.*)\0*.*\0";o.Flags=OFN_FILEMUSTEXIST|OFN_HIDEREADONLY;if(GetOpenFileNameW(&o))SetDlgItemTextW(h,6571,file);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(wp)==6591){w.page=w.page==PAction?(hasSchedule(h)?PSchedule:PTrigger):w.page-1;wizShow(h,w);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(wp)==6592){
        if(w.page==PTrigger&&wizTrigger(h)==6){MessageBoxW(h,L"Event triggers need the event log channels of the Task Scheduler, which this computer does not provide yet.",L"Task Scheduler",MB_ICONINFORMATION);return TRUE;}
        if(w.page==PSchedule){auto m=wizModel(h);auto& t=m.triggers[0];
            if(t.kind==TaskTrigger::Weekly&&!t.days){MessageBoxW(h,L"Select at least one day of the week.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}
            if(t.kind==TaskTrigger::Monthly&&(!t.months||(!t.days&&!t.lastDay))){MessageBoxW(h,L"Select at least one month and one day.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}}
        if(w.page==PAction&&!checked(h,6561)){MessageBoxW(h,L"This feature is no longer supported. Use Start a program with a program that sends the e-mail or shows the message.",L"Task Scheduler",MB_ICONWARNING);return TRUE;}
        if(w.page==PFinish){auto m=wizModel(h);Text leaf=itemText(h,6512);w.path=(w.folder==L"\\"?w.folder:w.folder+L"\\")+leaf;
            try{registerTaskAs(w.target,w.path,taskToXml(m),false,m.userId,{},m.logonType);w.saved=true;}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);return TRUE;}
            bool open=checked(h,6588);DeleteObject(w.title);EndDialog(h,open?2:1);return TRUE;}
        w.page=w.page==PTrigger?(hasSchedule(h)?PSchedule:PAction):w.page+1;wizShow(h,w);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(wp)==IDCANCEL){DeleteObject(w.title);EndDialog(h,0);return TRUE;}
    return FALSE;
}
}
bool showBasicTaskWizard(HWND owner,const Target& t,const Text& folder){
    INITCOMMONCONTROLSEX icc{sizeof(icc),ICC_DATE_CLASSES};InitCommonControlsEx(&icc);Wizard w;w.target=t;w.folder=folder.empty()?Text(L"\\"):folder;
    if(w.folder.size()>1&&w.folder.back()==L'\\')w.folder.pop_back();
    INT_PTR r=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(65),owner,wizardProc,reinterpret_cast<LPARAM>(&w));
    if(r==2&&w.saved)showTaskDialog(owner,t,w.path,false);return w.saved;
}
namespace {
const wchar_t historyChannel[]=L"Microsoft-Windows-TaskScheduler/Operational";
struct EvtH{EVT_HANDLE h=nullptr;~EvtH(){if(h)EvtClose(h);}};
Text categoryName(USHORT task){switch(task){case 100:return L"Task Started";case 102:return L"Task completed";case 106:return L"Task registered";
    case 107:return L"Task triggered on scheduler";case 110:return L"Task triggered by user";case 129:return L"Created Task Process";
    case 140:return L"Task registration updated";case 141:return L"Task registration deleted";case 200:return L"Action started";
    case 201:return L"Action completed";default:return std::to_wstring(task);}}
Text opcodeName(UCHAR op){switch(op){case 0:return L"Info";case 1:return L"Start";case 2:return L"Stop";default:return L"("+std::to_wstring(op)+L")";}}
unsigned number(const EVT_VARIANT& v,unsigned fallback){switch(v.Type){case EvtVarTypeByte:return v.ByteVal;case EvtVarTypeSByte:return unsigned(v.SByteVal);
    case EvtVarTypeUInt16:return v.UInt16Val;case EvtVarTypeInt16:return unsigned(v.Int16Val);case EvtVarTypeUInt32:return v.UInt32Val;case EvtVarTypeInt32:return unsigned(v.Int32Val);default:return fallback;}}
Text levelName(UCHAR level){switch(level){case 1:return L"Critical";case 2:return L"Error";case 3:return L"Warning";default:return L"Information";}}
}
bool taskHistoryEnabled(const Target& t){
    (void)t;EvtH cfg{EvtOpenChannelConfig(nullptr,historyChannel,0)};if(!cfg.h)return false;EVT_VARIANT v{};DWORD used=0;
    return EvtGetChannelConfigProperty(cfg.h,EvtChannelConfigEnabled,0,sizeof(v),&v,&used)&&v.Type==EvtVarTypeBoolean&&v.BooleanVal;
}
void setTaskHistoryEnabled(const Target& t,bool on){
    (void)t;EvtH cfg{EvtOpenChannelConfig(nullptr,historyChannel,0)};wincheck(cfg.h!=nullptr,L"Open the Task Scheduler history log");
    EVT_VARIANT v{};v.Type=EvtVarTypeBoolean;v.BooleanVal=on;
    wincheck(EvtSetChannelConfigProperty(cfg.h,EvtChannelConfigEnabled,0,&v)!=FALSE,L"Enable all tasks history");wincheck(EvtSaveChannelConfig(cfg.h,0)!=FALSE,L"Save the history setting");
}
std::vector<TaskHistoryRow> taskHistory(const Target& t,const Text& path){
    (void)t;std::vector<TaskHistoryRow> out;EvtH q{EvtQuery(nullptr,historyChannel,L"*",EvtQueryChannelPath|EvtQueryReverseDirection)};if(!q.h)return out;
    const wchar_t* props[]={L"Event/System/Level",L"Event/System/TimeCreated/@SystemTime",L"Event/System/EventID",L"Event/System/Task",L"Event/System/Opcode",L"Event/System/Correlation/@ActivityID"};
    EvtH ctx{EvtCreateRenderContext(6,props,EvtRenderContextValues)};if(!ctx.h)return out;EvtH meta{EvtOpenPublisherMetadata(nullptr,L"Microsoft-Windows-TaskScheduler",nullptr,0,0)};
    EVT_HANDLE ev[32];DWORD got=0;
    while(out.size()<500&&EvtNext(q.h,32,ev,1000,0,&got)){
        for(DWORD i=0;i<got;++i){EvtH e{ev[i]};DWORD used=0,count=0;EvtRender(nullptr,e.h,EvtRenderEventXml,0,nullptr,&used,&count);Text xml(used/sizeof(wchar_t)+1,L'\0');
            // the events name the task in their data; without a template the data has no names, so the path itself selects the task's events
            if(!used||!EvtRender(nullptr,e.h,EvtRenderEventXml,used,xml.data(),&used,&count)||xml.find(L">"+path+L"<")==Text::npos)continue;
            std::vector<BYTE> buf(512);if(!EvtRender(ctx.h,e.h,EvtRenderEventValues,DWORD(buf.size()),buf.data(),&used,&count)){buf.resize(used);if(!EvtRender(ctx.h,e.h,EvtRenderEventValues,DWORD(buf.size()),buf.data(),&used,&count))continue;}
            auto v=reinterpret_cast<EVT_VARIANT*>(buf.data());TaskHistoryRow r;r.level=levelName(UCHAR(number(v[0],4)));
            if(v[1].Type==EvtVarTypeFileTime){FILETIME ft{DWORD(v[1].FileTimeVal),DWORD(v[1].FileTimeVal>>32)};r.time=localTime(ft);}
            USHORT id=USHORT(number(v[2],0));r.id=std::to_wstring(id);r.category=categoryName(USHORT(number(v[3],id)));
            r.opcode=opcodeName(UCHAR(number(v[4],0)));
            // the manifest names the task and the opcode of each event id
            auto named=[&](EVT_FORMAT_MESSAGE_FLAGS f,Text& out){if(!meta.h)return;DWORD n=0;EvtFormatMessage(meta.h,e.h,0,0,nullptr,f,0,nullptr,&n);if(!n)return;Text g(n,L'\0');
                if(EvtFormatMessage(meta.h,e.h,0,0,nullptr,f,n,g.data(),&n)&&g[0]){g.resize(wcslen(g.c_str()));out=g;}};
            named(EvtFormatMessageTask,r.category);named(EvtFormatMessageOpcode,r.opcode);
            if(v[5].Type==EvtVarTypeGuid&&v[5].GuidVal){wchar_t g[64]{};StringFromGUID2(*v[5].GuidVal,g,64);r.correlation=g;}
            if(meta.h){DWORD n=0;EvtFormatMessage(meta.h,e.h,0,0,nullptr,EvtFormatMessageEvent,0,nullptr,&n);if(n){Text g(n,L'\0');
                if(EvtFormatMessage(meta.h,e.h,0,0,nullptr,EvtFormatMessageEvent,n,g.data(),&n)){g.resize(wcslen(g.c_str()));r.general=g;}}}
            out.push_back(r);}}
    return out;
}
namespace {
// ---- Preview under the task list: the Create Task pages, read-only, in a tab strip, as on Windows 11 ----
struct Preview{Dialog d;HWND tab=nullptr;HWND pages[6]{};PROPSHEETPAGEW psp[5]{};int current=0;};
const wchar_t previewClass[]=L"OrosiTaskPreview";
void previewLayout(HWND host,Preview& p){RECT r;GetClientRect(host,&r);MoveWindow(p.tab,0,0,r.right,r.bottom,TRUE);RECT d=r;TabCtrl_AdjustRect(p.tab,FALSE,&d);
    for(int i=0;i<6;++i)if(p.pages[i]){SetWindowPos(p.pages[i],HWND_TOP,d.left,d.top,d.right-d.left,d.bottom-d.top,SWP_NOACTIVATE|SWP_FRAMECHANGED);ShowWindow(p.pages[i],i==p.current?SW_SHOWNA:SW_HIDE);}}
BOOL CALLBACK readOnly(HWND c,LPARAM){wchar_t cls[32]{};GetClassNameW(c,cls,32);
    // lists stay scrollable; every other control shows its value without taking input
    if(!_wcsicmp(cls,L"Edit"))SendMessageW(c,EM_SETREADONLY,TRUE,0);else if(_wcsicmp(cls,WC_LISTVIEWW)&&_wcsicmp(cls,L"Static"))EnableWindow(c,FALSE);return TRUE;}
LRESULT CALLBACK previewProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto p=reinterpret_cast<Preview*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(m==WM_NCCREATE){auto np=new Preview;SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(np));return TRUE;}
    if(m==WM_CREATE){p->tab=CreateWindowExW(0,WC_TABCONTROLW,L"",WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|WS_TABSTOP|TCS_TABS,0,0,1,1,h,nullptr,nullptr,nullptr);
        SendMessageW(p->tab,WM_SETFONT,SendMessageW(GetParent(h),WM_GETFONT,0,0),FALSE);
        const wchar_t* names[]={L"General",L"Triggers",L"Actions",L"Conditions",L"Settings",L"History (disabled)"};
        for(int i=0;i<6;++i){TCITEMW it{TCIF_TEXT};it.pszText=const_cast<wchar_t*>(names[i]);TabCtrl_InsertItem(p->tab,i,&it);}return 0;}
    if(m==WM_SIZE&&p){previewLayout(h,*p);return 0;}
    if(m==WM_NOTIFY&&p&&reinterpret_cast<NMHDR*>(l)->hwndFrom==p->tab&&reinterpret_cast<NMHDR*>(l)->code==TCN_SELCHANGE){p->current=TabCtrl_GetCurSel(p->tab);previewLayout(h,*p);return 0;}
    if(m==WM_NCDESTROY&&p){for(auto pg:p->pages)if(pg)DestroyWindow(pg);delete p;SetWindowLongPtrW(h,GWLP_USERDATA,0);}
    return DefWindowProcW(h,m,w,l);
}
}
HWND createTaskPreview(HWND parent,int id){
    static bool registered=false;if(!registered){WNDCLASSW wc{};wc.lpfnWndProc=previewProc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=previewClass;
        wc.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);RegisterClassW(&wc);registered=true;}
    return CreateWindowExW(WS_EX_CONTROLPARENT,previewClass,L"",WS_CHILD|WS_CLIPCHILDREN,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
}
void stepTaskPreview(HWND host,int step){
    auto p=reinterpret_cast<Preview*>(GetWindowLongPtrW(host,GWLP_USERDATA));if(!p)return;int n=TabCtrl_GetItemCount(p->tab);if(n<=0)return;
    p->current=((p->current+step)%n+n)%n;TabCtrl_SetCurSel(p->tab,p->current);previewLayout(host,*p);}
void setTaskPreview(HWND host,const Target& t,const Text& path){
    auto p=reinterpret_cast<Preview*>(GetWindowLongPtrW(host,GWLP_USERDATA));if(!p)return;
    for(auto& pg:p->pages)if(pg){DestroyWindow(pg);pg=nullptr;}if(path.empty())return;
    p->d=Dialog{};p->d.target=t;p->d.path=path;p->d.creating=false;try{p->d.m=taskFromXml(taskDefinition(t,path));}catch(const Failure&){return;}
    DLGPROC procs[]={generalPage,triggersPage,actionsPage,conditionsPage,settingsPage};
    for(int i=0;i<5;++i){auto& s=p->psp[i];s={};s.dwSize=sizeof(s);s.lParam=reinterpret_cast<LPARAM>(&p->d);
        p->pages[i]=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(50+i),p->tab,procs[i],reinterpret_cast<LPARAM>(&s));
        if(p->pages[i]){SetWindowLongPtrW(p->pages[i],GWL_STYLE,(GetWindowLongPtrW(p->pages[i],GWL_STYLE)&~WS_CAPTION)|WS_CHILD);EnumChildWindows(p->pages[i],readOnly,0);}}
    bool enabled=taskHistoryEnabled(t);TCITEMW ti{TCIF_TEXT};ti.pszText=const_cast<wchar_t*>(enabled?L"History":L"History (disabled)");TabCtrl_SetItem(p->tab,5,&ti);
    p->pages[5]=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,0,0,1,1,p->tab,nullptr,nullptr,nullptr);
    SendMessageW(p->pages[5],WM_SETFONT,SendMessageW(p->tab,WM_GETFONT,0,0),FALSE);
    columns(p->pages[5],{{L"Level",90},{L"Date and Time",150},{L"Event ID",70},{L"Task Category",170},{L"Operational Code",110},{L"Correlation Id",250}});
    if(enabled){auto rows=taskHistory(t,path);for(size_t i=0;i<rows.size();++i){auto& r=rows[i];row(p->pages[5],int(i),{r.level,r.time,r.id,r.category,r.opcode,r.correlation});}}
    previewLayout(host,*p);
}
}
