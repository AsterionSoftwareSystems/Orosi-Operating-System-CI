// Orosi: Device Manager properties as on Windows 11 (General, class pages, Driver, Details, Events, Resources),
// the Driver File Details, Update Drivers, Uninstall Device and Add Drivers dialogs.
// deviceInfo() has no UI so the VM readback tests read the same data. Language: C++.
#include "devmgr.hpp"
#include <windowsx.h>
#include <shlobj.h>
#include <winevt.h>
#include <commctrl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <cstdio>
namespace orosi {
namespace {
struct DevSet{HDEVINFO h=INVALID_HANDLE_VALUE;~DevSet(){if(h!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(h);}};
std::vector<Text> registryProperty(HDEVINFO h,SP_DEVINFO_DATA& d,DWORD key){
    std::vector<Text> out;DWORD type=0,size=0;SetupDiGetDeviceRegistryPropertyW(h,&d,key,&type,nullptr,0,&size);if(!size)return out;
    std::vector<BYTE> b(size+4);if(!SetupDiGetDeviceRegistryPropertyW(h,&d,key,&type,b.data(),size,nullptr))return out;auto s=reinterpret_cast<const wchar_t*>(b.data());
    if(type==REG_MULTI_SZ){for(;*s;s+=wcslen(s)+1)out.push_back(s);}else if(type==REG_SZ||type==REG_EXPAND_SZ){if(*s)out.push_back(s);}
    else if(type==REG_DWORD&&size>=4){out.push_back(std::to_wstring(*reinterpret_cast<const DWORD*>(b.data())));}return out;
}
Text first(const std::vector<Text>& v){return v.empty()?Text{}:v.front();}
Text hex(DWORDLONG v,int width){wchar_t b[32]{};swprintf_s(b,L"%0*llX",width,v);return b;}
void readResources(DEVINST dev,DeviceInfo& info){
    for(ULONG kind:{ALLOC_LOG_CONF,BOOT_LOG_CONF}){LOG_CONF conf=0;if(CM_Get_First_Log_Conf(&conf,dev,kind)!=CR_SUCCESS)continue;
        RES_DES des=0,next=0;RESOURCEID id=0;LOG_CONF cur=conf;bool any=false;
        for(auto cr=CM_Get_Next_Res_Des(&next,cur,ResType_All,&id,0);cr==CR_SUCCESS;cr=CM_Get_Next_Res_Des(&next,des,ResType_All,&id,0)){
            if(des)CM_Free_Res_Des_Handle(des);des=next;ULONG size=0;if(CM_Get_Res_Des_Data_Size(&size,des,0)!=CR_SUCCESS||!size)continue;
            std::vector<BYTE> b(size);if(CM_Get_Res_Des_Data(des,b.data(),size,0)!=CR_SUCCESS)continue;any=true;
            switch(id){
            case ResType_IO:{auto r=reinterpret_cast<IO_DES*>(b.data());info.resources.push_back({L"I/O Range",hex(r->IOD_Alloc_Base,4)+L" - "+hex(r->IOD_Alloc_End,4)});break;}
            case ResType_Mem:{auto r=reinterpret_cast<MEM_DES*>(b.data());info.resources.push_back({L"Memory Range",hex(r->MD_Alloc_Base,16)+L" - "+hex(r->MD_Alloc_End,16)});break;}
            case ResType_IRQ:{auto r=reinterpret_cast<IRQ_DES*>(b.data());wchar_t s[48]{};swprintf_s(s,L"0x%08X (%02u)",r->IRQD_Alloc_Num,r->IRQD_Alloc_Num);info.resources.push_back({L"IRQ",s});break;}
            case ResType_DMA:{auto r=reinterpret_cast<DMA_DES*>(b.data());wchar_t s[16]{};swprintf_s(s,L"%02u",r->DD_Alloc_Chan);info.resources.push_back({L"DMA",s});break;}
            default:break;}}
        if(des)CM_Free_Res_Des_Handle(des);CM_Free_Log_Conf_Handle(conf);if(any){info.resourceSource=kind==ALLOC_LOG_CONF?L"allocated":L"boot";return;}}
}
}
Text deviceStatusText(bool present,bool started,ULONG problem){
    if(!present)return L"Currently, this hardware device is not connected to the computer. (Code 45)";
    if(problem==CM_PROB_DISABLED)return L"This device is disabled. (Code 22)";
    if(problem)return L"This device is not working properly. (Code "+std::to_wstring(problem)+L")";
    return started?L"This device is working properly.":L"This device is not started.";
}
DeviceInfo deviceInfo(const Text& instance){
    DeviceInfo info;info.instance=instance;DevSet set;set.h=SetupDiCreateDeviceInfoList(nullptr,nullptr);wincheck(set.h!=INVALID_HANDLE_VALUE,L"Open device information set");
    SP_DEVINFO_DATA d{sizeof(d)};wincheck(SetupDiOpenDeviceInfoW(set.h,instance.c_str(),nullptr,0,&d)!=FALSE,L"Select exact device instance");
    info.name=first(registryProperty(set.h,d,SPDRP_FRIENDLYNAME));if(info.name.empty())info.name=first(registryProperty(set.h,d,SPDRP_DEVICEDESC));
    wchar_t cls[256]{};if(SetupDiGetClassDescriptionW(&d.ClassGuid,cls,256,nullptr))info.classDescription=cls;
    info.manufacturer=first(registryProperty(set.h,d,SPDRP_MFG));info.location=first(registryProperty(set.h,d,SPDRP_LOCATION_INFORMATION));info.service=first(registryProperty(set.h,d,SPDRP_SERVICE));
    auto state=deviceState(instance);info.present=state.present;info.started=state.started;info.problem=state.problem;info.status=deviceStatusText(state.present,state.started,state.problem);
    if(HKEY k=SetupDiOpenDevRegKey(set.h,&d,DICS_FLAG_GLOBAL,0,DIREG_DRV,KEY_READ);k!=INVALID_HANDLE_VALUE){
        auto value=[&](const wchar_t* n){wchar_t b[512]{};DWORD sz=sizeof(b)-2,type=0;return RegQueryValueExW(k,n,nullptr,&type,reinterpret_cast<BYTE*>(b),&sz)==ERROR_SUCCESS&&type==REG_SZ?Text(b):Text{};};
        info.provider=value(L"ProviderName");info.driverDate=value(L"DriverDate");info.driverVersion=value(L"DriverVersion");info.infPath=value(L"InfPath");RegCloseKey(k);}
    const std::pair<const wchar_t*,DWORD> props[]={{L"Device description",SPDRP_DEVICEDESC},{L"Hardware Ids",SPDRP_HARDWAREID},{L"Compatible Ids",SPDRP_COMPATIBLEIDS},
        {L"Class",SPDRP_CLASS},{L"Class Guid",SPDRP_CLASSGUID},{L"Driver key",SPDRP_DRIVER},{L"Service",SPDRP_SERVICE},{L"Enumerator",SPDRP_ENUMERATOR_NAME},
        {L"Manufacturer",SPDRP_MFG},{L"Friendly name",SPDRP_FRIENDLYNAME},{L"Location information",SPDRP_LOCATION_INFORMATION},
        {L"Physical Device Object name",SPDRP_PHYSICAL_DEVICE_OBJECT_NAME},{L"Upper filters",SPDRP_UPPERFILTERS},{L"Lower filters",SPDRP_LOWERFILTERS},{L"Capabilities",SPDRP_CAPABILITIES}};
    for(auto& [n,key]:props){auto v=registryProperty(set.h,d,key);if(!v.empty())info.details.push_back({n,v});}
    info.details.insert(info.details.begin()+(info.details.empty()?0:1),{L"Device instance path",{instance}}); // after Device description, as on Windows 11
    DEVINST dev=0;if(CM_Locate_DevNodeW(&dev,const_cast<DEVINSTID_W>(instance.c_str()),CM_LOCATE_DEVNODE_NORMAL)==CR_SUCCESS)readResources(dev,info);
    return info;
}
namespace {
struct Sheet{Text instance;DeviceInfo info;GUID cls{};HICON icon{};bool changed=false;};
Sheet* sheet(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void reload(Sheet& s){try{s.info=deviceInfo(s.instance);}catch(const Failure&){}}
// Every page starts with the device icon and name, as on Windows 11.
void header(HWND h,int icon,int name){auto& s=*sheet(h);if(s.icon)SendDlgItemMessageW(h,icon,STM_SETICON,WPARAM(s.icon),0);SetDlgItemTextW(h,name,s.info.name.c_str());}
void bind(HWND h,LPARAM l){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);}
INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& i=sheet(h)->info;header(h,3000,3001);
        SetDlgItemTextW(h,3002,i.classDescription.c_str());SetDlgItemTextW(h,3003,i.manufacturer.empty()?L"Unknown":i.manufacturer.c_str());
        SetDlgItemTextW(h,3004,i.location.empty()?L"Unknown":i.location.c_str());SetDlgItemTextW(h,3005,i.status.c_str());return TRUE;}
    return FALSE;}
INT_PTR CALLBACK driverDetailsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto files=reinterpret_cast<std::vector<devmgr::DriverFile>*>(GetWindowLongPtrW(h,DWLP_USER));
    auto show=[&](int k){if(!files||k<0||size_t(k)>=files->size())return;auto& f=(*files)[size_t(k)];SetDlgItemTextW(h,3703,f.provider.c_str());SetDlgItemTextW(h,3704,f.version.c_str());
        SetDlgItemTextW(h,3705,f.copyright.c_str());SetDlgItemTextW(h,3706,f.signer.c_str());};
    if(m==WM_INITDIALOG){auto p=reinterpret_cast<std::pair<Sheet*,std::vector<devmgr::DriverFile>*>*>(l);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(p->second));files=p->second;
        if(p->first->icon)SendDlgItemMessageW(h,3700,STM_SETICON,WPARAM(p->first->icon),0);SetDlgItemTextW(h,3701,p->first->info.name.c_str());
        for(auto& f:*files)SendDlgItemMessageW(h,3702,LB_ADDSTRING,0,LPARAM(f.path.c_str()));
        if(files->empty())SendDlgItemMessageW(h,3702,LB_ADDSTRING,0,LPARAM(L"No driver files are required or have been loaded for this device."));
        SendDlgItemMessageW(h,3702,LB_SETCURSEL,0,0);show(0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==3702&&HIWORD(w)==LBN_SELCHANGE){show(int(SendDlgItemMessageW(h,3702,LB_GETCURSEL,0,0)));return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(h,IDOK);return TRUE;}
    return FALSE;}
