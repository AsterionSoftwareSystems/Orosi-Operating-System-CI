// Orosi: the Shared Folders window (fsmgmt.msc) with the Windows 11 layout: menu bar, toolbar, the tree
// Shared Folders (Local) > Shares / Sessions / Open Files, the list of the selected node with its
// columns, the context menus and the status bar. Language: C++20.
#include "fsmgmt.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <algorithm>
#include <map>
namespace orosi::fsmgmt {
namespace {
enum Id{TreeId=100,ListId,ToolId,StatusId,
    CmdExit=450,CmdOptions,CmdNewShare,CmdRefresh,CmdExport,CmdHelp,CmdHelpTopics,CmdAbout,CmdOpen,CmdStop,CmdProperties,
    CmdCloseSession,CmdCloseAllSessions,CmdCloseFile,CmdCloseAllFiles,CmdConnect,CmdColumns,CmdLarge,CmdSmall,CmdList,CmdDetail,CmdCustomize,
    CmdBack,CmdForward,CmdUp,CmdTree};
enum Node{Root,Shares,Sessions,Files};
struct Column{const wchar_t* name;int width;bool right;};
const std::vector<Column> columnsOf[4]={
    {{L"Name",200,false}},
    {{L"Share Name",120,false},{L"Folder Path",160,false},{L"Type",90,false},{L"# Client Connections",130,true},{L"Description",180,false}},
    {{L"User",120,false},{L"Computer",120,false},{L"Type",90,false},{L"# Open Files",90,true},{L"Connected Time",110,false},{L"Idle Time",90,false},{L"Guest",60,false}},
    {{L"Open File",260,false},{L"Accessed By",120,false},{L"Type",90,false},{L"# Locks",70,true},{L"Open Mode",100,false}}};
const wchar_t* nodeNames[]={nullptr,L"Shares",L"Sessions",L"Open Files"};
const wchar_t* settingsKey=L"Software\\Orosi\\SharedFolders";
struct Row{std::vector<Text> cells;Text key,user;DWORD id=0;bool special=false;int image=0;};
class Window{
public:
    explicit Window(Target t):target(std::move(t)){}
    HWND h{};
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);self->h=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->dispatch(msg,w,l);}
        catch(const Failure& f){MessageBoxW(hwnd,orosi::describe(f).c_str(),L"Shared Folders",MB_ICONERROR);}
        catch(...){MessageBoxW(hwnd,L"The operation could not complete.",L"Shared Folders",MB_ICONERROR);}
        return msg==WM_CREATE?-1:0;}
    static INT_PTR CALLBACK computerProc(HWND d,UINT m,WPARAM w,LPARAM l);
    static INT_PTR CALLBACK columnsProc(HWND d,UINT m,WPARAM w,LPARAM l);
    static INT_PTR CALLBACK customizeProc(HWND d,UINT m,WPARAM w,LPARAM l);
    static INT_PTR CALLBACK optionsProc(HWND d,UINT m,WPARAM w,LPARAM l);
