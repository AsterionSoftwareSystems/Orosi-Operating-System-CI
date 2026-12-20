// Orosi: the Device Manager window (devmgmt.msc) with the Windows 11 layout: menu bar, toolbar, the
// device tree in one of eight views, the device context menu and the status bar. Language: C++20.
#include "devmgr.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <uxtheme.h>
#include <algorithm>
namespace orosi::devmgr {
namespace {
enum Id{TreeId=100,ToolId,StatusId,
    CmdExit=400,CmdUpdate,CmdDisable,CmdEnable,CmdUninstall,CmdAddDrivers,CmdScan,CmdLegacy,CmdPrinters,CmdProperties,CmdHelp,CmdBack,CmdForward,
    CmdViewFirst=420,CmdHidden=430,CmdCustomize,CmdAbout,CmdHelpTopics};
const wchar_t* viewNames[]={L"Devices by &type",L"Devices by co&nnection",L"Devices by &container",L"Devices by d&river",L"D&rivers by type",L"Drivers by &device",L"Resources by t&ype",L"Resources by conn&ection"};
const wchar_t* viewHelp[]={L"Displays devices by hardware type.",L"Displays devices by connection.",L"Displays devices by container.",L"Displays devices by driver.",
    L"Displays drivers by type.",L"Displays drivers by device.",L"Displays resources by type.",L"Displays resources by connection."};
class Window{
public:
    explicit Window(Target t):target(std::move(t)){}
    HWND h{};
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);self->h=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->dispatch(msg,w,l);}
        catch(const Failure& f){MessageBoxW(hwnd,orosi::describe(f).c_str(),L"Device Manager",MB_ICONERROR);}
        catch(...){MessageBoxW(hwnd,L"The operation could not complete.",L"Device Manager",MB_ICONERROR);}
        return msg==WM_CREATE?-1:0;}
