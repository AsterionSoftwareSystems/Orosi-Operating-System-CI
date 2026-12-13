#include "engine.hpp"
#include <chrono>
#include <cstdio>
#include <charconv>
namespace orosi {
using namespace std::chrono;
static year_month_day parseDate(const std::string& s) {
    if(s.size()!=10||s[4]!='-'||s[7]!='-') throw Error("Use YYYY-MM-DD");
    auto read=[&](int pos,int len){unsigned n=0;auto end=s.data()+pos+len;
        auto r=std::from_chars(s.data()+pos,end,n);if(r.ec!=std::errc{}||r.ptr!=end)throw Error("Invalid date");return n;};
    year_month_day d=year(int(read(0,4)))/read(5,2)/read(8,2);
    if(!d.ok()||int(d.year())<1)throw Error("Invalid Gregorian date");
    return d;
}
static year_month_day shift(year_month_day d,int y,int m) {
    long long index=(int(d.year())-1LL)*12+unsigned(d.month())-1+y*12LL+m;
    if(index<0||index>=9999*12)throw Error("Date outside years 1 through 9999");
    auto target=year(int(index/12)+1)/month(unsigned(index%12)+1);
    return target/std::min(d.day(),(target/last).day());
}
std::string offsetDate(std::string date,int y,int m,int daysCount) {
    auto d=sys_days(shift(parseDate(date),y,m))+days(daysCount);
    if(d<sys_days(year(1)/1/1)||d>sys_days(year(9999)/12/31))throw Error("Date out of range");
    year_month_day v=d;char buf[16];
    snprintf(buf,sizeof(buf),"%04d-%02u-%02u",int(v.year()),unsigned(v.month()),unsigned(v.day()));
    return buf;
}
std::string dateDifference(std::string first,std::string second) {
    auto a=parseDate(first),b=parseDate(second);
    bool reverse=a>b;if(reverse)std::swap(a,b);
    int months=(int(b.year())-int(a.year()))*12+int(unsigned(b.month()))-int(unsigned(a.month()));
    if(shift(a,0,months)>b)--months;
    auto remainder=(sys_days(b)-sys_days(shift(a,0,months))).count();
    auto total=(sys_days(b)-sys_days(a)).count();
    return std::string(reverse?"-":"")+std::to_string(total)+" days ("+std::to_string(months/12)+"y "+
        std::to_string(months%12)+"m "+std::to_string(remainder)+"d)";
}
}
