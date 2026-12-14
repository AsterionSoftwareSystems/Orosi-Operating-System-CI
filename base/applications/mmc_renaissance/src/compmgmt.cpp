// SPDX-License-Identifier: GPL-3.0-or-later
// Computer Management (Orosi): the Windows 11 frame pieces of compmgmt.msc. The console window (window.cpp) owns the
// tree and the results; this file draws the Actions pane, builds the toolbar, the tree icons and the frame dialogs.
#include "compmgmt.hpp"
#include "certmgr.hpp"
#include "certmgr.hpp"
#include <shellapi.h>
#include <windowsx.h>
#include <commdlg.h>
#include <algorithm>
#include <vector>
#include <cwchar>
namespace orosi::compmgmt {
namespace {
constexpr UINT SetItems=WM_APP+41;
struct Pane{HWND h{};HFONT font{};std::vector<ActionItem> items;int hot=-1;UINT dpi=96;};
int px(const Pane& p,int n){return MulDiv(n,int(p.dpi),96);}
int rowHeight(const Pane& p,const ActionItem& it){return it.kind==1?px(p,9):px(p,24);}
void triangle(HDC dc,int cx,int cy,int s,bool up){POINT pts[3];if(up){pts[0]={cx-s,cy+s/2};pts[1]={cx+s,cy+s/2};pts[2]={cx,cy-s/2};}else{pts[0]={cx-s/2,cy-s};pts[1]={cx-s/2,cy+s};pts[2]={cx+s/2,cy};}
    HBRUSH b=GetSysColorBrush(COLOR_WINDOWTEXT);auto ob=SelectObject(dc,b);HPEN pen=CreatePen(PS_SOLID,1,GetSysColor(COLOR_WINDOWTEXT));auto op=SelectObject(dc,pen);Polygon(dc,pts,3);SelectObject(dc,op);SelectObject(dc,ob);DeleteObject(pen);}
void paint(Pane& p){PAINTSTRUCT ps{};HDC dc=BeginPaint(p.h,&ps);RECT r{};GetClientRect(p.h,&r);FillRect(dc,&r,GetSysColorBrush(COLOR_WINDOW));
    LOGFONTW lf{};HFONT bold=nullptr;if(p.font&&GetObjectW(p.font,sizeof(lf),&lf)){lf.lfWeight=FW_BOLD;bold=CreateFontIndirectW(&lf);}
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,GetSysColor(COLOR_WINDOWTEXT));
    int head=px(p,24);RECT band{0,0,r.right,head};FillRect(dc,&band,GetSysColorBrush(COLOR_BTNFACE));
    SelectObject(dc,bold?bold:p.font);RECT t=band;t.left=px(p,4);DrawTextW(dc,L"Actions",-1,&t,DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_NOPREFIX);
    SelectObject(dc,p.font);int y=head;HBRUSH blue=CreateSolidBrush(RGB(204,232,255)),hover=CreateSolidBrush(RGB(229,243,255));
    for(size_t i=0;i<p.items.size();++i){auto& it=p.items[i];int rh=rowHeight(p,it);RECT row{0,y,r.right,y+rh};
        if(it.kind==1){HPEN pen=CreatePen(PS_SOLID,1,GetSysColor(COLOR_BTNSHADOW));auto old=SelectObject(dc,pen);MoveToEx(dc,px(p,28),y+rh/2,nullptr);LineTo(dc,r.right-px(p,4),y+rh/2);SelectObject(dc,old);DeleteObject(pen);y+=rh;continue;}
        if(it.kind==2){FillRect(dc,&row,blue);t=row;t.left=px(p,4);t.right-=px(p,18);DrawTextW(dc,it.text.c_str(),-1,&t,DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_NOPREFIX|DT_END_ELLIPSIS);
            triangle(dc,r.right-px(p,12),y+rh/2,px(p,4),true);y+=rh;continue;}
        if(int(i)==p.hot)FillRect(dc,&row,hover);
        Text plain;for(wchar_t c:it.text)if(c!=L'&')plain+=c;t=row;t.left=px(p,28);t.right-=px(p,16);DrawTextW(dc,plain.c_str(),-1,&t,DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_END_ELLIPSIS|DT_NOPREFIX);
        if(it.id==MoreActions)triangle(dc,r.right-px(p,10),y+rh/2,px(p,4),false);
        y+=rh;}
    DeleteObject(blue);DeleteObject(hover);if(bold)DeleteObject(bold);EndPaint(p.h,&ps);}
int hit(const Pane& p,int y){int top=px(p,24);for(size_t i=0;i<p.items.size();++i){int rh=rowHeight(p,p.items[i]);if(y>=top&&y<top+rh)return p.items[i].kind==0?int(i):-1;top+=rh;}return -1;}
LRESULT CALLBACK paneProc(HWND h,UINT m,WPARAM w,LPARAM l){auto p=reinterpret_cast<Pane*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    switch(m){
    case WM_NCCREATE:{p=new Pane;p->h=h;p->dpi=GetDpiForWindow(h);SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));return TRUE;}
    case WM_NCDESTROY:delete p;SetWindowLongPtrW(h,GWLP_USERDATA,0);return 0;
    case WM_SETFONT:if(p){p->font=reinterpret_cast<HFONT>(w);InvalidateRect(h,nullptr,TRUE);}return 0;
    case WM_GETFONT:return reinterpret_cast<LRESULT>(p?p->font:nullptr);
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:if(p)paint(*p);return 0;
    case WM_DPICHANGED_AFTERPARENT:if(p){p->dpi=GetDpiForWindow(h);InvalidateRect(h,nullptr,TRUE);}return 0;
    case WM_MOUSEMOVE:if(p){int i=hit(*p,GET_Y_LPARAM(l));if(i!=p->hot){p->hot=i;InvalidateRect(h,nullptr,FALSE);}TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};TrackMouseEvent(&tme);}return 0;
    case WM_MOUSELEAVE:if(p&&p->hot!=-1){p->hot=-1;InvalidateRect(h,nullptr,FALSE);}return 0;
    case WM_LBUTTONDOWN:if(p){int i=hit(*p,GET_Y_LPARAM(l));if(i>=0)PostMessageW(GetParent(h),WM_COMMAND,MAKEWPARAM(p->items[size_t(i)].id,0),reinterpret_cast<LPARAM>(h));}return 0;
    case SetItems:if(p){p->items=*reinterpret_cast<const std::vector<ActionItem>*>(l);p->hot=-1;InvalidateRect(h,nullptr,TRUE);}return 0;
    }return DefWindowProcW(h,m,w,l);}
