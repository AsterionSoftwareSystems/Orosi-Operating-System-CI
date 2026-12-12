#include "msc_state.hpp"
#include <mmc.h>
#include <shlobj.h>
#include <commctrl.h>
#include <wrl/implements.h>
#include <iostream>
#include <thread>
#include <atomic>
#include <filesystem>
namespace orosi {void runComponent(HWND,IComponentData*);}
namespace {
// The observer callback is a plain CALLBACK function: a lambda converts only to a cdecl
// pointer, which is not a WNDENUMPROC on i386.
struct Observation{int tick;std::atomic<bool>* populated;};
BOOL CALLBACK observeConsole(HWND h,LPARAM p){
    auto tree=GetDlgItem(h,80);if(!tree||!GetDlgItem(h,81))return TRUE;
    auto tick=reinterpret_cast<Observation*>(p)->tick;
    if(tick==15){auto root=TreeView_GetRoot(tree);if(root)PostMessageW(tree,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(root));}
    if(tick==40||tick==85){wchar_t status[512]{};GetDlgItemTextW(h,82,status,512);
        wchar_t label[512]{};auto list=GetDlgItem(h,81);ListView_GetItemText(list,0,0,label,512);
        *reinterpret_cast<Observation*>(p)->populated=TreeView_GetCount(tree)>0&&ListView_GetItemCount(list)>0&&*label&&!*status;
        std::wcout<<L"Reference snap-in tree="<<TreeView_GetCount(tree)<<L" results="<<ListView_GetItemCount(GetDlgItem(h,81))<<L" first="<<label<<L" status="<<status<<L"\n";
        if(tick==85)*reinterpret_cast<Observation*>(p)->populated=false;
        PostMessageW(h,WM_COMMAND,*reinterpret_cast<Observation*>(p)->populated?IDOK:IDCANCEL,0);}return TRUE;}
}
using namespace Microsoft::WRL;
namespace {
class Fixture final:public RuntimeClass<RuntimeClassFlags<ClassicCom>,IComponentData,IComponent>{
public:
    ComPtr<IConsole> console;ComPtr<IConsoleNameSpace> space;bool results=false,closedView=false,closedData=false;
    STDMETHODIMP Initialize(IUnknown* host)override{return host->QueryInterface(IID_PPV_ARGS(&space));}
    STDMETHODIMP Initialize(IConsole* host)override{console=host;return S_OK;}
    STDMETHODIMP CreateComponent(IComponent** p)override{return QueryInterface(IID_PPV_ARGS(p));}
    STDMETHODIMP QueryDataObject(MMC_COOKIE,DATA_OBJECT_TYPES,IDataObject** out)override{return SHCreateDataObject(nullptr,0,nullptr,nullptr,IID_PPV_ARGS(out));}
    STDMETHODIMP GetResultViewType(MMC_COOKIE,LPOLESTR* type,long* opts)override{*type=nullptr;*opts=0;return S_FALSE;}
    STDMETHODIMP GetDisplayInfo(SCOPEDATAITEM* i)override{i->displayname=const_cast<LPWSTR>(L"Fixture scope");return S_OK;}
    STDMETHODIMP GetDisplayInfo(RESULTDATAITEM* i)override{i->str=const_cast<LPWSTR>(L"Fixture row");return S_OK;}
    STDMETHODIMP CompareObjects(IDataObject*,IDataObject*)override{return E_NOTIMPL;}
    STDMETHODIMP Notify(IDataObject*,MMC_NOTIFY_TYPE event,LPARAM arg,LPARAM item)override{
        if(event!=MMCN_SHOW||!arg)return S_OK;
        HWND h{};if(FAILED(console->GetMainWindow(&h)))return E_FAIL;
        PostMessageW(h,WM_CLOSE,0,0);
        ComPtr<IUnknown> result;ComPtr<IResultData> list;ComPtr<IHeaderCtrl> header;
        if(FAILED(console->QueryResultView(&result))||FAILED(result.As(&list))||FAILED(console.As(&header)))return E_FAIL;
        SCOPEDATAITEM child{};child.relativeID=item;child.lParam=42;child.mask=SDI_STR|SDI_PARAM;child.displayname=const_cast<LPWSTR>(L"Child");
        HSCOPEITEM handle=0;MMC_COOKIE cookie=0;if(FAILED(space->InsertItem(&child))||space->GetChildItem(item,&handle,&cookie)!=S_OK||handle!=child.ID||cookie!=42)return E_FAIL;
        if(FAILED(header->InsertColumn(0,L"Title",0,140)))return E_FAIL;
        RESULTDATAITEM record{};record.mask=RDI_STR|RDI_PARAM;record.str=const_cast<LPWSTR>(L"Fixture row");record.lParam=811;
        if(FAILED(list->InsertItem(&record)))return E_FAIL;
        HRESULTITEM found=0;wchar_t label[64]{};ListView_GetItemText(GetDlgItem(h,81),0,0,label,64);
        results=std::wstring(label)==L"Fixture row"&&list->FindItemByLParam(811,&found)==S_OK&&found==record.itemID;
        return results?S_OK:E_FAIL;
    }
    STDMETHODIMP Destroy(MMC_COOKIE)override{closedView=true;console.Reset();return S_OK;}
    STDMETHODIMP Destroy()override{closedData=true;space.Reset();return S_OK;}
};
}
int wmain(int argc,wchar_t** argv){
    auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(init))return 1;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_TREEVIEW_CLASSES|ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
    if(argc==2&&std::wstring(argv[1])==L"services"){
        auto exercise=[&](auto launch){std::atomic<bool> ended{false}, populated{false};DWORD thread=GetCurrentThreadId();
        std::thread observer([&]{for(int tick=0;tick<120&&!ended;++tick){Sleep(100);
            Observation state{tick,&populated};
            EnumThreadWindows(thread,observeConsole,reinterpret_cast<LPARAM>(&state));}});
        bool ran=true;try{launch();}catch(const orosi::Failure& f){std::wcerr<<orosi::describe(f);ran=false;}
        ended=true;observer.join();return ran&&populated.load();};
        int rc=0;try{
            orosi::MscDocument doc(orosi::systemPath(L"services.msc"));auto state=doc.state(doc.selected);
            if(!exercise([&]{orosi::hostDocumentNode(nullptr,doc.nodes.at(doc.selected),state);}))return 4;
            GUID g{};orosi::checked(CoCreateGuid(&g),L"Test filename");wchar_t id[40]{};StringFromGUID2(g,id,40);
            struct Temp{std::filesystem::path path;~Temp(){std::error_code ec;std::filesystem::remove(path,ec);}} temp{std::filesystem::temp_directory_path()/(std::wstring(id)+L".msc")};
            std::vector<std::optional<orosi::ComponentState>> updates(doc.nodes.size());updates[doc.selected]=state;
            doc.save(temp.path.wstring(),doc.selected,updates);orosi::MscDocument reopened(temp.path.wstring());
            auto loaded=reopened.state(reopened.selected);if(!loaded.data||loaded.data!=state.data||loaded.view!=state.view)return 5;
            if(!exercise([&]{orosi::hostDocumentNode(nullptr,reopened.nodes.at(reopened.selected),loaded);}))return 6;
            if(!exercise([&]{orosi::hostSnapin(nullptr,doc.nodes.at(doc.selected).clsid);}))return 7;
        }catch(const orosi::Failure& f){std::wcerr<<orosi::describe(f);rc=3;}
        CoUninitialize();return rc;}
    auto fixture=Make<Fixture>();orosi::runComponent(nullptr,fixture.Get());
    bool ok=fixture->results&&fixture->closedData&&fixture->closedView;fixture.Reset();CoUninitialize();
    std::cout<<"Independent COM host lifecycle, scope and result view: "<<(ok?"passed":"failed")<<"\n";return ok?0:2;
}