void showDriver(HWND h){auto& s=*sheet(h);auto& i=s.info;header(h,3100,3101);
    SetDlgItemTextW(h,3102,i.provider.empty()?L"Unknown":i.provider.c_str());SetDlgItemTextW(h,3103,i.driverDate.empty()?L"Not available":i.driverDate.c_str());
    SetDlgItemTextW(h,3104,i.driverVersion.empty()?L"Not available":i.driverVersion.c_str());
    Text signer;try{signer=devmgr::driverSigner(s.instance);}catch(const Failure&){signer=L"Not available";}SetDlgItemTextW(h,3105,signer.c_str());
    bool disabled=i.problem==CM_PROB_DISABLED;SetDlgItemTextW(h,3110,disabled?L"&Enable Device":L"&Disable Device");SetDlgItemTextW(h,3116,disabled?L"Enable the device.":L"Disable the device.");
    DEVINST d=0;ULONG st=0,pr=0;bool canDisable=CM_Locate_DevNodeW(&d,const_cast<DEVINSTID_W>(s.instance.c_str()),CM_LOCATE_DEVNODE_NORMAL)==CR_SUCCESS&&CM_Get_DevNode_Status(&st,&pr,d,0)==CR_SUCCESS&&(st&DN_DISABLEABLE);
    EnableWindow(GetDlgItem(h,3110),disabled||canDisable);EnableWindow(GetDlgItem(h,3116),disabled||canDisable);
    bool back=devmgr::canRollBack(s.instance);EnableWindow(GetDlgItem(h,3114),back);EnableWindow(GetDlgItem(h,3115),back);}
