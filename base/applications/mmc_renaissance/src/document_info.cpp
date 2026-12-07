#include "console.hpp"
#include <xmllite.h>
#include <shlwapi.h>
#include <wrl/client.h>
namespace orosi {
Rows documentInfo(const Text& file){
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> stream;checked(SHCreateStreamOnFileEx(file.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream),L"Read MMC document");
    STATSTG stat{};checked(stream->Stat(&stat,STATFLAG_NONAME),L"Console size");
    if(stat.cbSize.QuadPart>32*1024*1024)throw Failure{L"32 MiB document inspection limit",ERROR_FILE_TOO_LARGE,false};
    ComPtr<IXmlReader> xml;checked(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(xml.GetAddressOf()),nullptr),L"Create XML reader");
    checked(xml->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit),L"Disable DTD processing");
    checked(xml->SetProperty(XmlReaderProperty_MaxElementDepth,128),L"Limit XML depth");
    checked(xml->SetInput(stream.Get()),L"Open document stream");
    Rows rows;XmlNodeType type;HRESULT hr;bool root=false;std::vector<Text> pathElements;
    auto attr=[&](const wchar_t* name){Text result;HRESULT found=xml->MoveToAttributeByName(name,nullptr);checked(found,L"Read XML attribute");
        if(found==S_OK){const wchar_t* value=nullptr;UINT size=0;checked(xml->GetValue(&value,&size),L"Read XML value");result.assign(value,size);checked(xml->MoveToElement(),L"Return to XML element");}return result;};
    while((hr=xml->Read(&type))==S_OK){
        if(type!=XmlNodeType_Element)continue;
        const wchar_t* name=nullptr;checked(xml->GetLocalName(&name,nullptr),L"Read element name");
        Text element=name;UINT depth=0;checked(xml->GetDepth(&depth),L"Read document depth");
        pathElements.resize(depth);pathElements.push_back(element);
        if(!root){if(element!=L"MMC_ConsoleFile")throw Failure{L"Expected MMC_ConsoleFile",ERROR_BAD_FORMAT,false};
            root=true;rows.push_back({L"Console version",L"MMC document",attr(L"ConsoleVersion")});}
        else if(element==L"Node"&&depth>=3&&pathElements[1]==L"ScopeTree"&&pathElements[depth-1]==L"Nodes"){
            auto cls=attr(L"CLSID");if(!cls.empty()&&cls.size()<=64&&_wcsicmp(cls.c_str(),L"{C96401CC-0E17-11D3-885B-00C04F72C717}"))
                rows.push_back({cls,L"Scope snap-in",attr(L"ID")});}
        else if(element==L"Snapin"){auto cls=attr(L"CLSID");if(!cls.empty())rows.push_back({cls,L"Snap-in reference",attr(L"AllExtensionsEnabled")});}
        else if(element==L"RosLaunch")rows.push_back({attr(L"File"),L"Recovered launcher",attr(L"Parameters")});
        if(rows.size()>=4096)throw Failure{L"Document entry limit",ERROR_MORE_DATA,false};
    }
    checked(hr,L"Parse MMC document");if(!root)throw Failure{L"Empty console document",ERROR_BAD_FORMAT,false};return rows;
}
}