private:
    Target target;HWND tree{},tool{},status{};SP_CLASSIMAGELIST_DATA images{sizeof(images)};bool haveImages=false;
    View view=View::ByType;bool hidden=false,showToolbar=true,showStatus=true;std::vector<Item> items;std::vector<HTREEITEM> handles;
    std::vector<Text> history;size_t at=0;
    int image(const Item& i){int idx=0;GUID g=i.classGuid;static const GUID none{};
        if(haveImages&&memcmp(&g,&none,sizeof(g))&&SetupDiGetClassImageIndex(&images,&g,&idx))return idx;
        if(haveImages&&i.kind==1){GUID unknown={0x4d36e97e,0xe325,0x11ce,{0xbf,0xc1,0x08,0x00,0x2b,0xe1,0x03,0x18}};if(SetupDiGetClassImageIndex(&images,&unknown,&idx))return idx;}
        return 0;}
    HMENU menus(){
        HMENU bar=CreateMenu(),file=CreatePopupMenu(),action=CreatePopupMenu(),viewMenu=CreatePopupMenu(),help=CreatePopupMenu();
        AppendMenuW(file,MF_STRING,CmdExit,L"E&xit");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(file),L"&File");AppendMenuW(bar,MF_POPUP,UINT_PTR(action),L"&Action");
        for(int i=0;i<8;++i)AppendMenuW(viewMenu,MF_STRING,CmdViewFirst+i,viewNames[i]);
        AppendMenuW(viewMenu,MF_SEPARATOR,0,nullptr);AppendMenuW(viewMenu,MF_STRING,CmdHidden,L"Sho&w hidden devices");AppendMenuW(viewMenu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(viewMenu,MF_STRING,CmdCustomize,L"C&ustomize...");
        AppendMenuW(help,MF_STRING,CmdHelpTopics,L"&Help Topics");AppendMenuW(help,MF_SEPARATOR,0,nullptr);AppendMenuW(help,MF_STRING,CmdAbout,L"&About Device Manager");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(viewMenu),L"&View");AppendMenuW(bar,MF_POPUP,UINT_PTR(help),L"&Help");return bar;}
    // Action menu and the context menu follow the selection, as on Windows 11.
    void fillAction(HMENU m,bool context){
        while(GetMenuItemCount(m)>0)DeleteMenu(m,0,MF_BYPOSITION);auto it=selected();bool device=it&&it->kind==2&&!it->instance.empty();
        bool local=target.machine.empty();
        if(device){AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdUpdate,L"&Update driver");
            if(it->disabled)AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdEnable,L"&Enable device");
            else if(canDisable(it->instance))AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdDisable,L"&Disable device");
            AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdUninstall,L"U&ninstall device");AppendMenuW(m,MF_SEPARATOR,0,nullptr);}
        if(!context){AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdAddDrivers,L"Add &drivers");AppendMenuW(m,MF_SEPARATOR,0,nullptr);}
        AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdScan,L"&Scan for hardware changes");
        if(!context){AppendMenuW(m,MF_STRING|(local?0:MF_GRAYED),CmdLegacy,L"Add &legacy hardware");AppendMenuW(m,MF_SEPARATOR,0,nullptr);
            AppendMenuW(m,MF_STRING,CmdPrinters,L"Devices and &Printers");}
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING|(device?0:MF_GRAYED),CmdProperties,L"P&roperties");
        if(!context){AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,CmdHelp,L"&Help");}}
    static bool canDisable(const Text& instance){DEVINST d=0;ULONG st=0,pr=0;
        if(CM_Locate_DevNodeW(&d,const_cast<DEVINSTID_W>(instance.c_str()),CM_LOCATE_DEVNODE_NORMAL)!=CR_SUCCESS||CM_Get_DevNode_Status(&st,&pr,d,0)!=CR_SUCCESS)return false;return (st&DN_DISABLEABLE)!=0;}
    void toolbar(){
        tool=CreateWindowExW(0,TOOLBARCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|TBSTYLE_FLAT|TBSTYLE_TOOLTIPS|CCS_TOP|CCS_NODIVIDER,0,0,0,0,h,HMENU(INT_PTR(ToolId)),nullptr,nullptr);
        SendMessageW(tool,TB_BUTTONSTRUCTSIZE,sizeof(TBBUTTON),0);SendMessageW(tool,TB_SETMAXTEXTROWS,0,0);
        TBADDBITMAP std{HINST_COMMCTRL,IDB_STD_SMALL_COLOR},hist{HINST_COMMCTRL,IDB_HIST_SMALL_COLOR};
        int s=int(SendMessageW(tool,TB_ADDBITMAP,0,LPARAM(&std))),hh=int(SendMessageW(tool,TB_ADDBITMAP,0,LPARAM(&hist)));
        TBBUTTON b[]={{hh+HIST_BACK,CmdBack,0,BTNS_BUTTON,{},0,INT_PTR(L"Back")},{hh+HIST_FORWARD,CmdForward,0,BTNS_BUTTON,{},0,INT_PTR(L"Forward")},{0,0,0,BTNS_SEP},
            {s+STD_PROPERTIES,CmdProperties,0,BTNS_BUTTON,{},0,INT_PTR(L"Properties")},{s+STD_HELP,CmdHelp,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Help")},{0,0,0,BTNS_SEP},
            {s+STD_REDOW,CmdUpdate,0,BTNS_BUTTON,{},0,INT_PTR(L"Update Driver Software...")},{s+STD_FIND,CmdScan,TBSTATE_ENABLED,BTNS_BUTTON,{},0,INT_PTR(L"Scan for hardware changes")},
            {s+STD_UNDO,CmdDisable,0,BTNS_BUTTON,{},0,INT_PTR(L"Disable device")},{s+STD_DELETE,CmdUninstall,0,BTNS_BUTTON,{},0,INT_PTR(L"Uninstall device")}};
        SendMessageW(tool,TB_ADDBUTTONS,std::size(b),LPARAM(b));SendMessageW(tool,TB_AUTOSIZE,0,0);}
    void init(){
        SetMenu(h,menus());toolbar();
        status=CreateWindowExW(0,STATUSCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|SBARS_SIZEGRIP,0,0,0,0,h,HMENU(INT_PTR(StatusId)),nullptr,nullptr);
        tree=CreateWindowExW(WS_EX_CLIENTEDGE,WC_TREEVIEWW,L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|TVS_HASBUTTONS|TVS_LINESATROOT|TVS_SHOWSELALWAYS,0,0,1,1,h,HMENU(INT_PTR(TreeId)),nullptr,nullptr);
        SetWindowTheme(tree,L"Explorer",nullptr);
        if(SetupDiGetClassImageList(&images)){haveImages=true;TreeView_SetImageList(tree,images.ImageList,TVSIL_NORMAL);}
        NONCLIENTMETRICSW m{sizeof(m)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(m),&m,0);HFONT f=CreateFontIndirectW(&m.lfMessageFont);SendMessageW(tree,WM_SETFONT,WPARAM(f),TRUE);
        rebuild();SetFocus(tree);}
    void layout(){RECT r{};GetClientRect(h,&r);int top=0,bottom=0;
        ShowWindow(tool,showToolbar?SW_SHOWNA:SW_HIDE);ShowWindow(status,showStatus?SW_SHOWNA:SW_HIDE);
        if(showToolbar){SendMessageW(tool,TB_AUTOSIZE,0,0);RECT t{};GetWindowRect(tool,&t);top=t.bottom-t.top;}
        if(showStatus){SendMessageW(status,WM_SIZE,0,0);RECT s{};GetWindowRect(status,&s);bottom=s.bottom-s.top;int parts[]={r.right*3/4,r.right*7/8,-1};SendMessageW(status,SB_SETPARTS,3,LPARAM(parts));}
        MoveWindow(tree,0,top,r.right,std::max(1,int(r.bottom)-top-bottom),TRUE);}
    const Item* selected(){HTREEITEM s=TreeView_GetSelection(tree);if(!s)return nullptr;TVITEMW i{TVIF_PARAM};i.hItem=s;TreeView_GetItem(tree,&i);size_t k=size_t(i.lParam);return k<items.size()?&items[k]:nullptr;}
    void rebuild(const Text& keep={}){
        Text select=keep;if(select.empty())if(auto s=selected())select=s->instance;
        SendMessageW(tree,WM_SETREDRAW,FALSE,0);TreeView_DeleteAllItems(tree);items=build(view,hidden);handles.assign(items.size(),nullptr);HTREEITEM pick=nullptr;
        for(size_t i=0;i<items.size();++i){auto& it=items[i];TVINSERTSTRUCTW n{};n.hParent=it.parent<0?TVI_ROOT:handles[size_t(it.parent)];n.hInsertAfter=TVI_LAST;
            n.item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_IMAGE|TVIF_SELECTEDIMAGE|TVIF_STATE;n.item.pszText=it.label.data();n.item.lParam=LPARAM(i);n.item.iImage=n.item.iSelectedImage=image(it);
            n.item.stateMask=TVIS_OVERLAYMASK|TVIS_CUT;n.item.state=(it.problem?INDEXTOOVERLAYMASK(1):it.disabled?INDEXTOOVERLAYMASK(2):0)|(it.hidden?TVIS_CUT:0);
            handles[i]=TreeView_InsertItem(tree,&n);if(!select.empty()&&it.instance==select&&it.kind==2&&!pick)pick=handles[i];}
        if(!handles.empty())TreeView_Expand(tree,handles[0],TVE_EXPAND);
        if(view==View::ByConnection||view==View::ResourcesByConnection)for(size_t i=0;i<items.size();++i)if(items[i].parent==0)TreeView_Expand(tree,handles[i],TVE_EXPAND);
        // a device with a problem shows itself, as on Windows: its class opens
        for(size_t i=0;i<items.size();++i)if((items[i].problem||items[i].disabled)&&items[i].parent>0)TreeView_EnsureVisible(tree,handles[i]);
        SendMessageW(tree,WM_SETREDRAW,TRUE,0);if(pick){TreeView_SelectItem(tree,pick);TreeView_EnsureVisible(tree,pick);}else if(!handles.empty())TreeView_SelectItem(tree,handles[0]);
        Text title=L"Device Manager";SetWindowTextW(h,title.c_str());sync();}
    void sync(){auto it=selected();bool device=it&&it->kind==2&&!it->instance.empty(),local=target.machine.empty();
        SendMessageW(tool,TB_ENABLEBUTTON,CmdProperties,device);SendMessageW(tool,TB_ENABLEBUTTON,CmdUpdate,device&&local);
        SendMessageW(tool,TB_ENABLEBUTTON,CmdUninstall,device&&local);SendMessageW(tool,TB_ENABLEBUTTON,CmdDisable,device&&local&&(it->disabled||canDisable(it->instance)));
        SendMessageW(tool,TB_ENABLEBUTTON,CmdBack,at>0);SendMessageW(tool,TB_ENABLEBUTTON,CmdForward,at+1<history.size());
        SendMessageW(status,SB_SETTEXTW,0,LPARAM(L""));}
    void properties(){auto it=selected();if(!it||it->kind!=2||it->instance.empty())return;Text keep=it->instance;
        if(showDeviceProperties(h,keep))rebuild(keep);}
    void act(int id){auto it=selected();Text inst=it?it->instance:Text{},name=it?it->label:Text{};
        switch(id){
        case CmdExit:DestroyWindow(h);return;
        case CmdProperties:properties();return;
        case CmdScan:{HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));rescanDevices();SetCursor(old);rebuild();return;}
        case CmdUpdate:if(!inst.empty()&&showUpdateDriver(h,inst))rebuild(inst);return;
        case CmdDisable:if(it&&it->disabled){act(CmdEnable);return;}
            if(!inst.empty()&&MessageBoxW(h,L"Disabling this device will cause it to stop functioning.\nDo you really want to disable it?",name.c_str(),MB_YESNO|MB_ICONWARNING)==IDYES){
                if(setDeviceEnabled(inst,false))MessageBoxW(h,L"Your hardware settings have changed. You must restart your computer for these changes to take effect.",L"System Settings Change",MB_OK|MB_ICONINFORMATION);rebuild(inst);}return;
        case CmdEnable:if(!inst.empty()){if(setDeviceEnabled(inst,true))MessageBoxW(h,L"Your hardware settings have changed. You must restart your computer for these changes to take effect.",L"System Settings Change",MB_OK|MB_ICONINFORMATION);rebuild(inst);}return;
        case CmdUninstall:if(!inst.empty()&&showUninstall(h,inst,name))rebuild();return;
        case CmdAddDrivers:if(showAddDrivers(h))rebuild();return;
        case CmdLegacy:startSystemTool(L"hdwwiz.exe",L"");return;
        case CmdPrinters:startSystemTool(L"control.exe",L"printers");return;
        case CmdHelp:case CmdHelpTopics:MessageBoxW(h,L"Device Manager lists the hardware installed on this computer. Select a device and use the Action menu to update its driver, disable or uninstall it, or open its properties.",L"Device Manager Help",MB_OK|MB_ICONINFORMATION);return;
        case CmdAbout:ShellAboutW(h,L"Device Manager",nullptr,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)));return;
        case CmdHidden:hidden=!hidden;rebuild();return;
        case CmdCustomize:customize();return;
        case CmdBack:case CmdForward:if((id==CmdBack&&at>0)||(id==CmdForward&&at+1<history.size())){at+=id==CmdBack?size_t(-1):1;navigating=true;select(history[at]);navigating=false;sync();}return;}
        if(id>=CmdViewFirst&&id<CmdViewFirst+8){view=View(id-CmdViewFirst);rebuild();}}
    bool navigating=false;
    void select(const Text& key){for(size_t i=0;i<items.size();++i)if((items[i].instance.empty()?items[i].label:items[i].instance)==key){TreeView_SelectItem(tree,handles[i]);TreeView_EnsureVisible(tree,handles[i]);return;}}
    void remember(){auto it=selected();if(!it||navigating)return;Text key=it->instance.empty()?it->label:it->instance;if(at<history.size()&&history[at]==key)return;
        if(!history.empty())history.resize(at+1);history.push_back(key);at=history.size()-1;}
    struct Parts{bool toolbar,status;};
    static INT_PTR CALLBACK customizeProc(HWND d,UINT m,WPARAM w,LPARAM l){auto p=reinterpret_cast<Parts*>(GetWindowLongPtrW(d,DWLP_USER));
        if(m==WM_INITDIALOG){SetWindowLongPtrW(d,DWLP_USER,l);p=reinterpret_cast<Parts*>(l);CheckDlgButton(d,4802,BST_CHECKED);CheckDlgButton(d,4807,BST_CHECKED);CheckDlgButton(d,4808,BST_CHECKED);
            CheckDlgButton(d,4803,p->toolbar?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(d,4804,p->status?BST_CHECKED:BST_UNCHECKED);return TRUE;}
        if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){p->toolbar=IsDlgButtonChecked(d,4803)==BST_CHECKED;p->status=IsDlgButtonChecked(d,4804)==BST_CHECKED;EndDialog(d,IDOK);return TRUE;}
        return FALSE;}
    void customize(){Parts p{showToolbar,showStatus};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(48),h,customizeProc,LPARAM(&p));
        showToolbar=p.toolbar;showStatus=p.status;layout();}
    LRESULT dispatch(UINT m,WPARAM w,LPARAM l){
        switch(m){
        case WM_CREATE:init();return 0;
        case WM_SIZE:layout();return 0;
        case WM_SETFOCUS:SetFocus(tree);return 0;
        case WM_INITMENUPOPUP:{HMENU menu=HMENU(w);
            if(GetMenuItemID(menu,0)==CmdViewFirst||GetMenuState(menu,CmdHidden,MF_BYCOMMAND)!=UINT(-1)){
                CheckMenuRadioItem(menu,CmdViewFirst,CmdViewFirst+7,CmdViewFirst+int(view),MF_BYCOMMAND);CheckMenuItem(menu,CmdHidden,MF_BYCOMMAND|(hidden?MF_CHECKED:MF_UNCHECKED));}
            else if(GetSubMenu(GetMenu(h),1)==menu)fillAction(menu,false);return 0;}
        case WM_MENUSELECT:{UINT id=LOWORD(w);Text help;if(id>=CmdViewFirst&&id<CmdViewFirst+8)help=viewHelp[id-CmdViewFirst];
            else if(id==CmdUpdate)help=L"Launches the Update Driver Wizard for the selected device.";else if(id==CmdScan)help=L"Scans for changed or new Plug and Play devices.";
            else if(id==CmdProperties)help=L"Opens property sheet for the current selection.";else if(id==CmdUninstall)help=L"Uninstalls the driver for the selected device.";
            else if(id==CmdDisable)help=L"Disables the selected device.";else if(id==CmdEnable)help=L"Enables the selected device.";else if(id==CmdHidden)help=L"Displays legacy devices and devices that are no longer installed.";
            SendMessageW(status,SB_SETTEXTW,0,LPARAM(help.c_str()));return 0;}
        case WM_CONTEXTMENU:if(HWND(w)==tree){POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                if(p.x==-1&&p.y==-1){RECT r{};if(TreeView_GetItemRect(tree,TreeView_GetSelection(tree),&r,TRUE)){p={r.left,r.bottom};ClientToScreen(tree,&p);}}
                else{TVHITTESTINFO hit{};hit.pt=p;ScreenToClient(tree,&hit.pt);if(HTREEITEM t=TreeView_HitTest(tree,&hit))TreeView_SelectItem(tree,t);}
                HMENU menu=CreatePopupMenu();fillAction(menu,true);int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,h,nullptr);DestroyMenu(menu);if(cmd)act(cmd);return 0;}break;
        case WM_COMMAND:act(LOWORD(w));return 0;
        case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
            if(n->idFrom==TreeId&&n->code==TVN_SELCHANGEDW){remember();sync();return 0;}
            if(n->idFrom==TreeId&&(n->code==NM_DBLCLK||n->code==NM_RETURN)){auto it=selected();if(it&&it->kind==2&&!it->instance.empty()){properties();return 1;}return 0;}
            if(n->idFrom==TreeId&&n->code==TVN_KEYDOWN){auto k=reinterpret_cast<NMTVKEYDOWN*>(l);if(k->wVKey==VK_DELETE){act(CmdUninstall);return 1;}return 0;}
            if(n->code==TTN_GETDISPINFOW)return 0;
            return 0;}
        case WM_DEVICECHANGE:if(w==0x0007/*DBT_DEVNODES_CHANGED*/)SetTimer(h,1,1000,nullptr);return TRUE;
        case WM_TIMER:KillTimer(h,1);rebuild();return 0;
        case WM_DESTROY:if(haveImages)SetupDiDestroyClassImageList(&images);PostQuitMessage(0);return 0;}
        return DefWindowProcW(h,m,w,l);}
};
}
int showDeviceManager(Target target){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_TREEVIEW_CLASSES|ICC_BAR_CLASSES|ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&cc);
    Window app(std::move(target));WNDCLASSW wc{};wc.lpfnWndProc=Window::proc;wc.hInstance=GetModuleHandleW(nullptr);wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=HBRUSH(COLOR_BTNFACE+1);wc.lpszClassName=L"Orosi.DeviceManager";
    wincheck(RegisterClassW(&wc)!=0,L"Register Device Manager window");
    HWND h=CreateWindowW(wc.lpszClassName,L"Device Manager",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,780,570,nullptr,nullptr,wc.hInstance,&app);
    wincheck(h!=nullptr,L"Create Device Manager window");ShowWindow(h,SW_SHOWNORMAL);
    ACCEL keys[]={{FVIRTKEY,VK_F5,CmdScan},{FVIRTKEY|FALT,VK_RETURN,CmdProperties},{FVIRTKEY|FALT,VK_LEFT,CmdBack},{FVIRTKEY|FALT,VK_RIGHT,CmdForward}};
    HACCEL accel=CreateAcceleratorTableW(keys,int(std::size(keys)));MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){if(accel&&TranslateAcceleratorW(h,accel,&msg))continue;TranslateMessage(&msg);DispatchMessageW(&msg);}
    if(accel)DestroyAcceleratorTable(accel);return int(msg.wParam);}
}
