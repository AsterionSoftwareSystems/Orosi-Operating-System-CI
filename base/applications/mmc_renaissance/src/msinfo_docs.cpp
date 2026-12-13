// Orosi: System Information documents in the Windows 11 layouts: the /report and File > Export text
// (UTF-16) and the .nfo file (UTF-16 XML, MsInfo version 8.0), and a tolerant .nfo reader for File > Open.
#include "msinfo.hpp"
namespace orosi::msinfo {
namespace {
const wchar_t* crlf=L"\r\n";
Text stamp(bool utc){SYSTEMTIME t;if(utc)GetSystemTime(&t);else GetLocalTime(&t);wchar_t b[32];
    swprintf(b,32,L"%02u/%02u/%02u %02u:%02u:%02u",t.wMonth,t.wDay,t.wYear%100,t.wHour,t.wMinute,t.wSecond);return b;}
// Column names become element names as Windows writes them: spaces (and anything not a name character) to "_".
Text element(const Text& column){Text e;for(wchar_t c:column)e+=(iswalnum(c)||c==L'_'||c==L'-'||c==L'.')?c:L'_';if(e.empty()||iswdigit(e[0])||e[0]==L'-'||e[0]==L'.')e.insert(0,1,L'_');return e;}
Text clean(const Text& s){Text o;o.reserve(s.size());
    for(size_t i=0;i<s.size();++i){wchar_t ch=s[i];
        if(ch>=0xD800&&ch<=0xDBFF&&i+1<s.size()&&s[i+1]>=0xDC00&&s[i+1]<=0xDFFF){o+=ch;o+=s[++i];continue;}
        o+=xmlChar(ch)?ch:wchar_t(0xFFFD);}
    return o;}
Text cdata(const Text& s){Text c=clean(s),o=L"<![CDATA[";size_t at=0;for(size_t p;(p=c.find(L"]]>",at))!=Text::npos;at=p+2){o+=c.substr(at,p+2-at);o+=L"]]><![CDATA[";}o+=c.substr(at);return o+L"]]>";}
Text attribute(const Text& s){Text o;for(wchar_t c:clean(s)){if(c==L'&')o+=L"&amp;";else if(c==L'<')o+=L"&lt;";else if(c==L'"')o+=L"&quot;";else o+=c;}return o;}
void writeNode(const Snapshot& s,size_t i,Text& x){
    auto& n=s.nodes[i];x+=L"<Category name=\""+attribute(n.title)+L"\">"+crlf;
    if(!n.container){auto& t=n.table;std::vector<Text> names;for(auto& c:t.columns)names.push_back(element(c));
        auto data=[&](const std::vector<Text>* row){x+=L"<Data>";x+=crlf;
            for(size_t c=0;c<names.size();++c){x+=L"<"+names[c]+L">";if(row)x+=cdata(c<row->size()?(*row)[c]:Text{});x+=L"</"+names[c]+L">"+crlf;}
            x+=L"</Data>";x+=crlf;};
        if(t.rows.empty())data(nullptr);else for(auto& r:t.rows)data(&r);}
    for(size_t c=i+1;c<s.nodes.size();++c)if(s.nodes[c].parent==int(i))writeNode(s,c,x);
    x+=L"</Category>";x+=crlf;}
void reportNode(const Snapshot& s,size_t i,Text& o){
    auto& n=s.nodes[i];o+=L"["+n.title+L"]"+crlf+crlf;
    if(n.container)o+=Text(crlf)+crlf;
    else{auto line=[&](const std::vector<Text>& cells){for(size_t c=0;c<n.table.columns.size();++c){o+=c<cells.size()?cells[c]:Text{};o+=L'\t';}o+=crlf;};
        line(n.table.columns);for(auto& r:n.table.rows)line(r);o+=crlf;}
    for(size_t c=i+1;c<s.nodes.size();++c)if(s.nodes[c].parent==int(i))reportNode(s,c,o);}
Text entities(const Text& s){
    Text o;for(size_t i=0;i<s.size();++i){if(s[i]!=L'&'){o+=s[i];continue;}auto semi=s.find(L';',i);if(semi==Text::npos||semi-i>10){o+=s[i];continue;}
        Text e=s.substr(i+1,semi-i-1);wchar_t c=0;
        if(e==L"amp")c=L'&';else if(e==L"lt")c=L'<';else if(e==L"gt")c=L'>';else if(e==L"quot")c=L'"';else if(e==L"apos")c=L'\'';
        else if(e.size()>1&&e[0]==L'#')c=wchar_t(e[1]==L'x'?wcstoul(e.c_str()+2,nullptr,16):wcstoul(e.c_str()+1,nullptr,10));
        if(!c){o+=s[i];continue;}o+=c;i=semi;}
    return o;}
}
bool xmlChar(wchar_t ch){return ch==L'\t'||ch==L'\r'||ch==L'\n'||(ch>=0x20&&ch<0xD800)||(ch>=0xE000&&ch<=0xFFFD);}
Text reportText(const Snapshot& s,size_t root){
    Text o(1,wchar_t(0xFEFF));o+=L"System Information report written at: "+stamp(false)+crlf+L"System Name: "+s.machine+crlf;
    if(root<s.nodes.size())reportNode(s,root,o);return o;}
Text nfoXml(const Snapshot& s){
    Text x(1,wchar_t(0xFEFF));x+=Text(L"<?xml version=\"1.0\"?>")+crlf+L"<MsInfo>"+crlf+L"<Metadata>"+crlf+L"<Version>8.0</Version>"+crlf+
        L"<CreationUTC>"+(s.created.empty()?stamp(true):s.created)+L"</CreationUTC>"+crlf+L"</Metadata>"+crlf;
    for(size_t i=0;i<s.nodes.size();++i)if(s.nodes[i].parent<0)writeNode(s,i,x);
    return x+L"</MsInfo>"+crlf;}
// Reads what Windows writes, including its "<CDATA[" slips; unknown elements outside Data are skipped.
Snapshot readNfo(const Text& x){
    // Windows trees are under 10 deep: from 64 levels on a nested Category is not a node (its data goes to the deepest
    // kept one), so a crafted file cannot make writeNode/reportNode recurse past the stack
    constexpr size_t maxDepth=64;Snapshot s;std::vector<int> stack;size_t at=0,skipped=0;bool any=false;
    auto meta=x.find(L"<CreationUTC>");if(meta!=Text::npos){auto e=x.find(L"</CreationUTC>",meta);if(e!=Text::npos)s.created=x.substr(meta+13,e-meta-13);}
    while(true){
        auto lt=x.find(L'<',at);if(lt==Text::npos)break;
        if(!x.compare(lt,9,L"<Category")&&stack.size()>=maxDepth){auto gt=x.find(L'>',lt);if(gt==Text::npos)break;++skipped;at=gt+1;continue;}
        if(!x.compare(lt,9,L"<Category")){auto q=x.find(L"name=\"",lt);auto gt=x.find(L'>',lt);if(gt==Text::npos)break;Node n;
            if(q!=Text::npos&&q<gt){auto e=x.find(L'"',q+6);n.title=entities(x.substr(q+6,e-q-6));}
            n.parent=stack.empty()?-1:stack.back();n.container=true;n.loaded=true;s.nodes.push_back(std::move(n));stack.push_back(int(s.nodes.size()-1));any=true;at=gt+1;continue;}
        if(!x.compare(lt,11,L"</Category>")){if(skipped)--skipped;else if(!stack.empty())stack.pop_back();at=lt+11;continue;}
        if(!x.compare(lt,6,L"<Data>")&&!stack.empty()){
            auto end=x.find(L"</Data>",lt);if(end==Text::npos)break;auto& node=s.nodes[stack.back()];node.container=false;
            std::vector<Text> names,cells;size_t p=lt+6;
            while(true){auto o=x.find(L'<',p);if(o==Text::npos||o>=end)break;auto c=x.find(L'>',o);if(c==Text::npos||c>end)break;
                Text name=x.substr(o+1,c-o-1);if(name.empty()||name[0]==L'/'||name[0]==L'!'){p=c+1;continue;}
                bool empty=name.back()==L'/';if(empty)name.pop_back();Text value;
                if(!empty){auto close=x.find(L"</"+name+L">",c);if(close==Text::npos||close>end)close=end;Text raw=x.substr(c+1,close-c-1);
                    for(size_t r=0;r<raw.size();){auto cd=raw.find(L"CDATA[",r);if(cd==Text::npos){value+=entities(raw.substr(r));break;}
                        auto open=raw.rfind(L'<',cd);value+=entities(raw.substr(r,open==Text::npos||open<r?cd-r:open-r));
                        auto ce=raw.find(L"]]>",cd);if(ce==Text::npos){value+=raw.substr(cd+6);break;}value+=raw.substr(cd+6,ce-cd-6);r=ce+3;}
                    p=close+name.size()+3;}else p=c+1;
                names.push_back(name);cells.push_back(value);}
            if(node.table.columns.empty())for(auto& n:names){Text c=n;for(auto& ch:c)if(ch==L'_')ch=L' ';node.table.columns.push_back(c.empty()?n:c);}
            bool blank=true;for(auto& c:cells)if(!c.empty())blank=false;
            bool lone=blank&&x.find(L"<Data>",end)>x.find(L"</Category>",end); // Windows writes one empty Data for an empty page
            if(!(lone&&node.table.rows.empty())){cells.resize(node.table.columns.size());node.table.rows.push_back(std::move(cells));}
            at=end+7;continue;}
        at=lt+1;}
    if(!any)throw Failure{L"System Information file",ERROR_INVALID_DATA,false};
    for(auto& n:s.nodes)if(n.parent<0)for(auto& r:n.table.rows)if(r.size()>1&&r[0]==L"System Name")s.machine=r[1];
    return s;}
Text fileText(const Text& path){
    HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);wincheck(h!=INVALID_HANDLE_VALUE,path.c_str());
    LARGE_INTEGER size{};bool ok=GetFileSizeEx(h,&size)&&size.QuadPart<256ll*1024*1024;std::vector<BYTE> b(ok?size_t(size.QuadPart):0);DWORD got=0;
    ok=ok&&(b.empty()||(ReadFile(h,b.data(),DWORD(b.size()),&got,nullptr)&&got==b.size()));CloseHandle(h);
    if(!ok)throw Failure{L"Read "+path,ERROR_INVALID_DATA,false};
    if(b.size()>=2&&b[0]==0xFF&&b[1]==0xFE)return Text(reinterpret_cast<const wchar_t*>(b.data()+2),(b.size()-2)/2);
    size_t skip=b.size()>=3&&b[0]==0xEF&&b[1]==0xBB&&b[2]==0xBF?3:0;int n=MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<const char*>(b.data()+skip),int(b.size()-skip),nullptr,0);
    Text t(size_t(n),L'\0');if(n)MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<const char*>(b.data()+skip),int(b.size()-skip),t.data(),n);return t;}
}
