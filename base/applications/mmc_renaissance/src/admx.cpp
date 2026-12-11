#include "admx.hpp"
#include <xmllite.h>
#include <shlwapi.h>
#include <gpedit.h>
#include <wrl/client.h>
#include <mutex>
namespace orosi {
using Microsoft::WRL::ComPtr;
namespace {
// Open a standards-conformant XML document for pull parsing, with the same hardening the
// console uses for MMC documents (no DTD, bounded depth, bounded size).
ComPtr<IXmlReader> openXml(const Text& path,const wchar_t* what){
    ComPtr<IStream> stream;checked(SHCreateStreamOnFileEx(path.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream),what);
    STATSTG stat{};checked(stream->Stat(&stat,STATFLAG_NONAME),L"Template size");
    if(stat.cbSize.QuadPart>16*1024*1024)throw Failure{L"16 MiB policy template limit",ERROR_FILE_TOO_LARGE,false};
    ComPtr<IXmlReader> xml;checked(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(xml.GetAddressOf()),nullptr),L"Create XML reader");
    checked(xml->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit),L"Disable DTD processing");
    checked(xml->SetProperty(XmlReaderProperty_MaxElementDepth,64),L"Limit XML depth");
    checked(xml->SetInput(stream.Get()),what);
    return xml;
}
Text readAttr(IXmlReader* xml,const wchar_t* name){
    Text result;HRESULT found=xml->MoveToAttributeByName(name,nullptr);checked(found,L"Read template attribute");
    if(found==S_OK){const wchar_t* value=nullptr;UINT size=0;checked(xml->GetValue(&value,&size),L"Read template value");
        result.assign(value,size);checked(xml->MoveToElement(),L"Return to template element");}
    return result;
}
// Text content of the current (non-empty) element, consuming through its end tag.
Text readText(IXmlReader* xml){
    Text text;if(xml->IsEmptyElement())return text;
    XmlNodeType type;HRESULT hr;
    while((hr=xml->Read(&type))==S_OK){
        if(type==XmlNodeType_Text||type==XmlNodeType_CDATA){const wchar_t* v=nullptr;UINT n=0;checked(xml->GetValue(&v,&n),L"Read element text");text.append(v,n);}
        else if(type==XmlNodeType_EndElement)break;
    }
    checked(hr,L"Parse element text");return text;
}
unsigned long long number(const Text& s,unsigned long long fallback){
    if(s.empty()||s.size()>20)return fallback;unsigned long long v=0;
    for(wchar_t c:s){if(c<L'0'||c>L'9')return fallback;if(v>(~0ull-unsigned(c-L'0'))/10)return fallback;v=v*10+unsigned(c-L'0');}
    return v;
}
struct FindHandle { HANDLE h; ~FindHandle(){if(h!=INVALID_HANDLE_VALUE)FindClose(h);} };
struct RegKey { HKEY h{}; ~RegKey(){if(h)RegCloseKey(h);} };
void regCheck(LSTATUS e,const wchar_t* where){if(e)throw Failure{where,DWORD(e),false};}
}
const AdmxCategory* AdmxBundle::category(const Text& id)const{for(auto& c:categories)if(c.identity()==id)return &c;return nullptr;}
const AdmxPolicy* AdmxBundle::policy(const Text& id)const{for(auto& p:policies)if(p.identity()==id)return &p;return nullptr;}
AdmxBundle parseAdmxFile(const Text& admxPath){
    ComPtr<IXmlReader> xml=openXml(admxPath,L"Open ADMX template");
    AdmxBundle bundle;XmlNodeType type;HRESULT hr;
    std::map<Text,Text> prefixes; // <using>/<target> prefix -> namespace, for "prefix:name" refs
    // A ref "prefix:name" -> "namespace:name"; a bare "name" belongs to this template's namespace.
    auto normalise=[&](const Text& ref)->Text{
        if(ref.empty())return ref;size_t colon=ref.find(L':');
        if(colon==Text::npos)return bundle.targetNamespace+L":"+ref;
        auto it=prefixes.find(ref.substr(0,colon));return (it==prefixes.end()?ref.substr(0,colon):it->second)+L":"+ref.substr(colon+1);};
    int categoryDepth=-1,policyDepth=-1,elementsDepth=-1;bool enabledPending=false,disabledPending=false;
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read element name");Text name=raw;
        UINT d=0;checked(xml->GetDepth(&d),L"Read element depth");int depth=int(d);
        if(policyDepth>=0&&depth<=policyDepth){policyDepth=-1;elementsDepth=-1;enabledPending=disabledPending=false;}
        if(categoryDepth>=0&&depth<=categoryDepth)categoryDepth=-1;
        if(elementsDepth>=0&&depth<=elementsDepth)elementsDepth=-1;
        if(name==L"target"&&bundle.targetPrefix.empty()){bundle.targetPrefix=readAttr(xml.Get(),L"prefix");bundle.targetNamespace=readAttr(xml.Get(),L"namespace");prefixes[bundle.targetPrefix]=bundle.targetNamespace;}
        else if(name==L"using"){Text p=readAttr(xml.Get(),L"prefix"),n=readAttr(xml.Get(),L"namespace");if(!p.empty()&&!n.empty())prefixes[p]=n;}
        else if(name==L"category"){AdmxCategory c;c.ns=bundle.targetNamespace;c.name=readAttr(xml.Get(),L"name");c.displayName=readAttr(xml.Get(),L"displayName");bundle.categories.push_back(c);if(!xml->IsEmptyElement())categoryDepth=depth;}
        else if(name==L"policy"){AdmxPolicy p;p.ns=bundle.targetNamespace;p.name=readAttr(xml.Get(),L"name");p.displayName=readAttr(xml.Get(),L"displayName");p.explainText=readAttr(xml.Get(),L"explainText");p.presentation=readAttr(xml.Get(),L"presentation");p.key=readAttr(xml.Get(),L"key");p.valueName=readAttr(xml.Get(),L"valueName");
            Text cls=readAttr(xml.Get(),L"class");p.policyClass=cls==L"User"?PolicyClass::User:cls==L"Both"?PolicyClass::Both:PolicyClass::Machine;
            bundle.policies.push_back(p);if(!xml->IsEmptyElement())policyDepth=depth;}
        else if(name==L"parentCategory"){Text ref=normalise(readAttr(xml.Get(),L"ref"));if(policyDepth>=0&&!bundle.policies.empty())bundle.policies.back().parentCategory=ref;else if(categoryDepth>=0&&!bundle.categories.empty())bundle.categories.back().parent=ref;}
        else if(name==L"supportedOn"&&policyDepth>=0&&!bundle.policies.empty())bundle.policies.back().supportedOn=normalise(readAttr(xml.Get(),L"ref"));
        else if(name==L"enabledValue"&&policyDepth>=0&&elementsDepth<0){enabledPending=true;disabledPending=false;}
        else if(name==L"disabledValue"&&policyDepth>=0&&elementsDepth<0){disabledPending=true;enabledPending=false;}
        else if((name==L"decimal"||name==L"longDecimal"||name==L"string"||name==L"delete")&&(enabledPending||disabledPending)&&elementsDepth<0&&!bundle.policies.empty()){
            AdmxValue v;v.kind=name==L"delete"?AdmxValueKind::Delete:name==L"string"?AdmxValueKind::String:name==L"longDecimal"?AdmxValueKind::LongDecimal:AdmxValueKind::Decimal;
            if(v.kind==AdmxValueKind::String)v.text=readText(xml.Get());else if(v.kind!=AdmxValueKind::Delete)v.text=readAttr(xml.Get(),L"value");
            AdmxPolicy& p=bundle.policies.back();if(enabledPending){p.hasEnabled=true;p.enabledValue=v;enabledPending=false;}else{p.hasDisabled=true;p.disabledValue=v;disabledPending=false;}}
        else if(name==L"elements"&&policyDepth>=0){if(!xml->IsEmptyElement())elementsDepth=depth;}
        else if(elementsDepth>=0&&depth==elementsDepth+1&&policyDepth>=0&&!bundle.policies.empty()&&(name==L"text"||name==L"decimal"||name==L"longDecimal"||name==L"boolean"||name==L"enum"||name==L"list"||name==L"multiText")){
            // Direct children of <elements> only: an <enum><item><value><decimal/> is not an element.
            AdmxElement e;e.id=readAttr(xml.Get(),L"id");e.type=name;e.valueName=readAttr(xml.Get(),L"valueName");e.key=readAttr(xml.Get(),L"key");e.required=readAttr(xml.Get(),L"required")==L"true";
            e.maxLength=unsigned(number(readAttr(xml.Get(),L"maxLength"),0));e.minValue=number(readAttr(xml.Get(),L"minValue"),0);
            Text mx=readAttr(xml.Get(),L"maxValue");if(!mx.empty()){e.hasMax=true;e.maxValue=number(mx,0);}
            bundle.policies.back().elements.push_back(e);}
        if(bundle.categories.size()+bundle.policies.size()>8192)throw Failure{L"Policy template entry limit",ERROR_MORE_DATA,false};
    }
    checked(hr,L"Parse ADMX template");return bundle;
}
std::map<Text,Text> parseAdmlStrings(const Text& admlPath){
    ComPtr<IXmlReader> xml=openXml(admlPath,L"Open ADML resources");
    std::map<Text,Text> strings;XmlNodeType type;HRESULT hr;
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read resource name");
        if(Text(raw)==L"string"){Text id=readAttr(xml.Get(),L"id");Text text=readText(xml.Get());if(!id.empty())strings[id]=text;
            if(strings.size()>16384)throw Failure{L"Resource string limit",ERROR_MORE_DATA,false};}
    }
    checked(hr,L"Parse ADML resources");return strings;
}
namespace {
// "$(string.Foo)" -> strings["Foo"]; anything else (or a missing id) is left unchanged.
void resolveRef(Text& value,const std::map<Text,Text>& strings){
    const Text open=L"$(string.";
    if(value.size()<=open.size()+1||value.compare(0,open.size(),open)!=0||value.back()!=L')')return;
    Text id=value.substr(open.size(),value.size()-open.size()-1);
    auto it=strings.find(id);if(it!=strings.end())value=it->second;
}
// Fingerprint of a store: template count and the newest write time of any .admx or language .adml.
struct StoreStamp { unsigned count=0; FILETIME newest{}; bool operator==(const StoreStamp& o)const{return count==o.count&&newest.dwLowDateTime==o.newest.dwLowDateTime&&newest.dwHighDateTime==o.newest.dwHighDateTime;} };
StoreStamp stampOf(const Text& folder,const Text& language){
    StoreStamp s;for(const Text& pattern:{folder+L"\\*.admx",folder+L"\\"+language+L"\\*.adml",folder+L"\\en-US\\*.adml"}){
        WIN32_FIND_DATAW find{};FindHandle h{FindFirstFileW(pattern.c_str(),&find)};if(h.h==INVALID_HANDLE_VALUE)continue;
        do{if(find.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;++s.count;if(CompareFileTime(&find.ftLastWriteTime,&s.newest)>0)s.newest=find.ftLastWriteTime;}while(FindNextFileW(h.h,&find));}
    return s;
}
}
void resolveAdmxStrings(AdmxBundle& bundle,const std::map<Text,Text>& strings){
    for(auto& c:bundle.categories)resolveRef(c.displayName,strings);
    for(auto& p:bundle.policies){resolveRef(p.displayName,strings);resolveRef(p.explainText,strings);}
}
AdmxBundle loadPolicyDefinitions(const Text& folder,const Text& language){
    AdmxBundle merged;Text pattern=folder+L"\\*.admx";
    WIN32_FIND_DATAW find{};FindHandle h{FindFirstFileW(pattern.c_str(),&find)};
    if(h.h==INVALID_HANDLE_VALUE){DWORD e=GetLastError();if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return merged;throw Failure{L"Enumerate PolicyDefinitions",e,false};}
    do{
        if(find.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        Text admx=folder+L"\\"+find.cFileName;
        try{
            AdmxBundle one=parseAdmxFile(admx);
            Text base=find.cFileName;size_t dot=base.rfind(L'.');if(dot!=Text::npos)base=base.substr(0,dot);
            Text adml=folder+L"\\"+language+L"\\"+base+L".adml";
            if(GetFileAttributesW(adml.c_str())==INVALID_FILE_ATTRIBUTES)adml=folder+L"\\en-US\\"+base+L".adml";
            if(GetFileAttributesW(adml.c_str())!=INVALID_FILE_ATTRIBUTES){auto strings=parseAdmlStrings(adml);resolveAdmxStrings(one,strings);}
            if(merged.targetPrefix.empty())merged.targetPrefix=one.targetPrefix;
            if(merged.targetNamespace.empty())merged.targetNamespace=one.targetNamespace;
            merged.categories.insert(merged.categories.end(),one.categories.begin(),one.categories.end());
            merged.policies.insert(merged.policies.end(),one.policies.begin(),one.policies.end());
        }catch(const Failure& f){merged.errors.push_back({find.cFileName,f.where,f.code,f.hresult});} // keep the other templates
        if(merged.categories.size()+merged.policies.size()>65536)throw Failure{L"Policy store entry limit",ERROR_MORE_DATA,false};
    }while(FindNextFileW(h.h,&find));
    return merged;
}
Text uiLanguageName(){
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    if(LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(),SORT_DEFAULT),name,LOCALE_NAME_MAX_LENGTH,0)>1&&name[0])return name;
    return L"en-US";
}
std::shared_ptr<const AdmxBundle> policyDefinitions(){
    static std::mutex guard;static Text folder,language;static StoreStamp stamp;static std::shared_ptr<const AdmxBundle> bundle;
    std::lock_guard<std::mutex> lock(guard);
    Text f=policyDefinitionsPath(),l=uiLanguageName();StoreStamp now=stampOf(f,l);
    if(!bundle||f!=folder||l!=language||!(now==stamp)){bundle=std::make_shared<const AdmxBundle>(loadPolicyDefinitions(f,l));folder=f;language=l;stamp=now;}
    return bundle; // the previous bundle stays alive for whoever still holds it
}