// shell32 icon resources (shresdef.h ids): the shell icons of Orosi, until Forma brings the console set
HICON stock(int resource,int cx){
    static HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_AS_DATAFILE);
    if(resource>0&&shell)if(auto i=static_cast<HICON>(LoadImageW(shell,MAKEINTRESOURCEW(resource),IMAGE_ICON,cx,cx,LR_DEFAULTCOLOR)))return i;
    return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,cx,cx,LR_DEFAULTCOLOR));}
Text osVersion(){RTL_OSVERSIONINFOW v{};v.dwOSVersionInfoSize=sizeof(v);
    using Fn=LONG(NTAPI*)(PRTL_OSVERSIONINFOW);auto fn=reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion")));
    if(!fn||fn(&v)<0)return L"";return std::to_wstring(v.dwMajorVersion)+L"."+std::to_wstring(v.dwMinorVersion)+L"."+std::to_wstring(v.dwBuildNumber);}
Text wmiVersion(){Text file=systemPath(L"wbem\\wbemprox.dll");DWORD handle=0,size=GetFileVersionInfoSizeW(file.c_str(),&handle);
    if(size){std::vector<BYTE> data(size);VS_FIXEDFILEINFO* info=nullptr;UINT len=0;
        if(GetFileVersionInfoW(file.c_str(),0,size,data.data())&&VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&info),&len)&&info&&len>=sizeof(*info))
            return std::to_wstring(HIWORD(info->dwFileVersionMS))+L"."+std::to_wstring(LOWORD(info->dwFileVersionMS))+L"."+std::to_wstring(HIWORD(info->dwFileVersionLS))+L"."+std::to_wstring(LOWORD(info->dwFileVersionLS));}
    return osVersion();}
