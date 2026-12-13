// Group Policy Editor: the policy setting property dialog (Windows 11 layout: Not Configured /
// Enabled / Disabled, Comment, Supported on, Options built from the ADML presentation, Help,
// Previous/Next Setting), the Show Contents editor of list elements, and the comment store.
// Clean-room from the public gpedit.msc behaviour and the ADMX/ADML schema. Language: C++.
#include "console.hpp"
#include "admx.hpp"
#include "gpo_files.hpp"
#include "gp_dialogs.hpp"
#include <gpedit.h>
#include <wrl/client.h>
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
namespace orosi {
using Microsoft::WRL::ComPtr;
namespace {
struct Key{HKEY h{};~Key(){if(h)RegCloseKey(h);}};
// The local (or remote) GPO opened for one section: registry root and file system path.
struct Gpo{
    ComPtr<IGroupPolicyObject> object;Key root;Text dir;DWORD section;
    Gpo(const Target& t,DWORD sec,bool write):section(sec){
        checked(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(object.GetAddressOf())),L"Open policy object");
        DWORD flags=GPO_OPEN_LOAD_REGISTRY|(write?0:GPO_OPEN_READ_ONLY);Text remote=L"\\\\"+t.machine;
        checked(t.machine.empty()?object->OpenLocalMachineGPO(flags):object->OpenRemoteMachineGPO(remote.data(),flags),L"Open policy registry");
        checked(object->GetRegistryKey(sec,&root.h),L"Open policy hive");
        wchar_t path[1024]{};checked(object->GetFileSysPath(sec,path,1024),L"Read Group Policy path");dir=path;
    }
    void save(){GUID extension=REGISTRY_EXTENSION_GUID;GUID tool={0x85b5033d,0x3987,0x4bcd,{0x88,0xa3,0x7e,0x4b,0x35,0x23,0xc9,0xe0}};
        checked(object->Save(section==GPO_SECTION_MACHINE,TRUE,&extension,&tool),L"Commit policy");}
};
Text text(HWND c){int n=GetWindowTextLengthW(c);Text t(size_t(n)+1,L'\0');t.resize(size_t(GetWindowTextW(c,t.data(),n+1)));return t;}
Text crlf(Text s){Text o;for(size_t i=0;i<s.size();++i){if(s[i]==L'\n'&&(i==0||s[i-1]!=L'\r'))o+=L'\r';o+=s[i];}return o;}
Text lf(Text s){Text o;for(wchar_t c:s)if(c!=L'\r')o+=c;return o;}
// One Options control bound to an element.
struct Bound{const AdmxElement* element;HWND control;HWND extra;Text value;}; // extra: up-down buddy or the Show button's cache
struct Model{
    Target target;std::vector<Row>* rows;size_t index;std::shared_ptr<const AdmxBundle> defs;const AdmxPolicy* policy=nullptr;Row* row=nullptr;
    PolicyValues values;Text comment;bool dirty=false,saved=false;std::vector<Bound> bound;std::vector<HWND> created;HFONT font=nullptr;
    bool navigate=false;int direction=0;
};
void destroyOptions(Model& m){for(HWND c:m.created)DestroyWindow(c);m.created.clear();m.bound.clear();}
// Presentation items for the policy, or one generated item per element when the ADML has none.
std::vector<AdmlPresentationItem> presentation(const Model& m){
    std::vector<AdmlPresentationItem> items;const Text open=L"$(presentation.";Text ref=m.policy->presentation;
    if(ref.size()>open.size()+1&&ref.compare(0,open.size(),open)==0&&ref.back()==L')'){auto it=m.defs->presentations.find(m.policy->ns+L":"+ref.substr(open.size(),ref.size()-open.size()-1));if(it!=m.defs->presentations.end())items=it->second;}
    for(auto& e:m.policy->elements){bool have=false;for(auto& it:items)if(it.refId==e.id)have=true;if(have)continue;
        AdmlPresentationItem it;it.refId=e.id;it.label=e.id;it.kind=e.type==L"text"?L"textBox":e.type==L"decimal"?L"decimalTextBox":e.type==L"longDecimal"?L"longDecimalTextBox":e.type==L"boolean"?L"checkBox":e.type==L"enum"?L"dropdownList":e.type==L"list"?L"listBox":L"multiTextBox";items.push_back(it);}
    return items;
}
const AdmxElement* elementOf(const Model& m,const Text& id){for(auto& e:m.policy->elements)if(e.id==id)return &e;return nullptr;}
INT_PTR CALLBACK contentsProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){auto b=reinterpret_cast<Bound*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,l);SetWindowTextW(h,(L"Show Contents"));SetDlgItemTextW(h,1020,b->element->id.c_str());
        if(!b->element->explicitValue)SetDlgItemTextW(h,1021,L"One entry per line.");SetDlgItemTextW(h,1022,crlf(b->value).c_str());return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDOK){auto b=reinterpret_cast<Bound*>(GetWindowLongPtrW(h,GWLP_USERDATA));b->value=lf(text(GetDlgItem(h,1022)));EndDialog(h,IDOK);return TRUE;}
    if(msg==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;
}
// Build the Options pane: labels and controls stacked inside the frame (1015), in presentation order.
void buildOptions(HWND h,Model& m){
    destroyOptions(m);RECT pane{};GetWindowRect(GetDlgItem(h,1015),&pane);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&pane),2);
    int x=pane.left+6,y=pane.top+6,w=pane.right-pane.left-12,lineH=MulDiv(14,GetDpiForWindow(h),96),ctlH=MulDiv(22,GetDpiForWindow(h),96),gap=MulDiv(4,GetDpiForWindow(h),96);
    bool enabled=IsDlgButtonChecked(h,1011)==BST_CHECKED;int id=2000;
    auto make=[&](const wchar_t* cls,const Text& caption,DWORD style,int height,DWORD ex=0){HWND c=CreateWindowExW(ex,cls,caption.c_str(),WS_CHILD|WS_VISIBLE|style,x,y,w,height,h,reinterpret_cast<HMENU>(IntToPtr(id++)),nullptr,nullptr);
        SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(m.font),TRUE);EnableWindow(c,enabled);m.created.push_back(c);y+=height+gap;return c;};
    for(auto& it:presentation(m)){
        if(it.kind==L"text"){make(L"STATIC",it.label,SS_LEFT|SS_NOPREFIX,lineH);continue;}
        const AdmxElement* e=elementOf(m,it.refId);if(!e)continue;auto stored=m.values.elements.find(e->id);Text value=stored==m.values.elements.end()?it.defaultText:stored->second;
        if(stored==m.values.elements.end()&&e->type==L"enum"&&!it.defaultText.empty()&&it.defaultText.find_first_not_of(L"0123456789")!=Text::npos)value.clear();
        Bound b{e,nullptr,nullptr,value};
        if(e->type==L"boolean"){b.control=make(L"BUTTON",it.label,BS_AUTOCHECKBOX|WS_TABSTOP,lineH);Button_SetCheck(b.control,value==L"1"?BST_CHECKED:BST_UNCHECKED);}
        else if(e->type==L"enum"){make(L"STATIC",it.label,SS_LEFT|SS_NOPREFIX,lineH);b.control=make(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,ctlH*8);y-=ctlH*7;
            for(auto& item:e->items)ComboBox_AddString(b.control,item.displayName.c_str());if(!value.empty())ComboBox_SetCurSel(b.control,_wtoi(value.c_str()));}
        else if(e->type==L"list"){make(L"STATIC",it.label,SS_LEFT|SS_NOPREFIX,lineH);b.control=make(L"BUTTON",L"Show...",BS_PUSHBUTTON|WS_TABSTOP,ctlH);SetWindowPos(b.control,nullptr,0,0,MulDiv(70,GetDpiForWindow(h),96),ctlH,SWP_NOMOVE|SWP_NOZORDER);}
        else if(e->type==L"multiText"){make(L"STATIC",it.label,SS_LEFT|SS_NOPREFIX,lineH);b.control=make(L"EDIT",crlf(value),ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN|WS_VSCROLL|WS_BORDER|WS_TABSTOP,ctlH*3,WS_EX_CLIENTEDGE);}
        else{make(L"STATIC",it.label,SS_LEFT|SS_NOPREFIX,lineH);DWORD style=ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP;if(e->type!=L"text")style|=ES_NUMBER;
            b.control=make(L"EDIT",value,style,ctlH,WS_EX_CLIENTEDGE);if(e->type==L"text"&&e->maxLength)Edit_LimitText(b.control,int(e->maxLength));
            if(e->type!=L"text"){b.extra=CreateWindowExW(0,UPDOWN_CLASSW,L"",WS_CHILD|WS_VISIBLE|UDS_ALIGNRIGHT|UDS_SETBUDDYINT|UDS_ARROWKEYS|UDS_NOTHOUSANDS,0,0,0,0,h,reinterpret_cast<HMENU>(IntToPtr(id++)),nullptr,nullptr);
                SendMessageW(b.extra,UDM_SETBUDDY,reinterpret_cast<WPARAM>(b.control),0);int lo=int(std::min<unsigned long long>(e->minValue,0x7FFFFFFF)),hi=int(std::min<unsigned long long>(e->hasMax?e->maxValue:0x7FFFFFFF,0x7FFFFFFF));
                SendMessageW(b.extra,UDM_SETRANGE32,WPARAM(lo),LPARAM(hi));EnableWindow(b.extra,enabled);m.created.push_back(b.extra);}}
        m.bound.push_back(b);
    }
}
// Collect the Options controls into the model's element values.
void collect(HWND,Model& m){
    for(auto& b:m.bound){const AdmxElement& e=*b.element;Text v;
        if(e.type==L"boolean")v=Button_GetCheck(b.control)==BST_CHECKED?L"1":L"0";
        else if(e.type==L"enum"){int sel=ComboBox_GetCurSel(b.control);v=sel<0?Text{}:std::to_wstring(sel);}
        else if(e.type==L"list")v=b.value;
        else v=lf(text(b.control));
        m.values.elements[e.id]=v;}
}
void load(HWND h,Model& m){
    m.row=&(*m.rows)[m.index];m.policy=findPolicy(*m.defs,*m.row);
    if(!m.policy)throw Failure{L"Unknown Group Policy setting",ERROR_NOT_FOUND,false};
    Gpo gpo(m.target,policySection(*m.row),false);m.values=readPolicyValues(gpo.root.h,*m.policy);
    auto comments=readPolicyComments(gpo.dir);auto c=comments.find(m.policy->identity());m.comment=c==comments.end()?Text{}:c->second;
    Text name=policyDisplayName(*m.policy);SetWindowTextW(h,name.c_str());SetDlgItemTextW(h,1001,name.c_str());
    CheckRadioButton(h,1010,1012,m.values.state==L"Enabled"?1011:m.values.state==L"Disabled"?1012:1010);
    SetDlgItemTextW(h,1013,crlf(m.comment).c_str());SetDlgItemTextW(h,1014,policySupportedOn(*m.defs,*m.policy).c_str());SetDlgItemTextW(h,1016,crlf(m.policy->explainText).c_str());
    EnableWindow(GetDlgItem(h,1002),m.index>0);EnableWindow(GetDlgItem(h,1003),m.index+1<m.rows->size());
    buildOptions(h,m);m.dirty=false;if(GetFocus()==GetDlgItem(h,1017))SetFocus(GetDlgItem(h,IDOK));EnableWindow(GetDlgItem(h,1017),FALSE);
}
void save(HWND h,Model& m){
    collect(h,m);m.values.state=IsDlgButtonChecked(h,1011)==BST_CHECKED?L"Enabled":IsDlgButtonChecked(h,1012)==BST_CHECKED?L"Disabled":Text{};
    Gpo gpo(m.target,policySection(*m.row),true);writePolicyValues(gpo.root.h,*m.policy,m.values);
    Text comment=lf(text(GetDlgItem(h,1013)));auto comments=readPolicyComments(gpo.dir);if(comment.empty())comments.erase(m.policy->identity());else comments[m.policy->identity()]=comment;
    if(comment!=m.comment){writePolicyComments(gpo.dir,comments);m.comment=comment;}
    gpo.save();m.dirty=false;m.saved=true;if(GetFocus()==GetDlgItem(h,1017))SetFocus(GetDlgItem(h,IDOK));EnableWindow(GetDlgItem(h,1017),FALSE);
    // Keep the row's visible state current for the Previous/Next walk and the list behind the dialog.
    if(m.row->cells.size()>=3){m.row->cells[1]=m.values.state.empty()?L"Not configured":m.values.state;m.row->cells[2]=comment.empty()?L"No":L"Yes";}
}
bool confirmLeave(HWND h,Model& m){ // pending edits: Save them? Yes applies, No discards, Cancel stays
    if(!m.dirty)return true;int r=MessageBoxW(h,L"Save the changes to this setting?",L"Group Policy Editor",MB_YESNOCANCEL|MB_ICONQUESTION);
    if(r==IDCANCEL)return false;if(r==IDYES){try{save(h,m);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Group Policy Editor",MB_ICONERROR);return false;}}return true;
}
INT_PTR CALLBACK policyProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    auto m=reinterpret_cast<Model*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    switch(msg){
    case WM_INITDIALOG:{m=reinterpret_cast<Model*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,l);m->font=reinterpret_cast<HFONT>(SendMessageW(h,WM_GETFONT,0,0));
        HICON icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));if(icon){SendDlgItemMessageW(h,1000,STM_SETICON,reinterpret_cast<WPARAM>(icon),0);SendMessageW(h,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon));}
        try{load(h,*m);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Group Policy Editor",MB_ICONERROR);EndDialog(h,IDCANCEL);}return TRUE;}
    case WM_COMMAND:{int id=LOWORD(w),code=HIWORD(w);if(!m)return FALSE;
        if(id>=2000&&(code==EN_CHANGE||code==CBN_SELCHANGE||code==BN_CLICKED)){
            for(auto& b:m->bound)if(b.control==reinterpret_cast<HWND>(l)&&b.element->type==L"list"&&code==BN_CLICKED){if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(61),h,contentsProc,reinterpret_cast<LPARAM>(&b))!=IDOK)return TRUE;}
            m->dirty=true;EnableWindow(GetDlgItem(h,1017),TRUE);return TRUE;}
        if(id>=1010&&id<=1012&&code==BN_CLICKED){collect(h,*m);m->dirty=true;EnableWindow(GetDlgItem(h,1017),TRUE);bool en=id==1011;for(HWND c:m->created)EnableWindow(c,en);return TRUE;}
        if(id==1013&&code==EN_CHANGE){m->dirty=true;EnableWindow(GetDlgItem(h,1017),TRUE);return TRUE;}
        if(id==1017||id==IDOK){try{save(h,*m);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Group Policy Editor",MB_ICONERROR);return TRUE;}if(id==IDOK)EndDialog(h,IDOK);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,m->saved?IDOK:IDCANCEL);return TRUE;}
        if(id==1002||id==1003){if(!confirmLeave(h,*m))return TRUE;size_t next=id==1002?m->index-1:m->index+1;if(next>=m->rows->size())return TRUE;
            m->index=next;try{load(h,*m);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Group Policy Editor",MB_ICONERROR);}return TRUE;}
        return FALSE;}
    case WM_SIZE:{if(!m)return FALSE;int W=LOWORD(l),H=HIWORD(l);int d=GetDpiForWindow(h);auto px=[&](int n){return MulDiv(n,d,96);};
        // Help pane and buttons follow the window; Options keeps its width (Windows keeps the two panes side by side).
        HWND help=GetDlgItem(h,1016),opt=GetDlgItem(h,1015);RECT ro{};GetWindowRect(opt,&ro);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&ro),2);
        int top=int(ro.top),bottom=H-px(40);MoveWindow(opt,int(ro.left),top,int(ro.right-ro.left),std::max(10,bottom-top),TRUE);
        int hx=int(ro.right)+px(10);MoveWindow(help,hx,top,std::max(10,W-hx-px(10)),std::max(10,bottom-top),TRUE);
        int by=H-px(32),bw=px(72);for(int i=0;i<3;++i)MoveWindow(GetDlgItem(h,i==0?IDOK:i==1?IDCANCEL:1017),W-px(10)-(3-i)*(bw+px(6))+px(6),by,bw,px(23),TRUE);
        MoveWindow(GetDlgItem(h,1003),W-px(12)-px(100),px(10),px(100),px(24),TRUE);MoveWindow(GetDlgItem(h,1002),W-px(12)-px(100)-px(6)-px(106),px(10),px(106),px(24),TRUE);
        for(int id:{1013,1014}){RECT r{};GetWindowRect(GetDlgItem(h,id),&r);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&r),2);MoveWindow(GetDlgItem(h,id),int(r.left),int(r.top),std::max(10,W-int(r.left)-px(10)),int(r.bottom-r.top),TRUE);}
        InvalidateRect(h,nullptr,TRUE);return TRUE;}
    case WM_GETMINMAXINFO:{auto mm=reinterpret_cast<MINMAXINFO*>(l);int d=GetDpiForWindow(h);mm->ptMinTrackSize={MulDiv(560,d,96),MulDiv(480,d,96)};return TRUE;}
    case WM_DESTROY:if(m)destroyOptions(*m);return FALSE;
    }
    return FALSE;
}
}
// Opens the property dialog on rows[index] (an ADMX policy row); Previous/Next walk the given rows.
// Returns true when any setting was saved (the caller refreshes its list).
bool showPolicyProperties(HWND owner,const Target& t,std::vector<Row>& rows,size_t index){
    Model m;m.target=t;m.rows=&rows;m.index=index;m.defs=policyDefinitions();
    DialogBoxParamW(nullptr,MAKEINTRESOURCEW(60),owner,policyProc,reinterpret_cast<LPARAM>(&m));return m.saved;
}
// Description shown in the Extended view for a policy row (Windows: title, requirements, description).
Text policyDescription(const Row& r){
    auto defs=policyDefinitions();const AdmxPolicy* p=findPolicy(*defs,r);if(!p)return r.name;
    Text t=policyDisplayName(*p)+L"\r\n\r\n";Text req=policySupportedOn(*defs,*p);if(!req.empty())t+=L"Requirements:\r\n"+req+L"\r\n\r\n";
    return t+L"Description:\r\n"+crlf(p->explainText);
}
}
