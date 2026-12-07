#include "msc_state.hpp"
#include <atlcomcli.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <set>
#include <map>
namespace orosi {
namespace {
constexpr ULONG limit=32*1024*1024;
using Node=CComPtr<IXMLDOMNode>;
[[noreturn]] void invalid(const wchar_t* why){throw Failure{why,ERROR_INVALID_DATA,false};}
Node one(IXMLDOMNode* node,const wchar_t* query){Node r;checked(node->selectSingleNode(CComBSTR(query),&r),L"Read MSC element");return r;}
std::vector<Node> many(IXMLDOMNode* node,const wchar_t* query){CComPtr<IXMLDOMNodeList> list;checked(node->selectNodes(CComBSTR(query),&list),L"Read MSC elements");long count{};checked(list->get_length(&count),L"Count MSC elements");if(count>16384)invalid(L"MSC element limit");
    std::vector<Node> items;for(long i=0;i<count;++i){Node n;checked(list->get_item(i,&n),L"Read MSC element");items.push_back(n);}return items;}
Text content(IXMLDOMNode* n){if(!n)return {};CComBSTR s;checked(n->get_text(&s),L"Read MSC text");return s?Text(s,s.Length()):Text{};}
Text attr(IXMLDOMNode* n,const wchar_t* name){return content(one(n,(L"@"+Text(name)).c_str()));}
void set(IXMLDOMNode* n,const wchar_t* key,const Text& val){CComQIPtr<IXMLDOMElement> e(n);checked(e->setAttribute(CComBSTR(key),CComVariant(val.c_str())),L"Set MSC attribute");}
Node child(IXMLDOMNode* parent,const wchar_t* name){CComPtr<IXMLDOMDocument> doc;checked(parent->get_ownerDocument(&doc),L"Get document");CComPtr<IXMLDOMElement> e;checked(doc->createElement(CComBSTR(name),&e),L"Create MSC element");Node result;checked(parent->appendChild(e,&result),L"Append MSC element");return result;}
Node ensure(IXMLDOMNode* p,const wchar_t* name){auto n=one(p,name);return n?n:child(p,name);}
size_t number(const Text& s){if(s.empty()||s.size()>9||s.find_first_not_of(L"0123456789")!=Text::npos)invalid(L"Invalid MSC binary index");return std::stoul(s);}
const wchar_t* scopes=L"/MMC_ConsoleFile/ScopeTree/Nodes//Node[@CLSID]";
Node record(IXMLDOMNode* scope,const Text& clsid,const Text& view,bool component,bool create){
    const auto parent=component?L"Components":L"ComponentDatas",name=component?L"Component":L"ComponentData";
    auto group=one(scope,parent);if(!group&&create)group=child(scope,parent);if(!group)return {};
    for(auto& r:many(group,name)){if(component&&attr(r,L"ViewID")!=view)continue;
        if(!_wcsicmp(content(one(r,L"GUID[@Name='Snapin']")).c_str(),clsid.c_str()))return r;}
    if(!create)return {};auto r=child(group,name);if(component)set(r,L"ViewID",view);auto g=child(r,L"GUID");set(g,L"Name",L"Snapin");checked(g->put_text(CComBSTR(clsid.c_str())),L"Set component class");return r;
}
}
MscDocument::MscDocument(const Text& path){
    CComPtr<IStream> stream;checked(SHCreateStreamOnFileEx(path.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream),L"Open console document");
    STATSTG st{};checked(stream->Stat(&st,STATFLAG_NONAME),L"Console length");if(st.cbSize.QuadPart>limit)invalid(L"Console size limit");
    checked(dom.CoCreateInstance(__uuidof(DOMDocument60)),L"Create XML document");checked(dom->put_async(VARIANT_FALSE),L"Synchronous parsing");
    checked(dom->put_preserveWhiteSpace(VARIANT_TRUE),L"Preserve XML whitespace");checked(dom->put_resolveExternals(VARIANT_FALSE),L"Disable external references");checked(dom->put_validateOnParse(VARIANT_FALSE),L"Disable schema loading");
    checked(dom->setProperty(CComBSTR(L"ProhibitDTD"),CComVariant(true)),L"Prohibit document types");checked(dom->setProperty(CComBSTR(L"MaxElementDepth"),CComVariant(128L)),L"Limit XML depth");
    VARIANT_BOOL ok{};checked(dom->load(CComVariant(static_cast<IUnknown*>(stream)),&ok),L"Load console");if(!ok||!one(dom,L"/MMC_ConsoleFile"))invalid(L"Invalid MMC document");
    indexDocument({});
}
void MscDocument::indexDocument(const Text& requested){
    storage=one(dom,L"/MMC_ConsoleFile/BinaryStorage");if(storage)binaries=many(storage,L"Binary");
    auto root=one(dom,L"/MMC_ConsoleFile");auto desired=requested.empty()?attr(root,L"OrosiActiveView"):requested;
    auto views=many(root,L"Views/View");Node view;std::set<Text> idsSeen;
    for(auto& entry:views){auto key=attr(entry,L"ID");if(key.empty()||!idsSeen.insert(key).second)invalid(L"Missing or duplicate view ID");
        if(!view||key==desired){view=entry;activeView=viewIds.size();}viewIds.push_back(key);}
    if(viewIds.empty())viewIds.push_back(L"1");Text bookmark;
    if(view){viewId=attr(view,L"ID");if(auto b=one(view,L"BookMark[@Name='SelectedNode']"))bookmark=attr(b,L"NodeID");}
    if(viewId.empty())viewId=L"1";std::set<Text> ids;
    std::map<Text,Text> strings;
    for(auto& entry:many(dom,L"/MMC_ConsoleFile/StringTables/StringTable[1]/Strings/String"))strings.emplace(attr(entry,L"ID"),content(entry));
    for(auto& n:many(dom,scopes)){auto cls=attr(n,L"CLSID"),id=attr(n,L"ID");if(id.empty()||!ids.insert(id).second)invalid(L"Missing or duplicate scope ID");
        if(!_wcsicmp(cls.c_str(),L"{C96401CC-0E17-11D3-885B-00C04F72C717}"))continue;
        Text title;if(auto ref=one(n,L"String[@Name='Name']")){auto found=strings.find(attr(ref,L"ID"));if(found!=strings.end())title=found->second;}
        auto depth=many(n,L"ancestor::Node").size();if(id==bookmark)selected=nodes.size();nodes.push_back({cls,id,n,title,depth});}
}
ComponentState MscDocument::state(size_t index)const{
    const auto& n=nodes.at(index);ComponentState s;
    for(bool component:{false,true}){auto r=record(n.element,n.clsid,viewId,component,false);if(!r)continue;auto ref=one(r,L"Stream");if(!ref)continue;
        size_t i=number(attr(ref,L"BinaryRefIndex"));if(i>=binaries.size())invalid(L"Missing component binary");
        auto enc=content(binaries[i]);Blob bytes;if(!enc.empty()){DWORD count=0;wincheck(CryptStringToBinaryW(enc.data(),DWORD(enc.size()),CRYPT_STRING_BASE64,nullptr,&count,nullptr,nullptr)!=0,L"Decode component state");
            bytes.resize(count);wincheck(CryptStringToBinaryW(enc.data(),DWORD(enc.size()),CRYPT_STRING_BASE64,bytes.data(),&count,nullptr,nullptr)!=0,L"Read component state");}
        (component?s.view:s.data)=std::move(bytes);}
    return s;
}
CComPtr<IXMLDOMDocument2> MscDocument::snapshot(size_t index,const std::vector<std::optional<ComponentState>>& changes)const{
    if((nodes.empty()?index!=0:index>=nodes.size())||(!changes.empty()&&changes.size()!=nodes.size()))invalid(L"Invalid scope selection");
    size_t aggregate=0;for(const auto& entry:changes)if(entry)for(const auto* blob:{&entry->data,&entry->view})if(*blob){if((*blob)->size()>limit-aggregate)invalid(L"Aggregate component state limit");aggregate+=(*blob)->size();}
    Node copy;checked(dom->cloneNode(VARIANT_TRUE,&copy),L"Clone document");CComQIPtr<IXMLDOMDocument2> doc(copy);if(!doc)invalid(L"Unable to clone MSC");
    auto root=one(doc,L"/MMC_ConsoleFile"),views=ensure(root,L"Views");auto list=many(views,L"View");
    Node view=list.empty()?child(views,L"View"):list.at(activeView);set(view,L"ID",viewId);if(viewIds.size()>1)set(root,L"OrosiActiveView",viewId);
    if(!nodes.empty()){auto bookmark=one(view,L"BookMark[@Name='SelectedNode']");if(!bookmark){bookmark=child(view,L"BookMark");set(bookmark,L"Name",L"SelectedNode");}set(bookmark,L"NodeID",nodes[index].id);}
    auto all=many(doc,scopes);std::map<Text,Node> byId;for(auto& n:all)byId.emplace(attr(n,L"ID"),n);
    std::map<Text,unsigned> refs;for(auto& r:many(doc,L"//*[@BinaryRefIndex]"))++refs[attr(r,L"BinaryRefIndex")];
    size_t count=binaries.size();auto bin=one(root,L"BinaryStorage");
    for(size_t i=0;i<changes.size();++i)if(changes[i])for(bool component:{false,true}){
        const auto& value=component?changes[i]->view:changes[i]->data;if(!value)continue;
        const auto& n=nodes[i];auto rec=record(byId.at(n.id),n.clsid,viewId,component,true);
        auto stream=ensure(rec,L"Stream");
        if(!bin)bin=child(root,L"BinaryStorage");auto previous=attr(stream,L"BinaryRefIndex");Node b;
        if(!previous.empty()&&refs[previous]==1&&number(previous)<binaries.size()){auto query=L"Binary["+std::to_wstring(number(previous)+1)+L"]";b=one(bin,query.c_str());}
        else{if(count>=16384)invalid(L"Binary table limit");set(stream,L"BinaryRefIndex",std::to_wstring(count++));b=child(bin,L"Binary");}
        if(value->empty()){checked(b->put_text(CComBSTR(L"")),L"Clear component stream");}else{
            DWORD length=0;wincheck(CryptBinaryToStringW(value->data(),DWORD(value->size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&length)!=0,L"Encode state");Text encoded(length,0);
            wincheck(CryptBinaryToStringW(value->data(),DWORD(value->size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,encoded.data(),&length)!=0,L"Encode state");checked(b->put_text(CComBSTR(encoded.c_str())),L"Store component stream");}}
    return doc;
}
void MscDocument::switchView(size_t next,size_t index,const std::vector<std::optional<ComponentState>>& edits){
    if(next>=viewIds.size())invalid(L"Invalid view selection");if(next==activeView)return;
    MscDocument staged;staged.dom=snapshot(index,edits);staged.indexDocument(viewIds[next]);*this=std::move(staged);
}
void MscDocument::save(const Text& path,size_t index,const std::vector<std::optional<ComponentState>>& changes)const{
    auto doc=snapshot(index,changes);
    CComPtr<IStream> out;checked(CreateStreamOnHGlobal(nullptr,TRUE,&out),L"Create output stream");checked(doc->save(CComVariant(static_cast<IUnknown*>(out))),L"Serialize console");
    STATSTG st{};checked(out->Stat(&st,STATFLAG_NONAME),L"Serialized size");if(st.cbSize.QuadPart>limit)invalid(L"Console exceeds size limit");Blob bytes(st.cbSize.LowPart);checked(out->Seek({},STREAM_SEEK_SET,nullptr),L"Rewind console");ULONG read{};checked(out->Read(bytes.data(),ULONG(bytes.size()),&read),L"Read serialized console");if(read!=bytes.size())invalid(L"Incomplete console");saveBytes(path,bytes.data(),bytes.size());
}
bool loadWorkspace(const Text& path,const Snapin*& module,Target& target,WorkspaceView& view){
    MscDocument doc(path);auto n=one(doc.dom,L"/MMC_ConsoleFile/OrosiWorkspace");if(!n)return false;
    if(attr(n,L"Version")!=L"1")invalid(L"Unknown Orosi workspace version");auto s=lookup(attr(n,L"Module"));if(!s)invalid(L"Unknown workspace module");
    auto boolean=[&](const wchar_t* key){auto value=attr(n,key);if(value!=L"0"&&value!=L"1")invalid(L"Invalid workspace flag");return value==L"1";};
    WorkspaceView v;Target t;t.machine=attr(n,L"Computer");t.channel=attr(n,L"Channel");t.machineCertificates=boolean(L"MachineCertificates");
    v.filter=attr(n,L"Filter");v.live=boolean(L"Live");auto a=attr(n,L"Appearance");
    if((a!=L"0"&&a!=L"1"&&a!=L"2")||(!t.machine.empty()&&!validMachine(t.machine))||t.channel.empty()||t.channel.size()>512||v.filter.size()>256)invalid(L"Invalid workspace settings");
    v.appearance=a[0]-L'0';
    auto dimension=[&](const wchar_t* key){auto str=attr(n,key);if(str.empty())return 0;auto value=number(str);if(value>32768)invalid(L"Invalid workspace dimension");return int(value);};
    v.width=dimension(L"Width");v.height=dimension(L"Height");v.maximized=attr(n,L"Maximized")==L"1";for(int i=0;i<3;++i)v.columns[i]=dimension((L"Column"+std::to_wstring(i)).c_str());
    v.selectedName=attr(n,L"SelectedName");v.selectedType=attr(n,L"SelectedType");v.selectedIdentity=attr(n,L"SelectedIdentity");
    if(v.selectedName.size()>32768||v.selectedType.size()>32768||v.selectedIdentity.size()>1024)invalid(L"Invalid selected row");
    if(!t.machine.empty()&&MessageBoxW(nullptr,(L"Connect to "+t.machine+L" from this workspace?").c_str(),L"Restore remote workspace",MB_YESNO|MB_DEFBUTTON2)!=IDYES)throw Failure{L"Remote connection canceled",ERROR_CANCELLED,false};
    module=s;target=std::move(t);view=std::move(v);return true;
}
void saveWorkspace(const Text& file,const Snapin& module,const Target& t,const WorkspaceView& v){
    CComPtr<IXMLDOMDocument2> doc;checked(doc.CoCreateInstance(__uuidof(DOMDocument60)),L"Create workspace");
    VARIANT_BOOL ok{};checked(doc->loadXML(CComBSTR(L"<MMC_ConsoleFile ConsoleVersion='3.0' ProgramMode='Author'><ScopeTree><Nodes/></ScopeTree><OrosiWorkspace Version='1'/></MMC_ConsoleFile>"),&ok),L"Initialize workspace");if(!ok)invalid(L"Invalid workspace template");
    auto n=one(doc,L"/MMC_ConsoleFile/OrosiWorkspace");set(n,L"Module",module.key);set(n,L"Computer",t.machine);set(n,L"Channel",t.channel);set(n,L"Filter",v.filter);
    set(n,L"MachineCertificates",t.machineCertificates?L"1":L"0");set(n,L"Live",v.live?L"1":L"0");set(n,L"Appearance",std::to_wstring(v.appearance));
    set(n,L"Width",std::to_wstring(v.width));set(n,L"Height",std::to_wstring(v.height));set(n,L"Maximized",v.maximized?L"1":L"0");
    for(int i=0;i<3;++i)set(n,(L"Column"+std::to_wstring(i)).c_str(),std::to_wstring(v.columns[i]));
    set(n,L"SelectedName",v.selectedName);set(n,L"SelectedType",v.selectedType);set(n,L"SelectedIdentity",v.selectedIdentity);
    CComBSTR xml;checked(doc->get_xml(&xml),L"Serialize workspace");Text output(1,0xfeff);output.append(xml,xml.Length());saveBytes(file,output.data(),output.size()*sizeof(wchar_t));
}
}