INT_PTR CALLBACK driverPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);showDriver(h);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;auto& s=*sheet(h);int id=LOWORD(w);
    try{switch(id){
        case 3112:{auto files=devmgr::driverFiles(s.instance);std::pair<Sheet*,std::vector<devmgr::DriverFile>*> p{&s,&files};
            DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(37),h,driverDetailsProc,LPARAM(&p));return TRUE;}
        case 3113:if(devmgr::showUpdateDriver(h,s.instance)){s.changed=true;reload(s);showDriver(h);}return TRUE;
        case 3114:{if(MessageBoxW(h,L"Are you sure you would like to roll back to the previously installed driver software?",L"Driver Package rollback",MB_YESNO|MB_ICONQUESTION)!=IDYES)return TRUE;
            HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));bool restart=false;devmgr::rollBack(s.instance,&restart);SetCursor(old);
            if(restart)MessageBoxW(h,L"Your hardware settings have changed. You must restart your computer for these changes to take effect.",L"System Settings Change",MB_OK|MB_ICONINFORMATION);
            s.changed=true;reload(s);showDriver(h);return TRUE;}
        case 3110:{bool enable=s.info.problem==CM_PROB_DISABLED;
            if(!enable&&MessageBoxW(h,L"Disabling this device will cause it to stop functioning.\nDo you really want to disable it?",s.info.name.c_str(),MB_YESNO|MB_ICONWARNING)!=IDYES)return TRUE;
            if(setDeviceEnabled(s.instance,enable))MessageBoxW(h,L"Your hardware settings have changed. You must restart your computer for these changes to take effect.",L"System Settings Change",MB_OK|MB_ICONINFORMATION);
            s.changed=true;reload(s);showDriver(h);return TRUE;}
        case 3111:if(devmgr::showUninstall(h,s.instance,s.info.name)){s.changed=true;PropSheet_PressButton(GetParent(h),PSBTN_OK);}return TRUE;}}
    catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Device Manager",MB_ICONERROR);return TRUE;}
    return FALSE;}
