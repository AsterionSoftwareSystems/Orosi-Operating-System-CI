// Orosi: the Task Scheduler definition behind Create Task and the task Properties dialog, as Task Scheduler XML
// (schema "http://schemas.microsoft.com/windows/2004/02/mit/task", version 1.2). The dialog edits a TaskModel;
// registration goes through ITaskFolder::RegisterTask with the XML. Language: C++.
#include "console.hpp"
#include <xmllite.h>
#include <taskschd.h>
#include <shlwapi.h>
#include <wrl/client.h>
namespace orosi {
namespace {
const wchar_t* dayNames[]={L"Sunday",L"Monday",L"Tuesday",L"Wednesday",L"Thursday",L"Friday",L"Saturday"};
const wchar_t* monthNames[]={L"January",L"February",L"March",L"April",L"May",L"June",L"July",L"August",L"September",L"October",L"November",L"December"};
Text esc(const Text& s){Text r;for(wchar_t c:s){switch(c){case L'&':r+=L"&amp;";break;case L'<':r+=L"&lt;";break;case L'>':r+=L"&gt;";break;case L'"':r+=L"&quot;";break;default:r+=c;}}return r;}
struct W{Text s;int depth=0;
    void open(const Text& tag,const Text& attrs={}){s+=Text(size_t(depth)*2,L' ')+L"<"+tag+attrs+L">\r\n";++depth;}
    void close(const Text& tag){--depth;s+=Text(size_t(depth)*2,L' ')+L"</"+tag+L">\r\n";}
    void leaf(const Text& tag,const Text& v){s+=Text(size_t(depth)*2,L' ')+L"<"+tag+L">"+esc(v)+L"</"+tag+L">\r\n";}
    void opt(const Text& tag,const Text& v){if(!v.empty())leaf(tag,v);}
    void flag(const Text& tag,bool v){leaf(tag,v?L"true":L"false");}
    void empty(const Text& tag){s+=Text(size_t(depth)*2,L' ')+L"<"+tag+L" />\r\n";}};
void writeTrigger(W& w,const TaskTrigger& t){
    static const wchar_t* tags[]={L"TimeTrigger",L"CalendarTrigger",L"CalendarTrigger",L"CalendarTrigger",L"LogonTrigger",L"BootTrigger",L"IdleTrigger"};
    Text tag=tags[int(t.kind)];w.open(tag);
    if(!t.repeatInterval.empty()){w.open(L"Repetition");w.leaf(L"Interval",t.repeatInterval);w.opt(L"Duration",t.repeatDuration);w.flag(L"StopAtDurationEnd",t.stopAtDurationEnd);w.close(L"Repetition");}
    w.opt(L"StartBoundary",t.start);w.opt(L"EndBoundary",t.end);w.opt(L"ExecutionTimeLimit",t.executionLimit);w.flag(L"Enabled",t.enabled);
    switch(t.kind){
    case TaskTrigger::Once:w.opt(L"RandomDelay",t.delay);break;
    case TaskTrigger::Daily:w.opt(L"RandomDelay",t.delay);w.open(L"ScheduleByDay");w.leaf(L"DaysInterval",std::to_wstring(t.interval));w.close(L"ScheduleByDay");break;
    case TaskTrigger::Weekly:w.opt(L"RandomDelay",t.delay);w.open(L"ScheduleByWeek");w.open(L"DaysOfWeek");for(int i=0;i<7;++i)if(t.days&(1u<<i))w.empty(dayNames[i]);w.close(L"DaysOfWeek");
        w.leaf(L"WeeksInterval",std::to_wstring(t.interval));w.close(L"ScheduleByWeek");break;
    case TaskTrigger::Monthly:w.opt(L"RandomDelay",t.delay);w.open(L"ScheduleByMonth");w.open(L"DaysOfMonth");for(int i=0;i<31;++i)if(t.days&(1u<<i))w.leaf(L"Day",std::to_wstring(i+1));
        if(t.lastDay)w.leaf(L"Day",L"Last");w.close(L"DaysOfMonth");w.open(L"Months");for(int i=0;i<12;++i)if(t.months&(1u<<i))w.empty(monthNames[i]);w.close(L"Months");w.close(L"ScheduleByMonth");break;
    case TaskTrigger::Logon:w.opt(L"UserId",t.userId);w.opt(L"Delay",t.delay);break;
    case TaskTrigger::Boot:w.opt(L"Delay",t.delay);break;
    case TaskTrigger::Idle:break;}
    w.close(tag);
}
int indexOf(const wchar_t* const* names,int n,const Text& s){for(int i=0;i<n;++i)if(s==names[i])return i;return -1;}
}
Text taskToXml(const TaskModel& m){
    W w;w.s=L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n";
    w.open(L"Task",L" version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\"");
    w.open(L"RegistrationInfo");w.opt(L"Date",m.date);w.opt(L"Author",m.author);w.opt(L"Description",m.description);w.opt(L"URI",m.uri);w.close(L"RegistrationInfo");
    w.open(L"Triggers");for(auto& t:m.triggers)writeTrigger(w,t);w.close(L"Triggers");
    w.open(L"Principals");w.open(L"Principal",L" id=\"Author\"");w.opt(L"UserId",m.userId);
    w.leaf(L"LogonType",m.logonType==TASK_LOGON_PASSWORD?L"Password":m.logonType==TASK_LOGON_S4U?L"S4U":m.logonType==TASK_LOGON_SERVICE_ACCOUNT?L"ServiceAccount":L"InteractiveToken");
    w.leaf(L"RunLevel",m.highest?L"HighestAvailable":L"LeastPrivilege");w.close(L"Principal");w.close(L"Principals");
    w.open(L"Settings");w.leaf(L"MultipleInstancesPolicy",m.multipleInstances);w.flag(L"DisallowStartIfOnBatteries",m.disallowOnBatteries);
    w.flag(L"StopIfGoingOnBatteries",m.stopOnBatteries);w.flag(L"AllowHardTerminate",m.allowHardTerminate);w.flag(L"StartWhenAvailable",m.startWhenAvailable);
    w.flag(L"RunOnlyIfNetworkAvailable",m.onlyIfNetwork);w.open(L"IdleSettings");w.leaf(L"Duration",m.idleDuration);w.leaf(L"WaitTimeout",m.idleWait);
    w.flag(L"StopOnIdleEnd",m.stopOnIdleEnd);w.flag(L"RestartOnIdle",m.restartOnIdle);w.close(L"IdleSettings");w.flag(L"AllowStartOnDemand",m.allowDemandStart);
    w.flag(L"Enabled",m.enabled);w.flag(L"Hidden",m.hidden);w.flag(L"RunOnlyIfIdle",m.onlyIfIdle);w.flag(L"WakeToRun",m.wakeToRun);
    w.leaf(L"ExecutionTimeLimit",m.executionLimit.empty()?Text(L"PT0S"):m.executionLimit);w.opt(L"DeleteExpiredTaskAfter",m.deleteExpiredAfter);
    if(m.restartCount){w.open(L"RestartOnFailure");w.leaf(L"Interval",m.restartInterval);w.leaf(L"Count",std::to_wstring(m.restartCount));w.close(L"RestartOnFailure");}
    w.leaf(L"Priority",L"7");w.close(L"Settings");
    w.open(L"Actions",L" Context=\"Author\"");for(auto& a:m.actions){w.open(L"Exec");w.leaf(L"Command",a.path);w.opt(L"Arguments",a.args);w.opt(L"WorkingDirectory",a.workdir);w.close(L"Exec");}
    w.close(L"Actions");w.close(L"Task");return w.s;
}
TaskModel taskFromXml(const Text& xml){
    using Microsoft::WRL::ComPtr;TaskModel m;
    // the definition comes back as UTF-16 text; give the reader the bytes with a BOM so the declaration's encoding agrees
    std::vector<BYTE> bytes{0xFF,0xFE};bytes.insert(bytes.end(),reinterpret_cast<const BYTE*>(xml.data()),reinterpret_cast<const BYTE*>(xml.data()+xml.size()));
    ComPtr<IStream> stream;stream.Attach(SHCreateMemStream(bytes.data(),UINT(bytes.size())));if(!stream)throw Failure{L"Read task definition",ERROR_OUTOFMEMORY,false};
    ComPtr<IXmlReader> r;checked(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(r.GetAddressOf()),nullptr),L"Create XML reader");
    checked(r->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit),L"Disable DTD processing");checked(r->SetInput(stream.Get()),L"Read task definition");
    std::vector<Text> path;XmlNodeType type;bool inExec=false;
    auto at=[&](size_t i)->const Text&{static const Text none;return i<path.size()?path[i]:none;};
    while(r->Read(&type)==S_OK){
        if(type==XmlNodeType_Element){const wchar_t* name=nullptr;r->GetLocalName(&name,nullptr);Text e=name;BOOL isEmpty=r->IsEmptyElement();path.push_back(e);
            if(path.size()==3&&at(1)==L"Triggers"){TaskTrigger t;t.kind=e==L"TimeTrigger"?TaskTrigger::Once:e==L"LogonTrigger"?TaskTrigger::Logon:e==L"BootTrigger"?TaskTrigger::Boot:
                e==L"IdleTrigger"?TaskTrigger::Idle:TaskTrigger::Daily;t.supported=e==L"TimeTrigger"||e==L"CalendarTrigger"||e==L"LogonTrigger"||e==L"BootTrigger"||e==L"IdleTrigger";
                t.kind=t.supported?t.kind:TaskTrigger::Once;t.source=e;m.triggers.push_back(t);}
            if(path.size()==4&&at(1)==L"Triggers"&&!m.triggers.empty()){if(e==L"ScheduleByWeek")m.triggers.back().kind=TaskTrigger::Weekly;if(e==L"ScheduleByMonth")m.triggers.back().kind=TaskTrigger::Monthly;
                if(e==L"ScheduleByMonthDayOfWeek"){m.triggers.back().supported=false;m.triggers.back().source=e;}}
            if(at(1)==L"Triggers"&&!m.triggers.empty()){auto& t=m.triggers.back();
                if(at(4)==L"DaysOfWeek"&&path.size()==6){int i=indexOf(dayNames,7,e);if(i>=0)t.days|=1u<<i;}
                if(at(4)==L"Months"&&path.size()==6){int i=indexOf(monthNames,12,e);if(i>=0)t.months|=1u<<i;}}
            if(path.size()==3&&at(1)==L"Actions"){if(e==L"Exec"){m.actions.push_back({});inExec=true;}else{m.otherActions=true;inExec=false;}}
            if(isEmpty)path.pop_back();}
        else if(type==XmlNodeType_EndElement)path.pop_back();
        else if(type==XmlNodeType_Text||type==XmlNodeType_CDATA){const wchar_t* v=nullptr;r->GetValue(&v,nullptr);Text val=v;Text leaf=path.empty()?Text{}:path.back();bool on=val==L"true";
            if(at(1)==L"RegistrationInfo"){if(leaf==L"Author")m.author=val;else if(leaf==L"Description")m.description=val;else if(leaf==L"URI")m.uri=val;else if(leaf==L"Date")m.date=val;}
            else if(at(1)==L"Principals"&&at(2)==L"Principal"){if(leaf==L"UserId")m.userId=val;else if(leaf==L"RunLevel")m.highest=val==L"HighestAvailable";
                else if(leaf==L"LogonType")m.logonType=val==L"Password"?TASK_LOGON_PASSWORD:val==L"S4U"?TASK_LOGON_S4U:val==L"ServiceAccount"?TASK_LOGON_SERVICE_ACCOUNT:TASK_LOGON_INTERACTIVE_TOKEN;}
            else if(at(1)==L"Settings"){
                if(at(2)==L"IdleSettings"){if(leaf==L"Duration")m.idleDuration=val;else if(leaf==L"WaitTimeout")m.idleWait=val;else if(leaf==L"StopOnIdleEnd")m.stopOnIdleEnd=on;else if(leaf==L"RestartOnIdle")m.restartOnIdle=on;}
                else if(at(2)==L"RestartOnFailure"){if(leaf==L"Interval")m.restartInterval=val;else if(leaf==L"Count")m.restartCount=_wtoi(val.c_str());}
                else if(leaf==L"MultipleInstancesPolicy")m.multipleInstances=val;else if(leaf==L"DisallowStartIfOnBatteries")m.disallowOnBatteries=on;
                else if(leaf==L"StopIfGoingOnBatteries")m.stopOnBatteries=on;else if(leaf==L"AllowHardTerminate")m.allowHardTerminate=on;
                else if(leaf==L"StartWhenAvailable")m.startWhenAvailable=on;else if(leaf==L"RunOnlyIfNetworkAvailable")m.onlyIfNetwork=on;
                else if(leaf==L"AllowStartOnDemand")m.allowDemandStart=on;else if(leaf==L"Enabled")m.enabled=on;else if(leaf==L"Hidden")m.hidden=on;
                else if(leaf==L"RunOnlyIfIdle")m.onlyIfIdle=on;else if(leaf==L"WakeToRun")m.wakeToRun=on;else if(leaf==L"ExecutionTimeLimit")m.executionLimit=val;
                else if(leaf==L"DeleteExpiredTaskAfter")m.deleteExpiredAfter=val;}
            else if(at(1)==L"Triggers"&&!m.triggers.empty()){auto& t=m.triggers.back();
                if(at(3)==L"Repetition"){if(leaf==L"Interval")t.repeatInterval=val;else if(leaf==L"Duration")t.repeatDuration=val;else if(leaf==L"StopAtDurationEnd")t.stopAtDurationEnd=on;}
                else if(leaf==L"StartBoundary")t.start=val;else if(leaf==L"EndBoundary")t.end=val;else if(leaf==L"Enabled")t.enabled=on;
                else if(leaf==L"ExecutionTimeLimit")t.executionLimit=val;else if(leaf==L"RandomDelay"||leaf==L"Delay")t.delay=val;else if(leaf==L"UserId")t.userId=val;
                else if(leaf==L"DaysInterval"||leaf==L"WeeksInterval")t.interval=_wtoi(val.c_str());
                else if(leaf==L"Day"){if(val==L"Last")t.lastDay=true;else{int d=_wtoi(val.c_str());if(d>=1&&d<=31)t.days|=1u<<(d-1);}}}
            else if(at(1)==L"Actions"&&inExec&&!m.actions.empty()){auto& a=m.actions.back();if(leaf==L"Command")a.path=val;else if(leaf==L"Arguments")a.args=val;else if(leaf==L"WorkingDirectory")a.workdir=val;}}
    }
    return m;
}
}
