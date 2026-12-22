#include <windowsx.h>
#include "console.hpp"
#include "compmgmt.hpp"
#include "certmgr.hpp"
#include "cpu_chart.hpp"
#include "disk_ops.hpp"
#include "admx.hpp"
#include "event_views.hpp"
#include "gp_dialogs.hpp"
#include "secpol.hpp"
#include "lusrmgr.hpp"
#include <commctrl.h>
#include <setupapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <initguid.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <optional>
namespace orosi {
namespace {
enum Id {Tree=100,List,Search,Status,FilterLabel,Refresh=200,Properties,Editor,Connect,Local,Copy,Start,Stop,Open,Exit,ThemeSystem,ThemeLight,ThemeDark,MachineCerts,SaveConsole,InspectDocument,ReadPermissions,EnableTask,DisableTask,SelectChannel,LiveEvents,ImportCert,ExportCert,PauseService=240,ResumeService,RestartService,UninstallDev,HiddenDevices,ByConnection,SharePerms,StopShare,DeleteCert=254,ExportPfx,ImportPfx,CreateTaskDialog=257,ExportTaskFile,RunningTasks,CreateBasicTask=263,ToggleTaskHistory,FilterLog=280,ClearFilter,CreateView,ImportView,ExportView,DeleteView,EditView,OpenSavedLog,SaveAllAs,ClearLog,LogProps,ServiceHelp=296};
constexpr UINT Ready=WM_APP+1;
struct Job{Module mode;Target target;unsigned serial;Text securityItem;};
struct Response{Rows rows;Text error,securityItem,descriptor;};
struct Worker{
    std::mutex lock;std::condition_variable cv;std::optional<Job> job;std::optional<Response> result;
    HWND hwnd{};bool quit=false;std::atomic<unsigned> serial{0};
    void run(){
        HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        for(;;){std::unique_lock guard(lock);cv.wait(guard,[&]{return quit||job.has_value();});if(quit)break;
            auto work=std::move(*job);job.reset();guard.unlock();Response reply;
            try{checked(init,L"Initialize provider apartment");reply.securityItem=work.securityItem;if(reply.securityItem.empty())reply.rows=inspect(work.mode,work.target,[&]{return serial!=work.serial;});else reply.descriptor=permissions(work.mode,work.target,work.securityItem);}
            catch(const Failure& e){reply.error=describe(e);}catch(...){reply.error=L"Provider failed to complete.";}
            guard.lock();if(!quit&&serial==work.serial){result=std::move(reply);PostMessageW(hwnd,Ready,work.serial,0);}
        }
        if(SUCCEEDED(init))CoUninitialize();
    }
};
Text caption(HWND c){int n=GetWindowTextLengthW(c);Text s(n+1,L'\0');s.resize(GetWindowTextW(c,s.data(),n+1));return s;}
INT_PTR CALLBACK targetDialog(HWND h,UINT m,WPARAM wp,LPARAM lp){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,lp);SetDlgItemTextW(h,50,reinterpret_cast<Text*>(lp)->c_str());SendDlgItemMessageW(h,50,EM_SETLIMITTEXT,253,0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(wp)==IDOK){auto s=caption(GetDlgItem(h,50));if(!validMachine(s)){MessageBoxW(h,L"Enter a computer name or DNS name.",L"Computer",MB_ICONWARNING);return TRUE;}
        *reinterpret_cast<Text*>(GetWindowLongPtrW(h,DWLP_USER))=s;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(wp)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
INT_PTR CALLBACK detailDialog(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetDlgItemTextW(h,51,reinterpret_cast<LPCWSTR>(l));return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(h,IDOK);return TRUE;}
    return FALSE;
}
class Window{
public:
    Window(const Snapin& s,Target t,WorkspaceView v):active(&s),target(std::move(t)),initial(std::move(v)){}
    HWND h{};
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);self->h=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));}
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->dispatch(msg,w,l);}catch(const Failure& f){MessageBoxW(hwnd,describe(f).c_str(),L"Orosi Management Console",MB_ICONERROR);}
        catch(...){MessageBoxW(hwnd,L"The operation could not complete.",L"Orosi Management Console",MB_ICONERROR);}
        return msg==WM_CREATE?-1:0;
    }
    void shortcut(int id){command(id);}
    bool users(){return active->id==Module::Users;}
    // Windows 11 Services context menu: Start, Stop, Pause, Resume, Restart, All Tasks, Refresh, Properties, Help; verbs follow the service state
    HMENU contextMenus[2]{}; // the open row menu: its items carry their own state, not the Action menu's
    void serviceMenu(HWND h,LPARAM at){auto row=selected();if(!row)return;DWORD state=0,accepted=0;
        try{auto d=serviceDetail(target,row->name);state=d.state;accepted=d.accepted;}catch(const Failure&){}
        bool stopped=state==SERVICE_STOPPED,pausable=(accepted&SERVICE_ACCEPT_PAUSE_CONTINUE)!=0,stoppable=!stopped&&(accepted&SERVICE_ACCEPT_STOP);
        auto verbs=[&](HMENU m){auto add=[&](int id,const wchar_t* text,bool on){AppendMenuW(m,MF_STRING|(on?MF_ENABLED:MF_GRAYED),UINT_PTR(id),text);};
            add(Start,L"&Start",stopped);add(Stop,L"S&top",stoppable);add(PauseService,L"Pa&use",state==SERVICE_RUNNING&&pausable);
            add(ResumeService,L"Resu&me",state==SERVICE_PAUSED&&pausable);add(RestartService,L"R&estart",stoppable);};
        HMENU menu=CreatePopupMenu(),tasks=CreatePopupMenu();verbs(menu);verbs(tasks);AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_POPUP,UINT_PTR(tasks),L"All Tas&ks");AppendMenuW(menu,MF_SEPARATOR,0,nullptr);AppendMenuW(menu,MF_STRING,Refresh,L"Re&fresh");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);AppendMenuW(menu,MF_STRING,Properties,L"P&roperties");SetMenuDefaultItem(menu,Properties,FALSE);
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);AppendMenuW(menu,MF_STRING,ServiceHelp,L"&Help");
        POINT pt{GET_X_LPARAM(at),GET_Y_LPARAM(at)};HWND lv=GetDlgItem(h,List);
        if(at==-1){int i=ListView_GetNextItem(lv,-1,LVNI_SELECTED);RECT r{};ListView_GetItemRect(lv,i<0?0:i,&r,LVIR_LABEL);pt={r.left,r.bottom};ClientToScreen(lv,&pt);}
        contextMenus[0]=menu;contextMenus[1]=tasks;int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);contextMenus[0]=contextMenus[1]=nullptr;
        DestroyMenu(menu);if(id)command(id);}
    bool performance()const{return active->id==Module::Performance;}