private:
    Target target;HWND tree{},list{},tool{},status{},description{};HTREEITEM nodes[4]{};HIMAGELIST smallImages{},largeImages{};HFONT font{};
    Node node=Root;std::vector<Row> rows;std::vector<int> visible[4];DWORD viewMode=LV_VIEW_DETAILS;
    bool showTree=true,showToolbar=true,showStatus=true,showMenus=true,showDescription=true;int split=170;bool dragging=false;
    std::vector<Node> history;size_t at=0;bool navigating=false;
    int dpi=96;int px(int v)const{return MulDiv(v,dpi,96);}
    // ---- settings (per user): visible columns per node, view mode, bars ----
    void load(){HKEY k{};for(int n=0;n<4;++n){visible[n].clear();for(int i=0;i<int(columnsOf[n].size());++i)visible[n].push_back(i);}
        if(RegOpenKeyExW(HKEY_CURRENT_USER,settingsKey,0,KEY_READ,&k)!=ERROR_SUCCESS)return;
        for(int n=1;n<4;++n){wchar_t name[16],v[64]{};DWORD size=sizeof(v);swprintf(name,16,L"Columns%d",n);
            if(RegGetValueW(k,nullptr,name,RRF_RT_REG_SZ,nullptr,v,&size)==ERROR_SUCCESS){std::vector<int> c;for(wchar_t* p=v;*p;){int i=int(wcstol(p,&p,10));
                if(i>=0&&i<int(columnsOf[n].size())&&std::find(c.begin(),c.end(),i)==c.end())c.push_back(i);while(*p==L',')++p;}if(!c.empty())visible[n]=c;}}
        DWORD d=0,size=sizeof(d);auto get=[&](const wchar_t* name,DWORD def){size=sizeof(d);return RegGetValueW(k,nullptr,name,RRF_RT_REG_DWORD,nullptr,&d,&size)==ERROR_SUCCESS?d:def;};
        viewMode=get(L"View",LV_VIEW_DETAILS);showTree=get(L"Tree",1)!=0;showToolbar=get(L"Toolbar",1)!=0;showStatus=get(L"StatusBar",1)!=0;
        showMenus=get(L"Menus",1)!=0;showDescription=get(L"Description",1)!=0;RegCloseKey(k);}
    void save(){HKEY k{};if(RegCreateKeyExW(HKEY_CURRENT_USER,settingsKey,0,nullptr,0,KEY_WRITE,nullptr,&k,nullptr)!=ERROR_SUCCESS)return;
        for(int n=1;n<4;++n){Text v;for(int i:visible[n]){if(!v.empty())v+=L",";v+=std::to_wstring(i);}wchar_t name[16];swprintf(name,16,L"Columns%d",n);
            RegSetValueExW(k,name,0,REG_SZ,reinterpret_cast<const BYTE*>(v.c_str()),DWORD((v.size()+1)*sizeof(wchar_t)));}
        auto put=[&](const wchar_t* name,DWORD d){RegSetValueExW(k,name,0,REG_DWORD,reinterpret_cast<const BYTE*>(&d),sizeof(d));};
        put(L"View",viewMode);put(L"Tree",showTree);put(L"Toolbar",showToolbar);put(L"StatusBar",showStatus);put(L"Menus",showMenus);put(L"Description",showDescription);RegCloseKey(k);}
    // ---- menus ----
    void menus(){HMENU bar=CreateMenu(),file=CreatePopupMenu(),action=CreatePopupMenu(),view=CreatePopupMenu(),help=CreatePopupMenu();
        AppendMenuW(file,MF_STRING,CmdOptions,L"&Options...");AppendMenuW(file,MF_SEPARATOR,0,nullptr);AppendMenuW(file,MF_STRING,CmdExit,L"E&xit");
        AppendMenuW(help,MF_STRING,CmdHelpTopics,L"&Help Topics");AppendMenuW(help,MF_SEPARATOR,0,nullptr);AppendMenuW(help,MF_STRING,CmdAbout,L"&About Shared Folders...");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(file),L"&File");AppendMenuW(bar,MF_POPUP,UINT_PTR(action),L"&Action");AppendMenuW(bar,MF_POPUP,UINT_PTR(view),L"&View");AppendMenuW(bar,MF_POPUP,UINT_PTR(help),L"&Help");
        SetMenu(h,showMenus?bar:nullptr);if(!showMenus)DestroyMenu(bar);}
    Row* selected(){int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);return node!=Root&&i>=0&&size_t(i)<rows.size()?&rows[size_t(i)]:nullptr;}
    void actionItems(HMENU m,bool context){
        auto add=[&](UINT id,const wchar_t* text,bool on=true){AppendMenuW(m,MF_STRING|(on?0:MF_GRAYED),id,text);};
        auto sep=[&]{AppendMenuW(m,MF_SEPARATOR,0,nullptr);};
        auto tasks=[&](std::initializer_list<std::pair<UINT,const wchar_t*>> items){HMENU sub=CreatePopupMenu();for(auto& [id,t]:items)AppendMenuW(sub,MF_STRING,id,t);AppendMenuW(m,MF_POPUP,UINT_PTR(sub),L"All Tas&ks");};
        Row* r=selected();
        if(node==Root){add(CmdConnect,L"&Connect to another computer...");tasks({{CmdConnect,L"&Connect to another computer..."}});sep();add(CmdRefresh,L"Re&fresh");add(CmdExport,L"Export &List...");sep();add(CmdHelp,L"&Help");return;}
        if(node==Shares&&r){bool ipc=!_wcsicmp(r->key.c_str(),L"IPC$"); // IPC$ has no folder and is the server's own share
            add(CmdOpen,L"&Open",!r->cells[1].empty());add(CmdStop,L"&Stop Sharing",!ipc);tasks({{CmdStop,L"&Stop Sharing"}});sep();add(CmdRefresh,L"Re&fresh");sep();
            AppendMenuW(m,MF_STRING,CmdProperties,L"P&roperties");SetMenuDefaultItem(m,CmdProperties,FALSE);sep();add(CmdHelp,L"&Help");return;}
        if(node==Shares){add(CmdNewShare,L"New &Share...");HMENU sub=CreatePopupMenu();AppendMenuW(sub,MF_STRING,CmdNewShare,L"New &Share...");AppendMenuW(m,MF_POPUP,UINT_PTR(sub),L"Ne&w");
            sep();add(CmdRefresh,L"Re&fresh");add(CmdExport,L"Export &List...");sep();add(CmdHelp,L"&Help");return;}
        if(node==Sessions&&r){add(CmdCloseSession,L"&Close Session");tasks({{CmdCloseSession,L"&Close Session"}});sep();add(CmdRefresh,L"Re&fresh");sep();add(CmdHelp,L"&Help");return;}
        if(node==Sessions){add(CmdCloseAllSessions,L"&Disconnect All Sessions",!rows.empty());tasks({{CmdCloseAllSessions,L"&Disconnect All Sessions"}});sep();
            add(CmdRefresh,L"Re&fresh");add(CmdExport,L"Export &List...");sep();add(CmdHelp,L"&Help");return;}
        if(node==Files&&r){add(CmdCloseFile,L"&Close Open File");tasks({{CmdCloseFile,L"&Close Open File"}});sep();add(CmdRefresh,L"Re&fresh");sep();add(CmdHelp,L"&Help");return;}
        add(CmdCloseAllFiles,L"&Disconnect All Open Files",!rows.empty());tasks({{CmdCloseAllFiles,L"&Disconnect All Open Files"}});sep();
        add(CmdRefresh,L"Re&fresh");add(CmdExport,L"Export &List...");sep();add(CmdHelp,L"&Help");(void)context;}
    void viewItems(HMENU m){
        AppendMenuW(m,MF_STRING|(node==Root?MF_GRAYED:0),CmdColumns,L"&Add/Remove Columns...");AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        const std::pair<UINT,DWORD> modes[]={{CmdLarge,LV_VIEW_ICON},{CmdSmall,LV_VIEW_SMALLICON},{CmdList,LV_VIEW_LIST},{CmdDetail,LV_VIEW_DETAILS}};
        const wchar_t* names[]={L"Lar&ge Icons",L"S&mall Icons",L"&List",L"&Detail"};
        for(int i=0;i<4;++i){MENUITEMINFOW mi{sizeof(mi)};mi.fMask=MIIM_ID|MIIM_STRING|MIIM_FTYPE|MIIM_STATE;mi.fType=MFT_RADIOCHECK;mi.wID=modes[i].first;
            mi.dwTypeData=const_cast<LPWSTR>(names[i]);mi.fState=viewMode==modes[i].second?MFS_CHECKED:0;InsertMenuItemW(m,UINT(-1),TRUE,&mi);}
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,CmdCustomize,L"Customi&ze...");}
    // ---- tree, list ----
    void buildTree(){TreeView_DeleteAllItems(tree);Text root=computerLabel(target);
        TVINSERTSTRUCTW ins{};ins.hInsertAfter=TVI_LAST;ins.item.mask=TVIF_TEXT|TVIF_IMAGE|TVIF_SELECTEDIMAGE|TVIF_PARAM;ins.item.iImage=ins.item.iSelectedImage=0;
        ins.hParent=TVI_ROOT;ins.item.pszText=root.data();ins.item.lParam=Root;nodes[Root]=TreeView_InsertItem(tree,&ins);
        for(int n=1;n<4;++n){ins.hParent=nodes[Root];ins.item.pszText=const_cast<LPWSTR>(nodeNames[n]);ins.item.lParam=n;nodes[n]=TreeView_InsertItem(tree,&ins);}
        TreeView_Expand(tree,nodes[Root],TVE_EXPAND);}
    void columns(){while(Header_GetItemCount(ListView_GetHeader(list))>0)ListView_DeleteColumn(list,0);
        auto& all=columnsOf[node];std::vector<int> show=node==Root?std::vector<int>{0}:visible[node];
        for(size_t c=0;c<show.size();++c){auto& col=all[size_t(show[c])];LVCOLUMNW lc{LVCF_TEXT|LVCF_WIDTH|LVCF_FMT};lc.pszText=const_cast<LPWSTR>(col.name);lc.cx=px(col.width);
            lc.fmt=col.right?LVCFMT_RIGHT:LVCFMT_LEFT;ListView_InsertColumn(list,int(c),&lc);}}
    void collect(){rows.clear();
        switch(node){
        case Root:for(int n=1;n<4;++n){Row r;r.cells={nodeNames[n]};r.key=nodeNames[n];r.image=0;rows.push_back(r);}break;
        case Shares:for(auto& s:shares(target)){Row r;r.key=s.name;r.special=s.special;r.image=s.special&&s.name.size()==2&&s.name[1]==L'$'?2:1;
            r.cells={s.name,s.path,typeText(s),std::to_wstring(s.currentUses),s.remark};rows.push_back(r);}break;
        case Sessions:for(auto& s:sessions(target)){Row r;r.key=s.computer;r.user=s.user;r.image=3;
            r.cells={s.user,s.computer,s.type,std::to_wstring(s.openFiles),duration(s.seconds),duration(s.idle),s.guest?L"Yes":L"No"};rows.push_back(r);}break;
        case Files:for(auto& f:openFiles(target)){Row r;r.key=f.path;r.id=f.id;r.image=4;
            r.cells={f.path,f.user,L"Windows",std::to_wstring(f.locks),openMode(f.permissions)};rows.push_back(r);}break;}}
    void fill(){HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));Text keep;if(auto r=selected())keep=r->key+L"|"+r->user;
        try{collect();}catch(const Failure&){rows.clear();SetCursor(old);columns();ListView_DeleteAllItems(list);updateStatus();throw;}
        SendMessageW(list,WM_SETREDRAW,FALSE,0);ListView_DeleteAllItems(list);columns();
        std::vector<int> show=node==Root?std::vector<int>{0}:visible[node];int pick=-1;
        for(size_t i=0;i<rows.size();++i){auto& r=rows[i];LVITEMW it{LVIF_TEXT|LVIF_IMAGE|LVIF_PARAM};it.iItem=int(i);it.iImage=r.image;it.lParam=LPARAM(i);
            it.pszText=r.cells[size_t(show[0])].data();ListView_InsertItem(list,&it);
            for(size_t c=1;c<show.size();++c)ListView_SetItemText(list,int(i),int(c),r.cells[size_t(show[c])].data());
            if(!keep.empty()&&r.key+L"|"+r.user==keep)pick=int(i);}
        if(pick>=0){ListView_SetItemState(list,pick,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);ListView_EnsureVisible(list,pick,FALSE);}
        SendMessageW(list,WM_SETREDRAW,TRUE,0);InvalidateRect(list,nullptr,TRUE);SetCursor(old);updateStatus();toolbar();}
    void updateStatus(){Text t=node==Root?Text{}:std::to_wstring(rows.size())+(rows.size()==1?L" object":L" objects");SendMessageW(status,SB_SETTEXTW,0,LPARAM(t.c_str()));
        Text d=node==Root?computerLabel(target):nodeNames[node];SetWindowTextW(description,d.c_str());}
    void go(Node n,bool record=true){
        if(record&&!navigating&&n!=node){history.resize(at+(history.empty()?0:1));history.push_back(n);at=history.size()-1;}
        node=n;navigating=true;TreeView_SelectItem(tree,nodes[n]);navigating=false;fill();}
    // ---- toolbar ----
    int stdBase=0,viewBase=0,histBase=0;
    void makeToolbar(){
        tool=CreateWindowExW(0,TOOLBARCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|TBSTYLE_FLAT|TBSTYLE_TOOLTIPS|CCS_NODIVIDER|CCS_TOP,0,0,0,0,h,HMENU(INT_PTR(ToolId)),nullptr,nullptr);
        SendMessageW(tool,TB_BUTTONSTRUCTSIZE,sizeof(TBBUTTON),0);SendMessageW(tool,TB_SETEXTENDEDSTYLE,0,TBSTYLE_EX_MIXEDBUTTONS);
        histBase=int(SendMessageW(tool,TB_LOADIMAGES,IDB_HIST_SMALL_COLOR,LPARAM(HINST_COMMCTRL)));
        stdBase=int(SendMessageW(tool,TB_LOADIMAGES,IDB_STD_SMALL_COLOR,LPARAM(HINST_COMMCTRL)));
        viewBase=int(SendMessageW(tool,TB_LOADIMAGES,IDB_VIEW_SMALL_COLOR,LPARAM(HINST_COMMCTRL)));
        TBBUTTON b[]={{histBase+HIST_BACK,CmdBack,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Back")},{histBase+HIST_FORWARD,CmdForward,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Forward")},
            {0,0,0,BTNS_SEP},{viewBase+VIEW_PARENTFOLDER,CmdUp,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Up One Level")},
            {histBase+HIST_VIEWTREE,CmdTree,TBSTATE_ENABLED,BTNS_CHECK,{},0,INT_PTR(L"Show/Hide Console Tree")},{0,0,0,BTNS_SEP},
            {stdBase+STD_REDOW,CmdRefresh,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Refresh")},{stdBase+STD_FILESAVE,CmdExport,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Export List")},
            {0,0,0,BTNS_SEP},{stdBase+STD_HELP,CmdHelp,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Help")},{0,0,0,BTNS_SEP},
            {stdBase+STD_FILENEW,CmdNewShare,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"New Share")},{stdBase+STD_PROPERTIES,CmdProperties,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Properties")}};
        SendMessageW(tool,TB_ADDBUTTONS,std::size(b),LPARAM(b));SendMessageW(tool,TB_SETMAXTEXTROWS,0,0);}
    void toolbar(){auto set=[&](UINT id,bool on){SendMessageW(tool,TB_ENABLEBUTTON,id,on);};
        set(CmdBack,at>0&&!history.empty());set(CmdForward,at+1<history.size());set(CmdUp,node!=Root);set(CmdExport,true);
        SendMessageW(tool,TB_HIDEBUTTON,CmdNewShare,node!=Shares);Row* r=selected();SendMessageW(tool,TB_HIDEBUTTON,CmdProperties,!(node==Shares&&r));
        SendMessageW(tool,TB_CHECKBUTTON,CmdTree,showTree);}
    // ---- layout ----
    void layout(){RECT rc{};GetClientRect(h,&rc);int top=0,bottom=rc.bottom;
        ShowWindow(tool,showToolbar?SW_SHOW:SW_HIDE);ShowWindow(status,showStatus?SW_SHOW:SW_HIDE);ShowWindow(tree,showTree?SW_SHOW:SW_HIDE);ShowWindow(description,showDescription?SW_SHOW:SW_HIDE);
        if(showToolbar){SendMessageW(tool,TB_AUTOSIZE,0,0);RECT t{};GetWindowRect(tool,&t);top=t.bottom-t.top;}
        if(showStatus){SendMessageW(status,WM_SIZE,0,0);RECT s{};GetWindowRect(status,&s);bottom-=s.bottom-s.top;int parts[]={px(260),-1};SendMessageW(status,SB_SETPARTS,2,LPARAM(parts));}
        int left=showTree?std::clamp(split,px(80),int(rc.right)-px(120)):0;
        if(showTree)MoveWindow(tree,0,top,left,bottom-top,TRUE);
        int x=showTree?left+px(4):0,y=top;if(showDescription){MoveWindow(description,x,y,rc.right-x,px(20),TRUE);y+=px(20);}
        MoveWindow(list,x,y,rc.right-x,bottom-y,TRUE);}
    // ---- commands ----
    void exportList(){
        wchar_t file[MAX_PATH]=L"";OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFile=file;of.nMaxFile=MAX_PATH;of.lpstrTitle=L"Export List";
        of.lpstrFilter=L"Text (Tab Delimited) (*.txt)\0*.txt\0Text (Comma Delimited) (*.csv)\0*.csv\0Unicode Text (Tab Delimited) (*.txt)\0*.txt\0Unicode Text (Comma Delimited) (*.csv)\0*.csv\0";
        of.nFilterIndex=1;of.lpstrDefExt=L"txt";of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_HIDEREADONLY;if(!GetSaveFileNameW(&of))return;
        bool comma=of.nFilterIndex==2||of.nFilterIndex==4,unicode=of.nFilterIndex>=3;wchar_t sep=comma?L',':L'\t';
        std::vector<int> show=node==Root?std::vector<int>{0}:visible[node];auto quote=[&](const Text& v){return comma&&v.find_first_of(L",\"")!=Text::npos?L"\""+v+L"\"":v;};
        Text out;for(size_t c=0;c<show.size();++c){if(c)out+=sep;out+=quote(columnsOf[node][size_t(show[c])].name);}out+=L"\r\n";
        for(auto& r:rows){for(size_t c=0;c<show.size();++c){if(c)out+=sep;out+=quote(r.cells[size_t(show[c])]);}out+=L"\r\n";}
        HANDLE f=CreateFileW(file,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(f!=INVALID_HANDLE_VALUE,L"Export List");DWORD n=0;bool ok;
        if(unicode){WCHAR bom=0xFEFF;ok=WriteFile(f,&bom,2,&n,nullptr)&&WriteFile(f,out.data(),DWORD(out.size()*sizeof(wchar_t)),&n,nullptr);}
        else{int len=WideCharToMultiByte(CP_ACP,0,out.c_str(),int(out.size()),nullptr,0,nullptr,nullptr);std::string a(size_t(len),'\0');
            WideCharToMultiByte(CP_ACP,0,out.c_str(),int(out.size()),a.data(),len,nullptr,nullptr);ok=WriteFile(f,a.data(),DWORD(a.size()),&n,nullptr)!=FALSE;}
        CloseHandle(f);wincheck(ok,L"Export List");}
    void openShare(const Row& r){Text path=r.cells[1];if(path.empty())return;
        Text where=target.machine.empty()?path:L"\\\\"+target.machine+L"\\"+r.key;ShellExecuteW(h,L"open",where.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}
    void command(UINT id){Row* r=selected();
        switch(id){
        case CmdExit:DestroyWindow(h);return;
        case CmdOptions:DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(130),h,optionsProc,LPARAM(this));return;
        case CmdNewShare:if(showNewShareWizard(h,target)){if(node!=Shares)go(Shares);else fill();}return;
        case CmdRefresh:fill();return;
        case CmdExport:exportList();return;
        case CmdHelp:case CmdHelpTopics:MessageBoxW(h,L"Shared Folders lists the folders this computer shares on the network, the sessions of the users connected to them "
            L"and the files they have open. Select Shares and use the Action menu to share a folder, stop sharing it or change its properties and permissions.",L"Shared Folders",MB_ICONINFORMATION);return;
        case CmdAbout:ShellAboutW(h,L"Shared Folders",nullptr,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)));return;
        case CmdOpen:if(r)openShare(*r);return;
        case CmdStop:if(!r)return;
            if(r->cells[3]!=L"0"&&MessageBoxW(h,(L"There are "+r->cells[3]+L" user(s) connected to "+r->key+L". If you stop sharing "+r->key+L", these users will be disconnected. Do you want to continue?").c_str(),
                L"Shared Folders",MB_YESNO|MB_ICONWARNING)!=IDYES)return;
            if(MessageBoxW(h,(L"Are you sure you wish to stop sharing "+r->key+L"?").c_str(),L"Shared Folders",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            stopSharing(target,r->key);fill();return;
        case CmdProperties:if(r&&node==Shares){if(showShareProperties(h,target,r->key))fill();}return;
        case CmdCloseSession:if(!r)return;if(MessageBoxW(h,L"Are you sure you wish to close the selected session?",L"Shared Folders",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            closeSession(target,r->key,r->user);fill();return;
        case CmdCloseAllSessions:if(MessageBoxW(h,L"Are you sure you wish to close all sessions?",L"Shared Folders",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            for(auto& s:rows)closeSession(target,s.key,s.user);fill();return;
        case CmdCloseFile:if(!r)return;if(MessageBoxW(h,L"Are you sure you wish to close the selected open file?",L"Shared Folders",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            closeFile(target,r->id);fill();return;
        case CmdCloseAllFiles:if(MessageBoxW(h,L"Are you sure you wish to close all open files?",L"Shared Folders",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
            for(auto& f:rows)closeFile(target,f.id);fill();return;
        case CmdConnect:if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(117),h,computerProc,LPARAM(this))==IDOK){buildTree();go(node,false);}return;
        case CmdColumns:if(node!=Root&&DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(118),h,columnsProc,LPARAM(this))==IDOK){save();fill();}return;
        case CmdLarge:case CmdSmall:case CmdList:case CmdDetail:{const DWORD modes[]={LV_VIEW_ICON,LV_VIEW_SMALLICON,LV_VIEW_LIST,LV_VIEW_DETAILS};
            viewMode=modes[id-CmdLarge];ListView_SetView(list,viewMode);save();return;}
        case CmdCustomize:DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(119),h,customizeProc,LPARAM(this));save();menus();layout();return;
        case CmdBack:if(at>0){--at;go(history[at],false);}return;
        case CmdForward:if(at+1<history.size()){++at;go(history[at],false);}return;
        case CmdUp:if(node!=Root)go(Root);return;
        case CmdTree:showTree=!showTree;save();layout();toolbar();return;}}
    void contextMenu(POINT pt,bool fromTree){HMENU m=CreatePopupMenu();
        if(fromTree){TVHITTESTINFO hit{};hit.pt=pt;ScreenToClient(tree,&hit.pt);if(auto it=TreeView_HitTest(tree,&hit)){TVITEMW ti{TVIF_PARAM};ti.hItem=it;TreeView_GetItem(tree,&ti);go(Node(ti.lParam));}
            ListView_SetItemState(list,-1,0,LVIS_SELECTED);}
        actionItems(m,true);if(!fromTree&&!selected()){AppendMenuW(m,MF_SEPARATOR,0,nullptr);HMENU v=CreatePopupMenu();viewItems(v);AppendMenuW(m,MF_POPUP,UINT_PTR(v),L"&View");}
        if(pt.x==-1&&pt.y==-1){RECT r{};GetWindowRect(fromTree?tree:list,&r);pt={r.left+px(20),r.top+px(20)};}
        UINT id=UINT(TrackPopupMenuEx(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,h,nullptr));DestroyMenu(m);if(id)command(id);}
    LRESULT dispatch(UINT msg,WPARAM w,LPARAM l){
        switch(msg){
        case WM_CREATE:{load();{HDC dc=GetDC(h);dpi=GetDeviceCaps(dc,LOGPIXELSY);ReleaseDC(h,dc);}
            NONCLIENTMETRICSW nm{sizeof(nm)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(nm),&nm,0);font=CreateFontIndirectW(&nm.lfMessageFont);
            makeToolbar();status=CreateWindowExW(0,STATUSCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|SBARS_SIZEGRIP,0,0,0,0,h,HMENU(INT_PTR(StatusId)),nullptr,nullptr);
            tree=CreateWindowExW(WS_EX_CLIENTEDGE,WC_TREEVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|TVS_HASBUTTONS|TVS_HASLINES|TVS_LINESATROOT|TVS_SHOWSELALWAYS,0,0,1,1,h,HMENU(INT_PTR(TreeId)),nullptr,nullptr);
            list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS|LVS_SHAREIMAGELISTS,0,0,1,1,h,HMENU(INT_PTR(ListId)),nullptr,nullptr);
            description=CreateWindowExW(0,L"STATIC",L"",WS_CHILD|SS_LEFT|SS_CENTERIMAGE|SS_ENDELLIPSIS,0,0,1,1,h,nullptr,nullptr,nullptr);
            for(HWND c:{tree,list,status,description})SendMessageW(c,WM_SETFONT,WPARAM(font),FALSE);
            ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_HEADERDRAGDROP);SetWindowTheme(list,L"Explorer",nullptr);
            // the system's stock icons: shared folder for the nodes and shares, drive share for X$, users, documents
            smallImages=ImageList_Create(GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),ILC_COLOR32|ILC_MASK,5,0);
            largeImages=ImageList_Create(GetSystemMetrics(SM_CXICON),GetSystemMetrics(SM_CYICON),ILC_COLOR32|ILC_MASK,5,0);
            for(int big=0;big<2;++big){HIMAGELIST il=big?largeImages:smallImages;
                for(int k=0;k<2;++k)if(HICON i=shareIcon(GetSystemMetrics(big?SM_CXICON:SM_CXSMICON))){ImageList_AddIcon(il,i);DestroyIcon(i);}
                for(auto id:{SIID_DRIVENET,SIID_USERS,SIID_DOCNOASSOC}){SHSTOCKICONINFO si{sizeof(si)};
                    if(SUCCEEDED(SHGetStockIconInfo(id,SHGSI_ICON|(big?SHGSI_LARGEICON:SHGSI_SMALLICON),&si))){ImageList_AddIcon(il,si.hIcon);DestroyIcon(si.hIcon);}}}
            TreeView_SetImageList(tree,smallImages,TVSIL_NORMAL);ListView_SetImageList(list,smallImages,LVSIL_SMALL);ListView_SetImageList(list,largeImages,LVSIL_NORMAL);
            ListView_SetView(list,viewMode);menus();buildTree();history={Root};at=0;go(Root,false);layout();return 0;}
        case WM_SIZE:layout();return 0;
        case WM_SETFOCUS:SetFocus(showTree?tree:list);return 0;
        case WM_INITMENUPOPUP:{HMENU m=HMENU(w);HMENU bar=GetMenu(h);if(!bar||HIWORD(l))break;
            if(m==GetSubMenu(bar,1)){while(GetMenuItemCount(m)>0)DeleteMenu(m,0,MF_BYPOSITION);actionItems(m,false);}
            if(m==GetSubMenu(bar,2)){while(GetMenuItemCount(m)>0)DeleteMenu(m,0,MF_BYPOSITION);viewItems(m);}return 0;}
        case WM_COMMAND:command(LOWORD(w));return 0;
        case WM_CONTEXTMENU:if(HWND(w)==tree||HWND(w)==list)contextMenu({GET_X_LPARAM(l),GET_Y_LPARAM(l)},HWND(w)==tree);return 0;
        case WM_LBUTTONDOWN:if(showTree){int x=GET_X_LPARAM(l);if(x>=split-px(1)&&x<=split+px(5)){dragging=true;SetCapture(h);}}return 0;
        case WM_MOUSEMOVE:{int x=GET_X_LPARAM(l);if(dragging){split=x;layout();}else if(showTree&&x>=split-px(1)&&x<=split+px(5))SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));return 0;}
        case WM_LBUTTONUP:if(dragging){dragging=false;ReleaseCapture();}return 0;
        case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
            if(n->hwndFrom==tree&&n->code==TVN_SELCHANGEDW&&!navigating){go(Node(reinterpret_cast<NMTREEVIEWW*>(l)->itemNew.lParam));return 0;}
            if(n->hwndFrom==list){
                if(n->code==LVN_ITEMCHANGED){toolbar();return 0;}
                if(n->code==NM_DBLCLK||n->code==NM_RETURN){if(node==Root){int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(i>=0)go(Node(i+1));}else if(node==Shares)command(CmdProperties);return 0;}
                if(n->code==LVN_KEYDOWN&&reinterpret_cast<NMLVKEYDOWN*>(l)->wVKey==VK_DELETE){command(node==Shares?CmdStop:node==Sessions?CmdCloseSession:CmdCloseFile);return 0;}
                if(n->code==NM_CUSTOMDRAW){auto cd=reinterpret_cast<NMLVCUSTOMDRAW*>(l);
                    if(cd->nmcd.dwDrawStage==CDDS_PREPAINT)return CDRF_NOTIFYPOSTPAINT;
                    if(cd->nmcd.dwDrawStage==CDDS_POSTPAINT&&rows.empty()&&node!=Root){RECT r{};GetClientRect(list,&r);HWND head=ListView_GetHeader(list);RECT hr{};GetWindowRect(head,&hr);
                        r.top=(hr.bottom-hr.top)+px(8);SetBkMode(cd->nmcd.hdc,TRANSPARENT);SetTextColor(cd->nmcd.hdc,GetSysColor(COLOR_WINDOWTEXT));HGDIOBJ old=SelectObject(cd->nmcd.hdc,font);
                        DrawTextW(cd->nmcd.hdc,L"There are no items to show in this view.",-1,&r,DT_CENTER|DT_TOP|DT_SINGLELINE);SelectObject(cd->nmcd.hdc,old);}
                    return CDRF_DODEFAULT;}}
            break;}
        case WM_DESTROY:save();if(smallImages)ImageList_Destroy(smallImages);if(largeImages)ImageList_Destroy(largeImages);if(font)DeleteObject(font);PostQuitMessage(0);return 0;}
        return DefWindowProcW(h,msg,w,l);}
};
INT_PTR CALLBACK Window::computerProc(HWND d,UINT m,WPARAM w,LPARAM l){auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(d,DWLP_USER));
    auto sync=[&]{EnableWindow(GetDlgItem(d,9703),IsDlgButtonChecked(d,9702)==BST_CHECKED);};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(d,DWLP_USER,l);self=reinterpret_cast<Window*>(l);bool remote=!self->target.machine.empty();
        CheckRadioButton(d,9701,9702,remote?9702:9701);SetDlgItemTextW(d,9703,self->target.machine.c_str());sync();return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){case 9701:case 9702:sync();return TRUE;
    case IDOK:{Text name;if(IsDlgButtonChecked(d,9702)==BST_CHECKED){wchar_t b[256]{};GetDlgItemTextW(d,9703,b,256);name=b;while(!name.empty()&&name[0]==L'\\')name.erase(0,1);
            if(name.empty()){MessageBoxW(d,L"Type the name of the computer.",L"Select Computer",MB_ICONWARNING);return TRUE;}}
        self->target.machine=name;EndDialog(d,IDOK);return TRUE;}
    case IDCANCEL:EndDialog(d,IDCANCEL);return TRUE;}
    return FALSE;}