// --- Console-side policy state ---
bool policySingleValue(const AdmxPolicy& p){
    return p.elements.size()==1&&!p.elements[0].valueName.empty()&&(p.elements[0].type==L"text"||p.elements[0].type==L"decimal"||p.elements[0].type==L"longDecimal");
}
bool policyEditable(const AdmxPolicy& p){return (p.elements.empty()&&!p.valueName.empty())||policySingleValue(p);}
Text policyEditorLabel(const AdmxPolicy& p){
    if(policySingleValue(p)){const AdmxElement& e=p.elements[0];
        Text label=e.type==L"text"?L"Value (text":e.type==L"decimal"?L"Value (whole number":L"Value (whole number, 64-bit";
        if(e.type==L"text"&&e.maxLength)label+=L", up to "+std::to_wstring(e.maxLength)+L" characters";
        if(e.type!=L"text"&&e.hasMax)label+=L", "+std::to_wstring(e.minValue)+L" to "+std::to_wstring(e.maxValue);
        return label+L"; blank for Not configured)";}
    if(policyEditable(p))return L"State: Enabled, Disabled, or blank for Not configured";
    return {};
}
std::vector<BYTE> policyIdentity(const AdmxPolicy& p){
    Text id=p.identity();auto bytes=reinterpret_cast<const BYTE*>(id.data());return std::vector<BYTE>(bytes,bytes+id.size()*sizeof(wchar_t));
}
DWORD policySection(const Row& r){return r.type.rfind(L"M:",0)==0?GPO_SECTION_MACHINE:GPO_SECTION_USER;}
const AdmxPolicy* findPolicy(const AdmxBundle& b,const Row& r){
    if(!r.identity.empty()&&r.identity.size()%sizeof(wchar_t)==0){
        Text id(reinterpret_cast<const wchar_t*>(r.identity.data()),r.identity.size()/sizeof(wchar_t));
        return b.policy(id);}
    PolicyClass want=policySection(r)==GPO_SECTION_MACHINE?PolicyClass::Machine:PolicyClass::User;
    for(auto& p:b.policies){Text nm=p.displayName.empty()?p.name:p.displayName;if(nm==r.name&&(p.policyClass==want||p.policyClass==PolicyClass::Both))return &p;}
    return nullptr;
}
namespace {
// Read the stored value as text: REG_SZ verbatim, REG_DWORD/REG_QWORD as decimal. Empty when absent.
bool readValue(HKEY root,const Text& key,const Text& valueName,Text& out,DWORD& type){
    DWORD bytes=0;LSTATUS e=RegGetValueW(root,key.c_str(),valueName.c_str(),RRF_RT_ANY,&type,nullptr,&bytes);
    if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return false;
    if(e!=ERROR_SUCCESS&&e!=ERROR_MORE_DATA)regCheck(e,L"Read policy value");
    std::vector<BYTE> data(bytes+sizeof(wchar_t));DWORD size=bytes;
    regCheck(RegGetValueW(root,key.c_str(),valueName.c_str(),RRF_RT_ANY,&type,data.data(),&size),L"Read policy value");
    if(type==REG_DWORD&&size>=sizeof(DWORD)){DWORD v=0;memcpy(&v,data.data(),sizeof(v));out=std::to_wstring(v);}
    else if(type==REG_QWORD&&size>=sizeof(ULONGLONG)){ULONGLONG v=0;memcpy(&v,data.data(),sizeof(v));out=std::to_wstring(v);}
    else if(type==REG_SZ||type==REG_EXPAND_SZ){out.assign(reinterpret_cast<const wchar_t*>(data.data()));}
    else out=L"(binary)";
    return true;
}
bool matches(const AdmxValue& v,const Text& stored,DWORD type){
    switch(v.kind){
    case AdmxValueKind::Decimal:return type==REG_DWORD&&number(stored,~0ull)==number(v.text,0);
    case AdmxValueKind::LongDecimal:return (type==REG_QWORD||type==REG_DWORD)&&number(stored,~0ull)==number(v.text,0);
    case AdmxValueKind::String:return (type==REG_SZ||type==REG_EXPAND_SZ)&&stored==v.text;
    case AdmxValueKind::Delete:return false; // a deleted value is "absent", never "present and equal"
    }
    return false;
}
void removeValue(HKEY root,const Text& key,const Text& valueName){
    RegKey sub;LSTATUS e=RegOpenKeyExW(root,key.c_str(),0,KEY_SET_VALUE,&sub.h);
    if(e==ERROR_SUCCESS){e=RegDeleteValueW(sub.h,valueName.c_str());if(e!=ERROR_FILE_NOT_FOUND)regCheck(e,L"Remove policy value");}
    else if(e!=ERROR_FILE_NOT_FOUND&&e!=ERROR_PATH_NOT_FOUND)regCheck(e,L"Open policy key");
}
void storeValue(HKEY root,const Text& key,const Text& valueName,const AdmxValue& v){
    if(v.kind==AdmxValueKind::Delete){removeValue(root,key,valueName);return;}
    RegKey sub;regCheck(RegCreateKeyExW(root,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&sub.h,nullptr),L"Open policy key");
    if(v.kind==AdmxValueKind::String)regCheck(RegSetValueExW(sub.h,valueName.c_str(),0,REG_SZ,reinterpret_cast<const BYTE*>(v.text.c_str()),DWORD((v.text.size()+1)*sizeof(wchar_t))),L"Write policy value");
    else if(v.kind==AdmxValueKind::LongDecimal){ULONGLONG q=number(v.text,0);regCheck(RegSetValueExW(sub.h,valueName.c_str(),0,REG_QWORD,reinterpret_cast<const BYTE*>(&q),sizeof(q)),L"Write policy value");}
    else{DWORD d=DWORD(number(v.text,0));regCheck(RegSetValueExW(sub.h,valueName.c_str(),0,REG_DWORD,reinterpret_cast<const BYTE*>(&d),sizeof(d)),L"Write policy value");}
}
}
Text policyState(HKEY root,const AdmxPolicy& p,bool forEditor){
    Text stored;DWORD type=0;
    if(policySingleValue(p)){const AdmxElement& e=p.elements[0];
        bool present=readValue(root,e.key.empty()?p.key:e.key,e.valueName,stored,type);
        if(forEditor)return present?stored:Text{};
        return present?L"Enabled: "+stored:L"Not configured";}
    bool present=readValue(root,p.key,p.valueName,stored,type);
    if(!present)return forEditor?Text{}:L"Not configured";
    // Present: Disabled when it equals the declared disabled value (implicit 0 for a policy that
    // declares none), otherwise Enabled.
    AdmxValue disabled=p.hasDisabled?p.disabledValue:AdmxValue{AdmxValueKind::Decimal,L"0"};
    return matches(disabled,stored,type)?L"Disabled":L"Enabled";
}
void writePolicy(HKEY root,const AdmxPolicy& p,const Text& choice){
    if(policySingleValue(p)){const AdmxElement& e=p.elements[0];Text key=e.key.empty()?p.key:e.key;
        if(choice.empty()){removeValue(root,key,e.valueName);return;}
        AdmxValue v;v.text=choice;
        if(e.type==L"text"){v.kind=AdmxValueKind::String;if(e.maxLength&&choice.size()>e.maxLength)throw Failure{L"Value longer than the policy allows",ERROR_INVALID_DATA,false};}
        else{v.kind=e.type==L"decimal"?AdmxValueKind::Decimal:AdmxValueKind::LongDecimal;
            unsigned long long n=number(choice,~0ull);unsigned long long cap=e.hasMax?e.maxValue:(v.kind==AdmxValueKind::Decimal?0xFFFFFFFFull:~0ull-1);
            if(n==~0ull||n>cap||n<e.minValue)throw Failure{L"Expected a whole number within the policy's range",ERROR_INVALID_DATA,false};}
        storeValue(root,key,e.valueName,v);return;}
    if(!policyEditable(p))throw Failure{L"This policy needs a value editor (not yet implemented)",ERROR_NOT_SUPPORTED,false};
    if(choice.empty()){removeValue(root,p.key,p.valueName);return;}
    if(choice!=L"Enabled"&&choice!=L"Disabled")throw Failure{L"Expected Enabled, Disabled or blank",ERROR_INVALID_DATA,false};
    // A policy without explicit values is the common Windows shape: Enabled = 1, Disabled = 0.
    AdmxValue v=choice==L"Enabled"?(p.hasEnabled?p.enabledValue:AdmxValue{AdmxValueKind::Decimal,L"1"}):(p.hasDisabled?p.disabledValue:AdmxValue{AdmxValueKind::Decimal,L"0"});
    storeValue(root,p.key,p.valueName,v);
}
}
