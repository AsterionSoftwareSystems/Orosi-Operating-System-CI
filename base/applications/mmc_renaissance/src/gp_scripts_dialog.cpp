// Group Policy Editor: Scripts (Startup/Shutdown, Logon/Logoff) properties, as on Windows 11:
// tabs Scripts | PowerShell Scripts, a Name/Parameters list with Up/Down/Add/Edit/Remove and
// Show Files. Storage: Scripts\scripts.ini and Scripts\psscripts.ini of the GPO section.
#include "gp_dialogs.hpp"
#include "gpo_files.hpp"
#include <gpedit.h>
#include <wrl/client.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
namespace orosi {
using Microsoft::WRL::ComPtr;
namespace {
Text text(HWND c){int n=GetWindowTextLengthW(c);Text t(size_t(n)+1,L'\0');t.resize(size_t(GetWindowTextW(c,t.data(),n+1)));return t;}
struct Model{Target target;bool machine;Text section,dir;std::vector<GpoScript> lists[2];bool dirty[2]{};int tab=0;ComPtr<IGroupPolicyObject> gpo;};
struct AddModel{Text folder;GpoScript script;};
INT_PTR CALLBACK addProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    auto m=reinterpret_cast<AddModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){m=reinterpret_cast<AddModel*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,l);if(!m->script.command.empty())SetWindowTextW(h,L"Edit Script");
        SetDlgItemTextW(h,1051,m->script.command.c_str());SetDlgItemTextW(h,1054,m->script.parameters.c_str());return TRUE;}
    if(msg!=WM_COMMAND||!m)return FALSE;int id=LOWORD(w);
    if(id==1052){wchar_t path[MAX_PATH]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFilter=L"Script files (*.bat;*.cmd;*.vbs;*.js;*.ps1;*.exe)\0*.bat;*.cmd;*.vbs;*.js;*.ps1;*.exe\0All files (*.*)\0*.*\0";of.lpstrFile=path;of.nMaxFile=MAX_PATH;of.lpstrInitialDir=m->folder.c_str();of.Flags=OFN_FILEMUSTEXIST|OFN_HIDEREADONLY;
        if(GetOpenFileNameW(&of)){Text p=path;if(_wcsnicmp(p.c_str(),m->folder.c_str(),m->folder.size())==0&&p.size()>m->folder.size()+1)p=p.substr(m->folder.size()+1);SetDlgItemTextW(h,1051,p.c_str());}return TRUE;}
    if(id==IDOK){m->script.command=text(GetDlgItem(h,1051));m->script.parameters=text(GetDlgItem(h,1054));if(m->script.command.empty()){MessageBoxW(h,L"Enter a script name.",L"Add a Script",MB_ICONWARNING);return TRUE;}EndDialog(h,IDOK);return TRUE;}
    if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