void showDetail(HWND h){auto& i=sheet(h)->info;int k=int(SendDlgItemMessageW(h,3201,CB_GETCURSEL,0,0));SendDlgItemMessageW(h,3202,LB_RESETCONTENT,0,0);
    if(k>=0&&size_t(k)<i.details.size())for(auto& v:i.details[size_t(k)].values)SendDlgItemMessageW(h,3202,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(v.c_str()));}
INT_PTR CALLBACK detailsPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& i=sheet(h)->info;header(h,3200,3203);
        for(auto& p:i.details)SendDlgItemMessageW(h,3201,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(p.name.c_str()));
        SendDlgItemMessageW(h,3201,CB_SETCURSEL,0,0);showDetail(h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==3201&&HIWORD(w)==CBN_SELCHANGE){showDetail(h);return TRUE;}
    if(m==WM_CONTEXTMENU&&HWND(w)==GetDlgItem(h,3202)){int k=int(SendDlgItemMessageW(h,3202,LB_GETCURSEL,0,0));if(k<0)return TRUE;
        HMENU menu=CreatePopupMenu();AppendMenuW(menu,MF_STRING,1,L"&Copy");POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if(TrackPopupMenu(menu,TPM_RETURNCMD,p.x,p.y,0,h,nullptr)==1){int n=int(SendDlgItemMessageW(h,3202,LB_GETTEXTLEN,k,0));Text t(size_t(n)+1,L'\0');SendDlgItemMessageW(h,3202,LB_GETTEXT,k,LPARAM(t.data()));
            if(OpenClipboard(h)){EmptyClipboard();HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,t.size()*sizeof(wchar_t));if(g){memcpy(GlobalLock(g),t.c_str(),t.size()*sizeof(wchar_t));GlobalUnlock(g);if(!SetClipboardData(CF_UNICODETEXT,g))GlobalFree(g);}CloseClipboard();}}
        DestroyMenu(menu);return TRUE;}
    return FALSE;}
// Events: the device's Plug and Play events in the System log.
struct DeviceEvent{Text time,description,message;};
std::vector<DeviceEvent> deviceEvents(const Text& instance){
    std::vector<DeviceEvent> out;EVT_HANDLE q=EvtQuery(nullptr,L"System",L"*[System[Provider[@Name='Microsoft-Windows-Kernel-PnP' or @Name='Microsoft-Windows-UserPnp' or @Name='PlugPlayManager']]]",EvtQueryChannelPath|EvtQueryReverseDirection);
    if(!q)return out;Text want=instance;CharUpperBuffW(want.data(),DWORD(want.size()));
    for(int guard=0;guard<64&&out.size()<64;++guard){EVT_HANDLE ev[16];DWORD got=0;if(!EvtNext(q,16,ev,500,0,&got)||!got)break;
        for(DWORD i=0;i<got;++i){DWORD used=0,props=0;EvtRender(nullptr,ev[i],EvtRenderEventXml,0,nullptr,&used,&props);Text xml(used/sizeof(wchar_t)+1,L'\0');
            if(used&&EvtRender(nullptr,ev[i],EvtRenderEventXml,used,xml.data(),&used,&props)){Text up=xml;CharUpperBuffW(up.data(),DWORD(up.size()));
                if(up.find(want)!=Text::npos){DeviceEvent e;auto t=xml.find(L"SystemTime='");if(t==Text::npos)t=xml.find(L"SystemTime=\"");if(t!=Text::npos)e.time=xml.substr(t+12,19);
                    for(auto& c:e.time)if(c==L'T')c=L' ';
                    auto p=xml.find(L"Name='");if(p==Text::npos)p=xml.find(L"Name=\"");Text provider=p!=Text::npos?xml.substr(p+6,xml.find_first_of(L"'\"",p+6)-p-6):Text{};
                    EVT_HANDLE meta=EvtOpenPublisherMetadata(nullptr,provider.c_str(),nullptr,0,0);DWORD n=0;
                    if(meta){EvtFormatMessage(meta,ev[i],0,0,nullptr,EvtFormatMessageEvent,0,nullptr,&n);if(n){Text msg(n,L'\0');if(EvtFormatMessage(meta,ev[i],0,0,nullptr,EvtFormatMessageEvent,n,msg.data(),&n))e.message=msg.c_str();}EvtClose(meta);}
                    if(e.message.empty())e.message=provider;e.description=e.message.substr(0,e.message.find_first_of(L"\r\n"));out.push_back(std::move(e));}}
            EvtClose(ev[i]);}}
    EvtClose(q);return out;}
