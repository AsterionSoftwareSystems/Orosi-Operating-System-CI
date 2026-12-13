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
    int categoryDepth=-1,policyDepth=-1,elementsDepth=-1,definitionsDepth=-1;
    // Where the next <decimal>/<longDecimal>/<string>/<delete> value node belongs.
    enum class Sink{None,Enabled,Disabled,TrueValue,FalseValue,EnumItem,ListItem};Sink sink=Sink::None;
    bool enabledList=false; // the pending list item belongs to enabledList (else disabledList)
    auto readValueNode=[&](const Text& name)->AdmxValue{
        AdmxValue v;v.kind=name==L"delete"?AdmxValueKind::Delete:name==L"string"?AdmxValueKind::String:name==L"longDecimal"?AdmxValueKind::LongDecimal:AdmxValueKind::Decimal;
        if(v.kind==AdmxValueKind::String)v.text=readText(xml.Get());else if(v.kind!=AdmxValueKind::Delete)v.text=readAttr(xml.Get(),L"value");return v;};
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read element name");Text name=raw;
        UINT d=0;checked(xml->GetDepth(&d),L"Read element depth");int depth=int(d);
        if(policyDepth>=0&&depth<=policyDepth){policyDepth=-1;elementsDepth=-1;sink=Sink::None;}
        if(categoryDepth>=0&&depth<=categoryDepth)categoryDepth=-1;
        if(elementsDepth>=0&&depth<=elementsDepth)elementsDepth=-1;
        if(definitionsDepth>=0&&depth<=definitionsDepth)definitionsDepth=-1;
        bool inPolicy=policyDepth>=0&&!bundle.policies.empty();
        if(name==L"target"&&bundle.targetPrefix.empty()){bundle.targetPrefix=readAttr(xml.Get(),L"prefix");bundle.targetNamespace=readAttr(xml.Get(),L"namespace");prefixes[bundle.targetPrefix]=bundle.targetNamespace;}
        else if(name==L"using"){Text p=readAttr(xml.Get(),L"prefix"),n=readAttr(xml.Get(),L"namespace");if(!p.empty()&&!n.empty())prefixes[p]=n;}
        else if(name==L"definitions"&&policyDepth<0){if(!xml->IsEmptyElement())definitionsDepth=depth;}
        else if(name==L"definition"&&definitionsDepth>=0){Text n=readAttr(xml.Get(),L"name");if(!n.empty())bundle.supportedOn[bundle.targetNamespace+L":"+n]=readAttr(xml.Get(),L"displayName");}
        else if(name==L"category"){AdmxCategory c;c.ns=bundle.targetNamespace;c.name=readAttr(xml.Get(),L"name");c.displayName=readAttr(xml.Get(),L"displayName");bundle.categories.push_back(c);if(!xml->IsEmptyElement())categoryDepth=depth;}
        else if(name==L"policy"){AdmxPolicy p;p.ns=bundle.targetNamespace;p.name=readAttr(xml.Get(),L"name");p.displayName=readAttr(xml.Get(),L"displayName");p.explainText=readAttr(xml.Get(),L"explainText");p.presentation=readAttr(xml.Get(),L"presentation");p.key=readAttr(xml.Get(),L"key");p.valueName=readAttr(xml.Get(),L"valueName");
            Text cls=readAttr(xml.Get(),L"class");p.policyClass=cls==L"User"?PolicyClass::User:cls==L"Both"?PolicyClass::Both:PolicyClass::Machine;
            bundle.policies.push_back(p);if(!xml->IsEmptyElement())policyDepth=depth;}
        else if(name==L"parentCategory"){Text ref=normalise(readAttr(xml.Get(),L"ref"));if(inPolicy)bundle.policies.back().parentCategory=ref;else if(categoryDepth>=0&&!bundle.categories.empty())bundle.categories.back().parent=ref;}
        else if(name==L"supportedOn"&&inPolicy)bundle.policies.back().supportedOn=normalise(readAttr(xml.Get(),L"ref"));
        else if(name==L"enabledValue"&&inPolicy&&elementsDepth<0)sink=Sink::Enabled;
        else if(name==L"disabledValue"&&inPolicy&&elementsDepth<0)sink=Sink::Disabled;
        else if((name==L"enabledList"||name==L"disabledList")&&inPolicy&&elementsDepth<0){enabledList=name==L"enabledList";sink=Sink::None;}
        else if(name==L"item"&&inPolicy&&elementsDepth<0){AdmxListItem it;it.key=readAttr(xml.Get(),L"key");it.valueName=readAttr(xml.Get(),L"valueName");
            (enabledList?bundle.policies.back().enabledList:bundle.policies.back().disabledList).push_back(it);sink=Sink::ListItem;}
        else if(name==L"elements"&&inPolicy){if(!xml->IsEmptyElement())elementsDepth=depth;}
        else if(elementsDepth>=0&&depth==elementsDepth+1&&inPolicy&&(name==L"text"||name==L"decimal"||name==L"longDecimal"||name==L"boolean"||name==L"enum"||name==L"list"||name==L"multiText")){
            // Direct children of <elements> only: an <enum><item><value><decimal/> is not an element.
            AdmxElement e;e.id=readAttr(xml.Get(),L"id");e.type=name;e.valueName=readAttr(xml.Get(),L"valueName");e.key=readAttr(xml.Get(),L"key");e.required=readAttr(xml.Get(),L"required")==L"true";
            e.maxLength=unsigned(number(readAttr(xml.Get(),L"maxLength"),0));e.minValue=number(readAttr(xml.Get(),L"minValue"),0);
            Text mx=readAttr(xml.Get(),L"maxValue");if(!mx.empty()){e.hasMax=true;e.maxValue=number(mx,0);}
            e.additive=readAttr(xml.Get(),L"additive")==L"true";e.explicitValue=readAttr(xml.Get(),L"explicitValue")==L"true";e.valuePrefix=readAttr(xml.Get(),L"valuePrefix");
            e.expandable=readAttr(xml.Get(),L"expandable")==L"true";e.soft=readAttr(xml.Get(),L"soft")==L"true";
            bundle.policies.back().elements.push_back(e);sink=Sink::None;}
        else if(elementsDepth>=0&&inPolicy&&!bundle.policies.back().elements.empty()){
            AdmxElement& e=bundle.policies.back().elements.back();
            if(name==L"trueValue")sink=Sink::TrueValue;else if(name==L"falseValue")sink=Sink::FalseValue;
            else if(name==L"item"&&e.type==L"enum"){AdmxEnumItem it;it.displayName=readAttr(xml.Get(),L"displayName");e.items.push_back(it);sink=Sink::EnumItem;}
            else if(name==L"decimal"||name==L"longDecimal"||name==L"string"||name==L"delete"){AdmxValue v=readValueNode(name);
                if(sink==Sink::TrueValue)e.trueValue=v;else if(sink==Sink::FalseValue)e.falseValue=v;else if(sink==Sink::EnumItem&&!e.items.empty())e.items.back().value=v;sink=Sink::None;}}
        else if((name==L"decimal"||name==L"longDecimal"||name==L"string"||name==L"delete")&&inPolicy&&elementsDepth<0&&sink!=Sink::None){
            AdmxValue v=readValueNode(name);AdmxPolicy& p=bundle.policies.back();
            if(sink==Sink::Enabled){p.hasEnabled=true;p.enabledValue=v;}else if(sink==Sink::Disabled){p.hasDisabled=true;p.disabledValue=v;}
            else if(sink==Sink::ListItem){auto& lst=enabledList?p.enabledList:p.disabledList;if(!lst.empty())lst.back().value=v;}
            sink=Sink::None;}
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
std::map<Text,std::vector<AdmlPresentationItem>> parseAdmlPresentations(const Text& admlPath){
    ComPtr<IXmlReader> xml=openXml(admlPath,L"Open ADML presentations");
    std::map<Text,std::vector<AdmlPresentationItem>> out;XmlNodeType type;HRESULT hr;Text current;int presDepth=-1;
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read presentation name");Text name=raw;
        UINT d=0;checked(xml->GetDepth(&d),L"Read presentation depth");int depth=int(d);
        if(presDepth>=0&&depth<=presDepth){presDepth=-1;current.clear();}
        if(name==L"presentation"){current=readAttr(xml.Get(),L"id");if(!current.empty()&&!xml->IsEmptyElement()){presDepth=depth;out[current];}continue;}
        if(current.empty()||depth!=presDepth+1)continue;
        AdmlPresentationItem it;it.kind=name;it.refId=readAttr(xml.Get(),L"refId");
        if(name==L"checkBox")it.defaultText=readAttr(xml.Get(),L"defaultChecked")==L"true"?L"1":L"0";
        else if(name==L"decimalTextBox"||name==L"longDecimalTextBox")it.defaultText=readAttr(xml.Get(),L"defaultValue");
        else if(name==L"dropdownList")it.defaultText=readAttr(xml.Get(),L"defaultItem");
        if(name==L"textBox"||name==L"comboBox"){ // the caption is a child <label>; a comboBox also lists <default> and <suggestion>
            if(!xml->IsEmptyElement()){XmlNodeType t2;int inner=depth;while((hr=xml->Read(&t2))==S_OK){UINT d2=0;xml->GetDepth(&d2);
                if(t2==XmlNodeType_EndElement&&int(d2)<=inner)break;
                if(t2==XmlNodeType_Element){const wchar_t* n2=nullptr;xml->GetLocalName(&n2,nullptr);Text child=n2;
                    if(child==L"label")it.label=readText(xml.Get());else if(child==L"default")it.defaultText=readText(xml.Get());}}
                checked(hr,L"Parse presentation control");}}
        else it.label=readText(xml.Get());
        out[current].push_back(it);
        if(out.size()>16384)throw Failure{L"Presentation limit",ERROR_MORE_DATA,false};
    }
    checked(hr,L"Parse ADML presentations");return out;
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
    for(auto& [id,text]:bundle.supportedOn)resolveRef(text,strings);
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
            if(GetFileAttributesW(adml.c_str())!=INVALID_FILE_ATTRIBUTES){auto strings=parseAdmlStrings(adml);resolveAdmxStrings(one,strings);
                for(auto& [id,items]:parseAdmlPresentations(adml))merged.presentations[one.targetNamespace+L":"+id]=items;}
            for(auto& [id,text]:one.supportedOn)merged.supportedOn[id]=text;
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

