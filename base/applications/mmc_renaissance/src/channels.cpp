#include "console.hpp"
#include <winevt.h>
#include <algorithm>
namespace orosi {
namespace {
struct Handle{EVT_HANDLE p;~Handle(){if(p)EvtClose(p);}};
EVT_HANDLE session(const Target& t){if(t.machine.empty())return nullptr;EVT_RPC_LOGIN login{};login.Server=const_cast<LPWSTR>(t.machine.c_str());auto s=EvtOpenSession(EvtRpcLogin,&login,0,0);wincheck(s!=nullptr,L"Connect to event service");return s;}
struct Selection{std::vector<Text> channels;Text original,chosen;};
INT_PTR CALLBACK dialog(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){auto* model=reinterpret_cast<Selection*>(l);SetWindowLongPtrW(h,DWLP_USER,l);
        for(const auto& s:model->channels){auto i=SendDlgItemMessageW(h,72,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));if(s==model->original)SendDlgItemMessageW(h,72,LB_SETCURSEL,i,0);}return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||(LOWORD(w)==72&&HIWORD(w)==LBN_DBLCLK))){
        auto model=reinterpret_cast<Selection*>(GetWindowLongPtrW(h,DWLP_USER));int i=int(SendDlgItemMessageW(h,72,LB_GETCURSEL,0,0));if(i>=0&&size_t(i)<model->channels.size()){model->chosen=model->channels[i];EndDialog(h,IDOK);}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
}
std::vector<Text> eventChannels(const Target& t){Handle server{session(t)},enumerator{EvtOpenChannelEnum(server.p,0)};wincheck(enumerator.p!=nullptr,L"Enumerate channels");std::vector<Text> names;
    while(names.size()<4096){DWORD n=0;EvtNextChannelPath(enumerator.p,0,nullptr,&n);auto e=GetLastError();if(e==ERROR_NO_MORE_ITEMS)break;if(e!=ERROR_INSUFFICIENT_BUFFER||n>32768)throw Failure{L"Read channel name",e,false};
        Text name(n,L'\0');wincheck(EvtNextChannelPath(enumerator.p,n,name.data(),&n)!=FALSE,L"Read event channel");name.resize(wcslen(name.c_str()));names.push_back(std::move(name));}
    std::sort(names.begin(),names.end());return names;
}
bool chooseChannel(HWND owner,Target& t){Selection s{eventChannels(t),t.channel,{}};if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(7),owner,dialog,reinterpret_cast<LPARAM>(&s))!=IDOK)return false;t.channel=std::move(s.chosen);return true;}
Text eventDetails(const Target& t,const Row& row){
    if(row.identity.size()<sizeof(ULONGLONG)||(row.identity.size()-sizeof(ULONGLONG))%sizeof(wchar_t))throw Failure{L"Missing event identity",ERROR_INVALID_DATA,false};
    ULONGLONG id=0;memcpy(&id,row.identity.data(),sizeof(id));Text channel=t.channel;bool viewRow=row.identity.size()>sizeof(ULONGLONG);
    if(viewRow)channel.assign(reinterpret_cast<const wchar_t*>(row.identity.data()+sizeof(ULONGLONG)),(row.identity.size()-sizeof(ULONGLONG))/sizeof(wchar_t));auto query=L"*[System[EventRecordID="+std::to_wstring(id)+L"]]";
    Handle server{session(t)},q{EvtQuery(server.p,channel.c_str(),query.c_str(),t.logFile&&!viewRow?EvtQueryFilePath:EvtQueryChannelPath)};wincheck(q.p!=nullptr,L"Query selected event");
    Handle event{};DWORD count=0;wincheck(EvtNext(q.p,1,&event.p,3000,0,&count)!=FALSE,L"Retrieve selected event");DWORD bytes=0,properties=0;
    EvtRender(nullptr,event.p,EvtRenderEventXml,0,nullptr,&bytes,&properties);auto e=GetLastError();if(e!=ERROR_INSUFFICIENT_BUFFER)throw Failure{L"Size event XML",e,false};
    if(bytes>4*1024*1024)throw Failure{L"Event XML size",ERROR_MORE_DATA,false};
    Text xml(bytes/sizeof(wchar_t)+1,L'\0');wincheck(EvtRender(nullptr,event.p,EvtRenderEventXml,bytes,xml.data(),&bytes,&properties)!=FALSE,L"Render event XML");xml.resize(wcslen(xml.c_str()));return xml;
}
}