private:
    const Snapin* active;Target target;WorkspaceView initial;std::shared_ptr<Worker> worker=std::make_shared<Worker>();
    HWND tree{},list{},search{},status{},label{},chart{},preview{},tabs{},taskPreview{};bool w11=false,certFrame=false;Text certStatus;HWND toolbar{},actions{},statusBar{};compmgmt::ViewOptions viewOpts;HMENU verbTemplate{};std::vector<size_t> history;size_t historyPos=0; // Back / Forward: the nodes' tree lParam (index+1), resolved with findItem because buildTree deletes every HTREEITEM
    Text diskProbeName;bool diskProbeYes=false; // Initialize Disk: one readDisk per selected disk (enableVerbs also runs from updateActions on every filter())
    int nodeIconIndex[int(compmgmt::NodeKind::Count)]{};bool navigating=false;int viewMode=3;const Snapin* rootSnapin{};size_t navIndex=0;bool standardView=false;PolicyFilter policyFilter;std::vector<NavNode> nav;HIMAGELIST icons{};std::vector<int> navIcon;std::vector<std::pair<Text,int>> rowIcons;std::vector<std::pair<GUID,int>> guidIcons;size_t columns=0;Text category;CpuChart cpu;HFONT font{};HBRUSH brush{};int appearance=0;bool dark=false;UINT dpi=96;
    Rows rows;std::vector<size_t> shown;Text failure;bool loading=false,live=false;
    Microsoft::WRL::ComPtr<IAccPropServices> acc;
    HWND child(int id,const wchar_t* cls,const wchar_t* title,DWORD style){
        HWND c=CreateWindowExW(0,cls,title,WS_VISIBLE|WS_CHILD|style,0,0,1,1,h,reinterpret_cast<HMENU>(INT_PTR(id)),nullptr,nullptr);
        wincheck(c!=nullptr,L"Create console control");return c;
    }
    void fonts(){
        HFONT next=CreateFontW(-MulDiv(9,dpi,72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        wincheck(next!=nullptr,L"Create console font");
        for(HWND c:{tree,list,search,status,label,preview,tabs,actions})if(c)SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if(font)DeleteObject(font);font=next;
    }
    void theme(){
        DWORD light=1,size=4;RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size);
        HIGHCONTRASTW hc{sizeof(hc)};SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0);
        // Like the Windows MMC the console is a classic Win32 window: light under the System appearance
        // (its menu bar cannot turn dark), dark only when Appearance > Dark is chosen.
        (void)light;dark=!(hc.dwFlags&HCF_HIGHCONTRASTON)&&appearance==2;
        BOOL d=dark;DwmSetWindowAttribute(h,20,&d,sizeof(d));
        auto bg=dark?RGB(32,32,32):GetSysColor(COLOR_WINDOW),fg=dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT);
        if(brush)DeleteObject(brush);brush=CreateSolidBrush(bg);
        ListView_SetBkColor(list,bg);ListView_SetTextBkColor(list,bg);ListView_SetTextColor(list,fg);TreeView_SetBkColor(tree,bg);TreeView_SetTextColor(tree,fg);
        for(HWND c:{tree,list,search})SetWindowTheme(c,dark?L"DarkMode_Explorer":L"Explorer",nullptr);
        CheckMenuRadioItem(GetMenu(h),ThemeSystem,ThemeDark,ThemeSystem+appearance,MF_BYCOMMAND);
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    }
    void init(){
        dpi=GetDpiForWindow(h);w11=compmgmt::frame(*active);certFrame=w11&&active->id==Module::Certificates;if(certFrame)viewOpts.actions=false;rootSnapin=active; // Computer Management: the Windows 11 frame around the same console
        tree=child(Tree,WC_TREEVIEWW,L"Management modules",(w11?WS_BORDER:TVS_HASLINES|TVS_LINESATROOT)|TVS_HASBUTTONS|TVS_SHOWSELALWAYS|WS_TABSTOP);
        list=child(List,WC_LISTVIEWW,L"Results",LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS|LVS_OWNERDATA|WS_TABSTOP|(w11?WS_BORDER:0));
        search=child(Search,L"EDIT",L"",ES_AUTOHSCROLL|WS_BORDER|WS_TABSTOP);SendMessageW(search,EM_SETLIMITTEXT,256,0);
        chart=child(105,L"STATIC",L"Total processor utilization",SS_OWNERDRAW);ShowWindow(chart,SW_HIDE);
        preview=child(106,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_BORDER|WS_TABSTOP);ShowWindow(preview,SW_HIDE);
        tabs=child(107,WC_TABCONTROLW,L"",WS_TABSTOP);ShowWindow(tabs,SW_HIDE);
        taskPreview=createTaskPreview(h,108);if(initial.taskPage)stepTaskPreview(taskPreview,initial.taskPage);
        label=child(FilterLabel,L"STATIC",L"Filter results",SS_CENTERIMAGE);status=child(Status,L"STATIC",L"",SS_CENTERIMAGE|SS_PATHELLIPSIS);
        if(w11){toolbar=compmgmt::createToolbar(h,109,!certFrame,certFrame);actions=compmgmt::createActionsPane(h,110);statusBar=CreateWindowExW(0,STATUSCLASSNAMEW,L"",WS_CHILD|WS_VISIBLE|SBARS_SIZEGRIP,0,0,0,0,h,reinterpret_cast<HMENU>(INT_PTR(111)),nullptr,nullptr);
            for(HWND c:{search,label,status})ShowWindow(c,SW_HIDE);HMENU old=GetMenu(h);SetMenu(h,certFrame?certmgr::menu():compmgmt::frameMenu());if(old)DestroyMenu(old);verbTemplate=LoadMenuW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));}
        if(SUCCEEDED(CoCreateInstance(CLSID_AccPropServices,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&acc)))){
            for(auto [c,name]:{std::pair{tree,L"Management modules"},std::pair{list,L"Results"},std::pair{search,L"Filter results"},std::pair{status,L"Query status"}})
                acc->SetHwndPropStr(c,DWORD(OBJID_CLIENT),CHILDID_SELF,PROPID_ACC_NAME,name);
        }
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_LABELTIP);
        setColumns();tabsFor();
        fonts();theme();worker->hwnd=h;std::thread([w=worker]{w->run();}).detach();
        buildTree(*active);apply(initial);SetFocus(tree);
    }
    // Device Manager shows the setupapi class icons, as the Windows console does; the other modules keep the plain tree and list.
    HIMAGELIST iconList(){if(!icons){int cx=MulDiv(16,dpi,96);icons=ImageList_Create(cx,cx,ILC_COLOR32|ILC_MASK,32,8);}return icons;}
    int addClassIcon(const GUID& g){ // one image per class: the devnode tree repeats classes thousands of times
        for(auto& [known,i]:guidIcons)if(IsEqualGUID(known,g))return i;
        HICON icon=nullptr;int i=-1;if(iconList()&&SetupDiLoadClassIcon(&g,&icon,nullptr)&&icon){i=ImageList_AddIcon(icons,icon);DestroyIcon(icon);}
        guidIcons.push_back({g,i});return i;}
    int rowIcon(const Row& r){ // by class name (SPDRP_CLASS), resolved once per class
        for(auto& [name,i]:rowIcons)if(!_wcsicmp(name.c_str(),r.type.c_str()))return i;
        Text host=target.machine.empty()?Text{}:L"\\\\"+target.machine;GUID g{};DWORD n=0;int i=-1;
        if(!r.type.empty()&&SetupDiClassGuidsFromNameExW(r.type.c_str(),&g,1,&n,host.empty()?nullptr:host.c_str(),nullptr)&&n)i=addClassIcon(g);
        rowIcons.push_back({r.type,i});return i;}
    HIMAGELIST accounts=nullptr; // Local Users and Groups: the user and group icons (20, 21)
    HIMAGELIST accountIcons(){if(!accounts){int cx=MulDiv(16,dpi,96);accounts=ImageList_Create(cx,cx,ILC_COLOR32|ILC_MASK,2,0);for(int id:{20,21}){HICON i=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(id),IMAGE_ICON,cx,cx,LR_DEFAULTCOLOR));ImageList_AddIcon(accounts,i);if(i)DestroyIcon(i);}}return accounts;}
    HIMAGELIST levelIcons{}; // Event Viewer: one icon per event level (error, warning, information)
    HIMAGELIST eventLevelIcons(){
        if(!levelIcons){int s=GetSystemMetrics(SM_CXSMICON);levelIcons=ImageList_Create(s,s,ILC_COLOR32|ILC_MASK,3,0);
            for(auto id:{IDI_ERROR,IDI_WARNING,IDI_INFORMATION}){auto i=HICON(LoadImageW(nullptr,id,IMAGE_ICON,s,s,LR_SHARED));if(i)ImageList_AddIcon(levelIcons,i);else ImageList_AddIcon(levelIcons,LoadIconW(nullptr,id));}}
        return levelIcons;}
    static int levelImage(const Row& r){if(r.cells.empty())return I_IMAGENONE;auto& l=r.cells[0];return l==L"Critical"||l==L"Error"?0:l==L"Warning"?1:2;}
    void syncListIcons(){ListView_SetImageList(list,active->id==Module::Devices||(w11&&(active->id==Module::Computer||certFrame))?iconList():active->id==Module::Events?eventLevelIcons():active->id==Module::Users?accountIcons():nullptr,LVSIL_SMALL);}
    void loadIcons(){
        TreeView_SetImageList(tree,nullptr,TVSIL_NORMAL);ListView_SetImageList(list,nullptr,LVSIL_SMALL);if(icons){ImageList_Destroy(icons);icons=nullptr;}
        rowIcons.clear();guidIcons.clear();navIcon.assign(nav.size(),-1);static const GUID none{};for(int& i:nodeIconIndex)i=0;
        if(w11)for(size_t i=0;i<nav.size();++i){auto k=compmgmt::kindOf(nav,i);if(k!=compmgmt::NodeKind::None)navIcon[i]=nodeImage(k);}
        for(size_t i=0;i<nav.size();++i)if(!IsEqualGUID(nav[i].classGuid,none)){navIcon[i]=addClassIcon(nav[i].classGuid);
            if(navIcon[i]>=0&&nav[i].parent>=0&&!nav[i].category.empty())rowIcons.push_back({nav[i].category,navIcon[i]});}
        if(icons)TreeView_SetImageList(tree,icons,TVSIL_NORMAL);syncListIcons();
    }
    // The tree of the entry point, as on Windows: one module (Event Viewer with its logs), or Computer Management.
    void buildTree(const Snapin& entryIn){const Snapin& entry=w11&&rootSnapin?*rootSnapin:entryIn; // the frame keeps the Computer Management tree whatever module is active
        TreeView_DeleteAllItems(tree);nav=navigation(entry,target);loadIcons();std::vector<HTREEITEM> items(nav.size());HTREEITEM selected=nullptr;std::vector<char> hasChild(nav.size());for(auto& n:nav)if(n.parent>=0)hasChild[size_t(n.parent)]=1;
        for(size_t i=0;i<nav.size();++i){TVINSERTSTRUCTW node{};node.hParent=nav[i].parent<0?TVI_ROOT:items[nav[i].parent];node.hInsertAfter=TVI_LAST;
            node.item.mask=TVIF_TEXT|TVIF_PARAM;if(navIcon[i]>=0){node.item.mask|=TVIF_IMAGE|TVIF_SELECTEDIMAGE;node.item.iImage=node.item.iSelectedImage=navIcon[i];}node.item.pszText=const_cast<wchar_t*>(nav[i].title.c_str());node.item.lParam=LPARAM(i+1);if(certFrame&&nav[i].parent>=0&&nav[nav[i].parent].parent<0&&!hasChild[i]){node.item.mask|=TVIF_CHILDREN;node.item.cChildren=1;} // every store shows an expander, as on Windows; an empty one loses it when expanded
            items[i]=TreeView_InsertItem(tree,&node);
            if(nav[i].snapin==active&&nav[i].file==target.logFile&&(nav[i].channel.empty()||(nav[i].parent>=0&&nav[i].channel==target.channel)))
                if(!selected||nav[i].file)selected=items[i];}
        for(size_t i=0;i<nav.size();++i)if(w11?(nav[i].parent<0||(!certFrame&&nav[nav[i].parent].parent<0&&nav[i].title!=L"Services and Applications")):(nav[i].parent<0||nav[nav[i].parent].parent<0))TreeView_Expand(tree,items[i],TVE_EXPAND);
        if(!activeViewFile.empty())for(size_t i=0;i<nav.size();++i)if(nav[i].viewFile==activeViewFile)selected=items[i];
        if(!selected)for(size_t i=0;i<nav.size()&&!selected;++i)if(nav[i].snapin==active)selected=items[i];
        TreeView_SelectItem(tree,selected?selected:items.empty()?nullptr:items[0]);
    }
    HTREEITEM findItem(HTREEITEM it,size_t param){while(it){TVITEMW ti{TVIF_PARAM|TVIF_HANDLE};ti.hItem=it;TreeView_GetItem(tree,&ti);if(size_t(ti.lParam)==param)return it;if(HTREEITEM c=findItem(TreeView_GetChild(tree,it),param))return c;it=TreeView_GetNextSibling(tree,it);}return nullptr;}
    void selectCategory(const Text& cat){ // a folder row of the Group Policy Editor opens its tree node
        for(size_t i=0;i<nav.size();++i)if((!cat.empty()&&nav[i].category==cat)||(cat==L"security"&&nav[i].title==L"Security Settings")){if(HTREEITEM it=findItem(TreeView_GetRoot(tree),i+1)){TreeView_SelectItem(tree,it);TreeView_EnsureVisible(tree,it);}return;}}
    // Default column widths at 96 DPI, fixed like Windows MMC (the user resizes, the list scrolls): services.msc,
    // lusrmgr and diskmgmt.msc measured on Windows 11 26100, the other consoles at their usual widths.
    std::vector<int> columnDefaults(const std::vector<const wchar_t*>& names)const{
        size_t n=names.size();
        switch(active->id){
        case Module::Services:return {180,85,63,92,80};
        case Module::Events:return n==5?std::vector<int>{80,140,110,60,110}:n==4?std::vector<int>{200,80,110,80}:std::vector<int>{300};
        case Module::Users:return n==3?std::vector<int>{100,150,200}:n==2?std::vector<int>{120,300}:std::vector<int>{300};
        case Module::Devices:return {220,120,300};
        case Module::Tasks:return {160,70,300,130,130,220,150,130};
        case Module::Shares:return {100,150,140};
        case Module::Disks:return {200,90,300};
        case Module::Performance:return {160,90,70,70,70,70,120};
        case Module::Information:return {200,120,300};
        case Module::Configuration:return {220,140,300};
        case Module::Security:return (category==L"root"||category==L"Account Policies"||category==L"Local Policies")?std::vector<int>{200,300}:std::vector<int>{300,200};
        case Module::Certificates:return {200,160,200};
        default:return std::vector<int>(n,160);
        }
    }
    void setColumns(){
        auto names=columnsFor(active->id);while(columns)ListView_DeleteColumn(list,--columns);if(certFrame)names=certmgr::columns(category);
        if(active->id==Module::Events&&folder())names=folderNameOnly?std::vector<const wchar_t*>{L"Name"}:std::vector<const wchar_t*>{L"Name",L"Type",L"Number of Events",L"Size"}; // the folder summary list, as on Windows: Name alone when every child is a folder
        if(active->id==Module::Security&&(category==L"root"||category==L"Account Policies"||category==L"Local Policies"))names={L"Name",L"Description"}; // folder nodes, as on Windows
        if(active->id==Module::Users)names=category==L"root"?std::vector<const wchar_t*>{L"Name"}:category==L"Group"?std::vector<const wchar_t*>{L"Name",L"Description"}:names;
        for(auto n:names){LVCOLUMNW col{LVCF_WIDTH|LVCF_TEXT};col.cx=MulDiv(160,dpi,96);col.pszText=const_cast<LPWSTR>(n);ListView_InsertColumn(list,int(columns),&col);++columns;}
        {auto widths=columnDefaults(names);for(size_t i=0;i<names.size()&&i<widths.size();++i)ListView_SetColumnWidth(list,int(i),MulDiv(widths[i],dpi,96));}
        if(certFrame&&names.size()==7){int widths[7]={170,170,90,140,130,50,120};for(int i=0;i<7;++i)ListView_SetColumnWidth(list,i,MulDiv(widths[i],dpi,96));}
        if(active->id==Module::Policy){int widths[4]={300,110,80,standardView?240:0};for(int i=0;i<4;++i)ListView_SetColumnWidth(list,i,MulDiv(widths[i],dpi,96));} // Extended hides Path, as Windows does
    }
    void tabsFor(){ // one tab control, two uses: Policy Extended/Standard (bottom) and Event Viewer General/Details (above the detail pane)
        bool policy=active->id==Module::Policy;if(!tabs||(!policy&&active->id!=Module::Events))return;
        LONG_PTR st=GetWindowLongPtrW(tabs,GWL_STYLE);SetWindowLongPtrW(tabs,GWL_STYLE,policy?(st|TCS_BOTTOM):(st&~LONG_PTR(TCS_BOTTOM)));
        TabCtrl_DeleteAllItems(tabs);TCITEMW ti{TCIF_TEXT};ti.pszText=const_cast<LPWSTR>(policy?L"Extended":L"General");TabCtrl_InsertItem(tabs,0,&ti);ti.pszText=const_cast<LPWSTR>(policy?L"Standard":L"Details");TabCtrl_InsertItem(tabs,1,&ti);
        TabCtrl_SetCurSel(tabs,policy&&standardView?1:0);SetWindowPos(tabs,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    }
    void showPreview(){
        if(active->id==Module::Tasks){auto r=selected();setTaskPreview(taskPreview,target,r&&r->type==L"Scheduled task"?r->name:Text{});return;}
        if(active->id!=Module::Events&&active->id!=Module::Policy)return;Text text;
        if(auto r=selected()){try{if(active->id==Module::Events)text=TabCtrl_GetCurSel(tabs)==1?eventDetails(target,*r):eventGeneral(target,*r);else if(r->value==L"script"){Text kind=r->name;for(auto& c:kind)c=wchar_t(towlower(c));text=r->name+L"\r\n\r\nDescription:\r\nContains "+Text(r->type.rfind(L"M:",0)==0?L"computer ":L"user ")+kind+L" scripts.";}else if(r->value==L"folder"||r->identity.empty())text=r->name;else text=policyDescription(*r);}catch(const Failure& f){text=describe(f);}}
        else if(active->id==Module::Policy)text=L"Select an item to view its description.";
        SetWindowTextW(preview,text.c_str());
    }
    static Text identity(const Row& r){Text result;constexpr wchar_t hex[]=L"0123456789abcdef";for(BYTE b:r.identity){result+=hex[b>>4];result+=hex[b&15];}return result;}
    WorkspaceView currentView(){WorkspaceView v{caption(search),appearance,live};
        WINDOWPLACEMENT wp{sizeof(wp)};if(GetWindowPlacement(h,&wp)){auto r=wp.rcNormalPosition;v.width=MulDiv(r.right-r.left,96,dpi);v.height=MulDiv(r.bottom-r.top,96,dpi);v.maximized=IsZoomed(h)!=FALSE;}
        for(int i=0;i<3;++i)v.columns[i]=MulDiv(ListView_GetColumnWidth(list,i),96,dpi);
        if(auto r=selected()){v.selectedName=r->name;v.selectedType=r->type;v.selectedIdentity=identity(*r);}return v;}
    WorkspaceView pendingView;
    Text activeViewFile; // custom view of the selected tree node ("" for a log or the built-in Administrative Events)
    static Text fileDialog(HWND owner,const wchar_t* filter,const wchar_t* extension,bool save){
        wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=filter;of.lpstrDefExt=extension;
        of.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
        if(!(save?GetSaveFileNameW(&of):GetOpenFileNameW(&of)))return {};return path;}
    // Event Viewer commands: custom views, Filter Current Log, saved logs, log properties and Clear Log.
    bool overview()const{return (active&&active->id==Module::Events&&target.view.empty()&&!target.logFile&&target.channel==L"@overview")||(w11&&active&&active->id==Module::Computer&&category==L"wmi");} // the Overview and Summary page of the Event Viewer root
    bool folderNameOnly=false; // the folder page's rows are all folders: the list shows Name only (Microsoft, Microsoft\Windows on Windows)
    bool folder()const{return active&&active->id==Module::Events&&target.view.empty()&&!target.logFile&&target.channel.rfind(L"@folder",0)==0;} // a folder of logs (Windows Logs, Applications and Services Logs, Microsoft, ...): the summary list of its contents, as on Windows
    void eventCommand(int id){
        try{
            bool view=!target.view.empty(),custom=view&&!activeViewFile.empty();
            if((overview()||folder())&&(id==FilterLog||id==SaveAllAs||id==ClearLog||id==LogProps||id==ExportView||id==ClearFilter)){MessageBoxW(h,L"Select a log or a custom view in the console tree first.",L"Event Viewer",MB_ICONINFORMATION);return;}
            if(id==FilterLog){
                if(custom){auto v=readCustomViewFile(activeViewFile);Text q=v.queryList;if(eventFilterDialog(h,target,true,q,&v)){v.queryList=q;saveCustomView(v);buildTree(*active);}return;}
                if(view)return;Text q=target.query;if(eventFilterDialog(h,target,false,q,nullptr)){target.query=q==L"*"?Text{}:q;refresh();}return;}
            if(id==ClearFilter){target.query.clear();refresh();return;}
            if(id==CreateView){CustomView v;Text q;if(!eventFilterDialog(h,target,true,q,&v))return;v.queryList=q;activeViewFile=saveCustomView(v);target.view=q;buildTree(*active);return;}
            if(id==ImportView){auto f=fileDialog(h,L"Custom view (*.xml)\0*.xml\0",L"xml",false);if(f.empty())return;
                auto v=readCustomViewFile(f);v.file.clear();v.allUsers=false;activeViewFile=saveCustomView(v);target.view=v.queryList;buildTree(*active);return;}
            if(id==ExportView&&view&&target.view!=AdministrativeEventsPending){auto f=fileDialog(h,L"Custom view (*.xml)\0*.xml\0",L"xml",true);if(f.empty())return;
                CustomView v=custom?readCustomViewFile(activeViewFile):CustomView{};if(!custom){v.name=L"Administrative Events";v.queryList=target.view;}exportCustomView(v,f);return;}
            if(id==DeleteView&&custom){if(MessageBoxW(h,L"Delete this custom view?",L"Event Viewer",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
                deleteCustomView(activeViewFile);activeViewFile.clear();target.view.clear();buildTree(*active);return;}
            if(id==EditView&&custom){eventCommand(FilterLog);return;}
            if(id==OpenSavedLog){auto f=fileDialog(h,L"Event logs (*.evtx;*.evt;*.etl)\0*.evtx;*.evt;*.etl\0",L"evtx",false);if(f.empty())return;
                target.channel=f;target.logFile=true;target.view.clear();target.query.clear();activeViewFile.clear();buildTree(*active);return;}
            if(id==SaveAllAs){auto f=fileDialog(h,L"Event log (*.evtx)\0*.evtx\0",L"evtx",true);if(f.empty())return;saveEventsAs(target,target.channel,target.view,f);return;}
            if(id==ClearLog&&!view&&!target.logFile){
                auto r=MessageBoxW(h,L"Save the events in this log before clearing it?",(L"Clear Log - "+target.channel).c_str(),MB_YESNOCANCEL|MB_ICONQUESTION);if(r==IDCANCEL)return;
                Text backup;if(r==IDYES){backup=fileDialog(h,L"Event log (*.evtx)\0*.evtx\0",L"evtx",true);if(backup.empty())return;}
                clearEventLog(target,target.channel,backup);refresh();return;}
            if(id==LogProps&&!view&&!target.logFile){if(showLogProperties(h,target,target.channel))refresh();return;}
        }catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Event Viewer",MB_ICONERROR);}}
    void apply(const WorkspaceView& view){pendingView=view;
        if(view.width&&view.height){SetWindowPos(h,nullptr,0,0,std::clamp(MulDiv(view.width,dpi,96),200,GetSystemMetrics(SM_CXVIRTUALSCREEN)),std::clamp(MulDiv(view.height,dpi,96),160,GetSystemMetrics(SM_CYVIRTUALSCREEN)),SWP_NOZORDER|SWP_NOMOVE|SWP_NOACTIVATE);
            if(IsWindowVisible(h))ShowWindow(h,view.maximized?SW_MAXIMIZE:SW_RESTORE);}
        layout();appearance=view.appearance;theme();SetWindowTextW(search,view.filter.c_str());live=view.live&&(active->id==Module::Events||active->id==Module::Performance);if(live)SetTimer(h,1,2000,nullptr);else KillTimer(h,1);}
    void layout(){
        if(!list)return;RECT r{};GetClientRect(h,&r);int w=r.right,ht=r.bottom;auto px=[&](int n){return MulDiv(n,dpi,96);};
        int margin=px(8),nav=std::min(px(235),w/3),top=px(42),bottom=px(32);
        if(w11){margin=px(2);int tb=viewOpts.toolbar?px(28):0,sb=viewOpts.status?px(22):0;top=tb+margin;bottom=sb+margin;nav=viewOpts.tree?px(190)+margin:margin;int ap=viewOpts.actions?px(190):0;
            ShowWindow(toolbar,viewOpts.toolbar?SW_SHOWNA:SW_HIDE);if(viewOpts.toolbar)MoveWindow(toolbar,0,0,w,tb,TRUE);ShowWindow(statusBar,viewOpts.status?SW_SHOWNA:SW_HIDE);
            if(viewOpts.status){MoveWindow(statusBar,0,ht-sb,w,sb,TRUE);int parts[]={w-px(230),w-px(100),-1};SendMessageW(statusBar,SB_SETPARTS,3,reinterpret_cast<LPARAM>(parts));}
            ShowWindow(actions,viewOpts.actions?SW_SHOWNA:SW_HIDE);if(ap)MoveWindow(actions,w-ap-margin,top,ap,std::max(1,ht-top-bottom),TRUE);ShowWindow(tree,viewOpts.tree?SW_SHOWNA:SW_HIDE);if(ap)w-=ap+margin;}
        int body=std::max(1,ht-top-bottom);
        if(!w11){MoveWindow(label,margin,0,px(96),top,TRUE);MoveWindow(search,px(107),margin,std::max(1,w-px(117)),px(26),TRUE);}
        MoveWindow(tree,margin,top,nav-margin,body,TRUE);int plot=active->id==Module::Performance?std::min(px(160),body/3):0;
        ShowWindow(chart,plot?SW_SHOWNA:SW_HIDE);if(plot)MoveWindow(chart,nav+margin,top,std::max(1,w-nav-2*margin),plot,TRUE);
        int tpane=active->id==Module::Tasks?std::max(px(120),(body-plot)*2/5):0; // the read-only task pages under the Task Scheduler list
        bool policy=active->id==Module::Policy;int tabH=policy?px(28):0,tab=px(26);int pane=active->id==Module::Events&&!folder()?std::max(px(120),(body-plot)*2/5):0; // a folder page is the list alone
        if(tabs){ShowWindow(tabs,policy||pane?SW_SHOWNA:SW_HIDE);if(policy)MoveWindow(tabs,nav+margin,top+body-tabH,std::max(1,w-nav-2*margin),tabH,TRUE);}
        int side=policy&&!standardView?std::min(px(200),(w-nav)/3):0; // Extended view: the description pane left of the list, as on Windows
        if(policy&&columns>=4)ListView_SetColumnWidth(list,3,standardView?px(240):0); // Path only in the Standard view (restored workspace widths do not override it)
        ShowWindow(preview,pane||side?SW_SHOWNA:SW_HIDE);
        MoveWindow(list,nav+margin+side,top+plot,std::max(1,w-nav-2*margin-side),std::max(1,body-plot-pane-tabH-tpane),TRUE);
        if(pane){MoveWindow(tabs,nav+margin,top+body-pane+px(4),std::max(1,w-nav-2*margin),tab,TRUE);MoveWindow(preview,nav+margin,top+body-pane+px(4)+tab,std::max(1,w-nav-2*margin),std::max(1,pane-px(4)-tab),TRUE);}
        else if(side)MoveWindow(preview,nav+margin,top,std::max(1,side-px(4)),std::max(1,body-tabH),TRUE);
        ShowWindow(taskPreview,tpane?SW_SHOWNA:SW_HIDE);if(tpane)MoveWindow(taskPreview,nav+margin,top+body-tpane+px(4),std::max(1,w-nav-2*margin),std::max(1,tpane-px(4)),TRUE);
        if(overview()){ShowWindow(list,SW_HIDE);ShowWindow(tabs,SW_HIDE);ShowWindow(preview,SW_SHOWNA);MoveWindow(preview,nav+margin,top,std::max(1,w-nav-2*margin),std::max(1,body),TRUE);}else if(!IsWindowVisible(list))ShowWindow(list,SW_SHOWNA);
        MoveWindow(status,margin,ht-bottom,w-2*margin,bottom,TRUE);
        if(pendingView.columns[0]>0&&columns==3)for(int i=0;i<3;++i)ListView_SetColumnWidth(list,i,px(pendingView.columns[i])); // a saved workspace; otherwise the columns keep their defaults, as Windows does
    }
    void refresh(bool poll=false){
        loading=true;diskProbeName.clear();if(!poll){failure.clear();rows.clear();filter();SetWindowTextW(preview,active->id==Module::Policy?L"Select an item to view its description.":L"");}
        SetWindowTextW(h,w11?(certFrame?certmgr::windowTitle(nav,navIndex,target.machineCertificates).c_str():L"Computer Management"):(Text(active->title)+L" — "+(target.machine.empty()?L"Local computer":target.machine)+L" — Orosi Management Console").c_str());
        if(w11&&container()){{std::lock_guard guard(worker->lock);++worker->serial;worker->result.reset();}rows=containerRows();loading=false;filter();return;} // container nodes list their children, no provider
        std::lock_guard guard(worker->lock);auto serial=++worker->serial;worker->result.reset();worker->job=Job{active->id,target,serial};worker->cv.notify_one();
    }
    void filter(){
        Text q=caption(search);shown.clear();
        auto match=[&](const Text& s){return q.empty()||(!s.empty()&&FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,s.c_str(),int(s.size()),q.c_str(),int(q.size()),nullptr,nullptr,nullptr,0)>=0);};
        for(size_t i=0;i<rows.size();++i){auto& v=rows[i];
            // Task Scheduler folders: the tasks directly in the selected folder
            if(!category.empty()&&category.rfind(L"folder:",0)==0){if(v.type!=L"Scheduled task")continue;auto s=v.name.rfind(L'\\');
                Text f=s==Text::npos||!s?Text(L"\\"):v.name.substr(0,s);if(_wcsicmp(f.c_str(),category.c_str()+7))continue;}
            else if(!category.empty()&&!container()&&_wcsicmp(v.type.c_str(),category.c_str()))continue;if(active->id==Module::Policy&&!policyFilterMatch(policyFilter,v))continue;bool hit=match(v.name)||match(v.type)||match(v.value);for(auto& c:v.cells)hit=hit||match(c);if(hit)shown.push_back(i);}
        ListView_SetItemState(list,-1,0,LVIS_SELECTED|LVIS_FOCUSED);ListView_SetItemCountEx(list,int(shown.size()),0);InvalidateRect(list,nullptr,FALSE);
        if(overview()){DWORD stops[]={80,144,236,280};SendMessageW(preview,EM_SETTABSTOPS,4,reinterpret_cast<LPARAM>(stops));SetWindowTextW(preview,shown.empty()?L"":rows[shown[0]].value.c_str());}
        Text msg=loading?L"Reading system data…":!failure.empty()?failure:std::to_wstring(shown.size())+L" of "+std::to_wstring(rows.size())+L" returned items";
        if(!loading&&failure.empty()&&active->id==Module::Events)msg=folder()?(navIndex<nav.size()?nav[navIndex].title:Text{})+L"   "+std::to_wstring(shown.size())+L" item(s)":(target.view.empty()?(target.channel==L"ForwardedEvents"?Text(L"Forwarded Events"):target.channel):Text(L"Custom view"))+L"   Number of events: "+std::to_wstring(rows.size())+(shown.size()!=rows.size()?L" ("+std::to_wstring(shown.size())+L" shown)":L"")+(rows.size()>=1000?L" · latest 1000 events":L"");
        if(!loading&&failure.empty()&&active->id==Module::Policy)msg=std::to_wstring(shown.size())+L" setting(s)"+(policyFilter.on?L" · Filter On":L"");
        if(rows.size()>=4096)msg+=L" · result limit reached";
        SetWindowTextW(status,msg.c_str());NotifyWinEvent(EVENT_OBJECT_NAMECHANGE,status,OBJID_CLIENT,CHILDID_SELF);
        if(w11){if(statusBar){if(certFrame){certStatus=loading?Text{}:certmgr::status(category,shown.size(),target.machineCertificates);SendMessageW(statusBar,SB_SETTEXTW,0,reinterpret_cast<LPARAM>(certStatus.c_str()));SendMessageW(statusBar,SB_SETTEXTW,1,reinterpret_cast<LPARAM>(L""));}
            else SendMessageW(statusBar,SB_SETTEXTW,1,reinterpret_cast<LPARAM>(overview()?L"":msg.c_str()));}updateActions();}
    }
    const Row* selected(){int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);return i>=0&&size_t(i)<shown.size()?&rows[shown[i]]:nullptr;}
    // The Action menu items that apply to the active module and selection (the console menu; also the template of the Computer Management frame)
    void enableVerbs(HMENU menu){if(!menu)return;const wchar_t* action=L"Edit selected setting...";
            switch(active->id){case Module::Computer:case Module::Information:action=L"Save report...";break;
            case Module::Events:action=L"Export selected event channel...";break;case Module::Devices:action=L"Scan for hardware changes";break;
            case Module::Certificates:action=L"View selected certificate...";break;case Module::Tasks:action=L"Change enabled state...";break;
            case Module::Performance:action=live?L"Stop live monitoring":L"Start live monitoring";break;default:break;}
            if(GetMenuState(menu,Editor,MF_BYCOMMAND)!=UINT(-1)){
                bool allowed=active->id==Module::Performance||active->id==Module::Devices||active->id==Module::Events||active->id==Module::Computer||active->id==Module::Information;
                if(auto r=selected())allowed|=active->id==Module::Certificates||active->id==Module::Tasks||!settingLabel(active->id,*r).empty();
                ModifyMenuW(menu,Editor,MF_BYCOMMAND|MF_STRING|(allowed&&!loading&&failure.empty()?MF_ENABLED:MF_GRAYED),Editor,action);}
            for(int id:{int(Start),int(Stop),int(PauseService),int(ResumeService),int(RestartService)})EnableMenuItem(menu,id,MF_BYCOMMAND|(active->id==Module::Services&&selected()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,HiddenDevices,MF_BYCOMMAND|(active->id==Module::Devices?MF_ENABLED:MF_GRAYED));CheckMenuItem(menu,HiddenDevices,MF_BYCOMMAND|(target.hiddenDevices?MF_CHECKED:MF_UNCHECKED));
            EnableMenuItem(menu,ByConnection,MF_BYCOMMAND|(active->id==Module::Devices&&target.machine.empty()?MF_ENABLED:MF_GRAYED));CheckMenuItem(menu,ByConnection,MF_BYCOMMAND|(target.byConnection?MF_CHECKED:MF_UNCHECKED));
            for(int c:{int(DeleteCert),int(ExportPfx),int(ImportPfx)})EnableMenuItem(menu,c,MF_BYCOMMAND|(active->id==Module::Certificates&&selected()&&target.machine.empty()?MF_ENABLED:MF_GRAYED));
            for(int c:{int(SharePerms),int(StopShare)})EnableMenuItem(menu,c,MF_BYCOMMAND|(active->id==Module::Shares&&selected()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,UninstallDev,MF_BYCOMMAND|(active->id==Module::Devices&&selected()&&target.machine.empty()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,235,MF_BYCOMMAND|(active->id==Module::Performance&&target.machine.empty()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,236,MF_BYCOMMAND|(active->id==Module::Performance&&target.machine.empty()&&selected()?MF_ENABLED:MF_GRAYED));
            for(int id:{Copy,Properties})EnableMenuItem(menu,id,MF_BYCOMMAND|(selected()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,231,MF_BYCOMMAND|(active->id==Module::Policy&&selected()?MF_ENABLED:MF_GRAYED));
            for(int id:{260,261,262})EnableMenuItem(menu,id,MF_BYCOMMAND|(active->id==Module::Policy?MF_ENABLED:MF_GRAYED));CheckMenuItem(menu,260,MF_BYCOMMAND|(policyFilter.on?MF_CHECKED:MF_UNCHECKED));
            for(int cmd:{MountFolder,UnmountFolder})EnableMenuItem(menu,cmd,MF_BYCOMMAND|(active->id==Module::Disks&&target.machine.empty()&&selected()&&selected()->type==L"Volume"?MF_ENABLED:MF_GRAYED));
            {auto r=selected();bool users=active->id==Module::Users&&r&&r->value!=L"folder";EnableMenuItem(menu,SetPasswordCmd,MF_BYCOMMAND|(users&&r->type==L"User"?MF_ENABLED:MF_GRAYED));for(int c:{int(DeleteAccount),int(RenameAccount)})EnableMenuItem(menu,c,MF_BYCOMMAND|(users?MF_ENABLED:MF_GRAYED));}
            for(int cmd=CreateGroup;cmd<=EndTask;++cmd){
                bool yes=cmd==CreateGroup||cmd==NewUser?active->id==Module::Users:cmd==AddToGroup?(active->id==Module::Users&&selected()&&selected()->type==L"Group"):
                    cmd==CreateShare?active->id==Module::Shares:cmd<=DisableDevice?(active->id==Module::Devices&&selected()&&target.machine.empty()):
                    (active->id==Module::Tasks&&selected());
                EnableMenuItem(menu,cmd,MF_BYCOMMAND|(yes?MF_ENABLED:MF_GRAYED));}
            for(int cmd:{DiskInitialize,DiskCreatePartition,DiskDeletePartition,DiskFormat,DiskLetter}){
                auto row=selected();bool disk=row&&_wcsnicmp(row->name.c_str(),L"\\\\.\\PHYSICALDRIVE",17)==0,part=row&&row->name.rfind(L"Disk #",0)==0,volume=row&&row->type==L"Volume";
                bool yes=active->id==Module::Disks&&target.machine.empty()&&((cmd==DiskInitialize||cmd==DiskCreatePartition)?disk:cmd==DiskDeletePartition?part:volume);
                if(yes&&cmd==DiskInitialize){if(diskProbeName!=row->name){diskProbeName=row->name;try{auto cur=readDisk(DWORD(_wtoi(row->name.c_str()+17)));diskProbeYes=!cur.initialized||(cur.partitions.empty()&&!cur.complex);}catch(const Failure&){diskProbeYes=false;}}yes=diskProbeYes;}
                EnableMenuItem(menu,cmd,MF_BYCOMMAND|(yes?MF_ENABLED:MF_GRAYED));}
            EnableMenuItem(menu,CreateTaskDialog,MF_BYCOMMAND|(active->id==Module::Tasks?MF_ENABLED:MF_GRAYED));EnableMenuItem(menu,RunningTasks,MF_BYCOMMAND|(active->id==Module::Tasks?MF_ENABLED:MF_GRAYED));EnableMenuItem(menu,CreateBasicTask,MF_BYCOMMAND|(active->id==Module::Tasks?MF_ENABLED:MF_GRAYED));
            if(GetMenuState(menu,ToggleTaskHistory,MF_BYCOMMAND)!=UINT(-1)){bool on=active->id==Module::Tasks&&taskHistoryEnabled(target);
                ModifyMenuW(menu,ToggleTaskHistory,MF_BYCOMMAND|MF_STRING|(active->id==Module::Tasks?MF_ENABLED:MF_GRAYED),ToggleTaskHistory,on?L"Disable All Tasks &History":L"Enable All Tasks &History");}
            EnableMenuItem(menu,ExportTaskFile,MF_BYCOMMAND|(active->id==Module::Tasks&&selected()&&selected()->type==L"Scheduled task"?MF_ENABLED:MF_GRAYED));
            for(int cmd:{NewTask,DeleteTask,NewTaskFolder,DeleteTaskFolder}){
                bool yes=active->id==Module::Tasks&&(cmd==NewTask||cmd==NewTaskFolder||(selected()&&selected()->type==(cmd==DeleteTask?L"Scheduled task":L"Task folder")));
                EnableMenuItem(menu,cmd,MF_BYCOMMAND|(yes?MF_ENABLED:MF_GRAYED));}
            {bool ev=active->id==Module::Events,view=ev&&!target.view.empty(),custom=view&&!activeViewFile.empty(),log=ev&&!view&&!target.logFile&&!folder();
                auto on=[&](int cmd,bool yes){EnableMenuItem(menu,cmd,MF_BYCOMMAND|(yes?MF_ENABLED:MF_GRAYED));};
                on(FilterLog,custom||(ev&&!view&&!folder()));on(ClearFilter,ev&&!view&&!target.query.empty());on(CreateView,ev);on(ImportView,ev&&target.machine.empty());on(ExportView,view&&target.view!=AdministrativeEventsPending);on(DeleteView,custom);on(EditView,custom);
                on(OpenSavedLog,ev&&target.machine.empty());on(SaveAllAs,ev&&target.machine.empty()&&!folder());on(ClearLog,log);on(LogProps,log);}
            for(int cmd:{SelectChannel,LiveEvents})EnableMenuItem(menu,cmd,MF_BYCOMMAND|(active->id==Module::Events?MF_ENABLED:MF_GRAYED));
            CheckMenuItem(menu,LiveEvents,MF_BYCOMMAND|(active->id==Module::Events&&live?MF_CHECKED:MF_UNCHECKED));
            for(int cmd:{ImportCert,ExportCert})EnableMenuItem(menu,cmd,MF_BYCOMMAND|(active->id==Module::Certificates&&selected()?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,ReadPermissions,MF_BYCOMMAND|(selected()&&hasPermissions(active->id)?MF_ENABLED:MF_GRAYED));
            for(int id:{EnableTask,DisableTask})EnableMenuItem(menu,id,MF_BYCOMMAND|(selected()&&active->id==Module::Tasks?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,SaveConsole,MF_BYCOMMAND|(active->id==Module::Computer&&selected()&&selected()->type==L"Registered MMC snap-in"?MF_ENABLED:MF_GRAYED));
            EnableMenuItem(menu,MachineCerts,MF_BYCOMMAND|(active->id==Module::Certificates?MF_ENABLED:MF_GRAYED));CheckMenuItem(menu,MachineCerts,MF_BYCOMMAND|(target.machineCertificates?MF_CHECKED:MF_UNCHECKED));}
    // Computer Management: the Windows 11 frame (compmgmt.cpp draws the pieces; this console keeps hosting the modules)
    int nodeImage(compmgmt::NodeKind k){int& i=nodeIconIndex[int(k)];if(!i){HICON ic=compmgmt::nodeIcon(k,MulDiv(16,dpi,96));if(ic){i=ImageList_AddIcon(iconList(),ic)+1;DestroyIcon(ic);}}return i-1;}
    bool container()const{if(!w11)return false;if(active->id==Module::Computer)return true;return certFrame&&navIndex<nav.size()&&(nav[navIndex].parent<0||nav[navIndex].category.rfind(L"store:",0)==0);} // nodes that list their children
    Rows containerRows(){Rows r;if(certFrame){for(size_t i=0;i<nav.size();++i)if(nav[i].parent==int(navIndex))r.push_back({nav[i].title,Text{},Text{}});return r;}if(category==L"wmi"){r.push_back({L"Windows Management Instrumentation (WMI)",L"wmi",compmgmt::wmiDescription()});return r;}
        for(size_t i=0;i<nav.size();++i)if(nav[i].parent==int(navIndex))r.push_back({nav[i].title,compmgmt::nodeType(nav[i]),compmgmt::nodeDescription(nav[i].title)});return r;}
    int containerIcon(int item){if(item<0||size_t(item)>=shown.size())return I_IMAGENONE;auto& name=rows[shown[size_t(item)]].name;for(size_t i=0;i<nav.size();++i)if(nav[i].parent==int(navIndex)&&nav[i].title==name)return navIcon[i];return I_IMAGENONE;}
    void openChild(const Text& title){for(size_t i=0;i<nav.size();++i)if(nav[i].parent==int(navIndex)&&nav[i].title==title){if(HTREEITEM it=findItem(TreeView_GetRoot(tree),i+1)){TreeView_SelectItem(tree,it);TreeView_EnsureVisible(tree,it);}return;}}
    std::vector<compmgmt::ActionItem> templateVerbs(bool* properties){std::vector<compmgmt::ActionItem> v;HMENU tpl=verbTemplate?GetSubMenu(verbTemplate,1):nullptr;if(!tpl)return v;enableVerbs(tpl);
        for(int i=0,n=GetMenuItemCount(tpl);i<n;++i){wchar_t text[256]{};MENUITEMINFOW mi{sizeof(mi)};mi.fMask=MIIM_ID|MIIM_STATE|MIIM_STRING|MIIM_FTYPE;mi.dwTypeData=text;mi.cch=256;
            if(!GetMenuItemInfoW(tpl,UINT(i),TRUE,&mi)||(mi.fType&MFT_SEPARATOR)||(mi.fState&(MFS_DISABLED|MFS_GRAYED)))continue;int id=int(mi.wID);
            if(id==Properties){if(properties)*properties=true;continue;}if(id==Refresh||id==Copy||id==ReadPermissions)continue;
            Text t=text;auto tab=t.find(L'\t');if(tab!=Text::npos)t.erase(tab);v.push_back({t,id,0});}
        return v;}
    bool readOnlyRow(){auto row=selected();return row&&row->cells.size()>5&&row->cells[5]==L"R";} // Status R: a certificate this process cannot change; Cut and Delete leave the menu and the toolbar, as on Windows
    std::vector<compmgmt::ActionItem> certVerbs(){std::vector<compmgmt::ActionItem> v;bool certs=!container()&&category.rfind(L"crl:",0)!=0; // kind 3: in All Tasks only
        if(auto row=selected();row&&certs){bool ro=readOnlyRow();v.push_back({L"&Open",certmgr::Open,0});v.push_back({L"",0,1});v.push_back({L"E&xport...",certmgr::Export,3});v.push_back({L"",0,1});if(!ro)v.push_back({L"Cu&t",certmgr::Cut,0});v.push_back({L"&Copy",certmgr::Copy,0});if(!ro)v.push_back({L"&Delete",certmgr::Delete,0});
            v.push_back({L"",0,1});v.push_back({L"P&roperties",certmgr::Properties,0});v.push_back({L"",0,1});v.push_back({L"&Help",certmgr::HelpTopics,0});return v;}
        v.push_back({L"&Find Certificates...",certmgr::FindCertificates,0});if(navIndex<nav.size()&&nav[navIndex].parent>=0){v.push_back({L"&Import...",certmgr::Import,3});if(certmgr::pasteAvailable())v.push_back({L"&Paste",certmgr::Paste,0});}v.push_back({L"",0,1});
        v.push_back({L"&Refresh",Refresh,0});v.push_back({L"Export &List...",compmgmt::ExportList,0});v.push_back({L"",0,1});v.push_back({L"&Help",certmgr::HelpTopics,0});return v;}
    std::vector<compmgmt::ActionItem> nodeVerbs(){using namespace compmgmt;std::vector<ActionItem> v;if(certFrame)return certVerbs();
        if(active->id==Module::Computer){if(navIndex<nav.size()&&nav[navIndex].parent<0){v.push_back({L"&Connect to another computer...",Connect,0});v.push_back({L"",0,1});}
            if(category==L"wmi")v.push_back({L"P&roperties",WmiProperties,0});else v.push_back({L"Export &List...",ExportList,0});v.push_back({L"",0,1});v.push_back({L"&Help",HelpTopics,0});return v;}
        bool props=false;auto verbs=templateVerbs(&props);for(auto& t:verbs)v.push_back(t);if(!verbs.empty())v.push_back({L"",0,1});
        v.push_back({L"&Refresh",Refresh,0});v.push_back({L"Export &List...",ExportList,0});v.push_back({L"",0,1});if(props){v.push_back({L"P&roperties",Properties,0});v.push_back({L"",0,1});}
        v.push_back({L"&Help",HelpTopics,0});return v;}
    void rebuildActionMenu(HMENU menu){using namespace compmgmt;while(GetMenuItemCount(menu)>0)DeleteMenu(menu,0,MF_BYPOSITION);
        auto items=nodeVerbs();std::vector<ActionItem> tasks;for(auto& t:items)if(t.kind==3||(t.kind==0&&(t.id==Connect||(t.id<530&&t.id!=Refresh&&t.id!=Properties)||(certFrame&&(t.id==certmgr::Open||t.id==certmgr::FindCertificates)))))tasks.push_back(t); // All Tasks: the node's own verbs
        int anchor=certFrame?(selected()&&!container()?(readOnlyRow()?int(certmgr::Copy):int(certmgr::Cut)):certmgr::pasteAvailable()&&navIndex<nav.size()&&nav[navIndex].parent>=0?int(certmgr::Paste):int(Refresh)):active->id==Module::Computer?int(ExportList):int(Refresh);bool pending=false;size_t count=0;
        for(auto& t:items){if(t.kind==3)continue;if(t.kind==1){pending=count>0;continue;}if(pending){AppendMenuW(menu,MF_SEPARATOR,0,nullptr);pending=false;}
            if(t.id==anchor&&!tasks.empty()){HMENU all=CreatePopupMenu();for(auto& p:tasks)AppendMenuW(all,MF_STRING,UINT_PTR(p.id),p.text.c_str());AppendMenuW(menu,MF_POPUP,UINT_PTR(all),L"All Tas&ks");AppendMenuW(menu,MF_SEPARATOR,0,nullptr);tasks.clear();}
            AppendMenuW(menu,MF_STRING,UINT_PTR(t.id),t.text.c_str());++count;}}
    void updateActions(){if(!w11||!actions)return;using namespace compmgmt;std::vector<ActionItem> pane;
        pane.push_back({navIndex<nav.size()?nav[navIndex].title:Text(active->title),0,2});pane.push_back({L"More Actions",MoreActions,0});
        if(auto row=selected();row&&active->id!=Module::Computer){pane.push_back({row->cells.empty()?row->name:row->cells[0],0,2});for(auto& t:nodeVerbs())pane.push_back(t);pane.push_back({L"More Actions",MoreActions,0});}
        setActions(actions,pane);
        if(toolbar){SendMessageW(toolbar,TB_ENABLEBUTTON,Back,historyPos>1);SendMessageW(toolbar,TB_ENABLEBUTTON,Forward,historyPos<history.size());SendMessageW(toolbar,TB_ENABLEBUTTON,Up,TreeView_GetParent(tree,TreeView_GetSelection(tree))!=nullptr);
            if(certFrame){bool any=selected()!=nullptr,cert=any&&!container()&&category.rfind(L"crl:",0)!=0,ro=cert&&readOnlyRow();SendMessageW(toolbar,TB_HIDEBUTTON,certmgr::Cut,ro);SendMessageW(toolbar,TB_HIDEBUTTON,certmgr::Delete,ro);SendMessageW(toolbar,TB_ENABLEBUTTON,certmgr::Cut,cert);SendMessageW(toolbar,TB_ENABLEBUTTON,certmgr::Copy,any);SendMessageW(toolbar,TB_ENABLEBUTTON,certmgr::Delete,cert);SendMessageW(toolbar,TB_ENABLEBUTTON,certmgr::Properties,cert);}}}
    bool frameCommand(int id){using namespace compmgmt;
        if(id==Connect){Text name=target.machine;if(!selectComputerDialog(h,name))return true;target.machine=name;cpu.reset();buildTree(*active);refresh();return true;}
        if(id==Back){if(historyPos>1){navigating=true;--historyPos;if(HTREEITEM it=findItem(TreeView_GetRoot(tree),history[historyPos-1]))TreeView_SelectItem(tree,it);navigating=false;}return true;}
        if(id==Forward){if(historyPos<history.size()){navigating=true;++historyPos;if(HTREEITEM it=findItem(TreeView_GetRoot(tree),history[historyPos-1]))TreeView_SelectItem(tree,it);navigating=false;}return true;}
        if(id==Up){if(HTREEITEM p=TreeView_GetParent(tree,TreeView_GetSelection(tree)))TreeView_SelectItem(tree,p);return true;}
        if(id==ShowTree){viewOpts.tree=!viewOpts.tree;layout();return true;}if(id==ShowActions){viewOpts.actions=!viewOpts.actions;layout();return true;}
        if(id==ShowToolbar){viewOpts.toolbar=!viewOpts.toolbar;layout();return true;}if(id==ShowStatus){viewOpts.status=!viewOpts.status;layout();return true;}
        if(id==ExportList){exportList(h,list);return true;}
        if(id==HelpTopics){helpTopics(h,navIndex<nav.size()&&nav[navIndex].snapin?nav[navIndex].snapin->title:active->title);return true;}
        if(id==Customize){if(customizeDialog(h,viewOpts))layout();return true;}
        if(id==Options){int a=appearance;if(optionsDialog(h,a)){appearance=a;theme();}return true;}
        if(id==AboutConsole||id==AboutModule){about(h,id==AboutModule?L"Computer Management":nullptr);return true;}
        if(certFrame){auto row=selected();try{
            if(id==certmgr::Open){if(row&&!container())certmgr::openCertificate(h,target,*row);return true;}
            if(id==certmgr::FindCertificates){certmgr::findDialog(h,target);return true;}
            if(id==certmgr::Import){if(certmgr::importWizard(h,target,category)){buildTree(*active);refresh();}return true;}
            if(id==certmgr::Export){if(row&&!container())certmgr::exportWizard(h,target,*row);return true;}
            if(id==certmgr::Cut){if(row&&!container()&&!readOnlyRow())certmgr::cutOrCopy(target,*row,true);return true;}
            if(id==certmgr::Copy){if(row)certmgr::cutOrCopy(target,*row,false);return true;}
            if(id==certmgr::Paste){if(certmgr::paste(h,target,category)){buildTree(*active);refresh();}return true;}
            if(id==certmgr::Delete){if(row&&!container()&&!readOnlyRow()&&certmgr::deleteCertificate(h,target,*row)){buildTree(*active);refresh();}return true;}
            if(id==certmgr::Properties||(id==Properties&&row&&!container())){if(row&&certmgr::propertiesDialog(h,target,*row)){auto id_=row->identity;refresh(); // the row keeps the selection
                for(size_t i=0;i<shown.size();++i)if(rows[shown[i]].identity==id_){ListView_SetItemState(list,int(i),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);ListView_EnsureVisible(list,int(i),FALSE);break;}}return true;}
            if(id==certmgr::ViewOptions){if(certmgr::viewOptionsDialog(h,target)){buildTree(*active);refresh();}return true;}
            if(id==certmgr::HelpTopics){helpTopics(h,L"Certificates");return true;}
            if(id==certmgr::About){about(h,L"Certificates");return true;}}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);return true;}}
        if(id==AddRemoveColumns){columnsDialog(h,list);return true;}
        if(id>=ViewLarge&&id<=ViewDetail){viewMode=id-ViewLarge;DWORD st=DWORD(GetWindowLongW(list,GWL_STYLE))&~DWORD(LVS_TYPEMASK);SetWindowLongW(list,GWL_STYLE,LONG(st|(viewMode==0?LVS_ICON:viewMode==1?LVS_SMALLICON:viewMode==2?LVS_LIST:LVS_REPORT)));InvalidateRect(list,nullptr,TRUE);return true;}
        if(id==WmiProperties||(id==Properties&&active->id==Module::Computer&&category==L"wmi")){wmiPropertiesDialog(h,target);return true;}
        if(id==MoreActions){POINT pt{};GetCursorPos(&pt);TrackPopupMenu(GetSubMenu(GetMenu(h),1),TPM_LEFTALIGN|TPM_TOPALIGN,pt.x,pt.y,0,h,nullptr);return true;}
        return false;}
    void command(int id){if(w11&&frameCommand(id))return;
        if(id==234){wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrDefExt=L"msc";of.lpstrFilter=L"Console files\0*.msc\0";of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetSaveFileNameW(&of))saveWorkspace(path,*active,target,currentView());return;}
        if(id==Exit){DestroyWindow(h);return;}
        if(id==Refresh){refresh();return;}
        if(id==Connect||id==Local){Text name=id==Local?Text{}:target.machine;
            if(id==Connect&&DialogBoxParamW(nullptr,MAKEINTRESOURCEW(2),h,targetDialog,reinterpret_cast<LPARAM>(&name))!=IDOK)return;
            target.machine=name;cpu.reset();refresh();return;}
        if(id>=ThemeSystem&&id<=ThemeDark){appearance=id-ThemeSystem;theme();return;}
        if(id==MachineCerts){target.machineCertificates=!target.machineCertificates;CheckMenuItem(GetMenu(h),id,MF_BYCOMMAND|(target.machineCertificates?MF_CHECKED:MF_UNCHECKED));refresh();return;}
        if(id==HiddenDevices&&active->id==Module::Devices){target.hiddenDevices=!target.hiddenDevices;buildTree(*active);refresh();return;}
        if(id==ByConnection&&active->id==Module::Devices){target.byConnection=!target.byConnection;buildTree(*active);refresh();return;}
        if(id>=DeleteCert&&id<=ImportPfx&&active->id==Module::Certificates){auto row=selected();if(!row)return;auto copy=*row;
            try{if(certificateCommand(h,target,copy,id-DeleteCert))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);}return;}
        if((id==SharePerms||id==StopShare)&&active->id==Module::Shares){auto row=selected();if(!row)return;
            try{if(id==SharePerms){if(showSharePermissions(h,target,row->name))refresh();}
                else if(MessageBoxW(h,(L"Stop sharing "+row->name+L"?\r\nUsers connected to it lose their connection.").c_str(),L"Shared Folders",MB_YESNO|MB_ICONWARNING)==IDYES){stopSharing(target,row->name);refresh();}}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Shared Folders",MB_ICONERROR);}return;}
        if(id>=FilterLog&&id<=LogProps&&active->id==Module::Events){eventCommand(id);return;}
        if(id==SelectChannel&&active->id==Module::Events){if(chooseChannel(h,target))refresh();return;}
        if(id==LiveEvents&&active->id==Module::Events){live=!live;if(live)SetTimer(h,1,2000,nullptr);else KillTimer(h,1);return;}
        if((id==ImportCert||id==ExportCert)&&active->id==Module::Certificates){if(auto r=selected()){auto copy=*r;certificateFile(h,target,copy,id==ImportCert);refresh();}return;}
        if(id==260&&active->id==Module::Policy){policyFilter.on=!policyFilter.on;filter();return;}
        if(id==261&&active->id==Module::Policy){if(showFilterOptions(h,policyFilter)){policyFilter.on=true;filter();}return;}
        if(id==262&&active->id==Module::Policy){filter();return;}
        if(id==231&&active->id==Module::Policy){if(auto r=selected())editRegistryPolicy(h,target,r->type==L"Computer configuration");refresh();return;}
        if((id==MountFolder||id==UnmountFolder)&&active->id==Module::Disks){manageObject(h,id,target,selected());refresh();return;}
        if(id>=DiskInitialize&&id<=DiskLetter){if(active->id==Module::Disks){manageObject(h,id,target,selected());refresh();}return;}
        if(id==ExportTaskFile&&active->id==Module::Tasks){auto row=selected();if(row&&row->type==L"Scheduled task")try{exportTask(h,target,row->name);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}return;}
        if(id==RunningTasks&&active->id==Module::Tasks){showRunningTasks(h,target);refresh();return;}
        if(id==ToggleTaskHistory&&active->id==Module::Tasks){try{setTaskHistoryEnabled(target,!taskHistoryEnabled(target));}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}showPreview();return;}
        if(id==CreateBasicTask&&active->id==Module::Tasks){Text folder=category.rfind(L"folder:",0)==0?category.substr(7):Text(L"\\");
            try{if(showBasicTaskWizard(h,target,folder))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}return;}
        if(id==CreateTaskDialog&&active->id==Module::Tasks){auto row=selected();Text folder=L"\\";
            if(row){Text p=row->name;if(row->type==L"Scheduled task"){auto s=p.rfind(L'\\');p=s==Text::npos||!s?Text(L"\\"):p.substr(0,s);}folder=p;}
            try{if(showTaskDialog(h,target,(folder==L"\\"?folder:folder+L"\\"),true))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}return;}
        if(id>=NewTask&&id<=DeleteTaskFolder){if(active->id==Module::Tasks){manageObject(h,id,target,selected());refresh();}return;}
        if(active->id==Module::Users&&(id==CreateGroup||id==NewUser||id==AddToGroup||id==SetPasswordCmd||id==DeleteAccount||id==RenameAccount)){
            try{bool done=false;auto r=selected();
                if(id==NewUser)done=newUserDialog(h,target);else if(id==CreateGroup)done=newGroupDialog(h,target);
                else if(r&&id==AddToGroup&&r->type==L"Group")done=addToGroupDialog(h,target,r->name);
                else if(r&&id==SetPasswordCmd&&r->type==L"User")done=setPasswordDialog(h,target,r->name);
                else if(r&&id==DeleteAccount&&r->value!=L"folder")done=deleteAccountDialog(h,target,r->name,r->type==L"Group");
                else if(r&&id==RenameAccount&&r->value!=L"folder")done=renameAccountDialog(h,target,r->name,r->type==L"Group");
                if(done)refresh();}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Local Users and Groups",MB_ICONERROR);}return;}
        if(id>=CreateGroup&&id<=EndTask){
            Module applies=id<=AddToGroup?Module::Users:id==CreateShare?Module::Shares:id<=DisableDevice?Module::Devices:Module::Tasks;
            if(active->id==applies){manageObject(h,id,target,selected());refresh();}return;}
        // Performance Monitor: Add Counters dialog, and removing the selected counter (its row identity is the counter path)
        if((id==235||id==236)&&active->id==Module::Performance&&target.machine.empty()){
            try{bool changed=false;
                if(id==235)changed=chooseCounters(h);
                else if(auto r=selected()){Text path(reinterpret_cast<const wchar_t*>(r->identity.data()),r->identity.size()/sizeof(wchar_t));auto list=perfCounters();
                    list.erase(std::remove_if(list.begin(),list.end(),[&](const PerfCounter& c){
                        return !_wcsicmp((L"\\"+c.object+(c.instance.empty()?Text():L"("+c.instance+L")")+L"\\"+c.counter).c_str(),path.c_str());}),list.end());
                    perfAssign(list);changed=true;}
                if(changed){cpu.reset();refresh();}
            }catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Performance Monitor",MB_ICONERROR);}
            return;}
        if(id==Editor){
            if(active->id==Module::Performance){live=!live;if(live)SetTimer(h,1,2000,nullptr);else KillTimer(h,1);refresh();return;}
            if(active->id==Module::Tasks){if(auto r=selected())command(r->value==L"Disabled"?EnableTask:DisableTask);return;}
            nativeAction(h,active->id,target,selected(),rows);refresh();return;}
        if(id==Open||id==InspectDocument){wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFilter=L"Management consoles (*.msc)\0*.msc\0";of.lpstrFile=path;of.nMaxFile=32768;of.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetOpenFileNameW(&of)){
                if(id==InspectDocument){auto data=documentInfo(path);Text report;
                    for(size_t i=0;i<std::min<size_t>(data.size(),16);++i)report+=data[i].type+L"    "+data[i].name+L"    "+data[i].value+L"\n";
                    if(data.size()>16)report+=L"Additional entries: "+std::to_wstring(data.size()-16);
                    MessageBoxW(h,report.c_str(),L"Console document",MB_OK);return;}
                bool machine=false;auto s=recoveredFile(path,machine);
                Target loaded{L"",machine};WorkspaceView view;
                if(!s&&!loadWorkspace(path,s,loaded,view))s=openDocument(h,path);
                if(s){target=std::move(loaded);active=s;setColumns();tabsFor();buildTree(*s);apply(view);}
            }return;}
        auto row=selected();if(!row)return;Text detail=row->name+L"\r\n"+row->type+L"\r\n"+row->value;
        if(id==Properties&&folder()){openChild(row->name);return;} // Enter on a folder page row opens that log or folder, as on Windows
        if(id==SaveConsole&&active->id==Module::Computer&&row->type==L"Registered MMC snap-in"){
            Text registration=row->value;wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFilter=L"Management consoles (*.msc)\0*.msc\0";of.lpstrDefExt=L"msc";of.lpstrFile=path;of.nMaxFile=32768;of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetSaveFileNameW(&of))saveRegisteredConsole(registration,path);return;}
        if(id==Properties&&active->id==Module::Policy){
            if(row->value==L"folder"){Text cat(reinterpret_cast<const wchar_t*>(row->identity.data()),row->identity.size()/sizeof(wchar_t));selectCategory(cat);return;}
            if(row->value==L"script"){bool machine=row->type.rfind(L"M:",0)==0;try{if(showScriptsProperties(h,target,machine,row->name))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Scripts",MB_ICONERROR);}return;}
            if(!row->identity.empty()&&row->cells.size()>=3){std::vector<Row> walk;size_t k=0;const Row* me=&*row;
                for(size_t i:shown){if(rows[i].identity.empty()||rows[i].cells.size()<3||rows[i].value==L"folder")continue;if(&rows[i]==me)k=walk.size();walk.push_back(rows[i]);}
                if(!walk.empty()){try{if(showPolicyProperties(h,target,walk,k))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Group Policy Editor",MB_ICONERROR);}}return;}
        }
        if(id==Properties&&active->id==Module::Users){
            if(row->value==L"folder"){Text cat(reinterpret_cast<const wchar_t*>(row->identity.data()),row->identity.size()/sizeof(wchar_t));selectCategory(cat==L"Users"?L"User":L"Group");return;}
            try{if(row->type==L"Group"?showGroupProperties(h,target,row->name):showUserProperties(h,target,row->name))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Local Users and Groups",MB_ICONERROR);}return;}
        if(id==Properties&&active->id==Module::Security){
            if(row->value==L"folder"){Text cat(reinterpret_cast<const wchar_t*>(row->identity.data()),row->identity.size()/sizeof(wchar_t));selectCategory(cat);return;}
            try{if(showSecurityProperties(h,target,*row))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Local Security Policy",MB_ICONERROR);}return;}
        if(id==Properties&&active->id==Module::Devices&&target.machine.empty()){if(showDeviceProperties(h,row->value))refresh();return;}
        if(id==Properties&&active->id==Module::Disks&&target.machine.empty()&&_wcsnicmp(row->name.c_str(),L"\\\\.\\PHYSICALDRIVE",17)==0){try{showDiskProperties(h,DWORD(_wtoi(row->name.c_str()+17)));}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Disk properties",MB_ICONERROR);}return;}
        if(id==Properties&&active->id==Module::Services){if(showServiceProperties(h,target,row->name))refresh();return;}
        if(id==Properties&&active->id==Module::Tasks&&row->type==L"Scheduled task"){try{if(showTaskDialog(h,target,row->name,false))refresh();}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Task Scheduler",MB_ICONERROR);}return;}
        if(id==Properties){detail=itemDetails(active->id,target,*row);DialogBoxParamW(nullptr,MAKEINTRESOURCEW(3),h,detailDialog,reinterpret_cast<LPARAM>(detail.c_str()));return;}
        if(id==ReadPermissions&&hasPermissions(active->id)){
            std::lock_guard guard(worker->lock);auto n=++worker->serial;worker->result.reset();worker->job=Job{active->id,target,n,row->name};worker->cv.notify_one();SetWindowTextW(status,L"Reading permissions...");return;}
        if((id==EnableTask||id==DisableTask)&&active->id==Module::Tasks){
            Text name=row->name;Text question=(id==EnableTask?L"Enable ":L"Disable ")+name+L" on "+(target.machine.empty()?L"this computer":target.machine)+L"?";
            if(MessageBoxW(h,question.c_str(),L"Task Scheduler",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES){enableTask(target,name,id==EnableTask);refresh();}return;}
        if(id==Copy){HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,(detail.size()+1)*sizeof(wchar_t));wincheck(mem!=nullptr,L"Allocate clipboard");
            auto data=GlobalLock(mem);if(!data){GlobalFree(mem);wincheck(false,L"Lock clipboard data");}memcpy(data,detail.c_str(),(detail.size()+1)*sizeof(wchar_t));GlobalUnlock(mem);
            if(!OpenClipboard(h)){GlobalFree(mem);wincheck(false,L"Open clipboard");}
            BOOL ok=EmptyClipboard()&&SetClipboardData(CF_UNICODETEXT,mem)!=nullptr;DWORD e=GetLastError();CloseClipboard();if(!ok){GlobalFree(mem);throw Failure{L"Copy row",e,false};}return;}
        if(id==ServiceHelp){MessageBoxW(h,L"Services lists the services on this computer. Select a service to start, stop, pause, resume or restart it, "
            L"or open its properties to change how it starts, which account it logs on with, what happens when it fails and which components it depends on.",L"Services",MB_ICONINFORMATION);return;}
        if(id>=PauseService&&id<=RestartService&&active->id==Module::Services){Text name=row->name;
            if(id==RestartService){controlService(target,name,ServiceOp::Stop);waitServiceState(target,name,SERVICE_STOPPED,30000);controlService(target,name,ServiceOp::Start);}
            else controlService(target,name,id==PauseService?ServiceOp::Pause:ServiceOp::Resume);refresh();return;}
        if(id==UninstallDev&&active->id==Module::Devices&&target.machine.empty()){
            if(MessageBoxW(h,(L"Uninstall "+row->name+L"?\r\n"+row->value).c_str(),L"Uninstall Device",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return;
            if(uninstallDevice(row->value))MessageBoxW(h,L"Windows requires a restart to finish the device change.",L"Device Manager",MB_OK);refresh();return;}
        if((id==Start||id==Stop)&&active->id==Module::Services){
            Text name=row->name;Text question=(id==Start?L"Start ":L"Stop ")+name+L" on "+(target.machine.empty()?L"this computer":target.machine)+L"?";
            if(MessageBoxW(h,question.c_str(),L"Services",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES){changeService(target,name,id==Start);refresh();}
        }
    }
    LRESULT dispatch(UINT m,WPARAM w,LPARAM l){
        switch(m){
        case WM_CREATE:init();return 0;
        case WM_TIMER:if(w==1&&live&&!loading)refresh(true);return 0;
        case WM_SIZE:layout();return 0;
        case WM_SETTINGCHANGE:if(list)theme();return 0;
        case WM_DPICHANGED:{dpi=HIWORD(w);auto r=reinterpret_cast<RECT*>(l);fonts();loadIcons();SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOACTIVATE|SWP_NOZORDER);layout();return 0;}
        case WM_INITMENUPOPUP:{auto menu=reinterpret_cast<HMENU>(w);if(menu==contextMenus[0]||menu==contextMenus[1])return 0;
            if(w11){HMENU bar=GetMenu(h);if(menu==GetSubMenu(bar,1)){rebuildActionMenu(menu);return 0;}if(menu==GetSubMenu(bar,2)){CheckMenuRadioItem(menu,compmgmt::ViewLarge,compmgmt::ViewDetail,compmgmt::ViewLarge+viewMode,MF_BYCOMMAND);return 0;}}
            enableVerbs(menu);return 0;}
        case WM_MENUSELECT:if(w11&&statusBar){UINT flags=HIWORD(w);bool closed=(flags==0xFFFF&&!l)||(flags&MF_POPUP);const wchar_t* t=closed?(certFrame?certStatus.c_str():L""):compmgmt::hint(int(LOWORD(w)));if(certFrame&&!closed&&!*t)t=certmgr::hint(int(LOWORD(w)));SendMessageW(statusBar,SB_SETTEXTW,0,reinterpret_cast<LPARAM>(t));}break;
        case WM_CONTEXTMENU:if(reinterpret_cast<HWND>(w)==GetDlgItem(h,List)&&active->id==Module::Services&&selected()){serviceMenu(h,l);return 0;}break;
        case WM_COMMAND:if(LOWORD(w)==Search&&HIWORD(w)==EN_CHANGE)filter();else command(LOWORD(w));return 0;
        case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);if(w11&&n->code==TTN_GETDISPINFOW){auto d=reinterpret_cast<NMTTDISPINFOW*>(l);const wchar_t* tip=compmgmt::tooltip(int(d->hdr.idFrom));if(certFrame&&!*tip)tip=certmgr::tooltip(int(d->hdr.idFrom));d->lpszText=const_cast<wchar_t*>(tip);return 0;}
            if(certFrame&&n->idFrom==Tree&&n->code==TVN_ITEMEXPANDINGW){auto t=reinterpret_cast<NMTREEVIEWW*>(l);if((t->action&TVE_EXPAND)&&!TreeView_GetChild(tree,t->itemNew.hItem)){TVITEMW it{};it.mask=TVIF_HANDLE|TVIF_CHILDREN;it.hItem=t->itemNew.hItem;it.cChildren=0;TreeView_SetItem(tree,&it);return TRUE;}}if(n->idFrom==Tree&&n->code==TVN_SELCHANGEDW){auto t=reinterpret_cast<NMTREEVIEWW*>(l);size_t i=size_t(t->itemNew.lParam);if(!i||i>nav.size())return 0;auto& node=nav[i-1];navIndex=i-1;if(w11&&!navigating){history.resize(historyPos);history.push_back(i);historyPos=history.size();}
                KillTimer(h,1);live=false;bool changed=active!=node.snapin;active=node.snapin;category=node.category;folderNameOnly=false;if(!node.channel.empty()){target.channel=node.channel;target.logFile=node.file;}
                if(node.view==AdministrativeEventsPending)try{auto query=administrativeEvents(target).queryList;for(auto& n:nav)if(n.view==AdministrativeEventsPending)n.view=query;}catch(const Failure&){}
                target.view=node.view;activeViewFile=node.viewFile;target.query.clear();
                if(active->id==Module::Performance){live=true;SetTimer(h,1,2000,nullptr);}if(changed||active->id==Module::Security||active->id==Module::Users||active->id==Module::Events||(w11&&(active->id==Module::Computer||certFrame))){setColumns();syncListIcons();tabsFor();}cpu.reset();layout();refresh();}
            if(n->idFrom==107&&n->code==TCN_SELCHANGE){if(active->id==Module::Policy){standardView=TabCtrl_GetCurSel(tabs)==1;setColumns();layout();showPreview();InvalidateRect(list,nullptr,FALSE);}else showPreview();}
            if(n->idFrom==List&&n->code==LVN_ITEMCHANGED){auto c=reinterpret_cast<NMLISTVIEW*>(l);if((c->uChanged&LVIF_STATE)&&(c->uNewState&LVIS_SELECTED)&&!(c->uOldState&LVIS_SELECTED))showPreview();if(w11&&(c->uChanged&LVIF_STATE)&&((c->uNewState^c->uOldState)&LVIS_SELECTED))updateActions();}
            if(n->idFrom==List&&n->code==LVN_GETDISPINFOW){auto& item=reinterpret_cast<NMLVDISPINFOW*>(l)->item;
                if((item.mask&LVIF_IMAGE)&&item.iItem>=0&&size_t(item.iItem)<shown.size())item.iImage=w11&&container()?containerIcon(item.iItem):certFrame?nodeImage(category.rfind(L"crl:",0)==0?compmgmt::NodeKind::Crl:compmgmt::NodeKind::Certificate):active->id==Module::Devices?rowIcon(rows[shown[item.iItem]]):active->id==Module::Events?(folder()?I_IMAGENONE:levelImage(rows[shown[item.iItem]])):active->id==Module::Users&&rows[shown[item.iItem]].value!=L"folder"?(rows[shown[item.iItem]].type==L"Group"?1:0):I_IMAGENONE;
                if((item.mask&LVIF_TEXT)&&item.iItem>=0&&size_t(item.iItem)<shown.size()){auto& r=rows[shown[item.iItem]];static const Text none;size_t k=size_t(item.iSubItem);
                    auto& s=!r.cells.empty()?(k<r.cells.size()?r.cells[k]:none):k==0?r.name:k==1?r.type:k==2?r.value:none;lstrcpynW(item.pszText,s.c_str(),item.cchTextMax);}}
            // owner-data list: type-ahead finds the next row whose first column starts with the typed text
            if(n->idFrom==List&&n->code==LVN_ODFINDITEMW){auto f=reinterpret_cast<NMLVFINDITEMW*>(l);if(!(f->lvfi.flags&(LVFI_STRING|LVFI_PARTIAL))||!f->lvfi.psz)return -1;
                size_t len=wcslen(f->lvfi.psz),count=shown.size();if(!len||!count)return -1;size_t start=f->iStart<0?0:size_t(f->iStart)%count;
                for(size_t k=0;k<count;++k){size_t i=(start+k)%count;auto& r=rows[shown[i]];const Text& t=r.cells.empty()?r.name:r.cells[0];
                    if(t.size()>=len&&!_wcsnicmp(t.c_str(),f->lvfi.psz,len))return LRESULT(i);}return -1;}
            if(n->idFrom==List&&(n->code==NM_DBLCLK||n->code==NM_RETURN)){if((w11&&container()&&(certFrame||category.empty()))||folder()){if(auto r=selected())openChild(r->name);}else if(certFrame)command(certmgr::Open);else command(Properties);}return 0;}
        case Ready:{
            Response reply;
            {std::lock_guard guard(worker->lock);if(!worker->result||w!=worker->serial)return 0;reply=std::move(*worker->result);worker->result.reset();}
            if(!reply.securityItem.empty()){
                Text detail=reply.securityItem+L"\r\n\r\n"+(reply.error.empty()?reply.descriptor:reply.error);
                filter();DialogBoxParamW(nullptr,MAKEINTRESOURCEW(3),h,detailDialog,reinterpret_cast<LPARAM>(detail.c_str()));
            }else{rows=std::move(reply.rows);failure=std::move(reply.error);loading=false;if(active->id==Module::Performance){cpu.record(rows);InvalidateRect(chart,nullptr,FALSE);}
                if(folder()){bool nameOnly=!rows.empty();for(auto& r:rows)nameOnly=nameOnly&&r.value.empty();if(nameOnly!=folderNameOnly){folderNameOnly=nameOnly;setColumns();}} // a folder row carries no channel
                filter();
                /* a folder page selects its first row when it opens, as on Windows */
                if(folder()&&!shown.empty()&&pendingView.selectedName.empty())ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                if(!pendingView.selectedName.empty()){for(size_t i=0;i<shown.size();++i){const auto& r=rows[shown[i]];if(r.name==pendingView.selectedName&&r.type==pendingView.selectedType&&identity(r)==pendingView.selectedIdentity){ListView_SetItemState(list,int(i),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);ListView_EnsureVisible(list,int(i),FALSE);break;}}pendingView.selectedName.clear();}}return 0;}
        case WM_DRAWITEM:{auto d=reinterpret_cast<DRAWITEMSTRUCT*>(l);if(chart&&d->hwndItem==chart&&brush){cpu.paint(*d,font,brush,dark,dpi);return TRUE;}break;}
        case WM_ERASEBKGND:if(brush){RECT r{};GetClientRect(h,&r);FillRect(reinterpret_cast<HDC>(w),&r,brush);return 1;}break;
        case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:if(brush){auto dc=reinterpret_cast<HDC>(w);SetTextColor(dc,dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT));SetBkColor(dc,dark?RGB(32,32,32):GetSysColor(COLOR_WINDOW));return reinterpret_cast<LRESULT>(brush);}break;
        case WM_DESTROY:{std::lock_guard guard(worker->lock);worker->quit=true;++worker->serial;worker->cv.notify_one();PostQuitMessage(0);return 0;}
        }return DefWindowProcW(h,m,w,l);
    }
public:~Window(){if(verbTemplate)DestroyMenu(verbTemplate);if(font)DeleteObject(font);if(brush)DeleteObject(brush);if(icons)ImageList_Destroy(icons);if(levelIcons)ImageList_Destroy(levelIcons);if(accounts)ImageList_Destroy(accounts);}
};
}
int show(const Snapin& s,Target target,WorkspaceView view){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_TREEVIEW_CLASSES|ICC_LISTVIEW_CLASSES|ICC_TAB_CLASSES};wincheck(InitCommonControlsEx(&cc)!=0,L"Initialize common controls");
    bool maximized=view.maximized;Window app(s,std::move(target),std::move(view));WNDCLASSW wc{};wc.lpfnWndProc=Window::proc;wc.hInstance=GetModuleHandleW(nullptr);wc.hIcon=LoadIconW(wc.hInstance,MAKEINTRESOURCEW(1));wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=L"Orosi.ManagementConsole";wc.lpszMenuName=MAKEINTRESOURCEW(1);
    wincheck(RegisterClassW(&wc)!=0,L"Register console window");
    auto h=CreateWindowW(wc.lpszClassName,L"Orosi Management Console",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1000,680,nullptr,nullptr,wc.hInstance,&app);
    wincheck(h!=nullptr,L"Create console");ShowWindow(h,maximized?SW_SHOWMAXIMIZED:SW_SHOWNORMAL);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){
        if(msg.message==WM_KEYDOWN){if(GetKeyState(VK_CONTROL)<0&&msg.wParam=='S'){SendMessageW(h,WM_COMMAND,234,0);continue;}if(msg.wParam==VK_F5){app.shortcut(Refresh);continue;}}
        if(msg.message==WM_SYSKEYDOWN&&msg.wParam==VK_RETURN&&GetFocus()==GetDlgItem(h,List)){app.shortcut(Properties);continue;}
        if(msg.message==WM_KEYDOWN){
            if(GetKeyState(VK_CONTROL)<0&&msg.wParam=='F'){SetFocus(GetDlgItem(h,Search));continue;}
            if(GetKeyState(VK_CONTROL)<0&&msg.wParam=='C'&&GetFocus()==GetDlgItem(h,List)){app.shortcut(Copy);continue;}if(msg.wParam==VK_RETURN&&GetFocus()==GetDlgItem(h,List)){app.shortcut(Properties);continue;}
            // Performance Monitor only: Ctrl+N adds counters, Del removes the selected one; other modules get the keys unchanged
            if(app.performance()&&GetKeyState(VK_CONTROL)<0&&msg.wParam=='N'){app.shortcut(235);continue;}
            if(app.performance()&&msg.wParam==VK_DELETE&&GetFocus()==GetDlgItem(h,List)){app.shortcut(236);continue;}
            if(app.users()&&msg.wParam==VK_DELETE&&GetFocus()==GetDlgItem(h,List)){app.shortcut(DeleteAccount);continue;} // lusrmgr: Del deletes, F2 renames
            if(app.users()&&msg.wParam==VK_F2&&GetFocus()==GetDlgItem(h,List)){app.shortcut(RenameAccount);continue;}}
        if(!IsDialogMessageW(h,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }return int(msg.wParam);
}
}