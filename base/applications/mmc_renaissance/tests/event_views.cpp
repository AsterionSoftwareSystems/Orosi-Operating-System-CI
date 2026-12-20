// Event Viewer module: filters, QueryList, custom views, log properties and saved logs, checked against the system readback.
#include "event_views.hpp"
#include <filesystem>
#include <iostream>
using namespace orosi;
namespace {
int failures=0;
void check(bool ok,const char* what){std::cout<<(ok?"PASS ":"FAIL ")<<what<<std::endl;if(!ok)++failures;}
struct Query{EVT_HANDLE p;~Query(){if(p)EvtClose(p);}};
size_t count(const wchar_t* channel,const Text& query,DWORD flags,int level=-1){
    Query q{EvtQuery(nullptr,channel,query.c_str(),flags)};if(!q.p)return size_t(-1);size_t n=0;EVT_HANDLE e[16];DWORD got=0;
    EVT_HANDLE ctx=EvtCreateRenderContext(0,nullptr,EvtRenderContextSystem);
    while(n<2000&&EvtNext(q.p,16,e,2000,0,&got)){
        for(DWORD i=0;i<got;++i){if(level>=0&&ctx){DWORD bytes=0,props=0;EvtRender(ctx,e[i],EvtRenderEventValues,0,nullptr,&bytes,&props);std::vector<BYTE> b(bytes);
                if(EvtRender(ctx,e[i],EvtRenderEventValues,bytes,b.data(),&bytes,&props)){auto v=reinterpret_cast<EVT_VARIANT*>(b.data());
                    if(v[EvtSystemLevel].Type==EvtVarTypeByte&&v[EvtSystemLevel].ByteVal!=level){for(DWORD j=i;j<got;++j)EvtClose(e[j]);EvtClose(ctx);return size_t(-2);}}}
            EvtClose(e[i]);++n;}}
    if(ctx)EvtClose(ctx);return n;}
bool throws(const EventFilter& f){try{eventFilterXPath(f);}catch(const Failure&){return true;}return false;}
}
int wmain(){
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(init))return 1;
    try{
        EventFilter f;check(eventFilterXPath(f)==L"*","empty filter is *");
        f.levels=(1u<<1)|(1u<<2);check(eventFilterXPath(f)==L"*[System[(Level=1 or Level=2)]]","critical+error XPath");
        f.levels=1u<<4;check(eventFilterXPath(f)==L"*[System[(Level=4 or Level=0)]]","information includes level 0");
        f.levels=0x3e;check(eventFilterXPath(f)==L"*","all five levels is no filter");
        f=EventFilter{};f.ids=L"1,3,5-9,-7";check(eventFilterXPath(f)==L"*[System[((EventID=1 or EventID=3 or (EventID>=5 and EventID<=9)) and EventID!=7)]]","event id list, range and exclusion");
        f=EventFilter{};f.ids=L"-4";check(eventFilterXPath(f)==L"*[System[(EventID!=4)]]","exclusion only");
        f=EventFilter{};f.sources=L"Service Control Manager, Microsoft-Windows-Kernel-General";
        check(eventFilterXPath(f)==L"*[System[Provider[@Name='Service Control Manager' or @Name='Microsoft-Windows-Kernel-General']]]","sources");
        f=EventFilter{};f.period=3;check(eventFilterXPath(f)==L"*[System[TimeCreated[timediff(@SystemTime) <= 86400000]]]","last 24 hours");
        f=EventFilter{};f.computer=L"HOST1";check(eventFilterXPath(f)==L"*[System[(Computer='HOST1')]]","computer");
        f=EventFilter{};f.user=L"S-1-5-18";check(eventFilterXPath(f)==L"*[System[Security[@UserID='S-1-5-18']]]","user SID");
        f=EventFilter{};f.ids=L"abc";check(throws(f),"bad event id rejected");f.ids=L"70000";check(throws(f),"event id out of range rejected");f.ids=L"9-3";check(throws(f),"descending range rejected");
        f=EventFilter{};f.sources=L"a'b";check(throws(f),"quote in source rejected");
        auto ql=eventQueryList({L"System",L"Application"},L"*[System[(Level=2)]]");
        check(eventQueryValid(ql),"QueryList over two channels is accepted by EvtQuery");
        check(eventQueryChannels(ql)==std::vector<Text>({L"System",L"Application"}),"channels read back");check(eventQueryXPath(ql)==L"*[System[(Level=2)]]","xpath read back");
        auto amp=eventQueryList({L"System"},L"*[System[Provider[@Name='A&B']]]");check(eventQueryXPath(amp)==L"*[System[Provider[@Name='A&B']]]","xml escaping round trip");
        Text why;check(!eventQueryValid(L"<QueryList><Query Id=\"0\"><Select Path=\"System\">*[[</Select></Query></QueryList>",&why)&&!why.empty(),"invalid query refused with a reason");
        // the filter selects exactly what it says
        f=EventFilter{};f.levels=1u<<2;auto errors=count(L"System",eventFilterXPath(f),EvtQueryChannelPath,2);
        check(errors!=size_t(-1)&&errors!=size_t(-2),"filtered System query returns only Level=2 events");
        auto all=count(L"System",L"*",EvtQueryChannelPath);check(all!=size_t(-1)&&all>=errors,"filtered count does not exceed the log");
        auto viaView=count(nullptr,eventQueryList({L"System"},eventFilterXPath(f)),EvtQueryChannelPath,2);check(viaView==errors,"custom view over System equals the channel filter");
        // custom view store
        auto dir=std::filesystem::temp_directory_path()/(L"orosi-evt-views-"+std::to_wstring(GetCurrentProcessId()));std::filesystem::create_directories(dir);
        struct Clean{std::filesystem::path p;~Clean(){std::error_code ec;std::filesystem::remove_all(p,ec);}} clean{dir};
        customViewDirectoryOverride(dir.wstring());
        CustomView v;v.name=L"Errors & \"warnings\"";v.description=L"Test <view>";v.queryList=ql;v.allUsers=true;auto file=saveCustomView(v);
        check(std::filesystem::exists(file),"custom view file written");
        auto listed=customViews();bool found=false;for(auto& c:listed)if(c.file==file&&c.name==v.name&&c.description==v.description&&c.queryList==ql)found=true;check(found,"custom view listed with name, description and query");
        CustomView u=v;u.name=L"User view";u.allUsers=false;auto file2=saveCustomView(u);check(file2!=file&&customViews().size()==2,"all-users and per-user stores");
        auto exported=(dir/L"exported.xml").wstring();exportCustomView(v,exported);auto back=readCustomViewFile(exported);check(back.name==v.name&&back.queryList==ql,"export then import keeps the view");
        CustomView bad=v;bad.queryList=L"<QueryList><Query Id=\"0\"><Select Path=\"System\">*[[</Select></Query></QueryList>";bool refused=false;try{saveCustomView(bad);}catch(const Failure&){refused=true;}check(refused,"an invalid view is not saved");
        bool notView=false;try{readCustomViewFile((dir/L"exported.xml").wstring()+L".none");}catch(const Failure&){notView=true;}check(notView,"missing view file reports failure");
        deleteCustomView(file);deleteCustomView(file2);check(customViews().empty(),"views deleted");
        auto admin=administrativeEvents(Target{});check(eventQueryValid(admin.queryList)&&admin.queryList.find(L"Level=3")!=Text::npos,"Administrative Events is a valid query over warnings and worse");
        // log properties readback
        Target local;auto s=readLogSettings(local,L"System");
        check(!s.path.empty()&&s.maxBytes>=1024*1024&&s.retention>=0&&s.retention<=2,"System log properties: path, size limit and retention");
        check(s.records>0&&s.fileBytes>0&&(s.created.dwHighDateTime||s.created.dwLowDateTime),"System log statistics");
        writeLogSettings(local,s);auto again=readLogSettings(local,L"System");check(again.maxBytes==s.maxBytes&&again.retention==s.retention&&again.enabled==s.enabled,"writing the unchanged settings reads back identically");
        LogSettings tooSmall=s;tooSmall.maxBytes=1000;bool rejected=false;try{writeLogSettings(local,tooSmall);}catch(const Failure&){rejected=true;}check(rejected,"a size under 1 MB is rejected");
        // Save All Events As: export, then query the file
        auto saved=(dir/L"System.evtx").wstring();saveEventsAs(local,L"System",{},saved);
        auto inFile=count(saved.c_str(),L"*",EvtQueryFilePath);check(inFile!=size_t(-1)&&inFile>0,"exported .evtx can be opened as a saved log");
        Target filtered;filtered.query=eventFilterXPath(f);saveEventsAs(filtered,L"System",{},(dir/L"errors.evtx").wstring());
        auto inErrors=count((dir/L"errors.evtx").c_str(),L"*",EvtQueryFilePath,2);check(inErrors!=size_t(-1)&&inErrors!=size_t(-2),"Save Filtered Log keeps only the filtered events");
        auto overview=eventOverview(local);check(overview.find(L"Summary of Administrative Events")!=Text::npos&&overview.find(L"Log Summary")!=Text::npos&&overview.find(L"Forwarded Events")!=Text::npos&&overview.find(L"	Last 7 days")!=Text::npos,"Overview page: event counts and log summary");
        bool cancelled=false;try{eventOverview(local,[]{return true;});}catch(const Failure& e){cancelled=e.code==ERROR_CANCELLED;}check(cancelled,"a cancelled Overview stops with ERROR_CANCELLED");
        auto nav=navigation(*lookup(L"eventvwr"),local);bool deferred=false;for(auto& n:nav)if(n.title==L"Administrative Events")deferred=n.view==AdministrativeEventsPending;check(deferred,"the Event Viewer tree defers the Administrative Events channel scan");
    }catch(const Failure& e){std::wcout<<L"FAIL exception: "<<describe(e)<<std::endl;++failures;}
    std::cout<<(failures?"Event Viewer tests failed: ":"Event Viewer tests passed, failures ")<<failures<<std::endl;
    CoUninitialize();return failures?1:0;}
