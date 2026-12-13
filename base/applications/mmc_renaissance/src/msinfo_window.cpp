// Orosi: the System Information window (msinfo32.exe) with the Windows 11 layout and commands:
// category tree, report list, Find bar, File Open/Close/Save/Export/Print, Edit Copy/Select All/Hide Find,
// View Refresh/Remote Computer and Help About. Language: C++20.
#include "msinfo.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
namespace orosi::msinfo {
namespace {
enum Id{TreeId=100,ListId,FindLabel,FindEdit,FindButton,CloseFind,SelectedOnly,NamesOnly,
    CmdOpen=300,CmdClose,CmdSave,CmdExport,CmdPrint,CmdExit,CmdCopy,CmdSelectAll,CmdHideFind,CmdRefresh,CmdRemote,CmdAbout};
constexpr UINT Collected=WM_APP+7;
// A dialog template built in memory (DLGTEMPLATE + items), for the Remote Computer dialog.
struct DialogBuilder{
    std::vector<WORD> w;
    void align(){if(w.size()%2)w.push_back(0);}
    void text(const wchar_t* s){for(;*s;++s)w.push_back(WORD(*s));w.push_back(0);}
    void header(DWORD style,short cx,short cy,const wchar_t* title,WORD items){
        DLGTEMPLATE t{style|DS_SETFONT,0,items,0,0,cx,cy};auto p=reinterpret_cast<WORD*>(&t);w.assign(p,p+sizeof(t)/2);
        w.push_back(0);w.push_back(0);text(title);w.push_back(9);text(L"Segoe UI");}
    void item(DWORD style,short x,short y,short cx,short cy,WORD id,WORD atom,const wchar_t* title){
        align();DLGITEMTEMPLATE t{style|WS_CHILD|WS_VISIBLE,0,x,y,cx,cy,id};auto p=reinterpret_cast<WORD*>(&t);w.insert(w.end(),p,p+sizeof(t)/2);
        w.push_back(0xFFFF);w.push_back(atom);text(title);w.push_back(0);}
};
struct RemoteState{Text name;bool remote=false;};
INT_PTR CALLBACK remoteProc(HWND h,UINT m,WPARAM wp,LPARAM lp){
    auto st=reinterpret_cast<RemoteState*>(GetWindowLongPtrW(h,DWLP_USER));
    auto sync=[&]{bool r=IsDlgButtonChecked(h,11)==BST_CHECKED;EnableWindow(GetDlgItem(h,12),r);EnableWindow(GetDlgItem(h,13),r);};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,lp);st=reinterpret_cast<RemoteState*>(lp);CheckRadioButton(h,10,11,st->remote?11:10);
        SetDlgItemTextW(h,13,st->name.c_str());SendDlgItemMessageW(h,13,EM_SETLIMITTEXT,253,0);sync();return TRUE;}
    if(m==WM_COMMAND){int id=LOWORD(wp);if(id==10||id==11){sync();if(id==11)SetFocus(GetDlgItem(h,13));return TRUE;}
        if(id==IDOK){bool r=IsDlgButtonChecked(h,11)==BST_CHECKED;wchar_t b[256]{};GetDlgItemTextW(h,13,b,256);
            if(r&&!validMachine(b)){MessageBoxW(h,L"Enter the name of a computer on the network.",L"Remote Computer",MB_ICONWARNING);return TRUE;}
            st->remote=r;st->name=r?b:L"";EndDialog(h,IDOK);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    return FALSE;}
bool askRemote(HWND owner,Target& t){
    DialogBuilder d;d.header(WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER,220,66,L"Remote Computer",7);
    d.item(BS_GROUPBOX,5,4,160,58,0xFFFF,0x0080,L"System Information Source");
    d.item(BS_AUTORADIOBUTTON|WS_GROUP|WS_TABSTOP,12,16,140,10,10,0x0080,L"&Local Computer");
    d.item(BS_AUTORADIOBUTTON,12,29,140,10,11,0x0080,L"&Remote Computer on the Network:");
    d.item(SS_LEFT,24,43,60,8,12,0x0082,L"&Network Machine Name:");
    d.item(ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP,86,41,74,12,13,0x0081,L"");
    d.item(BS_DEFPUSHBUTTON|WS_TABSTOP|WS_GROUP,170,8,45,14,IDOK,0x0080,L"OK");
    d.item(BS_PUSHBUTTON|WS_TABSTOP,170,25,45,14,IDCANCEL,0x0080,L"Cancel");
    RemoteState st{t.machine,!t.machine.empty()};
    if(DialogBoxIndirectParamW(GetModuleHandleW(nullptr),reinterpret_cast<DLGTEMPLATE*>(d.w.data()),owner,remoteProc,reinterpret_cast<LPARAM>(&st))!=IDOK)return false;
    if(st.name==t.machine)return false;t.machine=st.name;return true;}
struct Job{std::mutex lock;Snapshot tree;Target target;size_t node=0;bool busy=false;};
class Window{
public:
    explicit Window(Target t):target(std::move(t)){}
    HWND h{};
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);self->h=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->dispatch(msg,w,l);}
        catch(const Failure& f){if(f.code!=ERROR_CANCELLED)MessageBoxW(hwnd,describe(f).c_str(),L"System Information",MB_ICONERROR);}
        catch(...){MessageBoxW(hwnd,L"The operation could not complete.",L"System Information",MB_ICONERROR);}
        return msg==WM_CREATE?-1:0;}
    void openFile(const Text& path){Snapshot s=readNfo(fileText(path));showSnapshot(std::move(s),path);}
