#include "engine.hpp"
namespace orosi {
const std::vector<Unit>& units() {
    static const std::vector<Unit> all=[] {
        std::vector<Unit> v={
#include "units.inc"
        };
        int id=10000;
        auto add=[&](int cat,const wchar_t* label,std::string factor){
            v.push_back({cat,id++,"x*"+factor,"x/"+factor,label});
        };
        for(auto [name,factor]:std::initializer_list<std::pair<const wchar_t*,const char*>>{
            {L"Bit","1"},{L"Byte","8"},{L"Kilobyte (kB)","8000"},{L"Kibibyte (KiB)","8192"},
            {L"Megabyte (MB)","8e6"},{L"Mebibyte (MiB)","8388608"},{L"Gigabyte (GB)","8e9"},
            {L"Gibibyte (GiB)","8589934592"},{L"Terabyte (TB)","8e12"},{L"Tebibyte (TiB)","8796093022208"},
            {L"Petabyte (PB)","8e15"},{L"Pebibyte (PiB)","9007199254740992"}})add(9900,name,factor);
        for(auto [name,factor]:std::initializer_list<std::pair<const wchar_t*,const char*>>{
            {L"Teaspoon (US)","0.00492892159375"},{L"Tablespoon (US)","0.01478676478125"},
            {L"Cup (US)","0.2365882365"},{L"Cup (metric)","0.25"}})add(IDS_CONV_VOLUME,name,factor);
        return v;
    }();
    return all;
}
Real convert(const Real& input,const Unit& a,const Unit& b) {
    if(a.category!=b.category)throw Error("Incompatible dimensions");
    if(a.id==b.id)return input;
    auto base=Expression(a.from).evaluate(input);
    return Expression(b.to).evaluate(base);
}
}
