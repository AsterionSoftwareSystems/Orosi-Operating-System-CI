#include "msc_state.hpp"
#include <commdlg.h>
#include <commctrl.h>
#include <algorithm>
namespace orosi {
void saveRegisteredConsole(const Text& registration,const Text& file){
    bool managed=registration.starts_with(L"FX:");auto raw=managed?registration.substr(3):registration;
    GUID cls{};if(raw.size()!=38||raw.front()!=L'{'||raw.back()!=L'}')throw Failure{L"Expected a snap-in CLSID",ERROR_INVALID_DATA,false};
    checked(CLSIDFromString(raw.c_str(),&cls),L"Snap-in CLSID");wchar_t id[40]{};StringFromGUID2(cls,id,40);
    Text value=(managed?Text(L"FX:"):Text{})+id;
    std::string guid;for(wchar_t ch:value)guid+=static_cast<char>(ch);
    std::string xml="<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<MMC_ConsoleFile ConsoleVersion=\"3.0\" ProgramMode=\"Author\"><Views><View ID=\"1\"><BookMark Name=\"SelectedNode\" NodeID=\"2\"/></View></Views><ScopeTree><SnapinCache><Snapin CLSID=\""+guid+"\" AllExtensionsEnabled=\"true\"/></SnapinCache><Nodes><Node ID=\"1\" CLSID=\"{C96401CC-0E17-11D3-885B-00C04F72C717}\"><Nodes><Node ID=\"2\" CLSID=\""+guid+"\"/></Nodes></Node></Nodes></ScopeTree></MMC_ConsoleFile>\r\n";
    saveBytes(file,xml.data(),xml.size());
}
long countDocumentSnapins(const Text& file){auto r=documentInfo(file);return long(std::count_if(r.begin(),r.end(),[](auto& row){return row.type==L"Scope snap-in";}));}
namespace {
const Snapin* builtin(const Text& cls){
    struct Mapping{const wchar_t* cls;const wchar_t* key;};static const Mapping map[]={
        {L"{58221C66-EA27-11CF-ADCF-00AA00A80033}",L"services"},{L"{74246BFC-4C96-11D0-ABEF-0020AF6B0B7A}",L"devmgmt"},
        {L"{DBFCA500-8C31-11D0-AA2C-00A0C92749A3}",L"diskmgmt"},{L"FX:{b05566ad-fe9c-4363-be05-7a4cbb7cb510}",L"eventvwr"},
        {L"{53D6AB1D-2488-11D1-A28C-00C04FB94F17}",L"certmgr"},{L"{5D6179C8-17EC-11D1-9AA9-00C04FD8FE93}",L"lusrmgr"},
        {L"FX:{c7b8fb06-bfe1-4c2e-9217-7a69a95bbac4}",L"taskschd"},{L"{7478EF61-8C46-11D1-8D99-00A0C913CAD4}",L"perfmon"},
        {L"{58221C65-EA27-11CF-ADCF-00AA00A80033}",L"fsmgmt"},{L"{58221C67-EA27-11CF-ADCF-00AA00A80033}",L"compmgmt"},
        {L"{8FC0B734-A0E1-11D1-A7D3-0000F87571E3}",L"gpedit"}};
    for(auto& m:map)if(!_wcsicmp(m.cls,cls.c_str()))return lookup(m.key);return nullptr;
}
struct Selection {
    MscDocument doc;
    std::vector<std::optional<ComponentState>> edits;
    const Snapin* selected=nullptr;
    explicit Selection(const Text& file):doc(file),edits(doc.nodes.size()){}
};
INT_PTR CALLBACK docProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    auto state=reinterpret_cast<Selection*>(GetWindowLongPtrW(h,DWLP_USER));
    try {
        if(msg==WM_INITDIALOG){
            state=reinterpret_cast<Selection*>(l);SetWindowLongPtrW(h,DWLP_USER,l);
            for(const auto& key:state->doc.viewIds)SendDlgItemMessageW(h,74,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(key.c_str()));SendDlgItemMessageW(h,74,CB_SETCURSEL,state->doc.activeView,0);
            for(auto& n:state->doc.nodes){auto mod=builtin(n.clsid);Text label(n.depth>1?(n.depth-1)*2:0,L' ');label+=n.id+L"   "+(!n.title.empty()?n.title:mod?Text(mod->title):n.clsid);
                SendDlgItemMessageW(h,70,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));}
            SendDlgItemMessageW(h,70,LB_SETCURSEL,state->doc.selected,0);
            for(int id:{71,72,73})EnableWindow(GetDlgItem(h,id),!state->doc.nodes.empty());return TRUE;}
        if(msg!=WM_COMMAND||!state)return FALSE;
        auto id=LOWORD(w);
        if(id==IDCANCEL||id==IDOK){EndDialog(h,id);return TRUE;}
        auto i=SendDlgItemMessageW(h,70,LB_GETCURSEL,0,0);
        if(i<0||size_t(i)>=state->doc.nodes.size())return FALSE;
        if(id==74&&HIWORD(w)==CBN_SELCHANGE){auto v=SendDlgItemMessageW(h,74,CB_GETCURSEL,0,0);if(v>=0&&size_t(v)!=state->doc.activeView){try{state->doc.switchView(size_t(v),size_t(i),state->edits);}catch(...){SendDlgItemMessageW(h,74,CB_SETCURSEL,state->doc.activeView,0);throw;}
            state->edits.assign(state->doc.nodes.size(),std::nullopt);SendDlgItemMessageW(h,70,LB_SETCURSEL,state->doc.selected,0);}return TRUE;}
        auto& n=state->doc.nodes[i];
        if(id==71){
            auto v=state->edits[i]?*state->edits[i]:state->doc.state(i);
            hostDocumentNode(h,n,v);auto original=state->doc.state(i);if(v.data!=original.data||v.view!=original.view)state->edits[i]=std::move(v);else state->edits[i].reset();return TRUE;}
        if(id==72){auto s=builtin(n.clsid);if(!s)throw Failure{L"No built-in module",ERROR_NOT_SUPPORTED,false};state->selected=s;EndDialog(h,IDOK);return TRUE;}
        if(id==73){wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=L"Console documents\0*.msc\0";of.lpstrDefExt=L"msc";of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetSaveFileNameW(&of))state->doc.save(path,size_t(i),state->edits);return TRUE;}
    }catch(const Failure& e){MessageBoxW(h,describe(e).c_str(),L"Console document",MB_ICONERROR);}
     catch(...){MessageBoxW(h,L"Document operation failed.",L"Console document",MB_ICONERROR);}
    return FALSE;
}
}
const Snapin* openDocument(HWND owner,const Text& path){Selection state(path);if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(5),owner,docProc,reinterpret_cast<LPARAM>(&state))==-1)wincheck(false,L"Open document");return state.selected;}
}