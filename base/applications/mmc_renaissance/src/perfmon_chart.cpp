// Orosi: Performance Monitor's chart model: the counters of one PDH query, their samples over the chart
// duration and the statistics the value bar, histogram and report show. Language: C++20.
#include "perfmon.hpp"
#include <cwchar>
#include <limits>
namespace orosi::perfmon {
namespace {
const double NaN=std::numeric_limits<double>::quiet_NaN();
}

Text Series::path() const {
    Text p=machine+L"\\"+object;
    if(!instance.empty())p+=L"("+(parent.empty()?Text():parent+L"/")+instance+L")";
    return p+L"\\"+counter;
}

// The Windows 11 sequence of line colors for new counters.
COLORREF defaultColor(size_t index){
    static const COLORREF colors[]={RGB(255,0,0),RGB(0,128,0),RGB(0,0,255),RGB(255,0,255),RGB(0,128,128),RGB(128,0,0),RGB(0,0,128),
        RGB(128,128,0),RGB(128,0,128),RGB(0,255,0),RGB(0,255,255),RGB(255,128,0),RGB(64,64,64),RGB(128,64,0),RGB(0,128,255),RGB(255,0,128)};
    return colors[index%std::size(colors)];
}

Text scaleText(int power){
    if(power>=0){Text s=L"1";for(int i=0;i<power;++i)s+=L"0";return s+L".0";}
    Text s=L"0.";for(int i=1;i<-power;++i)s+=L"0";return s+L"1";
}

// Three decimals as on Windows; the group separator follows the Appearance setting.
Text numberText(double v,bool groupSeparator){
    if(std::isnan(v))return L"---";
    wchar_t raw[64]{};swprintf(raw,64,L"%.3f",v);
    if(!groupSeparator)return raw;
    NUMBERFMTW f{};wchar_t dec[8]{},sep[8]{};GetLocaleInfoW(LOCALE_USER_DEFAULT,LOCALE_SDECIMAL,dec,8);GetLocaleInfoW(LOCALE_USER_DEFAULT,LOCALE_STHOUSAND,sep,8);
    f.NumDigits=3;f.LeadingZero=1;f.Grouping=3;f.lpDecimalSep=dec;f.lpThousandSep=sep;f.NegativeOrder=1;
    wchar_t out[96]{};return GetNumberFormatW(LOCALE_USER_DEFAULT,0,raw,&f,out,96)?Text(out):Text(raw);
}

Text localMachine(){wchar_t n[MAX_COMPUTERNAME_LENGTH+1]{};DWORD len=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(n,&len);return Text(L"\\\\")+n;}

Chart::Chart(){
    if(auto s=PdhOpenQueryW(nullptr,0,&query))throw Failure{L"Open performance counter query",DWORD(s),false};
}
Chart::~Chart(){if(query)PdhCloseQuery(query);}

bool Chart::add(Series s,Text* error){
    if(s.machine.empty())s.machine=localMachine();
    if(!settings.allowDuplicates)
        for(auto& e:series)if(!_wcsicmp(e.path().c_str(),s.path().c_str())){if(error)*error=L"The counter is already in the chart.";return false;}
    auto status=PdhAddCounterW(query,s.path().c_str(),0,&s.handle);
    if(status!=ERROR_SUCCESS){if(error){wchar_t m[32];swprintf(m,32,L"0x%08lX",ULONG(status));*error=Text(L"Unable to add counter ")+s.path()+L" ("+m+L")";}return false;}
    // a scale that brings the counter's usual range into the graph, from PDH's default scale
    DWORD size=0;PdhGetCounterInfoW(s.handle,FALSE,&size,nullptr);
    if(size>=sizeof(PDH_COUNTER_INFO_W)){std::vector<BYTE> buffer(size);auto info=reinterpret_cast<PPDH_COUNTER_INFO_W>(buffer.data());
        if(PdhGetCounterInfoW(s.handle,FALSE,&size,info)==ERROR_SUCCESS)s.scalePower=std::clamp<int>(info->lDefaultScale,-7,7);}
    s.values.assign(position?std::min(position,capacity()):0,NaN);   // a counter added later starts empty
    series.push_back(std::move(s));
    PdhCollectQueryData(query);                     // primes rate counters
    return true;
}

void Chart::remove(size_t i){if(i>=series.size())return;PdhRemoveCounter(series[i].handle);series.erase(series.begin()+i);}

void Chart::clear(){for(auto& s:series){s.values.clear();s.haveLast=false;}stamps.clear();position=0;}

void Chart::sample(){
    SYSTEMTIME now{};GetLocalTime(&now);
    PdhCollectQueryData(query);
    size_t cap=capacity();
    for(auto& s:series){
        PDH_FMT_COUNTERVALUE v{};DWORD type=0;double value=NaN;
        if(PdhGetFormattedCounterValue(s.handle,PDH_FMT_DOUBLE|PDH_FMT_NOCAP100,&type,&v)==ERROR_SUCCESS&&
           (v.CStatus==PDH_CSTATUS_VALID_DATA||v.CStatus==PDH_CSTATUS_NEW_DATA)){value=v.doubleValue;s.last=value;s.haveLast=true;}
        s.values.push_back(value);while(s.values.size()>cap)s.values.pop_front();
    }
    stamps.push_back(now);while(stamps.size()>cap)stamps.pop_front();
    ++position;
}

bool Chart::stats(const Series& s,double& last,double& average,double& minimum,double& maximum) const {
    double sum=0;size_t n=0;minimum=std::numeric_limits<double>::max();maximum=-minimum;
    for(double v:s.values)if(!std::isnan(v)){sum+=v;++n;minimum=std::min(minimum,v);maximum=std::max(maximum,v);}
    if(!n){last=average=minimum=maximum=NaN;return false;}
    last=s.haveLast?s.last:NaN;average=sum/double(n);return true;
}

double Chart::reportValue(const Series& s) const {
    double last,average,minimum,maximum;if(!stats(s,last,average,minimum,maximum))return NaN;
    switch(settings.reportData){
    case ReportData::Minimum:return minimum;
    case ReportData::Maximum:return maximum;
    case ReportData::Average:return average;
    default:return last;                            // Default and Current: the last sample of live data
    }
}
}