Text policyDisplayName(const AdmxPolicy& p){return p.displayName.empty()?p.name:p.displayName;}
Text policySupportedOn(const AdmxBundle& b,const AdmxPolicy& p){
    if(p.supportedOn.empty())return {};auto it=b.supportedOn.find(p.supportedOn);if(it!=b.supportedOn.end()&&!it->second.empty())return it->second;
    size_t colon=p.supportedOn.find(L':');return colon==Text::npos?p.supportedOn:p.supportedOn.substr(colon+1);
}
Text policyPath(const AdmxBundle& b,const AdmxPolicy& p){
    Text path;Text id=p.parentCategory;int guard=0;
    while(!id.empty()&&guard++<64){const AdmxCategory* c=b.category(id);Text nm=c&&!c->displayName.empty()?c->displayName:id.substr(id.find(L':')+1);path=L"\\"+nm+path;id=c?c->parent:Text{};}
    return path;
}
namespace {
Text join(const std::vector<Text>& lines){Text t;for(auto& l:lines){if(!t.empty())t+=L"\r\n";t+=l;}return t;}
std::vector<Text> split(const Text& t){std::vector<Text> out;size_t i=0;while(i<=t.size()){size_t j=t.find(L'\n',i);if(j==Text::npos)j=t.size();Text l=t.substr(i,j-i);if(!l.empty()&&l.back()==L'\r')l.pop_back();if(!l.empty())out.push_back(l);i=j+1;}return out;}
// Every value name under key (REG_SZ/EXPAND_SZ/DWORD as text), for list elements.
std::vector<std::pair<Text,Text>> readValues(HKEY root,const Text& key){
    std::vector<std::pair<Text,Text>> out;RegKey sub;if(RegOpenKeyExW(root,key.c_str(),0,KEY_QUERY_VALUE,&sub.h)!=ERROR_SUCCESS)return out;
    for(DWORD i=0;i<4096;++i){wchar_t name[16384];DWORD cch=16384,type=0,bytes=0;LSTATUS e=RegEnumValueW(sub.h,i,name,&cch,nullptr,&type,nullptr,&bytes);if(e==ERROR_NO_MORE_ITEMS)break;if(e)break;
        Text v;DWORD t2=0;if(readValue(sub.h,L"",name,v,t2))out.push_back({name,v});}
    return out;
}
void storeText(HKEY root,const Text& key,const Text& valueName,const Text& text,bool expandable){
    RegKey sub;regCheck(RegCreateKeyExW(root,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&sub.h,nullptr),L"Open policy key");
    regCheck(RegSetValueExW(sub.h,valueName.c_str(),0,expandable?REG_EXPAND_SZ:REG_SZ,reinterpret_cast<const BYTE*>(text.c_str()),DWORD((text.size()+1)*sizeof(wchar_t))),L"Write policy value");
}
void storeMulti(HKEY root,const Text& key,const Text& valueName,const std::vector<Text>& lines){
    std::vector<wchar_t> buf;for(auto& l:lines){buf.insert(buf.end(),l.begin(),l.end());buf.push_back(0);}buf.push_back(0);if(lines.empty())buf.push_back(0);
    RegKey sub;regCheck(RegCreateKeyExW(root,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&sub.h,nullptr),L"Open policy key");
    regCheck(RegSetValueExW(sub.h,valueName.c_str(),0,REG_MULTI_SZ,reinterpret_cast<const BYTE*>(buf.data()),DWORD(buf.size()*sizeof(wchar_t))),L"Write policy value");
}
void clearKey(HKEY root,const Text& key){ // remove every value of a list element's key (the key itself stays)
    for(auto& [n,v]:readValues(root,key))removeValue(root,key,n);
}
}
PolicyValues readPolicyValues(HKEY root,const AdmxPolicy& p){
    PolicyValues v;Text stored;DWORD type=0;
    bool present=!p.valueName.empty()&&readValue(root,p.key,p.valueName,stored,type);
    if(present){AdmxValue disabled=p.hasDisabled?p.disabledValue:AdmxValue{AdmxValueKind::Decimal,L"0"};v.state=matches(disabled,stored,type)?L"Disabled":L"Enabled";}
    for(auto& e:p.elements){Text key=e.key.empty()?p.key:e.key;Text text;DWORD t=0;
        if(e.type==L"list"){std::vector<Text> lines;for(auto& [n,val]:readValues(root,key)){if(!e.valuePrefix.empty()&&n.compare(0,e.valuePrefix.size(),e.valuePrefix)!=0)continue;lines.push_back(e.explicitValue?n+L"\t"+val:val);}
            if(!lines.empty()){v.elements[e.id]=join(lines);if(v.state.empty())v.state=L"Enabled";}continue;}
        if(e.valueName.empty()||!readValue(root,key,e.valueName,text,t))continue;
        if(v.state.empty())v.state=L"Enabled";
        if(e.type==L"boolean")v.elements[e.id]=matches(e.trueValue,text,t)?L"1":L"0";
        else if(e.type==L"enum"){size_t k=0;Text idx;for(auto& it:e.items){if(matches(it.value,text,t)){idx=std::to_wstring(k);break;}++k;}v.elements[e.id]=idx;}
        else if(e.type==L"multiText"){ // readValue renders REG_MULTI_SZ as "(binary)": read it raw here
            RegKey sub;if(RegOpenKeyExW(root,key.c_str(),0,KEY_QUERY_VALUE,&sub.h)==ERROR_SUCCESS){DWORD n=0,ty=0;if(RegQueryValueExW(sub.h,e.valueName.c_str(),nullptr,&ty,nullptr,&n)==ERROR_SUCCESS&&ty==REG_MULTI_SZ&&n<=1024*1024){
                std::vector<wchar_t> buf(n/sizeof(wchar_t)+2);DWORD got=n;if(RegQueryValueExW(sub.h,e.valueName.c_str(),nullptr,&ty,reinterpret_cast<BYTE*>(buf.data()),&got)==ERROR_SUCCESS){
                    std::vector<Text> lines;size_t i=0;while(i<buf.size()&&buf[i]){Text l(&buf[i]);lines.push_back(l);i+=l.size()+1;}v.elements[e.id]=join(lines);}}}}
        else v.elements[e.id]=text;}
    return v;
}
void writePolicyValues(HKEY root,const AdmxPolicy& p,const PolicyValues& v){
    auto removeElements=[&]{for(auto& e:p.elements){Text key=e.key.empty()?p.key:e.key;if(e.type==L"list")clearKey(root,key);else if(!e.valueName.empty())removeValue(root,key,e.valueName);}};
    auto removeList=[&](const std::vector<AdmxListItem>& lst){for(auto& it:lst)removeValue(root,it.key.empty()?p.key:it.key,it.valueName);};
    if(v.state.empty()){if(!p.valueName.empty())removeValue(root,p.key,p.valueName);removeElements();removeList(p.enabledList);removeList(p.disabledList);return;}
    if(v.state!=L"Enabled"&&v.state!=L"Disabled")throw Failure{L"Expected Enabled, Disabled or blank",ERROR_INVALID_DATA,false};
    if(v.state==L"Disabled"){
        if(!p.valueName.empty())storeValue(root,p.key,p.valueName,p.hasDisabled?p.disabledValue:AdmxValue{AdmxValueKind::Decimal,L"0"});
        removeElements();removeList(p.enabledList);for(auto& it:p.disabledList)storeValue(root,it.key.empty()?p.key:it.key,it.valueName,it.value);return;}
    if(!p.valueName.empty())storeValue(root,p.key,p.valueName,p.hasEnabled?p.enabledValue:AdmxValue{AdmxValueKind::Decimal,L"1"});
    removeList(p.disabledList);for(auto& it:p.enabledList)storeValue(root,it.key.empty()?p.key:it.key,it.valueName,it.value);
    for(auto& e:p.elements){Text key=e.key.empty()?p.key:e.key;auto it=v.elements.find(e.id);Text text=it==v.elements.end()?Text{}:it->second;
        if(e.type==L"list"){clearKey(root,key);unsigned n=1;for(auto& line:split(text)){Text name,val;if(e.explicitValue){size_t tab=line.find(L'\t');name=line.substr(0,tab);val=tab==Text::npos?Text{}:line.substr(tab+1);}
                else{val=line;name=e.valuePrefix.empty()?val:e.valuePrefix+std::to_wstring(n++);}if(name.empty())continue;storeText(root,key,name,val,e.expandable);}continue;}
        if(e.valueName.empty())continue;
        if(e.type==L"boolean"){storeValue(root,key,e.valueName,text==L"1"?e.trueValue:e.falseValue);continue;}
        if(e.type==L"enum"){unsigned long long k=number(text,~0ull);if(k>=e.items.size()){if(e.required)throw Failure{L"Choose a value for "+e.id,ERROR_INVALID_DATA,false};removeValue(root,key,e.valueName);continue;}storeValue(root,key,e.valueName,e.items[size_t(k)].value);continue;}
        if(e.type==L"multiText"){auto lines=split(text);if(lines.empty()){if(e.required)throw Failure{L"Enter a value for "+e.id,ERROR_INVALID_DATA,false};removeValue(root,key,e.valueName);continue;}storeMulti(root,key,e.valueName,lines);continue;}
        if(text.empty()){if(e.required)throw Failure{L"Enter a value for "+e.id,ERROR_INVALID_DATA,false};removeValue(root,key,e.valueName);continue;}
        if(e.type==L"text"){if(e.maxLength&&text.size()>e.maxLength)throw Failure{L"Value longer than the policy allows",ERROR_INVALID_DATA,false};storeText(root,key,e.valueName,text,e.expandable);continue;}
        AdmxValue n;n.kind=e.type==L"decimal"?AdmxValueKind::Decimal:AdmxValueKind::LongDecimal;n.text=text;
        unsigned long long num=number(text,~0ull),cap=e.hasMax?e.maxValue:(n.kind==AdmxValueKind::Decimal?0xFFFFFFFFull:~0ull-1);
        if(num==~0ull||num>cap||num<e.minValue)throw Failure{L"Expected a whole number within the policy's range",ERROR_INVALID_DATA,false};
        storeValue(root,key,e.valueName,n);}
}
}
