// Orosi: Performance Monitor's live counter session (PDH), kept apart from providers.cpp, whose
// headers collide with pdh.h. Language: C++20.
#include "console.hpp"
#include <pdh.h>
#include <mutex>
#include <algorithm>
#include <cwchar>
namespace orosi {
namespace {
// Performance Monitor: one PDH query for the process, kept between refreshes so rate counters have a
// previous sample. Rows: name = counter, type = instance, value = last; cells add average, minimum and
// maximum over the last 100 samples (the Windows counter list columns) and the object.
class PerfSession {
    struct Counter {Text object,counter,instance;PDH_HCOUNTER handle{};std::vector<double> history;};
    std::mutex lock;PDH_HQUERY query{};std::vector<Counter> counters;
    static Text number(double v){wchar_t s[48]{};swprintf_s(s,L"%.3f",v);return s;}
    void add(const wchar_t* object,const wchar_t* instance,const wchar_t* counter){
        Text path=Text(L"\\")+object+(instance?Text(L"(")+instance+L")":Text())+L"\\"+counter;Counter c{object,counter,instance?instance:L""};
        if(PdhAddEnglishCounterW(query,path.c_str(),0,&c.handle)==ERROR_SUCCESS)counters.push_back(std::move(c));
    }
public:
    static PerfSession& get(){static PerfSession session;return session;}
    Rows sample(){
        std::lock_guard<std::mutex> hold(lock);
        if(!query){
            if(auto s=PdhOpenQueryW(nullptr,0,&query))throw Failure{L"Open performance counter query",DWORD(s),false};
            // the Windows 11 default view and the Resource overview counters that the Orosi providers publish
            add(L"Processor",L"_Total",L"% Processor Time");add(L"Memory",nullptr,L"Available MBytes");
            add(L"Memory",nullptr,L"% Committed Bytes In Use");add(L"LogicalDisk",L"_Total",L"% Disk Time");
            add(L"LogicalDisk",L"_Total",L"Disk Bytes/sec");
            if(counters.empty())throw Failure{L"Add performance counters",ERROR_NOT_FOUND,false};
            PdhCollectQueryData(query);Sleep(1000);   // a first sample, so rate counters have one value at once
        }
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
            Row row{c.counter,c.instance.empty()?Text(L"---"):c.instance,last};row.cells={c.counter,row.type,last,average,low,high,c.object};
            out.push_back(std::move(row));
        }
        return out;
    }
};
}
Rows perfSample(){return PerfSession::get().sample();}
}
