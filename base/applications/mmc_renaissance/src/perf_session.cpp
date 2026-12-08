// Orosi: Performance Monitor's live counter session (PDH) and its Add Counters dialog, kept apart from
// providers.cpp, whose headers collide with pdh.h. Language: C++20.
#include "console.hpp"
#include <pdh.h>
#include <pdhmsg.h>
#include <mutex>
#include <algorithm>
#include <cwchar>
namespace orosi {
namespace {
Text counterPath(const PerfCounter& c){return L"\\"+c.object+(c.instance.empty()?Text():L"("+c.instance+L")")+L"\\"+c.counter;}
bool same(const PerfCounter& a,const PerfCounter& b){return !_wcsicmp(a.object.c_str(),b.object.c_str())&&!_wcsicmp(a.instance.c_str(),b.instance.c_str())&&!_wcsicmp(a.counter.c_str(),b.counter.c_str());}
std::vector<Text> multiString(const std::vector<wchar_t>& buffer){
    std::vector<Text> out;for(size_t i=0;i<buffer.size()&&buffer[i];){Text s(&buffer[i]);i+=s.size()+1;out.push_back(std::move(s));}return out;
}
// One PDH query for the process, kept between refreshes so rate counters have a previous sample.
// Rows: name = counter, type = instance, value = last; cells add average, minimum and maximum over the
// last 100 samples (the Windows counter list columns) and the object.
class PerfSession {
    struct Counter {PerfCounter path;PDH_HCOUNTER handle{};std::vector<double> history;};
    std::mutex lock;PDH_HQUERY query{};std::vector<Counter> counters;
    static Text number(double v){wchar_t s[48]{};swprintf_s(s,L"%.3f",v);return s;}
    void open(){
        if(query)return;
        if(auto s=PdhOpenQueryW(nullptr,0,&query))throw Failure{L"Open performance counter query",DWORD(s),false};
        // the Windows 11 default view plus the Resource overview counters the Orosi providers publish
        for(PerfCounter c:{PerfCounter{L"Processor",L"_Total",L"% Processor Time"},PerfCounter{L"Memory",L"",L"Available MBytes"},
                PerfCounter{L"Memory",L"",L"% Committed Bytes In Use"},PerfCounter{L"LogicalDisk",L"_Total",L"% Disk Time"},
                PerfCounter{L"LogicalDisk",L"_Total",L"Disk Bytes/sec"}}){
            Counter k{c};if(PdhAddEnglishCounterW(query,counterPath(c).c_str(),0,&k.handle)==ERROR_SUCCESS)counters.push_back(std::move(k));}
        if(counters.empty())throw Failure{L"Add performance counters",ERROR_NOT_FOUND,false};
        PdhCollectQueryData(query);Sleep(1000);   // a first sample, so rate counters have a value at once
    }
public:
    static PerfSession& get(){static PerfSession session;return session;}
    std::vector<PerfCounter> list(){std::lock_guard<std::mutex> hold(lock);open();std::vector<PerfCounter> out;for(auto& c:counters)out.push_back(c.path);return out;}
    // Adds the new counters first (by localized path; a failure rolls them back and leaves the session as it was),
    // then removes the counters no longer wanted. Kept counters keep their history.
    void assign(const std::vector<PerfCounter>& wanted){
        std::lock_guard<std::mutex> hold(lock);open();
        std::vector<Counter> fresh;
        for(auto& w:wanted){
            if(std::any_of(counters.begin(),counters.end(),[&](const Counter& c){return same(c.path,w);})||
               std::any_of(fresh.begin(),fresh.end(),[&](const Counter& c){return same(c.path,w);}))continue;
            Counter k{w};auto s=PdhAddCounterW(query,counterPath(w).c_str(),0,&k.handle);
            if(s!=ERROR_SUCCESS){for(auto& f:fresh)PdhRemoveCounter(f.handle);throw Failure{L"Add counter "+counterPath(w),DWORD(s),false};}
            fresh.push_back(std::move(k));}
        for(auto it=counters.begin();it!=counters.end();){
            if(std::none_of(wanted.begin(),wanted.end(),[&](const PerfCounter& w){return same(w,it->path);})){PdhRemoveCounter(it->handle);it=counters.erase(it);}else ++it;}
        bool added=!fresh.empty();for(auto& f:fresh)counters.push_back(std::move(f));
        if(added)PdhCollectQueryData(query);
    }
    Rows sample(){
        std::lock_guard<std::mutex> hold(lock);open();
        if(counters.empty())return {};
        if(auto s=PdhCollectQueryData(query))throw Failure{L"Collect performance counters",DWORD(s),false};
        Rows out;
        for(auto& c:counters){
            PDH_FMT_COUNTERVALUE v{};DWORD type=0;Text last;
            if(PdhGetFormattedCounterValue(c.handle,PDH_FMT_DOUBLE|PDH_FMT_NOCAP100,&type,&v)==ERROR_SUCCESS){
                c.history.push_back(v.doubleValue);if(c.history.size()>100)c.history.erase(c.history.begin());last=number(v.doubleValue);}
            Text average,low,high;
            if(!c.history.empty()){double sum=0;for(double x:c.history)sum+=x;
                average=number(sum/double(c.history.size()));
                low=number(*std::min_element(c.history.begin(),c.history.end()));high=number(*std::max_element(c.history.begin(),c.history.end()));}
            Row row{c.path.counter,c.path.instance.empty()?Text(L"---"):c.path.instance,last};
            row.cells={c.path.counter,row.type,last,average,low,high,c.path.object};
            auto path=counterPath(c.path);auto bytes=reinterpret_cast<const BYTE*>(path.c_str());   // identity: the counter path
            row.identity.assign(bytes,bytes+path.size()*sizeof(wchar_t));
            out.push_back(std::move(row));
        }
        return out;
    }
};
// Add Counters (resource 10): objects, the selected object's counters and instances, the added list.
struct Picker {std::vector<Text> objects,counters,instances;std::vector<PerfCounter> added;};
enum {Objects=101,Counters,Instances,AddButton,Added,RemoveButton};
std::vector<int> selection(HWND h,int id){
    int n=int(SendDlgItemMessageW(h,id,LB_GETSELCOUNT,0,0));std::vector<int> s(n>0?n:0);
    if(n>0)SendDlgItemMessageW(h,id,LB_GETSELITEMS,n,reinterpret_cast<LPARAM>(s.data()));return s;
}
void fill(HWND h,int id,const std::vector<Text>& items){
    SendDlgItemMessageW(h,id,LB_RESETCONTENT,0,0);for(auto& s:items)SendDlgItemMessageW(h,id,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));
}
void showAdded(HWND h,const Picker& p){std::vector<Text> paths;for(auto& c:p.added)paths.push_back(counterPath(c));fill(h,Added,paths);}
INT_PTR CALLBACK pickerProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto p=reinterpret_cast<Picker*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);p=reinterpret_cast<Picker*>(l);fill(h,Objects,p->objects);showAdded(h,*p);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){
    case Objects:
        if(HIWORD(w)==LBN_SELCHANGE){int i=int(SendDlgItemMessageW(h,Objects,LB_GETCURSEL,0,0));
            if(i>=0&&size_t(i)<p->objects.size()){try{perfObjectItems(p->objects[i],p->counters,p->instances);}catch(const Failure&){p->counters.clear();p->instances.clear();}
                fill(h,Counters,p->counters);fill(h,Instances,p->instances);
                if(!p->counters.empty())SendDlgItemMessageW(h,Counters,LB_SETSEL,TRUE,0);
                if(!p->instances.empty())SendDlgItemMessageW(h,Instances,LB_SETSEL,TRUE,0);}}
        return TRUE;
    case AddButton:{
        int o=int(SendDlgItemMessageW(h,Objects,LB_GETCURSEL,0,0));if(o<0||size_t(o)>=p->objects.size())return TRUE;
        auto cs=selection(h,Counters);auto is=selection(h,Instances);
        for(int c:cs){
            std::vector<Text> instances;for(int i:is)instances.push_back(p->instances[i]);if(p->instances.empty())instances.push_back(L"");
            for(auto& inst:instances){PerfCounter pc{p->objects[o],inst,p->counters[c]};
                if(std::none_of(p->added.begin(),p->added.end(),[&](const PerfCounter& a){return same(a,pc);}))p->added.push_back(pc);}}
        showAdded(h,*p);return TRUE;}
    case RemoveButton:{auto s=selection(h,Added);std::sort(s.rbegin(),s.rend());for(int i:s)if(size_t(i)<p->added.size())p->added.erase(p->added.begin()+i);showAdded(h,*p);return TRUE;}
    case IDOK:EndDialog(h,IDOK);return TRUE;
    case IDCANCEL:EndDialog(h,IDCANCEL);return TRUE;
    }
    return FALSE;
}
}
Rows perfSample(){return PerfSession::get().sample();}
std::vector<PerfCounter> perfCounters(){return PerfSession::get().list();}
void perfAssign(const std::vector<PerfCounter>& counters){PerfSession::get().assign(counters);}
std::vector<Text> perfObjects(){
    DWORD n=0;auto s=PdhEnumObjectsW(nullptr,nullptr,nullptr,&n,PERF_DETAIL_WIZARD,TRUE);
    if(s!=PDH_MORE_DATA&&s!=ERROR_SUCCESS)throw Failure{L"Enumerate performance objects",DWORD(s),false};
    std::vector<wchar_t> buffer(n+2);s=PdhEnumObjectsW(nullptr,nullptr,buffer.data(),&n,PERF_DETAIL_WIZARD,FALSE);
    if(s!=ERROR_SUCCESS)throw Failure{L"Enumerate performance objects",DWORD(s),false};
    auto out=multiString(buffer);std::sort(out.begin(),out.end(),[](const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;});return out;
}
void perfObjectItems(const Text& object,std::vector<Text>& counters,std::vector<Text>& instances){
    DWORD nc=0,ni=0;auto s=PdhEnumObjectItemsW(nullptr,nullptr,object.c_str(),nullptr,&nc,nullptr,&ni,PERF_DETAIL_WIZARD,0);
    if(s!=PDH_MORE_DATA&&s!=ERROR_SUCCESS)throw Failure{L"Enumerate counters of "+object,DWORD(s),false};
    std::vector<wchar_t> c(nc+2),i(ni+2);
    s=PdhEnumObjectItemsW(nullptr,nullptr,object.c_str(),c.data(),&nc,ni?i.data():nullptr,&ni,PERF_DETAIL_WIZARD,0);
    if(s!=ERROR_SUCCESS)throw Failure{L"Enumerate counters of "+object,DWORD(s),false};
    counters=multiString(c);instances=multiString(i);
}
bool chooseCounters(HWND owner){
    Picker p{perfObjects(),{},{},perfCounters()};
    auto rc=DialogBoxParamW(nullptr,MAKEINTRESOURCEW(10),owner,pickerProc,reinterpret_cast<LPARAM>(&p));
    if(rc==-1)wincheck(false,L"Open Add Counters");if(rc!=IDOK)return false;
    perfAssign(p.added);return true;
}
}
