#include "Catalog.h"
#include <map>
#include <set>
#include <cstdio>
#include <cstring>

Table::Table(int id) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    auto p = static_cast<const BYTE*>(LockResource(LoadResource(nullptr, res)));
    auto bytes = SizeofResource(nullptr, res);
    if (!p || bytes < sizeof(DWORD)) throw std::runtime_error("Missing Unicode data");
    size = *reinterpret_cast<const DWORD*>(p);
    if (size > (bytes-4)/sizeof(Entry)) throw std::runtime_error("Invalid Unicode data");
    rows = reinterpret_cast<const Entry*>(p+4);
    pool = reinterpret_cast<const char*>(rows+size);
}

const char* Table::raw(UINT32 cp) const {
    auto it = std::lower_bound(rows, rows+size, cp,
        [](const Entry& row, UINT32 point){ return row.last < point; });
    return it == rows+size || cp < it->first ? "" : pool+it->offset;
}
std::wstring Table::lookup(UINT32 cp) const {
    auto p=raw(cp);
    if (!*p) return std::wstring();
    int n=static_cast<int>(strlen(p));
    int len=MultiByteToWideChar(CP_UTF8,0,p,n,nullptr,0);
    std::wstring result(len,L' ');
    MultiByteToWideChar(CP_UTF8,0,p,n,&result[0],len);
    return result;
}
std::vector<std::wstring> Table::values() const {
    std::set<UINT32> visited;
    std::set<std::wstring> groups;
    for (size_t i=0; i<size; ++i) {
        if (!visited.insert(rows[i].offset).second) continue;
        auto s=lookup(rows[i].first);
        size_t begin=0;
        do {
            auto end=s.find(L'|',begin);
            groups.insert(s.substr(begin,end-begin));
            if (end==s.npos) break;
            begin=end+1;
        } while (begin<s.size());
    }
    return std::vector<std::wstring>(groups.begin(),groups.end());

}
namespace {
const wchar_t* const sjisLabels[]={L"Halfwidth",L"Symbols, digits and Latin",L"Hiragana and Katakana",
    L"Greek",L"Cyrillic",L"Special characters",L"Level one kanji",L"Level two kanji",L"Extensions"};
const std::vector<std::wstring> sjisNames(sjisLabels,sjisLabels+ARRAYSIZE(sjisLabels));
int sjisGroup(UINT32 cp) {
    if (!inCodePage(cp,932)) return -1;
    auto s=glyph(cp); char buf[4];
    int n=WideCharToMultiByte(932,0,s.data(),static_cast<int>(s.size()),buf,4,nullptr,nullptr);
    if (n==1) return 0;
    if (n!=2) return -1;
    auto x=(static_cast<unsigned char>(buf[0])<<8)|static_cast<unsigned char>(buf[1]);
    if ((x>=0x829f && x<=0x82f1) || (x>=0x8340 && x<=0x8396)) return 2;
    if (x>=0x839f && x<=0x83d6) return 3;
    if (x>=0x8440 && x<=0x8491) return 4;
    if (x>=0x8140 && x<=0x829a) return 1;
    if (x>=0x849f && x<=0x889e) return 5;
    if (x>=0x889f && x<=0x9872) return 6;
    if (x>=0x989f && x<=0xeaa4) return 7;
    return 8;
}
}
std::vector<std::wstring> Catalog::groups(int group) const {
    if (group==1) return blocks.values();
    if (group==2) return categories.values();
    if (group==8) return han[0].values();
    if (group==9) return sjisNames;
    if (group>=3 && group<=7) return han[group-3].values();
    return std::vector<std::wstring>();
}
bool Catalog::inGroup(UINT32 cp,int group,const std::wstring& sub) const {
    if (!group) return true;
    if (group<=2) return sub.empty() || (group==1?blocks:categories).lookup(cp)==sub;
    if (group==9) {
        auto i=sjisGroup(cp);
        return i>=0 && (sub.empty() || sjisNames[i]==sub);
    }
    if (group==8 && !inCodePage(cp,932)) return false;
    auto s=han[group==8?0:group-3].lookup(cp);
    if (s.empty() || sub.empty()) return !s.empty();
    return (L"|"+s+L"|").find(L"|"+sub+L"|")!=std::wstring::npos;
}
std::wstring glyph(UINT32 cp) {
    if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return std::wstring();
    if (cp <= 0xffff) return std::wstring(1,static_cast<wchar_t>(cp));
    cp -= 0x10000;
    { const wchar_t pair[2]={static_cast<wchar_t>(0xd800+(cp>>10)),static_cast<wchar_t>(0xdc00+(cp&1023))}; return std::wstring(pair,2); }
}
std::wstring code(UINT32 cp) {
    wchar_t buf[12];
    swprintf_s(buf,_countof(buf),L"U+%04X",cp);
    return buf;
}
std::wstring Catalog::name(UINT32 cp) const {
    auto s = names.lookup(cp);
    auto pos = s.find(L'*');
    if (pos != s.npos) s.replace(pos,1,code(cp).substr(2));
    if (s.empty()) s = aliases.lookup(cp);
    return s;
}
std::wstring Catalog::category(UINT32 cp) const {
    static const wchar_t* const labels[] = {
        L"Lu Uppercase Letter",L"Ll Lowercase Letter",L"Lt Titlecase Letter",L"Lm Modifier Letter",L"Lo Other Letter",
        L"Mn Nonspacing Mark",L"Mc Spacing Mark",L"Me Enclosing Mark",L"Nd Decimal Number",L"Nl Letter Number",
        L"No Other Number",L"Pc Connector Punctuation",L"Pd Dash Punctuation",L"Ps Open Punctuation",
        L"Pe Close Punctuation",L"Pi Initial Punctuation",L"Pf Final Punctuation",L"Po Other Punctuation",
        L"Sm Math Symbol",L"Sc Currency Symbol",L"Sk Modifier Symbol",L"So Other Symbol",L"Zs Space Separator",
        L"Zl Line Separator",L"Zp Paragraph Separator",L"Cc Control",L"Cf Format",L"Cs Surrogate",
        L"Co Private Use",L"Cn Unassigned"};
    auto s = categories.lookup(cp);
    for (auto label : labels) if (s.size()==2 && wcsncmp(label,s.c_str(),2)==0) return label;
    return s;
}
std::wstring fold(std::wstring s) {
    if (!s.empty()) CharUpperBuffW(&s[0],static_cast<DWORD>(s.size()));
    return s;
}
void Catalog::search(std::vector<UINT32>& points,const std::wstring& q) const {
    if (q.empty()) return;
    bool explicitCode=q.rfind(L"U+",0)==0 || q.rfind(L"0X",0)==0;
    std::wstring hex=q.substr(explicitCode?2:0);
    UINT32 wanted=UINT_MAX;
    if (hex.size()>=(explicitCode?1u:4u) && hex.size()<=6 && hex.find_first_not_of(L"0123456789ABCDEF")==hex.npos)
        wanted=wcstoul(hex.c_str(),nullptr,16);
    std::string ascii;
    bool isAscii=std::find_if(q.begin(),q.end(),[](wchar_t c){return c>=128;})==q.end();
    if (isAscii) {
        ascii.reserve(q.size());
        for (wchar_t ch:q) ascii.push_back(static_cast<char>(ch));
    }
    std::map<const char*,bool> blockCache,categoryCache;
    auto matches=[&](UINT32 cp) {
        if (cp==wanted) return true;
        if (explicitCode) return false;
        if (q.size()<=2 && fold(glyph(cp))==q) return true;
        if (!isAscii) return false;
        const char* label=names.raw(cp);
        const char* star=std::strchr(label,'*');
        if (star) {
            // UCD algorithmic names end with an uppercase hexadecimal scalar.
            size_t pattern=static_cast<size_t>(star-label);
            char buffer[128];
            if (pattern+6<sizeof(buffer)) {
                std::memcpy(buffer,label,pattern);
                _snprintf(buffer+pattern,sizeof(buffer)-pattern-1,"%X",static_cast<unsigned>(cp)); buffer[sizeof(buffer)-1]=0;
                if (std::strstr(buffer,ascii.c_str())) return true;
            }
        } else if (std::strstr(label,ascii.c_str())) return true;
        if (std::strstr(aliases.raw(cp),ascii.c_str())) return true;
        std::pair<std::map<const char*,bool>::iterator,bool> block=blockCache.insert(std::make_pair(blocks.raw(cp),false));
        if (block.second) block.first->second=fold(blocks.lookup(cp)).find(q)!=q.npos;
        if (block.first->second) return true;
        std::pair<std::map<const char*,bool>::iterator,bool> cat=categoryCache.insert(std::make_pair(categories.raw(cp),false));
        if (cat.second) cat.first->second=fold(category(cp)).find(q)!=q.npos;
        return cat.first->second;
    };
    points.erase(std::remove_if(points.begin(),points.end(),[&](UINT32 cp){return !matches(cp);}),points.end());
}
bool inCodePage(UINT32 cp, UINT page) {
    if (!page) return true;
    auto s=glyph(cp);
    char buf[12]; BOOL used=FALSE;
    int n=WideCharToMultiByte(page,WC_NO_BEST_FIT_CHARS,s.data(),static_cast<int>(s.size()),buf,sizeof(buf),nullptr,&used);
    if (!n || used) return false;
    wchar_t dest[4];
    int w=MultiByteToWideChar(page,0,buf,n,dest,4);
    return w==static_cast<int>(s.size()) && std::equal(s.begin(),s.end(),dest);
}
std::vector<UINT32> coverage(IDWriteFontFace* face) {
    std::vector<DWRITE_UNICODE_RANGE> ranges;
    ATL::CComPtr<IDWriteFontFace1> newer;
    if (face) face->QueryInterface(IID_IDWriteFontFace1,reinterpret_cast<void**>(&newer));
    UINT32 n=0;
    if (newer) {
        newer->GetUnicodeRanges(0,nullptr,&n);
        if (n && n<=0x110000) {
            ranges.resize(n);
            if (FAILED(newer->GetUnicodeRanges(n,ranges.data(),&n))) ranges.clear();
        }
    }
    if (ranges.empty()) ranges.push_back({0x20,0x10ffff});
    std::vector<UINT32> result;
    UINT32 points[2048];
    UINT16 ids[2048];
    for (auto r:ranges) {
        auto end=std::min(r.last,0x10ffffu);
        for (auto start=std::max(0x20u,r.first); start<=end;) {
            auto count=std::min(static_cast<UINT32>(ARRAYSIZE(points)),end-start+1);
            for (UINT32 i=0;i<count;++i) points[i]=start+i;
            if (FAILED(face->GetGlyphIndices(points,count,ids))) throw std::runtime_error("Glyph lookup failed");
            for (UINT32 i=0;i<count;++i) if (ids[i] && (points[i]<0xd800 || points[i]>0xdfff)) result.push_back(points[i]);
            start+=count;
        }
    }
    return result;
}