INT_PTR CALLBACK Window::columnsProc(HWND d,UINT m,WPARAM w,LPARAM l){auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(d,DWLP_USER));
    HWND v=GetDlgItem(d,9801);
    auto fill=[&](const std::vector<int>& order,const std::vector<int>& on){ListView_DeleteAllItems(v);auto& all=columnsOf[self->node];int row=0;
        auto put=[&](int c){LVITEMW it{LVIF_TEXT|LVIF_PARAM};it.iItem=row;it.pszText=const_cast<LPWSTR>(all[size_t(c)].name);it.lParam=c;ListView_InsertItem(v,&it);
            ListView_SetCheckState(v,row,std::find(on.begin(),on.end(),c)!=on.end());++row;};
        for(int c:order)put(c);};
    auto order=[&]{std::vector<int> o;for(int i=0;i<ListView_GetItemCount(v);++i){LVITEMW it{LVIF_PARAM};it.iItem=i;ListView_GetItem(v,&it);o.push_back(int(it.lParam));}return o;};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(d,DWLP_USER,l);self=reinterpret_cast<Window*>(l);v=GetDlgItem(d,9801);ListView_SetExtendedListViewStyle(v,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);
        LVCOLUMNW c{LVCF_WIDTH};c.cx=220;ListView_InsertColumn(v,0,&c);auto& vis=self->visible[self->node];std::vector<int> all=vis;
        for(int i=0;i<int(columnsOf[self->node].size());++i)if(std::find(all.begin(),all.end(),i)==all.end())all.push_back(i);fill(all,vis);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){
    case 9802:case 9803:{int i=ListView_GetNextItem(v,-1,LVNI_SELECTED);int j=LOWORD(w)==9802?i-1:i+1;if(i<0||j<0||j>=ListView_GetItemCount(v))return TRUE;
        auto o=order();std::vector<int> on;for(int k=0;k<int(o.size());++k)if(ListView_GetCheckState(v,k))on.push_back(o[size_t(k)]);std::swap(o[size_t(i)],o[size_t(j)]);fill(o,on);
        ListView_SetItemState(v,j,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);return TRUE;}
    case 9804:{std::vector<int> all;for(int i=0;i<int(columnsOf[self->node].size());++i)all.push_back(i);fill(all,all);return TRUE;}
    case IDOK:{auto o=order();std::vector<int> on;for(int k=0;k<int(o.size());++k)if(ListView_GetCheckState(v,k))on.push_back(o[size_t(k)]);
        if(on.empty()){MessageBoxW(d,L"At least one column must be displayed.",L"Add/Remove Columns",MB_ICONWARNING);return TRUE;}self->visible[self->node]=on;EndDialog(d,IDOK);return TRUE;}
    case IDCANCEL:EndDialog(d,IDCANCEL);return TRUE;}
    return FALSE;}