Text servicePack(){RTL_OSVERSIONINFOW v{};v.dwOSVersionInfoSize=sizeof(v);using Fn=LONG(NTAPI*)(PRTL_OSVERSIONINFOW);
    auto fn=reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlGetVersion")));if(fn&&fn(&v)>=0&&v.szCSDVersion[0])return v.szCSDVersion;return L"None";}
Text registryText(HKEY root,const wchar_t* key,const wchar_t* value){wchar_t buf[512]{};DWORD n=sizeof(buf);
    if(RegGetValueW(root,key,value,RRF_RT_REG_SZ,nullptr,buf,&n)==ERROR_SUCCESS)return buf;return L"";}
Text computerName(const Target& t){if(!t.machine.empty())return t.machine;wchar_t name[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(name,&n);return name;}
INT_PTR CALLBACK wmiProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){auto t=reinterpret_cast<const Target*>(l);Text name=computerName(*t);
        SetDlgItemTextW(h,60,(L"Successfully connected to: "+(t->machine.empty()?Text(L"<local computer>"):name)).c_str());
        SetDlgItemTextW(h,61,registryText(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",L"ProcessorNameString").c_str());
        Text product=registryText(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",L"ProductName");
        SetDlgItemTextW(h,62,(product.empty()?Text(L"Orosi"):product).c_str());SetDlgItemTextW(h,63,osVersion().c_str());SetDlgItemTextW(h,64,servicePack().c_str());
        SetDlgItemTextW(h,65,wmiVersion().c_str());SetDlgItemTextW(h,66,systemPath(L"wbem").c_str());return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(h,LOWORD(w));return TRUE;}
    return FALSE;}
INT_PTR CALLBACK selectProc(HWND h,UINT m,WPARAM w,LPARAM l){auto name=reinterpret_cast<Text*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);name=reinterpret_cast<Text*>(l);CheckRadioButton(h,50,51,name->empty()?50:51);SetDlgItemTextW(h,52,name->c_str());EnableWindow(GetDlgItem(h,52),!name->empty());
        SendDlgItemMessageW(h,52,EM_SETLIMITTEXT,255,0);SetFocus(GetDlgItem(h,name->empty()?50:52));return FALSE;}
    if(m==WM_COMMAND){int id=LOWORD(w);
        if(id==50||id==51){EnableWindow(GetDlgItem(h,52),id==51);return TRUE;}
        if(id==IDOK){Text v;if(IsDlgButtonChecked(h,51)==BST_CHECKED){wchar_t buf[256]{};GetDlgItemTextW(h,52,buf,256);v=buf;
                if(!v.empty()&&!validMachine(v)){MessageBoxW(h,L"The computer name is not valid.",L"Select Computer",MB_ICONWARNING);return TRUE;}}
            if(name)*name=v;EndDialog(h,IDOK);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    return FALSE;}
INT_PTR CALLBACK optionsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);int a=*reinterpret_cast<int*>(l);CheckRadioButton(h,60,62,60+std::clamp(a,0,2));return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){auto a=reinterpret_cast<int*>(GetWindowLongPtrW(h,DWLP_USER));for(int i=0;i<3;++i)if(IsDlgButtonChecked(h,60+i)==BST_CHECKED)*a=i;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
INT_PTR CALLBACK customizeProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);auto v=reinterpret_cast<ViewOptions*>(l);
        CheckDlgButton(h,70,v->tree?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,71,BST_CHECKED);CheckDlgButton(h,72,v->toolbar?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(h,73,v->status?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,76,v->actions?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,77,BST_CHECKED);CheckDlgButton(h,78,BST_CHECKED);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){auto v=reinterpret_cast<ViewOptions*>(GetWindowLongPtrW(h,DWLP_USER));
        v->tree=IsDlgButtonChecked(h,70)==BST_CHECKED;v->toolbar=IsDlgButtonChecked(h,72)==BST_CHECKED;v->status=IsDlgButtonChecked(h,73)==BST_CHECKED;v->actions=IsDlgButtonChecked(h,76)==BST_CHECKED;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
struct Columns{HWND list;std::vector<std::pair<Text,bool>> names;}; // name, shown
INT_PTR CALLBACK columnsProc(HWND h,UINT m,WPARAM w,LPARAM l){auto c=reinterpret_cast<Columns*>(GetWindowLongPtrW(h,DWLP_USER));
    auto fill=[&](){SendDlgItemMessageW(h,80,LB_RESETCONTENT,0,0);SendDlgItemMessageW(h,81,LB_RESETCONTENT,0,0);
        for(size_t i=0;i<c->names.size();++i){int idx=int(SendDlgItemMessageW(h,c->names[i].second?81:80,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(c->names[i].first.c_str())));SendDlgItemMessageW(h,c->names[i].second?81:80,LB_SETITEMDATA,idx,LPARAM(i));}};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);c=reinterpret_cast<Columns*>(l);fill();return TRUE;}
    if(m==WM_COMMAND&&c){int id=LOWORD(w);
        if(id==82||id==83){int box=id==82?80:81;int sel=int(SendDlgItemMessageW(h,box,LB_GETCURSEL,0,0));if(sel<0)return TRUE;size_t i=size_t(SendDlgItemMessageW(h,box,LB_GETITEMDATA,sel,0));
            if(i<c->names.size()){if(id==83&&std::count_if(c->names.begin(),c->names.end(),[](auto& n){return n.second;})<=1){MessageBoxW(h,L"At least one column must be displayed.",L"Modify Columns",MB_ICONINFORMATION);return TRUE;}c->names[i].second=id==82;fill();}return TRUE;}
        if(id==IDOK){EndDialog(h,IDOK);return TRUE;}if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    return FALSE;}
}
bool frame(const Snapin& entry){return entry.id==Module::Computer||entry.id==Module::Certificates;}
HMENU frameMenu(){return LoadMenuW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(141));}
HWND createToolbar(HWND parent,int id,bool actionsButton,bool editButtons){
    HWND tb=CreateWindowExW(0,TOOLBARCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|TBSTYLE_FLAT|TBSTYLE_TOOLTIPS|CCS_NODIVIDER|CCS_NORESIZE|CCS_NOPARENTALIGN,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
    if(!tb)return nullptr;SendMessageW(tb,TB_BUTTONSTRUCTSIZE,sizeof(TBBUTTON),0);SendMessageW(tb,TB_SETBITMAPSIZE,0,MAKELPARAM(16,16));
    int hist=int(SendMessageW(tb,TB_LOADIMAGES,IDB_HIST_SMALL_COLOR,reinterpret_cast<LPARAM>(HINST_COMMCTRL)));
    int view=int(SendMessageW(tb,TB_LOADIMAGES,IDB_VIEW_SMALL_COLOR,reinterpret_cast<LPARAM>(HINST_COMMCTRL)));
    int std_=int(SendMessageW(tb,TB_LOADIMAGES,IDB_STD_SMALL_COLOR,reinterpret_cast<LPARAM>(HINST_COMMCTRL)));
    auto b=[](int image,int cmd,BYTE style){TBBUTTON t{};t.iBitmap=image;t.idCommand=cmd;t.fsState=TBSTATE_ENABLED;t.fsStyle=style;return t;};
    std::vector<TBBUTTON> buttons{b(hist+HIST_BACK,Back,BTNS_BUTTON),b(hist+HIST_FORWARD,Forward,BTNS_BUTTON),b(0,0,BTNS_SEP),b(view+VIEW_PARENTFOLDER,Up,BTNS_BUTTON),b(view+VIEW_LIST,ShowTree,BTNS_BUTTON)};
    if(editButtons)for(auto t:{b(0,0,BTNS_SEP),b(std_+STD_CUT,certmgr::Cut,BTNS_BUTTON),b(std_+STD_COPY,certmgr::Copy,BTNS_BUTTON),b(0,0,BTNS_SEP),b(std_+STD_DELETE,certmgr::Delete,BTNS_BUTTON),b(std_+STD_PROPERTIES,certmgr::Properties,BTNS_BUTTON)})buttons.push_back(t); // the certificates console, as Windows
    for(auto t:{b(0,0,BTNS_SEP),b(std_+STD_COPY,ExportList,BTNS_BUTTON),b(0,0,BTNS_SEP),b(std_+STD_HELP,HelpTopics,BTNS_BUTTON)})buttons.push_back(t);if(actionsButton)buttons.push_back(b(std_+STD_PROPERTIES,ShowActions,BTNS_BUTTON));
    SendMessageW(tb,TB_ADDBUTTONSW,buttons.size(),reinterpret_cast<LPARAM>(buttons.data()));SendMessageW(tb,TB_AUTOSIZE,0,0);return tb;}
HWND createActionsPane(HWND parent,int id){
    static bool registered=false;if(!registered){WNDCLASSW wc{};wc.lpfnWndProc=paneProc;wc.hInstance=GetModuleHandleW(nullptr);wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=L"Orosi.ActionsPane";wc.style=CS_HREDRAW|CS_VREDRAW;registered=RegisterClassW(&wc)!=0;}
    return CreateWindowExW(0,L"Orosi.ActionsPane",L"Actions",WS_CHILD|WS_VISIBLE|WS_BORDER,0,0,1,1,parent,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);}
void setActions(HWND pane,const std::vector<ActionItem>& items){if(pane)SendMessageW(pane,SetItems,0,reinterpret_cast<LPARAM>(&items));}
NodeKind kindOf(const std::vector<NavNode>& nav,size_t i){auto& n=nav[i];if(!n.snapin)return NodeKind::None;
    if(n.snapin->id==Module::Certificates)return n.parent<0?NodeKind::Certificates:NodeKind::Folder; // certmgr: the root, then store folders
    if(n.snapin->id==Module::Computer){if(n.parent<0)return NodeKind::Computer;if(n.title==L"System Tools")return NodeKind::Tools;if(n.title==L"Storage")return NodeKind::Storage;
        if(n.title==L"Services and Applications")return NodeKind::Applications;if(n.title==L"WMI Control")return NodeKind::Wmi;return NodeKind::Folder;}
    bool top=n.parent>=0&&nav[size_t(n.parent)].snapin&&nav[size_t(n.parent)].snapin->id==Module::Computer;
    if(top)switch(n.snapin->id){case Module::Tasks:return NodeKind::Tasks;case Module::Events:return NodeKind::Events;case Module::Shares:return NodeKind::Shares;case Module::Users:return NodeKind::Users;
        case Module::Performance:return NodeKind::Performance;case Module::Devices:return NodeKind::Devices;case Module::Disks:return NodeKind::Disks;case Module::Services:return NodeKind::Services;default:return NodeKind::Folder;}
    static const GUID none{};return IsEqualGUID(n.classGuid,none)?NodeKind::Folder:NodeKind::None;}
HICON nodeIcon(NodeKind k,int cx){switch(k){ // IDI_SHELL_MY_COMPUTER 16, SETTINGS_FOLDER 148, RECENT_DOCUMENTS 21, MY_DOCUMENTS 235, SHARED_FOLDER 267, USERS 269, NETWORK_CHART 176, PRINTER_MOUSE 272, DRIVE 9, PROGRAMS_FOLDER 20, CONTROL_PANEL 22, VIEW_SETTINGS 177, FOLDER 4
    case NodeKind::Computer:return stock(16,cx);case NodeKind::Tools:return stock(148,cx);case NodeKind::Tasks:return stock(21,cx);case NodeKind::Events:return stock(235,cx);
    case NodeKind::Shares:return stock(267,cx);case NodeKind::Users:return stock(269,cx);case NodeKind::Performance:return stock(176,cx);case NodeKind::Devices:return stock(272,cx);
    case NodeKind::Storage:case NodeKind::Disks:return stock(9,cx);case NodeKind::Applications:return stock(20,cx);case NodeKind::Services:return stock(22,cx);case NodeKind::Wmi:return stock(177,cx);
    case NodeKind::Certificates:case NodeKind::Certificate:return certmgr::icon(0,cx);case NodeKind::Crl:return certmgr::icon(1,cx);
    case NodeKind::Folder:return stock(4,cx);default:return stock(-1,cx);}}
Text nodeType(const NavNode& n){if(!n.snapin||n.snapin->id==Module::Computer)return L"";return n.snapin->id==Module::Users||n.snapin->id==Module::Shares||n.snapin->id==Module::Devices?L"Extension Snap-in":n.title;}
Text nodeDescription(const Text& t){
    if(t==L"Shared Folders")return L"Displays shared folders, current sessions and open files.";if(t==L"Local Users and Groups")return L"Manages Local Users and Groups.";
    if(t==L"Performance")return L"Performance";if(t==L"Device Manager")return L"View and update your device hardware settings and driver software.";
    if(t==L"Disk Management")return L"Disk Management";if(t==L"Services")return L"Starts, stops, and configures Windows services.";if(t==L"WMI Control")return L"Configures and controls the Windows Management Instrumentation (WMI) service.";
    return L"";}
Text wmiDescription(){return L"Windows Management Instrumentation (WMI)\r\n\r\nConfigures and controls the Windows Management Instrumentation (WMI) service.";}
const wchar_t* hint(int id){switch(id){
    case 200:return L"Refreshes the current selection.";case 201:return L"Opens the properties dialog box for the current selection.";case 203:return L"Manage a different computer";case 209:return L"Exits this console.";
    case ExportList:return L"Exports the current list to a file";case HelpTopics:return L"Displays Help for the current selection";case Options:return L"Changes options for this console.";
    case AboutConsole:case AboutModule:return L"Displays program information, version number, and copyright.";case AddRemoveColumns:return L"Opens a dialog box in which you can modify the columns in result pane.";
    case ViewLarge:return L"Displays items by using large icons.";case ViewSmall:return L"Displays items by using small icons.";case ViewList:return L"Displays items in a list.";case ViewDetail:return L"Displays information about each item in the window.";
    case Customize:return L"Customizes the view.";case WmiProperties:return L"Opens the properties dialog box for the current selection.";default:return L"";}}
const wchar_t* tooltip(int id){switch(id){case Back:return L"Back";case Forward:return L"Forward";case Up:return L"Up one level";case ShowTree:return L"Show/Hide Console Tree";case ExportList:return L"Export List";
    case HelpTopics:return L"Help";case ShowActions:return L"Show/Hide Action Pane";default:return L"";}}
bool selectComputerDialog(HWND owner,Text& machine){Text v=machine;if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(142),owner,selectProc,reinterpret_cast<LPARAM>(&v))!=IDOK)return false;machine=v;return true;}
void wmiPropertiesDialog(HWND owner,const Target& t){DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(140),owner,wmiProc,reinterpret_cast<LPARAM>(&t));}
bool optionsDialog(HWND owner,int& appearance){int a=appearance;if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(143),owner,optionsProc,reinterpret_cast<LPARAM>(&a))!=IDOK)return false;appearance=a;return true;}
bool customizeDialog(HWND owner,ViewOptions& v){ViewOptions copy=v;if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(145),owner,customizeProc,reinterpret_cast<LPARAM>(&copy))!=IDOK)return false;v=copy;return true;}
bool columnsDialog(HWND owner,HWND list){HWND header=ListView_GetHeader(list);int n=header?Header_GetItemCount(header):0;if(n<=0)return false;Columns c{list,{}};
    for(int i=0;i<n;++i){wchar_t name[128]{};LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.pszText=name;col.cchTextMax=128;ListView_GetColumn(list,i,&col);c.names.push_back({name,col.cx>0});}
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(144),owner,columnsProc,reinterpret_cast<LPARAM>(&c))!=IDOK)return false;
    for(int i=0;i<n;++i){int cx=ListView_GetColumnWidth(list,i);if(c.names[size_t(i)].second&&cx<=0)ListView_SetColumnWidth(list,i,MulDiv(120,int(GetDpiForWindow(list)),96));else if(!c.names[size_t(i)].second&&cx>0)ListView_SetColumnWidth(list,i,0);}
    return true;}