struct EventsState{std::vector<DeviceEvent> events;};
INT_PTR CALLBACK eventsPage(HWND h,UINT m,WPARAM w,LPARAM l){
    auto st=reinterpret_cast<EventsState*>(GetPropW(h,L"OrosiEvents"));
    if(m==WM_INITDIALOG){bind(h,l);header(h,3600,3601);st=new EventsState;SetPropW(h,L"OrosiEvents",st);st->events=deviceEvents(sheet(h)->instance);HWND list=GetDlgItem(h,3602);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(L"Timestamp");c.cx=140;ListView_InsertColumn(list,0,&c);
        c.pszText=const_cast<LPWSTR>(L"Description");c.cx=240;ListView_InsertColumn(list,1,&c);
        for(size_t k=0;k<st->events.size();++k){LVITEMW it{LVIF_TEXT};it.iItem=int(k);it.pszText=st->events[k].time.data();ListView_InsertItem(list,&it);ListView_SetItemText(list,int(k),1,st->events[k].description.data());}
        if(!st->events.empty()){ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);SetDlgItemTextW(h,3603,st->events[0].message.c_str());}
        else SetDlgItemTextW(h,3603,L"No events are recorded for this device.");return TRUE;}
    if(m==WM_NOTIFY&&st){auto n=reinterpret_cast<NMLISTVIEW*>(l);if(n->hdr.idFrom==3602&&n->hdr.code==LVN_ITEMCHANGED&&(n->uNewState&LVIS_SELECTED)&&size_t(n->iItem)<st->events.size())
            SetDlgItemTextW(h,3603,st->events[size_t(n->iItem)].message.c_str());return FALSE;}
    if(m==WM_COMMAND&&LOWORD(w)==3604){startSystemTool(L"eventvwr.exe",L"");return TRUE;}
    if(m==WM_DESTROY){delete st;RemovePropW(h,L"OrosiEvents");}
    return FALSE;}