INT_PTR CALLBACK Window::customizeProc(HWND d,UINT m,WPARAM w,LPARAM l){auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(d,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(d,DWLP_USER,l);self=reinterpret_cast<Window*>(l);
        CheckDlgButton(d,9901,self->showTree);CheckDlgButton(d,9902,self->showMenus);CheckDlgButton(d,9903,self->showToolbar);CheckDlgButton(d,9904,self->showStatus);CheckDlgButton(d,9905,self->showDescription);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){ // as MMC: each box applies at once
    case 9901:self->showTree=IsDlgButtonChecked(d,9901)==BST_CHECKED;self->layout();self->toolbar();return TRUE;
    case 9902:self->showMenus=IsDlgButtonChecked(d,9902)==BST_CHECKED;self->menus();self->layout();return TRUE;
    case 9903:self->showToolbar=IsDlgButtonChecked(d,9903)==BST_CHECKED;self->layout();return TRUE;
    case 9904:self->showStatus=IsDlgButtonChecked(d,9904)==BST_CHECKED;self->layout();return TRUE;
    case 9905:self->showDescription=IsDlgButtonChecked(d,9905)==BST_CHECKED;self->layout();return TRUE;
    case IDOK:case IDCANCEL:EndDialog(d,IDOK);return TRUE;}
    return FALSE;}