void helpTopics(HWND owner,const wchar_t* module){
    Text text=L"Computer Management manages this computer or a remote one from one console: System Tools (Task Scheduler, Event Viewer, Shared Folders, Local Users and Groups, Performance, Device Manager), "
        L"Storage (Disk Management) and Services and Applications (Services, WMI Control).\r\n\r\nSelect a node in the console tree; its actions are in the Action menu and in the Actions pane.";
    if(module&&wcscmp(module,L"Computer Management"))text=Text(module)+L": select an item in the results and open its actions from the Action menu or the Actions pane.\r\n\r\n"+text;
    MessageBoxW(owner,text.c_str(),L"Computer Management",MB_ICONINFORMATION);}
void about(HWND owner,const wchar_t* module){Text text=module?Text(module)+L" runs on the Orosi management console in the Windows layout.":Text(L"The native management console of Orosi.");ShellAboutW(owner,module?module:L"Orosi Management Console",text.c_str(),LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)));}
void exportList(HWND owner,HWND list){
    wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrDefExt=L"txt";
    of.lpstrFilter=L"Text (Tab Delimited) (*.txt)\0*.txt\0Text (Comma Delimited) (*.csv)\0*.csv\0Unicode Text (Tab Delimited) (*.txt)\0*.txt\0Unicode Text (Comma Delimited) (*.csv)\0*.csv\0";
    of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;of.lpstrTitle=L"Export List";if(!GetSaveFileNameW(&of))return;
    bool comma=of.nFilterIndex==2||of.nFilterIndex==4,unicode=of.nFilterIndex>=3;wchar_t sep=comma?L',':L'\t';
    HWND header=ListView_GetHeader(list);int cols=header?Header_GetItemCount(header):0,rows=ListView_GetItemCount(list);Text out;
    auto cell=[&](const Text& s){if(comma&&(s.find(L',')!=Text::npos||s.find(L'"')!=Text::npos)){Text q=L"\"";for(wchar_t c:s){if(c==L'"')q+=L'"';q+=c;}return q+L"\"";}return s;};
    for(int c=0;c<cols;++c){wchar_t name[128]{};LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.pszText=name;col.cchTextMax=128;ListView_GetColumn(list,c,&col);if(col.cx<=0)continue;out+=(out.empty()||out.back()==L'\n'?L"":Text(1,sep))+cell(name);}
    out+=L"\r\n";
    for(int r=0;r<rows;++r){bool first=true;for(int c=0;c<cols;++c){if(ListView_GetColumnWidth(list,c)<=0)continue;wchar_t text[1024]{};ListView_GetItemText(list,r,c,text,1024);if(!first)out+=sep;first=false;out+=cell(text);}out+=L"\r\n";}
    if(unicode){Text bom(1,wchar_t(0xfeff));bom+=out;saveBytes(path,bom.data(),bom.size()*sizeof(wchar_t));}
    else{int n=WideCharToMultiByte(CP_UTF8,0,out.c_str(),int(out.size()),nullptr,0,nullptr,nullptr);std::string bytes(size_t(std::max(n,0)),'\0');if(n>0)WideCharToMultiByte(CP_UTF8,0,out.c_str(),int(out.size()),bytes.data(),n,nullptr,nullptr);saveBytes(path,bytes.data(),bytes.size());}}
}