INT_PTR CALLBACK resourcesPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){bind(h,l);auto& s=*sheet(h);auto& i=s.info;header(h,3300,3303);HWND list=GetDlgItem(h,3301);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(L"Resource type");c.cx=110;ListView_InsertColumn(list,0,&c);
        c.pszText=const_cast<LPWSTR>(L"Setting");c.cx=240;ListView_InsertColumn(list,1,&c);
        for(size_t k=0;k<i.resources.size();++k){LVITEMW it{LVIF_TEXT};it.iItem=int(k);it.pszText=const_cast<LPWSTR>(i.resources[k].first.c_str());ListView_InsertItem(list,&it);
            ListView_SetItemText(list,int(k),1,const_cast<LPWSTR>(i.resources[k].second.c_str()));}
        if(!i.resources.empty())ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        const wchar_t* basis=i.resources.empty()?L"":i.resourceSource==L"boot"?L"Basic configuration 0000":L"Current configuration";
        SendDlgItemMessageW(h,3302,CB_ADDSTRING,0,LPARAM(basis));SendDlgItemMessageW(h,3302,CB_SETCURSEL,0,0);CheckDlgButton(h,3305,BST_CHECKED);
        // Conflicting device list: the other devices holding one of these ranges
        Text conflicts;DEVINST self=0;CM_Locate_DevNodeW(&self,const_cast<DEVINSTID_W>(s.instance.c_str()),CM_LOCATE_DEVNODE_NORMAL);
        HDEVINFO all=SetupDiGetClassDevsW(nullptr,nullptr,nullptr,DIGCF_ALLCLASSES|DIGCF_PRESENT);
        if(all!=INVALID_HANDLE_VALUE&&!i.resources.empty()){SP_DEVINFO_DATA d{sizeof(d)};
            for(DWORD k=0;SetupDiEnumDeviceInfo(all,k,&d);++k){if(d.DevInst==self)continue;wchar_t id[MAX_DEVICE_ID_LEN]{};if(CM_Get_Device_IDW(d.DevInst,id,MAX_DEVICE_ID_LEN,0)!=CR_SUCCESS)continue;
                DeviceInfo other;other.instance=id;readResources(d.DevInst,other);
                for(auto& a:i.resources)for(auto& b:other.resources)if(a==b&&a.first!=L"IRQ"){Text n;wchar_t buf[256]{};DWORD type=0;
                    if(SetupDiGetDeviceRegistryPropertyW(all,&d,SPDRP_FRIENDLYNAME,&type,reinterpret_cast<BYTE*>(buf),sizeof(buf)-2,nullptr)||SetupDiGetDeviceRegistryPropertyW(all,&d,SPDRP_DEVICEDESC,&type,reinterpret_cast<BYTE*>(buf),sizeof(buf)-2,nullptr))n=buf;
                    conflicts+=a.first+L" "+a.second+L" used by:\r\n"+n+L"\r\n";}}
            SetupDiDestroyDeviceInfoList(all);}
        SetDlgItemTextW(h,3307,i.resources.empty()?L"This device is not using any resources.":conflicts.empty()?L"No conflicts.":conflicts.c_str());return TRUE;}
    return FALSE;}
}
bool showDeviceProperties(HWND owner,const Text& instance){
    Sheet s{instance,deviceInfo(instance)};
    HDEVINFO set=SetupDiCreateDeviceInfoList(nullptr,nullptr);SP_DEVINFO_DATA d{sizeof(d)};bool haveDev=set!=INVALID_HANDLE_VALUE&&SetupDiOpenDeviceInfoW(set,instance.c_str(),nullptr,0,&d);
    if(haveDev){s.cls=d.ClassGuid;SetupDiLoadClassIcon(&d.ClassGuid,&s.icon,nullptr);}
    auto page=[&](int id,DLGPROC proc){PROPSHEETPAGEW p{sizeof(p)};p.hInstance=GetModuleHandleW(nullptr);p.pszTemplate=MAKEINTRESOURCEW(id);p.pfnDlgProc=proc;p.lParam=reinterpret_cast<LPARAM>(&s);return CreatePropertySheetPageW(&p);};
    std::vector<HPROPSHEETPAGE> pages(64);PROPSHEETHEADERW hd{sizeof(hd)};hd.phpage=pages.data();hd.nPages=0;
    pages[hd.nPages++]=page(30,generalPage);
    // class installer and co-installer pages (Advanced, Port Settings, Power Management, ...) follow General
    if(haveDev){DWORD need=0;if(!SetupDiGetClassDevPropertySheetsW(set,&d,&hd,UINT(pages.size()),&need,DIGCDP_FLAG_ADVANCED)&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&need<UINT(pages.size()))
            SetupDiGetClassDevPropertySheetsW(set,&d,&hd,UINT(pages.size()),nullptr,DIGCDP_FLAG_ADVANCED);}
    if(hd.nPages+4<=pages.size()){pages[hd.nPages++]=page(31,driverPage);pages[hd.nPages++]=page(32,detailsPage);pages[hd.nPages++]=page(36,eventsPage);
        if(!s.info.resources.empty())pages[hd.nPages++]=page(33,resourcesPage);}
    Text caption=s.info.name+L" Properties";hd.dwFlags=PSH_NOAPPLYNOW|PSH_NOCONTEXTHELP|PSH_PROPTITLE*0;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);hd.pszCaption=caption.c_str();
    hd.phpage=pages.data();PropertySheetW(&hd);
    if(set!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(set);if(s.icon)DestroyIcon(s.icon);return s.changed;
}
namespace devmgr {
namespace {
struct UninstallState{Text instance,name;HICON icon{};bool done=false;};
INT_PTR CALLBACK uninstallProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto st=reinterpret_cast<UninstallState*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);st=reinterpret_cast<UninstallState*>(l);if(st->icon)SendDlgItemMessageW(h,3800,STM_SETICON,WPARAM(st->icon),0);
        SetDlgItemTextW(h,3801,st->name.c_str());DEVINST d=0;Text inf;
        // the checkbox is offered for third-party driver packages only, the ones that can leave the driver store
        HDEVINFO set=SetupDiCreateDeviceInfoList(nullptr,nullptr);SP_DEVINFO_DATA dd{sizeof(dd)};
        if(set!=INVALID_HANDLE_VALUE&&SetupDiOpenDeviceInfoW(set,st->instance.c_str(),nullptr,0,&dd)){wchar_t drv[128]{};DWORD t=0;
            if(SetupDiGetDeviceRegistryPropertyW(set,&dd,SPDRP_DRIVER,&t,reinterpret_cast<BYTE*>(drv),sizeof(drv)-2,nullptr)){wchar_t b[MAX_PATH]{};DWORD n=sizeof(b);
                if(RegGetValueW(HKEY_LOCAL_MACHINE,(Text(L"SYSTEM\\CurrentControlSet\\Control\\Class\\")+drv).c_str(),L"InfPath",RRF_RT_REG_SZ,nullptr,b,&n)==ERROR_SUCCESS)inf=b;}}
        if(set!=INVALID_HANDLE_VALUE)SetupDiDestroyDeviceInfoList(set);(void)d;
        ShowWindow(GetDlgItem(h,3802),!_wcsnicmp(inf.c_str(),L"oem",3)?SW_SHOW:SW_HIDE);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){bool restart=false;HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        try{uninstall(st->instance,IsDlgButtonChecked(h,3802)==BST_CHECKED,&restart);st->done=true;}catch(const Failure& f){SetCursor(old);MessageBoxW(h,describe(f).c_str(),L"Uninstall Device",MB_ICONERROR);return TRUE;}
        SetCursor(old);if(restart)MessageBoxW(h,L"Your hardware settings have changed. You must restart your computer for these changes to take effect.",L"System Settings Change",MB_OK|MB_ICONINFORMATION);
        EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
Text browseFolder(HWND owner){BROWSEINFOW bi{};bi.hwndOwner=owner;bi.lpszTitle=L"Select the folder that contains drivers for your hardware.";bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
    Text out;if(auto pidl=SHBrowseForFolderW(&bi)){wchar_t p[MAX_PATH]{};if(SHGetPathFromIDListW(pidl,p))out=p;CoTaskMemFree(pidl);}return out;}
struct UpdateState{Text instance,name;int step=0;bool changed=false;std::vector<DriverChoice> choices;};
void updateStep(HWND h,UpdateState& s,int step){
    s.step=step;int show[][13]={{3901,3902,3903,3904},{3901,3905,3906,3907,3908,3911,3912},{3901,3902,3909,3910,3912},{3901,3902,3912}};
    for(int id=3901;id<=3912;++id){bool on=false;for(int k:show[step])on|=k==id;ShowWindow(GetDlgItem(h,id),on?SW_SHOW:SW_HIDE);}
    Text title=L"Update Drivers - "+s.name;SetWindowTextW(h,title.c_str());SetDlgItemTextW(h,3912,step==3?L"&Close":L"&Next");
    if(step==0){SetDlgItemTextW(h,3901,L"How do you want to search for drivers?");SetDlgItemTextW(h,3902,L"");
        SetDlgItemTextW(h,3903,L"\u2192  Search automatically for drivers\nWindows will search your computer for the best available driver and install it on your device.");
        SetDlgItemTextW(h,3904,L"\u2192  Browse my computer for drivers\nLocate and install a driver manually.");}
    if(step==1){SetDlgItemTextW(h,3901,L"Browse for drivers on your computer");SetDlgItemTextW(h,3905,L"Search for drivers in this location:");
        wchar_t win[MAX_PATH]{};GetWindowsDirectoryW(win,MAX_PATH);if(!GetWindowTextLengthW(GetDlgItem(h,3906)))SetDlgItemTextW(h,3906,win);CheckDlgButton(h,3908,BST_CHECKED);}
    if(step==2){SetDlgItemTextW(h,3901,L"Select the device driver you want to install for this hardware.");SetDlgItemTextW(h,3902,L"");HWND list=GetDlgItem(h,3909);
        if(!Header_GetItemCount(ListView_GetHeader(list))){ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};
            const wchar_t* names[]={L"Model",L"Provider",L"Version",L"Date"};int widths[]={220,110,90,80};for(int k=0;k<4;++k){c.pszText=const_cast<LPWSTR>(names[k]);c.cx=widths[k];ListView_InsertColumn(list,k,&c);}
            CheckDlgButton(h,3910,BST_CHECKED);}
        HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));ListView_DeleteAllItems(list);
        try{s.choices=availableDrivers(s.instance,L"",false,IsDlgButtonChecked(h,3910)==BST_CHECKED);}catch(const Failure&){s.choices.clear();}
        for(size_t k=0;k<s.choices.size();++k){auto& c=s.choices[k];LVITEMW it{LVIF_TEXT};it.iItem=int(k);it.pszText=c.description.data();ListView_InsertItem(list,&it);
            ListView_SetItemText(list,int(k),1,c.provider.data());ListView_SetItemText(list,int(k),2,c.version.data());ListView_SetItemText(list,int(k),3,c.date.data());}
        if(!s.choices.empty())ListView_SetItemState(list,0,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);SetCursor(old);}}