INT_PTR CALLBACK Window::optionsProc(HWND d,UINT m,WPARAM w,LPARAM l){auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(d,DWLP_USER));
    auto usage=[&]{HKEY k{};DWORD values=0,bytes=0;if(RegOpenKeyExW(HKEY_CURRENT_USER,settingsKey,0,KEY_READ,&k)==ERROR_SUCCESS){DWORD name=0,data=0;
            RegQueryInfoKeyW(k,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,&values,&name,&data,nullptr,nullptr);bytes=values*(name+data);RegCloseKey(k);}
        wchar_t t[96];swprintf(t,96,L"Disk usage: %lu KB",(bytes+1023)/1024);SetDlgItemTextW(d,8901,t);EnableWindow(GetDlgItem(d,8902),values>0);};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(d,DWLP_USER,l);usage();return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){
    case 8902:if(MessageBoxW(d,L"Delete the view settings this console stored for you?",L"Options",MB_YESNO|MB_ICONQUESTION)==IDYES){RegDeleteKeyW(HKEY_CURRENT_USER,settingsKey);self->load();self->menus();self->fill();self->layout();}
        usage();return TRUE;
    case IDOK:case IDCANCEL:EndDialog(d,LOWORD(w));return TRUE;}
    return FALSE;}
}
int showSharedFolders(Target target){
    INITCOMMONCONTROLSEX icc{sizeof(icc),ICC_LISTVIEW_CLASSES|ICC_TREEVIEW_CLASSES|ICC_BAR_CLASSES|ICC_UPDOWN_CLASS};InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{sizeof(wc)};wc.lpfnWndProc=Window::proc;wc.hInstance=GetModuleHandleW(nullptr);wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);wc.lpszClassName=L"Orosi.SharedFolders";wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));RegisterClassExW(&wc);
    Window app(std::move(target));
    HWND h=CreateWindowExW(0,wc.lpszClassName,L"Shared Folders",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,800,560,nullptr,nullptr,wc.hInstance,&app);
    wincheck(h!=nullptr,L"Create the Shared Folders window");ShowWindow(h,SW_SHOWNORMAL);
    MSG msg;while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return int(msg.wParam);}
}