private:
    Target target;Snapshot tree;Text file;std::vector<HTREEITEM> items;size_t current=0;std::shared_ptr<std::atomic<unsigned>> serial=std::make_shared<std::atomic<unsigned>>(0);
    HWND treeView{},list{},label{},edit{},find{},close{},selectedOnly{},namesOnly{};HFONT font{};UINT dpi=96;bool findVisible=true,loading=false;
    size_t findNode=0,findRow=0;bool findStarted=false;
    HWND child(int id,const wchar_t* cls,const wchar_t* title,DWORD style,DWORD ex=0){
        HWND c=CreateWindowExW(ex,cls,title,WS_CHILD|WS_VISIBLE|style,0,0,1,1,h,reinterpret_cast<HMENU>(INT_PTR(id)),nullptr,nullptr);wincheck(c!=nullptr,L"Create System Information control");return c;}
    int px(int n)const{return MulDiv(n,int(dpi),96);}
    void fonts(){NONCLIENTMETRICSW m{sizeof(m)};
        // exported by user32 but not declared by every SDK this builds with
        using Spifd=BOOL(WINAPI*)(UINT,UINT,PVOID,UINT,UINT);
        auto spifd=reinterpret_cast<Spifd>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"SystemParametersInfoForDpi")));
        if(!spifd||!spifd(SPI_GETNONCLIENTMETRICS,sizeof(m),&m,0,dpi))SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(m),&m,0);
        HFONT f=CreateFontIndirectW(&m.lfMessageFont);if(!f)return;for(HWND c:{treeView,list,label,edit,find,close,selectedOnly,namesOnly})SendMessageW(c,WM_SETFONT,WPARAM(f),TRUE);
        if(font)DeleteObject(font);font=f;}
    HMENU menus(){
        HMENU bar=CreateMenu(),fileMenu=CreatePopupMenu(),editMenu=CreatePopupMenu(),viewMenu=CreatePopupMenu(),help=CreatePopupMenu();
        AppendMenuW(fileMenu,MF_STRING,CmdOpen,L"&Open...\tCtrl+O");AppendMenuW(fileMenu,MF_STRING,CmdClose,L"&Close");AppendMenuW(fileMenu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(fileMenu,MF_STRING,CmdSave,L"&Save...\tCtrl+S");AppendMenuW(fileMenu,MF_STRING,CmdExport,L"&Export...");AppendMenuW(fileMenu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(fileMenu,MF_STRING,CmdPrint,L"&Print...\tCtrl+P");AppendMenuW(fileMenu,MF_SEPARATOR,0,nullptr);AppendMenuW(fileMenu,MF_STRING,CmdExit,L"E&xit");
        AppendMenuW(editMenu,MF_STRING,CmdCopy,L"&Copy\tCtrl+C");AppendMenuW(editMenu,MF_STRING,CmdSelectAll,L"Select &All\tCtrl+A");AppendMenuW(editMenu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(editMenu,MF_STRING,CmdHideFind,L"Hide &Find\tCtrl+F");
        AppendMenuW(viewMenu,MF_STRING,CmdRefresh,L"&Refresh");AppendMenuW(viewMenu,MF_SEPARATOR,0,nullptr);AppendMenuW(viewMenu,MF_STRING,CmdRemote,L"Remote &Computer...\tCtrl+R");
        AppendMenuW(help,MF_STRING,CmdAbout,L"&About System Information");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(fileMenu),L"&File");AppendMenuW(bar,MF_POPUP,UINT_PTR(editMenu),L"&Edit");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(viewMenu),L"&View");AppendMenuW(bar,MF_POPUP,UINT_PTR(help),L"&Help");return bar;}
    void init(){
        dpi=GetDpiForWindow(h);SetMenu(h,menus());
        treeView=child(TreeId,WC_TREEVIEWW,L"",TVS_HASLINES|TVS_HASBUTTONS|TVS_SHOWSELALWAYS|WS_TABSTOP|WS_BORDER);
        list=child(ListId,WC_LISTVIEWW,L"",LVS_REPORT|LVS_SHOWSELALWAYS|LVS_OWNERDATA|WS_TABSTOP|WS_BORDER);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        label=child(FindLabel,L"STATIC",L"Fi&nd what:",SS_LEFT);edit=child(FindEdit,L"EDIT",L"",ES_AUTOHSCROLL|WS_TABSTOP,WS_EX_CLIENTEDGE);SendMessageW(edit,EM_SETLIMITTEXT,256,0);
        find=child(FindButton,L"BUTTON",L"&Find",BS_PUSHBUTTON|WS_TABSTOP);close=child(CloseFind,L"BUTTON",L"C&lose Find",BS_PUSHBUTTON|WS_TABSTOP);
        selectedOnly=child(SelectedOnly,L"BUTTON",L"&Search selected category only",BS_AUTOCHECKBOX|WS_TABSTOP);
        namesOnly=child(NamesOnly,L"BUTTON",L"Search category names o&nly",BS_AUTOCHECKBOX|WS_TABSTOP);
        EnableWindow(find,FALSE);for(HWND c:{treeView,list})SetWindowTheme(c,L"Explorer",nullptr);
        fonts();tree=liveTree();if(!target.machine.empty())tree.machine=target.machine;buildTree();}
    void title(){Text t=L"System Information";if(!file.empty())t+=L" - "+file.substr(file.find_last_of(L"\\/")+1);else if(!target.machine.empty())t+=L" - "+target.machine;SetWindowTextW(h,t.c_str());}
    void buildTree(){
        TreeView_DeleteAllItems(treeView);items.assign(tree.nodes.size(),nullptr);
        for(size_t i=0;i<tree.nodes.size();++i){TVINSERTSTRUCTW n{};n.hParent=tree.nodes[i].parent<0?TVI_ROOT:items[size_t(tree.nodes[i].parent)];n.hInsertAfter=TVI_LAST;
            n.item.mask=TVIF_TEXT|TVIF_PARAM;n.item.pszText=const_cast<wchar_t*>(tree.nodes[i].title.c_str());n.item.lParam=LPARAM(i);items[i]=TreeView_InsertItem(treeView,&n);}
        for(size_t i=0;i<tree.nodes.size();++i)if(tree.nodes[i].parent<0)TreeView_Expand(treeView,items[i],TVE_EXPAND);
        title();findStarted=false;if(!items.empty()){current=size_t(-1);TreeView_SelectItem(treeView,items[0]);}}
    void showSnapshot(Snapshot s,const Text& path){++*serial;tree=std::move(s);file=path;loading=false;buildTree();}
    void columns(){
        while(Header_GetItemCount(ListView_GetHeader(list))>0)ListView_DeleteColumn(list,0);
        auto& n=tree.nodes[current];RECT r{};GetClientRect(list,&r);int width=std::max(int(r.right)-GetSystemMetrics(SM_CXVSCROLL),px(200));
        auto cols=n.container?std::vector<Text>{L"Item",L"Value"}:n.table.columns;
        for(size_t i=0;i<cols.size();++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=cols[i].data();
            c.cx=cols.size()==2&&cols[0]==L"Item"?(i==0?width*35/100:width*65/100):std::max(px(100),width/int(std::min<size_t>(cols.size(),4)));ListView_InsertColumn(list,int(i),&c);}}
    void showCurrent(){
        if(current>=tree.nodes.size())return;auto& n=tree.nodes[current];
        if(!n.loaded){loading=true;ListView_SetItemCountEx(list,0,0);columns();collectAsync(current);return;}
        loading=false;columns();ListView_SetItemCountEx(list,n.container?0:int(n.table.rows.size()),0);InvalidateRect(list,nullptr,TRUE);
        SetCursor(LoadCursorW(nullptr,IDC_ARROW));}
    void collectAsync(size_t node){
        unsigned mine=++*serial;auto counter=serial;HWND hwnd=h;Target t=target;
        std::thread([counter,mine,hwnd,t,node]{HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            auto table=std::make_unique<Node>();
            try{table->table=collect(node,t,[&]{return counter->load()!=mine;});}
            catch(const Failure& f){if(f.code==ERROR_CANCELLED){if(SUCCEEDED(init))CoUninitialize();return;}
                table->table.columns=split(pages()[node].columns);table->table.rows.assign(1,std::vector<Text>(table->table.columns.size()));table->table.rows[0][0]=L"Cannot collect information: "+describe(f);}
            catch(...){table->table.columns=split(pages()[node].columns);}
            if(SUCCEEDED(init))CoUninitialize();
            if(counter->load()==mine&&PostMessageW(hwnd,Collected,WPARAM(node),reinterpret_cast<LPARAM>(table.get())))table.release();}).detach();}
    void ensure(size_t node){ // synchronous collection (Find, Save, Export, Print)
        if(node>=tree.nodes.size()||tree.nodes[node].loaded||!file.empty())return;HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        fill(tree,node,target,[]{return false;});SetCursor(old);}
    void subtree(size_t root,std::vector<size_t>& out){out.push_back(root);for(size_t i=root+1;i<tree.nodes.size();++i)if(tree.nodes[i].parent==int(root))subtree(i,out);}
    void layout(){
        if(!list)return;RECT r{};GetClientRect(h,&r);int w=r.right,ht=r.bottom,bar=findVisible?px(70):0,m=px(3);
        int body=std::max(1,ht-bar-m),split=std::max(px(120),w*30/100);
        MoveWindow(treeView,m,m,split-m,body-m,TRUE);MoveWindow(list,split+m,m,std::max(1,w-split-2*m),body-m,TRUE);
        for(HWND c:{label,edit,find,close,selectedOnly,namesOnly})ShowWindow(c,findVisible?SW_SHOWNA:SW_HIDE);
        if(findVisible){int y=ht-bar+px(6),bw=px(122);
            MoveWindow(label,px(5),y+px(4),px(90),px(20),TRUE);MoveWindow(edit,px(100),y,std::max(px(60),w-px(100)-2*bw-px(18)),px(26),TRUE);
            MoveWindow(find,w-2*bw-px(12),y,bw,px(24),TRUE);MoveWindow(close,w-bw-px(6),y,bw,px(24),TRUE);
            MoveWindow(selectedOnly,px(5),y+px(34),px(300),px(22),TRUE);MoveWindow(namesOnly,px(322),y+px(34),px(320),px(22),TRUE);}
        // the Item/Value pages keep their 35/65 split as the window resizes
        RECT lr{};GetClientRect(list,&lr);int width=std::max(int(lr.right)-GetSystemMetrics(SM_CXVSCROLL),px(200));
        if(Header_GetItemCount(ListView_GetHeader(list))==2){ListView_SetColumnWidth(list,0,width*35/100);ListView_SetColumnWidth(list,1,width*65/100);}}
    void setFind(bool visible){findVisible=visible;layout();if(visible)SetFocus(edit);}
    bool matches(const Text& text,const Text& q){return !text.empty()&&FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,text.c_str(),int(text.size()),q.c_str(),int(q.size()),nullptr,nullptr,nullptr,0)>=0;}
    void doFind(){
        wchar_t b[260]{};GetWindowTextW(edit,b,260);Text q=b;if(q.empty())return;
        bool namesOnlyOn=IsDlgButtonChecked(h,NamesOnly)==BST_CHECKED,selected=IsDlgButtonChecked(h,SelectedOnly)==BST_CHECKED;
        std::vector<size_t> scope;if(selected)subtree(current,scope);else for(size_t i=0;i<tree.nodes.size();++i)scope.push_back(i);
        if(!findStarted){findNode=0;findRow=0;for(size_t i=0;i<scope.size();++i)if(scope[i]==current)findNode=i;findStarted=true;}
        HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        for(;findNode<scope.size();++findNode,findRow=0){size_t n=scope[findNode];
            if(namesOnlyOn){if(findRow==0&&matches(tree.nodes[n].title,q)){findRow=1;select(n,-1);SetCursor(old);return;}continue;}
            if(findRow==0&&matches(tree.nodes[n].title,q)){findRow=1;select(n,-1);SetCursor(old);return;}
            ensure(n);auto& rows=tree.nodes[n].table.rows;
            for(size_t r=findRow?findRow-1:0;r<rows.size();++r)for(auto& c:rows[r])if(matches(c,q)){findRow=r+2;select(n,int(r));SetCursor(old);return;}}
        SetCursor(old);findStarted=false;SetWindowTextW(find,L"&Find");
        MessageBoxW(h,(L"System Information has finished searching the information"+(selected?Text(L" in the selected category"):Text{})+L".").c_str(),L"System Information",MB_ICONINFORMATION);}
    void select(size_t node,int row){
        SetWindowTextW(find,L"&Find Next");
        if(node!=current)TreeView_SelectItem(treeView,items[node]);else showCurrent();
        ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        if(row>=0){ListView_SetItemState(list,row,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);ListView_EnsureVisible(list,row,FALSE);}}
    Text pickFile(bool save,const wchar_t* filter,const wchar_t* ext,const wchar_t* caption){
        wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFilter=filter;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrDefExt=ext;of.lpstrTitle=caption;
        of.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
        return (save?GetSaveFileNameW(&of):GetOpenFileNameW(&of))?Text(path):Text{};}
    void copy(){
        Text out;auto& n=tree.nodes[current];if(n.container||!n.loaded)return;
        for(int i=-1;(i=ListView_GetNextItem(list,i,LVNI_SELECTED))>=0;){auto& r=n.table.rows[size_t(i)];for(size_t c=0;c<r.size();++c){if(c)out+=L'\t';out+=r[c];}out+=L"\r\n";}
        if(out.empty())return;HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,(out.size()+1)*sizeof(wchar_t));if(!mem)return;
        memcpy(GlobalLock(mem),out.c_str(),(out.size()+1)*sizeof(wchar_t));GlobalUnlock(mem);
        if(OpenClipboard(h)){EmptyClipboard();if(!SetClipboardData(CF_UNICODETEXT,mem))GlobalFree(mem);CloseClipboard();}else GlobalFree(mem);}
    void print(){
        PRINTDLGW pd{sizeof(pd)};pd.hwndOwner=h;pd.Flags=PD_RETURNDC|PD_NOPAGENUMS|PD_SELECTION;
        if(!PrintDlgW(&pd))return;bool selection=(pd.Flags&PD_SELECTION)!=0;size_t root=selection?current:0;
        std::vector<size_t> nodes;subtree(root,nodes);for(auto n:nodes)ensure(n);
        Text text=reportText(tree,root);HDC dc=pd.hDC;DOCINFOW di{sizeof(di)};di.lpszDocName=L"System Information";
        int pageH=GetDeviceCaps(dc,VERTRES),margin=GetDeviceCaps(dc,LOGPIXELSY)/2;
        LOGFONTW lf{};lf.lfHeight=-MulDiv(9,GetDeviceCaps(dc,LOGPIXELSY),72);wcscpy_s(lf.lfFaceName,L"Segoe UI");HFONT f=CreateFontIndirectW(&lf),old=HFONT(SelectObject(dc,f));
        TEXTMETRICW tm{};GetTextMetricsW(dc,&tm);int line=tm.tmHeight+tm.tmExternalLeading,y=margin;
        if(StartDocW(dc,&di)>0){StartPage(dc);size_t at=text[0]==0xFEFF?1:0;
            while(at<text.size()){auto e=text.find(L"\r\n",at);Text l=text.substr(at,e==Text::npos?Text::npos:e-at);at=e==Text::npos?text.size():e+2;
                for(auto& c:l)if(c==L'\t')c=L' ';if(y+line>pageH-margin){EndPage(dc);StartPage(dc);y=margin;}
                TextOutW(dc,margin,y,l.c_str(),int(l.size()));y+=line;}
            EndPage(dc);EndDoc(dc);}
        SelectObject(dc,old);DeleteObject(f);DeleteDC(dc);if(pd.hDevMode)GlobalFree(pd.hDevMode);if(pd.hDevNames)GlobalFree(pd.hDevNames);}
    void command(int id){
        switch(id){
        case CmdExit:DestroyWindow(h);return;
        case CmdOpen:{Text p=pickFile(false,L"System Information Files (.nfo)\0*.nfo\0",L"nfo",nullptr);if(!p.empty())openFile(p);return;}
        case CmdClose:if(!file.empty()){file.clear();tree=liveTree();if(!target.machine.empty())tree.machine=target.machine;buildTree();}return;
        case CmdSave:{Text p=pickFile(true,L"System Information File (*.nfo)\0*.nfo\0",L"nfo",L"Save As");if(p.empty())return;
            for(size_t i=0;i<tree.nodes.size();++i)ensure(i);auto x=nfoXml(tree);saveBytes(p,x.data(),x.size()*sizeof(wchar_t));return;}
        case CmdExport:{Text p=pickFile(true,L"Text File\0*.txt\0",L"txt",L"Export As");if(p.empty())return;
            std::vector<size_t> nodes;subtree(current,nodes);for(auto n:nodes)ensure(n);auto t=reportText(tree,current);saveBytes(p,t.data(),t.size()*sizeof(wchar_t));return;}
        case CmdPrint:print();return;
        case CmdCopy:if(GetFocus()==edit)SendMessageW(edit,WM_COPY,0,0);else copy();return;
        case CmdSelectAll:if(GetFocus()==edit)SendMessageW(edit,EM_SETSEL,0,-1);else ListView_SetItemState(list,-1,LVIS_SELECTED,LVIS_SELECTED);return;
        case CmdHideFind:setFind(!findVisible);return;
        case CmdRefresh:if(file.empty()){for(auto& n:tree.nodes)if(!n.container){n.loaded=false;n.table={};}findStarted=false;showCurrent();}return;
        case CmdRemote:if(askRemote(h,target)){file.clear();tree=liveTree();tree.machine=target.machine.empty()?tree.machine:target.machine;buildTree();}return;
        case CmdAbout:ShellAboutW(h,L"System Information",nullptr,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)));return;
        case FindButton:doFind();return;
        case CloseFind:setFind(false);return;
        case SelectedOnly:case NamesOnly:findStarted=false;SetWindowTextW(find,L"&Find");return;}}
    LRESULT dispatch(UINT m,WPARAM w,LPARAM l){
        switch(m){
        case WM_CREATE:init();return 0;
        case WM_SIZE:layout();return 0;
        case WM_DPICHANGED:{dpi=HIWORD(w);auto r=reinterpret_cast<RECT*>(l);fonts();SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);layout();return 0;}
        case WM_INITMENUPOPUP:{auto menu=HMENU(w);
            EnableMenuItem(menu,CmdClose,MF_BYCOMMAND|(file.empty()?MF_GRAYED:MF_ENABLED));
            EnableMenuItem(menu,CmdRefresh,MF_BYCOMMAND|(file.empty()?MF_ENABLED:MF_GRAYED));
            CheckMenuItem(menu,CmdHideFind,MF_BYCOMMAND|(findVisible?MF_CHECKED:MF_UNCHECKED));
            EnableMenuItem(menu,CmdCopy,MF_BYCOMMAND|(ListView_GetSelectedCount(list)||GetFocus()==edit?MF_ENABLED:MF_GRAYED));return 0;}
        case WM_COMMAND:
            if(LOWORD(w)==FindEdit&&HIWORD(w)==EN_CHANGE){wchar_t b[2]{};GetWindowTextW(edit,b,2);EnableWindow(find,b[0]!=0);findStarted=false;SetWindowTextW(find,L"&Find");return 0;}
            command(LOWORD(w));return 0;
        case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
            if(n->idFrom==TreeId&&n->code==TVN_SELCHANGEDW){size_t i=size_t(reinterpret_cast<NMTREEVIEWW*>(l)->itemNew.lParam);if(i<tree.nodes.size()&&i!=current){current=i;showCurrent();}return 0;}
            if(n->idFrom==ListId&&n->code==LVN_GETDISPINFOW){auto& item=reinterpret_cast<NMLVDISPINFOW*>(l)->item;
                if(!(item.mask&LVIF_TEXT)||current>=tree.nodes.size())return 0;auto& rows=tree.nodes[current].table.rows;
                if(item.iItem>=0&&size_t(item.iItem)<rows.size()&&size_t(item.iSubItem)<rows[size_t(item.iItem)].size())lstrcpynW(item.pszText,rows[size_t(item.iItem)][size_t(item.iSubItem)].c_str(),item.cchTextMax);
                else if(item.cchTextMax)item.pszText[0]=0;return 0;}
            return 0;}
        case Collected:{std::unique_ptr<Node> node(reinterpret_cast<Node*>(l));size_t i=size_t(w);
            if(file.empty()&&i<tree.nodes.size()&&!tree.nodes[i].loaded){tree.nodes[i].table=std::move(node->table);tree.nodes[i].loaded=true;}
            if(i==current)showCurrent();return 0;}
        case WM_SETCURSOR:if(loading&&LOWORD(l)==HTCLIENT){SetCursor(LoadCursorW(nullptr,IDC_APPSTARTING));return TRUE;}break;
        case WM_DESTROY:++*serial;if(font)DeleteObject(font);PostQuitMessage(0);return 0;}
        return DefWindowProcW(h,m,w,l);}
};
}
int showInformation(Target target,const Text& document){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_TREEVIEW_CLASSES|ICC_LISTVIEW_CLASSES|ICC_STANDARD_CLASSES};InitCommonControlsEx(&cc);
    Window app(std::move(target));WNDCLASSW wc{};wc.lpfnWndProc=Window::proc;wc.hInstance=GetModuleHandleW(nullptr);wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=HBRUSH(COLOR_BTNFACE+1);wc.lpszClassName=L"Orosi.SystemInformation";
    wincheck(RegisterClassW(&wc)!=0,L"Register System Information window");
    HWND h=CreateWindowW(wc.lpszClassName,L"System Information",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,910,610,nullptr,nullptr,wc.hInstance,&app);
    wincheck(h!=nullptr,L"Create System Information window");
    if(!document.empty()){try{app.openFile(document);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"System Information",MB_ICONERROR);}}
    ShowWindow(h,SW_SHOWNORMAL);SetFocus(GetDlgItem(h,TreeId)); // the category tree has the keyboard at start, as on Windows 11
    ACCEL keys[]={{FVIRTKEY|FCONTROL,'O',CmdOpen},{FVIRTKEY|FCONTROL,'S',CmdSave},{FVIRTKEY|FCONTROL,'P',CmdPrint},{FVIRTKEY|FCONTROL,'C',CmdCopy},
        {FVIRTKEY|FCONTROL,'A',CmdSelectAll},{FVIRTKEY|FCONTROL,'F',CmdHideFind},{FVIRTKEY|FCONTROL,'R',CmdRemote},{FVIRTKEY,VK_F5,CmdRefresh}};
    HACCEL accel=CreateAcceleratorTableW(keys,int(std::size(keys)));
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){
        if(accel&&TranslateAcceleratorW(h,accel,&msg))continue;
        if(msg.message==WM_KEYDOWN&&msg.wParam==VK_RETURN&&GetFocus()==GetDlgItem(h,FindEdit)){SendMessageW(h,WM_COMMAND,FindButton,0);continue;}
        if(!IsDialogMessageW(h,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
    if(accel)DestroyAcceleratorTable(accel);return int(msg.wParam);}
}
