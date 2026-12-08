#include "admx.hpp"
#include <xmllite.h>
#include <shlwapi.h>
#include <wrl/client.h>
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
}
AdmxBundle parseAdmxFile(const Text& admxPath){
    ComPtr<IXmlReader> xml=openXml(admxPath,L"Open ADMX template");
    AdmxBundle bundle;XmlNodeType type;HRESULT hr;
    int categoryDepth=-1,policyDepth=-1,elementsDepth=-1;bool enabledPending=false,disabledPending=false;
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* raw=nullptr;checked(xml->GetLocalName(&raw,nullptr),L"Read element name");Text name=raw;
        UINT d=0;checked(xml->GetDepth(&d),L"Read element depth");int depth=int(d);
        if(policyDepth>=0&&depth<=policyDepth){policyDepth=-1;elementsDepth=-1;enabledPending=disabledPending=false;}
        if(categoryDepth>=0&&depth<=categoryDepth)categoryDepth=-1;
        if(elementsDepth>=0&&depth<=elementsDepth)elementsDepth=-1;
        if(name==L"target"&&bundle.targetPrefix.empty()){bundle.targetPrefix=readAttr(xml.Get(),L"prefix");bundle.targetNamespace=readAttr(xml.Get(),L"namespace");}
        else if(name==L"category"){AdmxCategory c;c.name=readAttr(xml.Get(),L"name");c.displayName=readAttr(xml.Get(),L"displayName");bundle.categories.push_back(c);if(!xml->IsEmptyElement())categoryDepth=depth;}
        else if(name==L"policy"){AdmxPolicy p;p.name=readAttr(xml.Get(),L"name");p.displayName=readAttr(xml.Get(),L"displayName");p.explainText=readAttr(xml.Get(),L"explainText");p.presentation=readAttr(xml.Get(),L"presentation");p.key=readAttr(xml.Get(),L"key");p.valueName=readAttr(xml.Get(),L"valueName");
            Text cls=readAttr(xml.Get(),L"class");p.policyClass=cls==L"User"?PolicyClass::User:cls==L"Both"?PolicyClass::Both:PolicyClass::Machine;
            bundle.policies.push_back(p);if(!xml->IsEmptyElement())policyDepth=depth;}
        else if(name==L"parentCategory"){Text ref=readAttr(xml.Get(),L"ref");if(policyDepth>=0&&!bundle.policies.empty())bundle.policies.back().parentCategory=ref;else if(!bundle.categories.empty())bundle.categories.back().parent=ref;}
        else if(name==L"supportedOn"&&policyDepth>=0&&!bundle.policies.empty())bundle.policies.back().supportedOn=readAttr(xml.Get(),L"ref");
        else if(name==L"enabledValue"&&policyDepth>=0){enabledPending=true;}
        else if(name==L"disabledValue"&&policyDepth>=0){disabledPending=true;}
        else if((name==L"decimal"||name==L"longDecimal"||name==L"string"||name==L"delete")&&(enabledPending||disabledPending)&&!bundle.policies.empty()){
            Text v=name==L"delete"?Text(L"<delete>"):readAttr(xml.Get(),L"value");if(v.empty()&&name==L"string")v=readText(xml.Get());
            AdmxPolicy& p=bundle.policies.back();if(enabledPending){p.hasEnabled=true;p.enabledValue=v;enabledPending=false;}else{p.hasDisabled=true;p.disabledValue=v;disabledPending=false;}}
        else if(name==L"elements"&&policyDepth>=0){if(!xml->IsEmptyElement())elementsDepth=depth;}
        else if(elementsDepth>=0&&policyDepth>=0&&!bundle.policies.empty()&&(name==L"text"||name==L"decimal"||name==L"longDecimal"||name==L"boolean"||name==L"enum"||name==L"list"||name==L"multiText")){
            AdmxElement e;e.id=readAttr(xml.Get(),L"id");e.type=name;e.valueName=readAttr(xml.Get(),L"valueName");e.required=readAttr(xml.Get(),L"required")==L"true";bundle.policies.back().elements.push_back(e);}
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
}
void resolveAdmxStrings(AdmxBundle& bundle,const std::map<Text,Text>& strings){
    for(auto& c:bundle.categories)resolveRef(c.displayName,strings);
    for(auto& p:bundle.policies){resolveRef(p.displayName,strings);resolveRef(p.explainText,strings);}
}
AdmxBundle loadPolicyDefinitions(const Text& folder,const Text& language){
    AdmxBundle merged;Text pattern=folder+L"\\*.admx";
    WIN32_FIND_DATAW find{};HANDLE h=FindFirstFileW(pattern.c_str(),&find);
    if(h==INVALID_HANDLE_VALUE){DWORD e=GetLastError();if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return merged;throw Failure{L"Enumerate PolicyDefinitions",e,false};}
    do{
        if(find.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
        Text admx=folder+L"\\"+find.cFileName;
        AdmxBundle one=parseAdmxFile(admx);
        Text base=find.cFileName;size_t dot=base.rfind(L'.');if(dot!=Text::npos)base=base.substr(0,dot);
        Text adml=folder+L"\\"+language+L"\\"+base+L".adml";
        if(GetFileAttributesW(adml.c_str())!=INVALID_FILE_ATTRIBUTES){auto strings=parseAdmlStrings(adml);resolveAdmxStrings(one,strings);}
        if(merged.targetPrefix.empty())merged.targetPrefix=one.targetPrefix;
        if(merged.targetNamespace.empty())merged.targetNamespace=one.targetNamespace;
        merged.categories.insert(merged.categories.end(),one.categories.begin(),one.categories.end());
        merged.policies.insert(merged.policies.end(),one.policies.begin(),one.policies.end());
    }while(FindNextFileW(h,&find));
    FindClose(h);return merged;
}
}
