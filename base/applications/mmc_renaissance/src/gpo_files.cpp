#include "gpo_files.hpp"
#include <xmllite.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <algorithm>
namespace orosi {
using Microsoft::WRL::ComPtr;
namespace {
bool exists(const Text& path){return GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES;}
std::vector<BYTE> slurp(const Text& path,size_t limit){
    HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(h==INVALID_HANDLE_VALUE){DWORD e=GetLastError();if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return {};throw Failure{L"Open policy file",e,false};}
    LARGE_INTEGER size{};GetFileSizeEx(h,&size);if(size.QuadPart>LONGLONG(limit)){CloseHandle(h);throw Failure{L"Policy file too large",ERROR_FILE_TOO_LARGE,false};}
    std::vector<BYTE> data;data.resize(static_cast<size_t>(size.QuadPart));DWORD got=0;if(!data.empty()&&!ReadFile(h,data.data(),DWORD(data.size()),&got,nullptr)){DWORD e=GetLastError();CloseHandle(h);throw Failure{L"Read policy file",e,false};}
    CloseHandle(h);data.resize(got);return data;
}
// Atomic replace: write <path>.tmp, then MoveFileEx over the destination (hidden attribute kept by the caller).
void replace(const Text& path,const std::vector<BYTE>& data,bool hidden){
    Text tmp=path+L".tmp";HANDLE h=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    wincheck(h!=INVALID_HANDLE_VALUE,L"Create policy file");DWORD n=0;BOOL ok=data.empty()||WriteFile(h,data.data(),DWORD(data.size()),&n,nullptr);DWORD e=GetLastError();FlushFileBuffers(h);CloseHandle(h);
    if(!ok){DeleteFileW(tmp.c_str());throw Failure{L"Write policy file",e,false};}
    if(exists(path))SetFileAttributesW(path.c_str(),FILE_ATTRIBUTE_NORMAL);
    if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){e=GetLastError();DeleteFileW(tmp.c_str());throw Failure{L"Replace policy file",e,false};}
    if(hidden)SetFileAttributesW(path.c_str(),FILE_ATTRIBUTE_HIDDEN);
}
// Creates every missing component: on a fresh installation not even System32\GroupPolicy exists yet.
void ensureDir(const Text& dir){
    if(GetFileAttributesW(dir.c_str())!=INVALID_FILE_ATTRIBUTES)return;
    size_t cut=dir.find_last_of(L"\\/");if(cut!=Text::npos&&cut>2)ensureDir(dir.substr(0,cut));
    if(!CreateDirectoryW(dir.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)throw Failure{L"Create policy folder",GetLastError(),false};}
Text xmlEscape(const Text& s){Text o;for(wchar_t c:s){switch(c){case L'&':o+=L"&amp;";break;case L'<':o+=L"&lt;";break;case L'>':o+=L"&gt;";break;case L'"':o+=L"&quot;";break;default:if(c==L'\t'||c==L'\n'||c==L'\r'||c>=0x20)o+=c;}}return o;}
Text utf8to16(const std::vector<BYTE>& data){
    size_t skip=data.size()>=3&&data[0]==0xEF&&data[1]==0xBB&&data[2]==0xBF?3:0;if(data.size()<=skip)return {};
    int n=MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<const char*>(data.data()+skip),int(data.size()-skip),nullptr,0);Text t(size_t(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<const char*>(data.data()+skip),int(data.size()-skip),t.data(),n);return t;}
std::vector<BYTE> utf16to8(const Text& t){int n=WideCharToMultiByte(CP_UTF8,0,t.c_str(),int(t.size()),nullptr,0,nullptr,nullptr);std::vector<BYTE> o;o.resize(static_cast<size_t>(n));WideCharToMultiByte(CP_UTF8,0,t.c_str(),int(t.size()),reinterpret_cast<char*>(o.data()),n,nullptr,nullptr);return o;}
Text readAttr(IXmlReader* xml,const wchar_t* name){
    Text r;HRESULT f=xml->MoveToAttributeByName(name,nullptr);checked(f,L"Read comment attribute");
    if(f==S_OK){const wchar_t* v=nullptr;UINT n=0;checked(xml->GetValue(&v,&n),L"Read comment value");r.assign(v,n);checked(xml->MoveToElement(),L"Return to comment element");}
    return r;}
Text readText(IXmlReader* xml){Text t;if(xml->IsEmptyElement())return t;XmlNodeType ty;HRESULT hr;
    while((hr=xml->Read(&ty))==S_OK){if(ty==XmlNodeType_Text||ty==XmlNodeType_CDATA){const wchar_t* v=nullptr;UINT n=0;checked(xml->GetValue(&v,&n),L"Read comment text");t.append(v,n);}else if(ty==XmlNodeType_EndElement)break;}
    checked(hr,L"Parse comment text");return t;}
}
std::map<Text,Text> readPolicyComments(const Text& sectionDir){
    std::map<Text,Text> out;Text path=sectionDir+L"\\comment.cmtx";if(!exists(path))return out;
    ComPtr<IStream> stream;checked(SHCreateStreamOnFileEx(path.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream),L"Open comment file");
    STATSTG st{};checked(stream->Stat(&st,STATFLAG_NONAME),L"Comment file size");if(st.cbSize.QuadPart>4*1024*1024)throw Failure{L"Comment file too large",ERROR_FILE_TOO_LARGE,false};
    ComPtr<IXmlReader> xml;checked(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(xml.GetAddressOf()),nullptr),L"Create XML reader");
    checked(xml->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit),L"Disable DTD processing");checked(xml->SetProperty(XmlReaderProperty_MaxElementDepth,16),L"Limit XML depth");
    checked(xml->SetInput(stream.Get()),L"Read comment file");
    std::map<Text,Text> prefixes,strings;std::vector<std::pair<Text,Text>> refs; // policyRef -> "$(resource.id)"
    XmlNodeType type;HRESULT hr;
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read comment node");Text name=raw;
        if(name==L"using"){Text p=readAttr(xml.Get(),L"prefix"),n=readAttr(xml.Get(),L"namespace");if(!p.empty())prefixes[p]=n;}
        else if(name==L"comment"){refs.push_back({readAttr(xml.Get(),L"policyRef"),readAttr(xml.Get(),L"commentText")});}
        else if(name==L"string"){Text id=readAttr(xml.Get(),L"id");strings[id]=readText(xml.Get());}
        if(refs.size()+strings.size()>65536)throw Failure{L"Comment entry limit",ERROR_MORE_DATA,false};
    }
    checked(hr,L"Parse comment file");
    for(auto& [ref,text]:refs){size_t colon=ref.find(L':');if(colon==Text::npos)continue;auto ns=prefixes.find(ref.substr(0,colon));if(ns==prefixes.end())continue;
        Text id=ns->second+L":"+ref.substr(colon+1);Text value=text;const Text open=L"$(resource.";
        if(value.size()>open.size()+1&&value.compare(0,open.size(),open)==0&&value.back()==L')'){auto s=strings.find(value.substr(open.size(),value.size()-open.size()-1));value=s==strings.end()?Text{}:s->second;}
        if(!value.empty())out[id]=value;}
    return out;
}
void writePolicyComments(const Text& sectionDir,const std::map<Text,Text>& comments){
    Text path=sectionDir+L"\\comment.cmtx";
    if(comments.empty()){if(exists(path)){SetFileAttributesW(path.c_str(),FILE_ATTRIBUTE_NORMAL);wincheck(DeleteFileW(path.c_str())!=FALSE,L"Remove comment file");}return;}
    ensureDir(sectionDir);
    std::map<Text,Text> prefixOf;unsigned n=0;for(auto& [id,text]:comments){Text ns=id.substr(0,id.find(L':'));if(!prefixOf.count(ns))prefixOf[ns]=L"ns"+std::to_wstring(n++);}
    Text x=L"<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<policyComments xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" revision=\"1.0\" schemaVersion=\"1.0\" xmlns=\"http://www.microsoft.com/GroupPolicy/CommentDefinitions\">\r\n  <policyNamespaces>\r\n";
    for(auto& [ns,prefix]:prefixOf)x+=L"    <using prefix=\""+prefix+L"\" namespace=\""+xmlEscape(ns)+L"\"></using>\r\n";
    x+=L"  </policyNamespaces>\r\n  <comments>\r\n    <admTemplate>\r\n";
    std::vector<std::pair<Text,Text>> table;
    for(auto& [id,text]:comments){size_t colon=id.find(L':');Text prefix=prefixOf[id.substr(0,colon)],nm=id.substr(colon+1);Text rid=prefix+L"_"+nm;
        x+=L"      <comment policyRef=\""+xmlEscape(prefix+L":"+nm)+L"\" commentText=\"$(resource."+xmlEscape(rid)+L")\" />\r\n";table.push_back({rid,text});}
    x+=L"    </admTemplate>\r\n  </comments>\r\n  <resources minRequiredRevision=\"1.0\">\r\n    <stringTable>\r\n";
    for(auto& [rid,text]:table)x+=L"      <string id=\""+xmlEscape(rid)+L"\">"+xmlEscape(text)+L"</string>\r\n";
    x+=L"    </stringTable>\r\n  </resources>\r\n</policyComments>";
    std::vector<BYTE> data{0xEF,0xBB,0xBF};auto body=utf16to8(x);data.insert(data.end(),body.begin(),body.end());replace(path,data,false);
}
namespace {
Text decodeIni(const std::vector<BYTE>& data){
    if(data.size()>=2&&data[0]==0xFF&&data[1]==0xFE)return Text(reinterpret_cast<const wchar_t*>(data.data()+2),(data.size()-2)/2);
    return utf8to16(data);}
struct IniSection{Text name;std::vector<Text> lines;};
std::vector<IniSection> parseIni(const Text& t){std::vector<IniSection> out;IniSection cur;size_t i=0;
    while(i<=t.size()){size_t j=t.find(L'\n',i);if(j==Text::npos)j=t.size();Text l=t.substr(i,j-i);i=j+1;if(!l.empty()&&l.back()==L'\r')l.pop_back();
        if(l.size()>=2&&l.front()==L'['&&l.back()==L']'){if(!cur.name.empty()||!cur.lines.empty())out.push_back(cur);cur={l.substr(1,l.size()-2),{}};}
        else if(!l.empty())cur.lines.push_back(l);}
    if(!cur.name.empty()||!cur.lines.empty())out.push_back(cur);return out;}
}
Text scriptsFolder(const Text& sectionDir,const Text& section){return sectionDir+L"\\Scripts\\"+section;}
std::vector<GpoScript> readScripts(const Text& sectionDir,const Text& file,const Text& section){
    std::vector<GpoScript> out;auto data=slurp(sectionDir+L"\\Scripts\\"+file,4*1024*1024);if(data.empty())return out;
    for(auto& s:parseIni(decodeIni(data))){if(_wcsicmp(s.name.c_str(),section.c_str()))continue;
        std::map<unsigned,GpoScript> byIndex;
        for(auto& l:s.lines){size_t eq=l.find(L'=');if(eq==Text::npos)continue;Text k=l.substr(0,eq),v=l.substr(eq+1);size_t d=0;while(d<k.size()&&iswdigit(k[d]))++d;if(!d)continue;
            unsigned idx=unsigned(_wtoi(k.substr(0,d).c_str()));Text field=k.substr(d);if(!_wcsicmp(field.c_str(),L"CmdLine"))byIndex[idx].command=v;else if(!_wcsicmp(field.c_str(),L"Parameters"))byIndex[idx].parameters=v;}
        for(auto& [i,sc]:byIndex)if(!sc.command.empty())out.push_back(sc);}
    return out;
}
void writeScripts(const Text& sectionDir,const Text& file,const Text& section,const std::vector<GpoScript>& scripts){
    Text dir=sectionDir+L"\\Scripts";ensureDir(sectionDir);ensureDir(dir);ensureDir(scriptsFolder(sectionDir,section));
    Text path=dir+L"\\"+file;auto data=slurp(path,4*1024*1024);auto sections=parseIni(data.empty()?Text{}:decodeIni(data));
    bool found=false;for(auto& s:sections)if(!_wcsicmp(s.name.c_str(),section.c_str())){s.lines.clear();found=true;
        unsigned i=0;for(auto& sc:scripts){s.lines.push_back(std::to_wstring(i)+L"CmdLine="+sc.command);s.lines.push_back(std::to_wstring(i)+L"Parameters="+sc.parameters);++i;}}
    if(!found){IniSection s{section,{}};unsigned i=0;for(auto& sc:scripts){s.lines.push_back(std::to_wstring(i)+L"CmdLine="+sc.command);s.lines.push_back(std::to_wstring(i)+L"Parameters="+sc.parameters);++i;}sections.push_back(s);}
    Text t=L"\r\n";for(auto& s:sections){t+=L"["+s.name+L"]\r\n";for(auto& l:s.lines)t+=l+L"\r\n";}
    std::vector<BYTE> out{0xFF,0xFE};out.insert(out.end(),reinterpret_cast<const BYTE*>(t.data()),reinterpret_cast<const BYTE*>(t.data()+t.size()));replace(path,out,true);
}
}
