// Orosi: Device Manager properties as on Windows 11 (General, Driver, Details, Resources).
// deviceInfo() has no UI so the VM readback tests read the same data. Language: C++.
#include "console.hpp"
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
    info.details.push_back({L"Device instance path",{instance}});
    for(auto& [n,key]:props){auto v=registryProperty(set.h,d,key);if(!v.empty())info.details.push_back({n,v});}
    DEVINST dev=0;if(CM_Locate_DevNodeW(&dev,const_cast<DEVINSTID_W>(instance.c_str()),CM_LOCATE_DEVNODE_NORMAL)==CR_SUCCESS)readResources(dev,info);
    return info;
}
namespace {
struct Sheet{Text instance;DeviceInfo info;bool changed=false;};
Sheet* sheet(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void reload(Sheet& s){try{s.info=deviceInfo(s.instance);}catch(const Failure&){}}
INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);auto& i=sheet(h)->info;
        SetDlgItemTextW(h,3001,i.name.c_str());SetDlgItemTextW(h,3002,i.classDescription.c_str());SetDlgItemTextW(h,3003,i.manufacturer.c_str());
        SetDlgItemTextW(h,3004,i.location.empty()?L"Unknown":i.location.c_str());SetDlgItemTextW(h,3005,i.status.c_str());return TRUE;}
    return FALSE;
}
void showDriver(HWND h){auto& i=sheet(h)->info;SetDlgItemTextW(h,3101,i.name.c_str());SetDlgItemTextW(h,3102,i.provider.empty()?L"Unknown":i.provider.c_str());
    SetDlgItemTextW(h,3103,i.driverDate.empty()?L"Not available":i.driverDate.c_str());SetDlgItemTextW(h,3104,i.driverVersion.empty()?L"Not available":i.driverVersion.c_str());
    SetDlgItemTextW(h,3105,i.infPath.c_str());SetDlgItemTextW(h,3106,i.service.c_str());SetDlgItemTextW(h,3110,i.problem==CM_PROB_DISABLED?L"&Enable Device":L"&Disable Device");}
INT_PTR CALLBACK driverPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);showDriver(h);return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==3110||LOWORD(w)==3111)){auto& s=*sheet(h);
        try{if(LOWORD(w)==3110){bool enable=s.info.problem==CM_PROB_DISABLED;
                if(!enable&&MessageBoxW(h,L"Disabling this device will cause it to stop functioning.\nDo you really want to disable it?",s.info.name.c_str(),MB_YESNO|MB_ICONWARNING)!=IDYES)return TRUE;
                if(setDeviceEnabled(s.instance,enable))MessageBoxW(h,L"Windows requires a restart to finish the device change.",L"Device Manager",MB_OK);reload(s);showDriver(h);}
            else{if(MessageBoxW(h,(L"You are about to uninstall this device from your system:\n"+s.info.name).c_str(),L"Uninstall Device",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return TRUE;
                uninstallDevice(s.instance);PropSheet_PressButton(GetParent(h),PSBTN_OK);}
            s.changed=true;}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Device Manager",MB_ICONERROR);}return TRUE;}
    return FALSE;
}
void showDetail(HWND h){auto& i=sheet(h)->info;int k=int(SendDlgItemMessageW(h,3201,CB_GETCURSEL,0,0));SendDlgItemMessageW(h,3202,LB_RESETCONTENT,0,0);
    if(k>=0&&size_t(k)<i.details.size())for(auto& v:i.details[k].values)SendDlgItemMessageW(h,3202,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(v.c_str()));}
INT_PTR CALLBACK detailsPage(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);auto& i=sheet(h)->info;
        for(auto& p:i.details)SendDlgItemMessageW(h,3201,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(p.name.c_str()));
        SendDlgItemMessageW(h,3201,CB_SETCURSEL,i.details.size()>1?1:0,0);showDetail(h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==3201&&HIWORD(w)==CBN_SELCHANGE){showDetail(h);return TRUE;}
    return FALSE;
}
INT_PTR CALLBACK resourcesPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);auto& i=sheet(h)->info;HWND list=GetDlgItem(h,3301);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(L"Resource type");c.cx=130;ListView_InsertColumn(list,0,&c);
        c.pszText=const_cast<LPWSTR>(L"Setting");c.cx=260;ListView_InsertColumn(list,1,&c);
        for(size_t k=0;k<i.resources.size();++k){LVITEMW it{LVIF_TEXT};it.iItem=int(k);it.pszText=const_cast<LPWSTR>(i.resources[k].first.c_str());ListView_InsertItem(list,&it);
            ListView_SetItemText(list,int(k),1,const_cast<LPWSTR>(i.resources[k].second.c_str()));}
        SetDlgItemTextW(h,3302,i.resources.empty()?L"This device is not using any resources.":(i.resourceSource==L"boot"?L"Setting based on: Basic configuration (boot)":L"Setting based on: Current configuration"));return TRUE;}
    return FALSE;
}
}
bool showDeviceProperties(HWND owner,const Text& instance){
    Sheet s{instance,deviceInfo(instance)};DLGPROC procs[]={generalPage,driverPage,detailsPage,resourcesPage};PROPSHEETPAGEW pages[4]{};
    for(int i=0;i<4;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(30+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&s);}
    Text caption=s.info.name+L" Properties";PROPSHEETHEADERW hd{sizeof(hd)};hd.dwFlags=PSH_PROPSHEETPAGE|PSH_NOAPPLYNOW|PSH_NOCONTEXTHELP;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);
    hd.pszCaption=caption.c_str();hd.nPages=4;hd.ppsp=pages;PropertySheetW(&hd);return s.changed;
}
}