void finish(HWND h,UpdateState& s,Update r,bool restart){updateStep(h,s,3);
    SetDlgItemTextW(h,3901,r==Update::Installed?L"Windows has successfully updated your drivers":r==Update::AlreadyBest?L"The best drivers for your device are already installed":L"Windows could not find drivers for your device");
    Text detail=r==Update::Installed?L"Windows has finished installing the drivers for this device:\n"+s.name:r==Update::AlreadyBest?L"Windows has determined that the best driver for this device is already installed.":
        L"No driver that matches this device was found in the location you chose.";
    if(restart)detail+=L"\nYou must restart your computer for these changes to take effect.";SetDlgItemTextW(h,3902,detail.c_str());if(r==Update::Installed)s.changed=true;}
INT_PTR CALLBACK updateProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto s=reinterpret_cast<UpdateState*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);s=reinterpret_cast<UpdateState*>(l);updateStep(h,*s,0);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;int id=LOWORD(w);
    auto run=[&](const Text& folder,bool recurse,const DriverChoice* c){bool restart=false;HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));Update r=Update::NoneFound;
        try{r=updateDriver(s->instance,folder,recurse,c,&restart);}catch(const Failure& f){SetCursor(old);MessageBoxW(h,describe(f).c_str(),L"Update Drivers",MB_ICONERROR);return;}
        SetCursor(old);finish(h,*s,r,restart);};
    switch(id){
    case 3903:run(L"",false,nullptr);return TRUE;
    case 3904:updateStep(h,*s,1);return TRUE;
    case 3907:{Text f=browseFolder(h);if(!f.empty())SetDlgItemTextW(h,3906,f.c_str());return TRUE;}
    case 3911:updateStep(h,*s,2);return TRUE;
    case 3910:if(HIWORD(w)==BN_CLICKED)updateStep(h,*s,2);return TRUE;
    case 3912:
        if(s->step==3){EndDialog(h,IDOK);return TRUE;}
        if(s->step==1){wchar_t b[MAX_PATH]{};GetDlgItemTextW(h,3906,b,MAX_PATH);if(!*b)return TRUE;run(b,IsDlgButtonChecked(h,3908)==BST_CHECKED,nullptr);return TRUE;}
        if(s->step==2){int k=ListView_GetNextItem(GetDlgItem(h,3909),-1,LVNI_SELECTED);if(k<0||size_t(k)>=s->choices.size())return TRUE;
            auto c=s->choices[size_t(k)];Text dir=c.inf.substr(0,c.inf.find_last_of(L"\\/"));run(dir,false,&c);return TRUE;}
        return TRUE;
    case IDCANCEL:EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
struct AddState{std::vector<Text> staged;};
INT_PTR CALLBACK addProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto s=reinterpret_cast<AddState*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);wchar_t win[MAX_PATH]{};GetWindowsDirectoryW(win,MAX_PATH);SetDlgItemTextW(h,4001,win);CheckDlgButton(h,4003,BST_CHECKED);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    if(LOWORD(w)==4002){Text f=browseFolder(h);if(!f.empty())SetDlgItemTextW(h,4001,f.c_str());return TRUE;}
    if(LOWORD(w)==IDOK){if(!s->staged.empty()||(GetDlgItem(h,4004)&&GetWindowTextLengthW(GetDlgItem(h,4004)))){EndDialog(h,IDOK);return TRUE;}
        wchar_t b[MAX_PATH]{};GetDlgItemTextW(h,4001,b,MAX_PATH);HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        try{s->staged=addDrivers(b,IsDlgButtonChecked(h,4003)==BST_CHECKED);}catch(const Failure& f){SetCursor(old);MessageBoxW(h,describe(f).c_str(),L"Add Drivers",MB_ICONERROR);return TRUE;}
        SetCursor(old);Text r=s->staged.empty()?Text(L"No driver packages were found in this location."):L"Windows has added "+std::to_wstring(s->staged.size())+L" driver package(s) to the driver store:\r\n";
        for(size_t k=0;k<s->staged.size()&&k<6;++k)r+=s->staged[k]+L"  ";SetDlgItemTextW(h,4004,r.c_str());SetDlgItemTextW(h,IDOK,L"&Close");return TRUE;}
    if(LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
HICON classIcon(const Text& instance){HICON icon{};HDEVINFO set=SetupDiCreateDeviceInfoList(nullptr,nullptr);SP_DEVINFO_DATA d{sizeof(d)};
    if(set!=INVALID_HANDLE_VALUE){if(SetupDiOpenDeviceInfoW(set,instance.c_str(),nullptr,0,&d))SetupDiLoadClassIcon(&d.ClassGuid,&icon,nullptr);SetupDiDestroyDeviceInfoList(set);}return icon;}
}
bool showUninstall(HWND owner,const Text& instance,const Text& name){UninstallState s{instance,name,classIcon(instance)};
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(38),owner,uninstallProc,LPARAM(&s));if(s.icon)DestroyIcon(s.icon);return s.done;}
bool showUpdateDriver(HWND owner,const Text& instance){Text name;try{name=deviceInfo(instance).name;}catch(const Failure&){name=instance;}UpdateState s{instance,name};
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(39),owner,updateProc,LPARAM(&s));return s.changed;}
bool showAddDrivers(HWND owner){AddState s;DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(47),owner,addProc,LPARAM(&s));return !s.staged.empty();}
}
}