void fill(HWND h,Model& m){HWND lv=GetDlgItem(h,1033);ListView_DeleteAllItems(lv);int i=0;
    for(auto& s:m.lists[m.tab]){LVITEMW it{LVIF_TEXT};it.iItem=i++;it.pszText=const_cast<LPWSTR>(s.command.c_str());ListView_InsertItem(lv,&it);ListView_SetItemText(lv,it.iItem,1,const_cast<LPWSTR>(s.parameters.c_str()));}
    Text header=m.section+(m.tab?L" PowerShell Scripts for ":L" Scripts for ")+(m.target.machine.empty()?L"Local Computer":m.target.machine);SetDlgItemTextW(h,1032,header.c_str());
    bool pending=m.dirty[0]||m.dirty[1];if(!pending&&GetFocus()==GetDlgItem(h,1041))SetFocus(GetDlgItem(h,IDOK));EnableWindow(GetDlgItem(h,1041),pending);
}
int selectedIndex(HWND h){return ListView_GetNextItem(GetDlgItem(h,1033),-1,LVNI_SELECTED);}
void save(HWND,Model& m){
    for(int t=0;t<2;++t)if(m.dirty[t]){writeScripts(m.dir,t?L"psscripts.ini":L"scripts.ini",m.section,m.lists[t]);m.dirty[t]=false;}
    GUID scripts={0x42B5FAAE,0x6536,0x11d2,{0xAE,0x5A,0x00,0x00,0xF8,0x75,0x71,0xE3}},tool={0x40B66650,0x4972,0x11d1,{0xA7,0xCA,0x00,0x00,0xF8,0x75,0x71,0xE3}};
    checked(m.gpo->Save(m.machine,TRUE,&scripts,&tool),L"Commit scripts");
}
INT_PTR CALLBACK scriptsProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    auto m=reinterpret_cast<Model*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    switch(msg){
    case WM_INITDIALOG:{m=reinterpret_cast<Model*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,l);SetWindowTextW(h,(m->section+L" Properties").c_str());
        HWND tab=GetDlgItem(h,1030);TCITEMW ti{TCIF_TEXT};ti.pszText=const_cast<LPWSTR>(L"Scripts");TabCtrl_InsertItem(tab,0,&ti);ti.pszText=const_cast<LPWSTR>(L"PowerShell Scripts");TabCtrl_InsertItem(tab,1,&ti);
        HWND lv=GetDlgItem(h,1033);ListView_SetExtendedListViewStyle(lv,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(L"Name");c.cx=MulDiv(130,GetDpiForWindow(h),96);ListView_InsertColumn(lv,0,&c);c.pszText=const_cast<LPWSTR>(L"Parameters");c.cx=MulDiv(90,GetDpiForWindow(h),96);ListView_InsertColumn(lv,1,&c);
        HICON icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));if(icon)SendDlgItemMessageW(h,1031,STM_SETICON,reinterpret_cast<WPARAM>(icon),0);
        fill(h,*m);return TRUE;}
    case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);if(!m)return FALSE;if(n->idFrom==1030&&n->code==TCN_SELCHANGE){m->tab=TabCtrl_GetCurSel(n->hwndFrom);fill(h,*m);return TRUE;}
        if(n->idFrom==1033&&n->code==NM_DBLCLK){SendMessageW(h,WM_COMMAND,1037,0);return TRUE;}return FALSE;}
    case WM_COMMAND:{if(!m)return FALSE;int id=LOWORD(w);auto& list=m->lists[m->tab];int sel=selectedIndex(h);
        if(id==1036||(id==1037&&sel>=0)){AddModel a{scriptsFolder(m->dir,m->section),id==1037?list[size_t(sel)]:GpoScript{}};
            if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(63),h,addProc,reinterpret_cast<LPARAM>(&a))==IDOK){if(id==1037)list[size_t(sel)]=a.script;else list.push_back(a.script);m->dirty[m->tab]=true;fill(h,*m);}return TRUE;}
        if(id==1038&&sel>=0){list.erase(list.begin()+sel);m->dirty[m->tab]=true;fill(h,*m);return TRUE;}
        if((id==1034&&sel>0)||(id==1035&&sel>=0&&size_t(sel)+1<list.size())){int to=id==1034?sel-1:sel+1;std::swap(list[size_t(sel)],list[size_t(to)]);m->dirty[m->tab]=true;fill(h,*m);ListView_SetItemState(GetDlgItem(h,1033),to,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);return TRUE;}
        if(id==1040){Text folder=scriptsFolder(m->dir,m->section);CreateDirectoryW((m->dir+L"\\Scripts").c_str(),nullptr);CreateDirectoryW(folder.c_str(),nullptr);ShellExecuteW(h,L"explore",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);return TRUE;}
        if(id==1041||id==IDOK){try{save(h,*m);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Scripts",MB_ICONERROR);return TRUE;}if(id==IDOK)EndDialog(h,IDOK);else fill(h,*m);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;}
    }
    return FALSE;
}
}
bool showScriptsProperties(HWND owner,const Target& t,bool machine,const Text& section){
    Model m;m.target=t;m.machine=machine;m.section=section;
    checked(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(m.gpo.GetAddressOf())),L"Open policy object");
    Text remote=L"\\\\"+t.machine;checked(t.machine.empty()?m.gpo->OpenLocalMachineGPO(GPO_OPEN_LOAD_REGISTRY):m.gpo->OpenRemoteMachineGPO(remote.data(),GPO_OPEN_LOAD_REGISTRY),L"Open policy object");
    wchar_t path[1024]{};checked(m.gpo->GetFileSysPath(machine?GPO_SECTION_MACHINE:GPO_SECTION_USER,path,1024),L"Read Group Policy path");m.dir=path;
    m.lists[0]=readScripts(m.dir,L"scripts.ini",section);m.lists[1]=readScripts(m.dir,L"psscripts.ini",section);
    return DialogBoxParamW(nullptr,MAKEINTRESOURCEW(62),owner,scriptsProc,reinterpret_cast<LPARAM>(&m))==IDOK;
}
}
