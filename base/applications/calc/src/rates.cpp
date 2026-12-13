#include "rates.hpp"
#include <winhttp.h>
#include <regex>
#include <set>
namespace orosi {
Rates readRates(const std::string& xml){
    if(xml.size()>65536)throw Error("Currency feed too large");
    std::smatch m;
    static const std::regex date(R"(time=['"]([0-9]{4}-[0-9]{2}-[0-9]{2})['"])");
    if(!std::regex_search(xml,m,date))throw Error("Missing currency date");
    Rates r;r.xml=xml;r.date=offsetDate(m[1].str(),0,0,0);
    r.units.push_back({9901,20000,"x","x",L"EUR"});
    static const std::regex entry(R"(currency=['"]([A-Z]{3})['"]\s+rate=['"]([0-9]{1,10}(?:\.[0-9]{1,10})?)['"])");
    std::set<std::string> codes{"EUR"};
    for(std::sregex_iterator i(xml.begin(),xml.end(),entry),end;i!=end;++i){
        auto code=(*i)[1].str(),rate=(*i)[2].str();
        if(!codes.insert(code).second||std::stod(rate)<=0)throw Error("Invalid currency rate");
        r.units.push_back({9901,int(20000+r.units.size()),"x/"+rate,"x*"+rate,{code.begin(),code.end()}});
    }
    if(r.units.size()<2)throw Error("Empty currency feed");
    return r;
}
struct Internet {HINTERNET h;~Internet(){if(h)WinHttpCloseHandle(h);} };
Rates downloadRates(){
    Internet session{WinHttpOpen(L"Orosi Calculator/1.0",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,nullptr,nullptr,0)};
    if(!session.h)throw Error("Network unavailable");
    WinHttpSetTimeouts(session.h,4000,4000,4000,5000);
    Internet conn{WinHttpConnect(session.h,L"www.ecb.europa.eu",INTERNET_DEFAULT_HTTPS_PORT,0)};
    Internet req{WinHttpOpenRequest(conn.h,L"GET",L"/stats/eurofxref/eurofxref-daily.xml",nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
    if(!req.h||!WinHttpSendRequest(req.h,nullptr,0,nullptr,0,0,0)||!WinHttpReceiveResponse(req.h,nullptr))
        throw Error("Cannot retrieve ECB rates");
    DWORD status=0,n=sizeof(status);
    if(!WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&n,nullptr)||status!=200)
        throw Error("ECB service unavailable");
    std::string xml;char buf[4096];DWORD got;
    auto deadline=GetTickCount64()+15000;
    do{
        if(GetTickCount64()>deadline)throw Error("Currency request timed out");
        if(!WinHttpReadData(req.h,buf,sizeof(buf),&got))throw Error("Incomplete currency feed");
        xml.append(buf,got);if(xml.size()>65536)throw Error("Currency feed too large");
    }while(got);
    return readRates(xml);
}
}
