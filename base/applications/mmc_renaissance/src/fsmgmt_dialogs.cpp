// Orosi: Shared Folders dialogs as on Windows 11: the Create A Shared Folder Wizard, Offline Settings,
// and a share's property sheet (General, Share Permissions, Security). Share Permissions and Security
// are the system access control editor pages (aclui CreateSecurityPage) over two ISecurityInformation
// implementations: the share's descriptor (NetShare 502/1501) and the folder's own ACL. Its Add button
// is the system object picker. Language: C++20.
#include "fsmgmt.hpp"
#include <commctrl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <lm.h>
#include <initguid.h>
#include <aclui.h>
namespace orosi::fsmgmt {
namespace {
const wchar_t* offlineText(Offline v){
    switch(v){case Offline::None:return L"No files or programs available offline";
    case Offline::Automatic:case Offline::AutomaticOptimized:return L"All files and programs available offline";
    default:return L"Selected files and programs available offline";}}
Text itemText(HWND h,int id){int n=GetWindowTextLengthW(GetDlgItem(h,id));Text t(size_t(n),L'\0');GetDlgItemTextW(h,id,t.data(),n+1);return t;}
HICON stockIcon(SHSTOCKICONID id,int px){ // the stock icon at px pixels, from its location; the system large icon if that fails
    SHSTOCKICONINFO si{sizeof(si)};HICON i=nullptr;
    if(SUCCEEDED(SHGetStockIconInfo(id,SHGSI_ICONLOCATION,&si))&&SHDefExtractIconW(si.szPath,si.iIcon,0,&i,nullptr,MAKELONG(px,px))==S_OK&&i)return i;
    si={sizeof(si)};return SUCCEEDED(SHGetStockIconInfo(id,SHGSI_ICON|(px<=GetSystemMetrics(SM_CXSMICON)?SHGSI_SMALLICON:SHGSI_LARGEICON),&si))?si.hIcon:nullptr;}
// The wizard header picture: the shared folder icon on white, the 49 x 49 header bitmap Wizard97 draws at the right
HBITMAP headerBitmap(){
    HDC screen=GetDC(nullptr);HDC dc=CreateCompatibleDC(screen);HBITMAP bmp=CreateCompatibleBitmap(screen,49,49);ReleaseDC(nullptr,screen);
    if(!dc||!bmp){if(dc)DeleteDC(dc);if(bmp)DeleteObject(bmp);return nullptr;}
    HGDIOBJ old=SelectObject(dc,bmp);RECT r{0,0,49,49};FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    if(HICON i=shareIcon(48)){DrawIconEx(dc,0,0,i,48,48,0,nullptr,DI_NORMAL);DestroyIcon(i);}
    SelectObject(dc,old);DeleteDC(dc);return bmp;}
// Exterior wizard pages (welcome, completion): white page, light panel behind the picture, as on Windows 11
INT_PTR exteriorColors(UINT m,WPARAM wp,LPARAM l){
    static HBRUSH panel=CreateSolidBrush(RGB(233,233,233));
    if(m==WM_CTLCOLORDLG)return INT_PTR(GetStockObject(WHITE_BRUSH));
    if(m!=WM_CTLCOLORSTATIC)return 0;
    bool picture=GetDlgCtrlID(reinterpret_cast<HWND>(l))==9000;SetBkMode(reinterpret_cast<HDC>(wp),TRANSPARENT);
    return INT_PTR(picture?panel:GetStockObject(WHITE_BRUSH));}
// The wizard opens centred on the window that started it
int CALLBACK centreOnOwner(HWND h,UINT m,LPARAM){
    if(m!=PSCB_INITIALIZED)return 0;HWND o=GetWindow(h,GW_OWNER);RECT r{},ro{};
    if(o&&GetWindowRect(h,&r)&&GetWindowRect(o,&ro))
        SetWindowPos(h,nullptr,ro.left+((ro.right-ro.left)-(r.right-r.left))/2,ro.top+((ro.bottom-ro.top)-(r.bottom-r.top))/2,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
    return 0;}
// A self-relative copy of sd holding only its DACL (a share descriptor carries nothing else)
std::vector<BYTE> daclOnly(PSECURITY_DESCRIPTOR sd){
    BOOL present=FALSE,def=FALSE;PACL dacl=nullptr;GetSecurityDescriptorDacl(sd,&present,&dacl,&def);
    SECURITY_DESCRIPTOR abs{};InitializeSecurityDescriptor(&abs,SECURITY_DESCRIPTOR_REVISION);SetSecurityDescriptorDacl(&abs,present,dacl,FALSE);
    DWORD n=0;MakeSelfRelativeSD(&abs,nullptr,&n);std::vector<BYTE> out(n);wincheck(MakeSelfRelativeSD(&abs,out.data(),&n)!=FALSE,L"Build share permissions");return out;}
PSECURITY_DESCRIPTOR localCopy(const std::vector<BYTE>& sd){auto p=LocalAlloc(LMEM_FIXED,sd.size());if(p)memcpy(p,sd.data(),sd.size());return p;}
GENERIC_MAPPING fileMapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
// The minimal COM object both editors share
template<class Self> struct SecurityBase:ISecurityInformation{
    LONG refs=1;
    STDMETHODIMP QueryInterface(REFIID iid,void** out)override{
        if(IsEqualIID(iid,IID_IUnknown)||IsEqualIID(iid,IID_ISecurityInformation)){*out=static_cast<ISecurityInformation*>(this);AddRef();return S_OK;}
        *out=nullptr;return E_NOINTERFACE;}
    STDMETHODIMP_(ULONG) AddRef()override{return ULONG(InterlockedIncrement(&refs));}
    STDMETHODIMP_(ULONG) Release()override{LONG n=InterlockedDecrement(&refs);if(!n)delete static_cast<Self*>(this);return ULONG(n);}
    STDMETHODIMP MapGeneric(GUID*,UCHAR*,ACCESS_MASK* mask)override{MapGenericMask(mask,&fileMapping);return S_OK;}
    STDMETHODIMP PropertySheetPageCallback(HWND,UINT,SI_PAGE_TYPE)override{return S_OK;}
    virtual ~SecurityBase()=default;};
// Share Permissions: the share's descriptor, or a pending one (the wizard's Custom... before the share exists)
struct ShareSecurity:SecurityBase<ShareSecurity>{
    Target target;Text share;std::vector<BYTE>* pending=nullptr;Text server;
    ShareSecurity(Target t,Text s,std::vector<BYTE>* p):target(std::move(t)),share(std::move(s)),pending(p){server=target.machine;}
    STDMETHODIMP GetObjectInformation(PSI_OBJECT_INFO info)override{
        *info={};info->dwFlags=SI_EDIT_PERMS|SI_NO_ACL_PROTECT|SI_PAGE_TITLE;info->hInstance=GetModuleHandleW(nullptr);
        info->pszServerName=server.empty()?nullptr:server.data();info->pszObjectName=share.data();info->pszPageTitle=const_cast<LPWSTR>(L"Share Permissions");return S_OK;}
    STDMETHODIMP GetSecurity(SECURITY_INFORMATION,PSECURITY_DESCRIPTOR* out,BOOL)override{
        try{std::vector<BYTE> sd=pending?*pending:shareDescriptor(target,share);
            if(sd.empty()){ // none stored: no share-level restriction, shown as Everyone with Full Control
                PSECURITY_DESCRIPTOR p=nullptr;ULONG n=0;
                if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;0x1F01FF;;;WD)",SDDL_REVISION_1,&p,&n))return HRESULT_FROM_WIN32(GetLastError());
                sd.assign(static_cast<BYTE*>(p),static_cast<BYTE*>(p)+n);LocalFree(p);}
            *out=localCopy(sd);return *out?S_OK:E_OUTOFMEMORY;}
        catch(const Failure& f){return HRESULT_FROM_WIN32(f.code);}}
    STDMETHODIMP SetSecurity(SECURITY_INFORMATION what,PSECURITY_DESCRIPTOR sd)override{
        if(!(what&DACL_SECURITY_INFORMATION))return S_OK;
        try{auto v=daclOnly(sd);if(pending)*pending=v;else setShareDescriptor(target,share,v);return S_OK;}
        catch(const Failure& f){return HRESULT_FROM_WIN32(f.code);}}
    STDMETHODIMP GetAccessRights(GUID*,DWORD,PSI_ACCESS* access,ULONG* count,ULONG* def)override{
        static SI_ACCESS rights[]={{&GUID_NULL,ShareFullControl,L"Full Control",SI_ACCESS_GENERAL},{&GUID_NULL,ShareChangeMask,L"Change",SI_ACCESS_GENERAL},{&GUID_NULL,ShareReadMask,L"Read",SI_ACCESS_GENERAL}};
        *access=rights;*count=3;*def=2;return S_OK;}
    STDMETHODIMP GetInheritTypes(PSI_INHERIT_TYPE* types,ULONG* count)override{*types=nullptr;*count=0;return S_OK;}};
// Security: the shared folder's own access control list
struct FolderSecurity:SecurityBase<FolderSecurity>{
    Text path,server;bool folder=true;
    FolderSecurity(Text p,Text s):path(std::move(p)),server(std::move(s)){DWORD a=GetFileAttributesW(path.c_str());folder=a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_DIRECTORY);}
    STDMETHODIMP GetObjectInformation(PSI_OBJECT_INFO info)override{
        *info={};info->dwFlags=SI_EDIT_ALL|SI_ADVANCED|(folder?SI_CONTAINER:0);info->hInstance=GetModuleHandleW(nullptr);
        info->pszServerName=server.empty()?nullptr:server.data();info->pszObjectName=path.data();return S_OK;}
    STDMETHODIMP GetSecurity(SECURITY_INFORMATION what,PSECURITY_DESCRIPTOR* out,BOOL)override{
        DWORD rc=GetNamedSecurityInfoW(path.data(),SE_FILE_OBJECT,what,nullptr,nullptr,nullptr,nullptr,out);return HRESULT_FROM_WIN32(rc);}
    STDMETHODIMP SetSecurity(SECURITY_INFORMATION what,PSECURITY_DESCRIPTOR sd)override{
        PSID owner=nullptr,group=nullptr;PACL dacl=nullptr,sacl=nullptr;BOOL present=FALSE,def=FALSE;SECURITY_DESCRIPTOR_CONTROL control=0;DWORD rev=0;
        GetSecurityDescriptorControl(sd,&control,&rev);GetSecurityDescriptorOwner(sd,&owner,&def);GetSecurityDescriptorGroup(sd,&group,&def);
        GetSecurityDescriptorDacl(sd,&present,&dacl,&def);GetSecurityDescriptorSacl(sd,&present,&sacl,&def);
        if(what&DACL_SECURITY_INFORMATION)what|=(control&SE_DACL_PROTECTED)?PROTECTED_DACL_SECURITY_INFORMATION:UNPROTECTED_DACL_SECURITY_INFORMATION;
        if(what&SACL_SECURITY_INFORMATION)what|=(control&SE_SACL_PROTECTED)?PROTECTED_SACL_SECURITY_INFORMATION:UNPROTECTED_SACL_SECURITY_INFORMATION;
        return HRESULT_FROM_WIN32(SetNamedSecurityInfoW(path.data(),SE_FILE_OBJECT,what,owner,group,dacl,sacl));}
    STDMETHODIMP GetAccessRights(GUID*,DWORD,PSI_ACCESS* access,ULONG* count,ULONG* def)override{
        static SI_ACCESS rights[]={{&GUID_NULL,FILE_ALL_ACCESS,L"Full control",SI_ACCESS_GENERAL|SI_ACCESS_SPECIFIC},
            {&GUID_NULL,0x1301BF,L"Modify",SI_ACCESS_GENERAL},{&GUID_NULL,0x1200A9,L"Read & execute",SI_ACCESS_GENERAL},
            {&GUID_NULL,0x1200A9,L"List folder contents",SI_ACCESS_CONTAINER},{&GUID_NULL,0x120089,L"Read",SI_ACCESS_GENERAL},
            {&GUID_NULL,0x100116,L"Write",SI_ACCESS_GENERAL},{&GUID_NULL,FILE_TRAVERSE,L"Traverse folder / execute file",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,FILE_LIST_DIRECTORY,L"List folder / read data",SI_ACCESS_SPECIFIC},{&GUID_NULL,FILE_READ_ATTRIBUTES,L"Read attributes",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,FILE_READ_EA,L"Read extended attributes",SI_ACCESS_SPECIFIC},{&GUID_NULL,FILE_ADD_FILE,L"Create files / write data",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,FILE_ADD_SUBDIRECTORY,L"Create folders / append data",SI_ACCESS_SPECIFIC},{&GUID_NULL,FILE_WRITE_ATTRIBUTES,L"Write attributes",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,FILE_WRITE_EA,L"Write extended attributes",SI_ACCESS_SPECIFIC},{&GUID_NULL,FILE_DELETE_CHILD,L"Delete subfolders and files",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,DELETE,L"Delete",SI_ACCESS_SPECIFIC},{&GUID_NULL,READ_CONTROL,L"Read permissions",SI_ACCESS_SPECIFIC},
            {&GUID_NULL,WRITE_DAC,L"Change permissions",SI_ACCESS_SPECIFIC},{&GUID_NULL,WRITE_OWNER,L"Take ownership",SI_ACCESS_SPECIFIC}};
        *access=rights;*count=ULONG(std::size(rights));*def=2;return S_OK;}
    STDMETHODIMP GetInheritTypes(PSI_INHERIT_TYPE* types,ULONG* count)override{
        static SI_INHERIT_TYPE inherit[]={{&GUID_NULL,CONTAINER_INHERIT_ACE|OBJECT_INHERIT_ACE,L"This folder, subfolders and files"},{&GUID_NULL,0,L"This folder only"},
            {&GUID_NULL,CONTAINER_INHERIT_ACE,L"This folder and subfolders"},{&GUID_NULL,OBJECT_INHERIT_ACE,L"This folder and files"},
            {&GUID_NULL,CONTAINER_INHERIT_ACE|OBJECT_INHERIT_ACE|INHERIT_ONLY_ACE,L"Subfolders and files only"},
            {&GUID_NULL,CONTAINER_INHERIT_ACE|INHERIT_ONLY_ACE,L"Subfolders only"},{&GUID_NULL,OBJECT_INHERIT_ACE|INHERIT_ONLY_ACE,L"Files only"}};
        if(!folder){*types=nullptr;*count=0;return S_OK;}*types=inherit;*count=ULONG(std::size(inherit));return S_OK;}};
// The folder as the target machine's administrative share sees it (\\machine\C$\...) for a remote computer
Text reachable(const Target& t,const Text& path){
    if(t.machine.empty()||path.size()<2||path[1]!=L':')return path;return L"\\\\"+t.machine+L"\\"+path.substr(0,1)+L"$"+path.substr(2);}
// The access control editor page (aclui.dll, loaded when a sheet first needs it)
HPROPSHEETPAGE securityPage(ISecurityInformation* info){
    using Create=HPROPSHEETPAGE(WINAPI*)(LPSECURITYINFO);
    static Create create=[]{HMODULE m=LoadLibraryW(L"aclui.dll");return m?reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(m,"CreateSecurityPage"))):nullptr;}();
    return create?create(info):nullptr;}
// ---- Offline Settings ----
struct OfflineState{Offline value;};
INT_PTR CALLBACK offlineProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto s=reinterpret_cast<OfflineState*>(GetWindowLongPtrW(h,DWLP_USER));
    auto sync=[&]{EnableWindow(GetDlgItem(h,9504),IsDlgButtonChecked(h,9503)==BST_CHECKED);};
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);s=reinterpret_cast<OfflineState*>(l);
        SHSTOCKICONINFO si{sizeof(si)};if(SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER,SHGSI_ICON|SHGSI_LARGEICON,&si)))SendDlgItemMessageW(h,9500,STM_SETICON,WPARAM(si.hIcon),0);
        int pick=s->value==Offline::None?9502:(s->value==Offline::Automatic||s->value==Offline::AutomaticOptimized)?9503:9501;
        CheckRadioButton(h,9501,9503,pick);CheckDlgButton(h,9504,s->value==Offline::AutomaticOptimized?BST_CHECKED:BST_UNCHECKED);sync();return TRUE;}
    if(m==WM_DESTROY){HICON i=reinterpret_cast<HICON>(SendDlgItemMessageW(h,9500,STM_GETICON,0,0));if(i)DestroyIcon(i);return FALSE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){
    case 9501:case 9502:case 9503:sync();return TRUE;
    case IDOK:s->value=IsDlgButtonChecked(h,9502)==BST_CHECKED?Offline::None:IsDlgButtonChecked(h,9503)==BST_CHECKED?
            (IsDlgButtonChecked(h,9504)==BST_CHECKED?Offline::AutomaticOptimized:Offline::Automatic):Offline::Manual;EndDialog(h,IDOK);return TRUE;
    case IDCANCEL:EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;}
// ---- Create A Shared Folder Wizard ----
struct Wizard{Target target;Text computer,path,name,remark;Offline offline=Offline::Manual;Preset preset=Preset::AllRead;bool custom=false;
    std::vector<BYTE> customSd;bool created=false,again=false;HFONT title{};HICON icon{};};
Wizard* wizardOf(HWND h,UINT m,LPARAM l){
    if(m==WM_INITDIALOG){auto w=reinterpret_cast<Wizard*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(w));return w;}
    return reinterpret_cast<Wizard*>(GetWindowLongPtrW(h,DWLP_USER));}
void decorate(HWND h,Wizard* w){ // the welcome and completion pages: large bold title and the shared folder icon
    if(!w->title){NONCLIENTMETRICSW nm{sizeof(nm)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(nm),&nm,0);LOGFONTW f=nm.lfMessageFont;
        f.lfWeight=FW_BOLD;HDC dc=GetDC(h);f.lfHeight=-MulDiv(12,GetDeviceCaps(dc,LOGPIXELSY),72);ReleaseDC(h,dc);w->title=CreateFontIndirectW(&f);}
    if(!w->icon)w->icon=shareIcon(64);
    SendDlgItemMessageW(h,9001,WM_SETFONT,WPARAM(w->title),TRUE);SendDlgItemMessageW(h,9000,STM_SETICON,WPARAM(w->icon),0);}
bool showCustomPermissions(HWND owner,Wizard* w){ // Custom...: the Share Permissions page over the pending descriptor
    if(w->customSd.empty())w->customSd=presetDescriptor(w->preset);
    auto sec=new ShareSecurity(w->target,w->name.empty()?Text(L"New share"):w->name,&w->customSd);HPROPSHEETPAGE pages[2]{};int n=0;
    if((pages[n]=securityPage(sec)))++n;
    Text path=reachable(w->target,w->path);auto folder=new FolderSecurity(path,w->target.machine);if((pages[n]=securityPage(folder)))++n;
    sec->Release();folder->Release();if(!n){MessageBoxW(owner,L"The permissions editor is not available.",L"Create A Shared Folder Wizard",MB_ICONERROR);return false;}
    PROPSHEETHEADERW ph{sizeof(ph)};ph.dwFlags=PSH_NOAPPLYNOW;ph.hwndParent=owner;ph.pszCaption=L"Customize Permissions";ph.nPages=UINT(n);ph.phpage=pages;
    return PropertySheetW(&ph)>0;}
INT_PTR CALLBACK welcomeProc(HWND h,UINT m,WPARAM wp,LPARAM l){auto w=wizardOf(h,m,l);
    if(m==WM_CTLCOLORDLG||m==WM_CTLCOLORSTATIC)return exteriorColors(m,wp,l);
    if(m==WM_INITDIALOG){decorate(h,w);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_SETACTIVE){PropSheet_SetWizButtons(GetParent(h),PSWIZB_NEXT);return TRUE;}
    return FALSE;}
int CALLBACK browseInit(HWND h,UINT m,LPARAM,LPARAM data){if(m==BFFM_INITIALIZED&&data)SendMessageW(h,BFFM_SETSELECTIONW,TRUE,data);return 0;}
INT_PTR CALLBACK folderProc(HWND h,UINT m,WPARAM wp,LPARAM l){auto w=wizardOf(h,m,l);
    if(m==WM_INITDIALOG){SetDlgItemTextW(h,9101,w->computer.c_str());return TRUE;}
    if(m==WM_COMMAND&&LOWORD(wp)==9103){Text cur=itemText(h,9102);BROWSEINFOW bi{};bi.hwndOwner=h;bi.lpszTitle=L"Select the folder you want to share.";
        bi.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;bi.lpfn=browseInit;bi.lParam=cur.empty()?0:LPARAM(cur.c_str());
        if(auto id=SHBrowseForFolderW(&bi)){wchar_t p[MAX_PATH]{};if(SHGetPathFromIDListW(id,p))SetDlgItemTextW(h,9102,p);CoTaskMemFree(id);}return TRUE;}
    if(m!=WM_NOTIFY)return FALSE;
    switch(reinterpret_cast<NMHDR*>(l)->code){
    case PSN_SETACTIVE:PropSheet_SetWizButtons(GetParent(h),PSWIZB_BACK|PSWIZB_NEXT);return TRUE;
    case PSN_WIZNEXT:{Text p=itemText(h,9102);while(p.size()>3&&(p.back()==L'\\'||p.back()==L'/'))p.pop_back();
        if(p.empty()){MessageBoxW(h,L"Type the path to the folder you want to share.",L"Create A Shared Folder Wizard",MB_ICONWARNING);SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}
        Text there=reachable(w->target,p);DWORD a=GetFileAttributesW(there.c_str());
        if(a==INVALID_FILE_ATTRIBUTES){
            if(MessageBoxW(h,(L"The system cannot find the specified path "+p+L".\r\nDo you want to create it?").c_str(),L"Create A Shared Folder Wizard",MB_YESNO|MB_ICONQUESTION)!=IDYES||
               SHCreateDirectoryExW(h,there.c_str(),nullptr)!=ERROR_SUCCESS){SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}}
        else if(!(a&FILE_ATTRIBUTE_DIRECTORY)){MessageBoxW(h,L"The path must be a folder.",L"Create A Shared Folder Wizard",MB_ICONWARNING);SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}
        if(p!=w->path){w->path=p;auto slash=p.find_last_of(L"\\/");Text leaf=slash==Text::npos?p:p.substr(slash+1);
            if(leaf.empty()||leaf.back()==L':')leaf=Text(1,p[0]);w->name=leaf;}
        return TRUE;}}
    return FALSE;}
INT_PTR CALLBACK nameProc(HWND h,UINT m,WPARAM wp,LPARAM l){auto w=wizardOf(h,m,l);
    auto pathText=[&]{SetDlgItemTextW(h,9202,(L"\\\\"+w->computer+L"\\"+itemText(h,9201)).c_str());};
    if(m==WM_INITDIALOG){SendDlgItemMessageW(h,9201,EM_LIMITTEXT,NNLEN,0);SendDlgItemMessageW(h,9203,EM_LIMITTEXT,MAXCOMMENTSZ,0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(wp)==9201&&HIWORD(wp)==EN_CHANGE){pathText();return TRUE;}
    if(m==WM_COMMAND&&LOWORD(wp)==9205){OfflineState s{w->offline};
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(115),h,offlineProc,LPARAM(&s))==IDOK){w->offline=s.value;SetDlgItemTextW(h,9204,offlineText(w->offline));}return TRUE;}
    if(m!=WM_NOTIFY)return FALSE;
    switch(reinterpret_cast<NMHDR*>(l)->code){
    case PSN_SETACTIVE:SetDlgItemTextW(h,9201,w->name.c_str());SetDlgItemTextW(h,9203,w->remark.c_str());SetDlgItemTextW(h,9204,offlineText(w->offline));pathText();
        PropSheet_SetWizButtons(GetParent(h),PSWIZB_BACK|PSWIZB_NEXT);SendDlgItemMessageW(h,9201,EM_SETSEL,0,-1);return TRUE;
    case PSN_WIZNEXT:{Text n=itemText(h,9201);
        if(n.empty()||n.find_first_of(L"\\/:*?\"<>|")!=Text::npos){MessageBoxW(h,L"The share name is not valid. A share name cannot be empty or contain any of these characters: \\ / : * ? \" < > |",L"Create A Shared Folder Wizard",MB_ICONWARNING);
            SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}
        for(auto& s:shares(w->target))if(!_wcsicmp(s.name.c_str(),n.c_str())){MessageBoxW(h,(L"The share name "+n+L" is already in use on this computer. Choose another share name.").c_str(),L"Create A Shared Folder Wizard",MB_ICONWARNING);
            SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}
        w->name=n;w->remark=itemText(h,9203);return TRUE;}}
    return FALSE;}
INT_PTR CALLBACK permissionsProc(HWND h,UINT m,WPARAM wp,LPARAM l){auto w=wizardOf(h,m,l);
    auto sync=[&]{EnableWindow(GetDlgItem(h,9305),IsDlgButtonChecked(h,9304)==BST_CHECKED);};
    if(m==WM_INITDIALOG){CheckRadioButton(h,9301,9304,9301);sync();return TRUE;}
    if(m==WM_COMMAND){int id=LOWORD(wp);if(id>=9301&&id<=9304){sync();return TRUE;}if(id==9305){w->custom=showCustomPermissions(h,w)||w->custom;return TRUE;}return FALSE;}
    if(m!=WM_NOTIFY)return FALSE;
    switch(reinterpret_cast<NMHDR*>(l)->code){
    case PSN_SETACTIVE:PropSheet_SetWizButtons(GetParent(h),PSWIZB_BACK|PSWIZB_NEXT);PropSheet_SetNextText(GetParent(h),L"&Finish");return TRUE;
    case PSN_WIZBACK:PropSheet_SetNextText(GetParent(h),L"&Next >");return FALSE;
    case PSN_WIZNEXT:{ // Finish creates the share; the last page reports it
        bool customize=IsDlgButtonChecked(h,9304)==BST_CHECKED;
        w->preset=IsDlgButtonChecked(h,9302)==BST_CHECKED?Preset::AdminFullOthersRead:IsDlgButtonChecked(h,9303)==BST_CHECKED?Preset::AdminFullOthersNone:Preset::AllRead;
        HCURSOR old=SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        try{addShare(w->target,w->name,w->path,w->remark,customize&&!w->customSd.empty()?w->customSd:presetDescriptor(w->preset));
            if(w->offline!=Offline::Manual)setOffline(w->target,w->name,w->offline);w->created=true;}
        catch(const Failure& f){SetCursor(old);MessageBoxW(h,describe(f).c_str(),L"Create A Shared Folder Wizard",MB_ICONERROR);SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE;}
        SetCursor(old);return TRUE;}}
    return FALSE;}
INT_PTR CALLBACK finishProc(HWND h,UINT m,WPARAM wp,LPARAM l){auto w=wizardOf(h,m,l);
    if(m==WM_CTLCOLORDLG||m==WM_CTLCOLORSTATIC)return exteriorColors(m,wp,l);
    if(m==WM_INITDIALOG){decorate(h,w);return TRUE;}
    if(m!=WM_NOTIFY)return FALSE;
    switch(reinterpret_cast<NMHDR*>(l)->code){
    case PSN_SETACTIVE:{SetDlgItemTextW(h,9401,L"You have successfully completed the Share a Folder Wizard.");
        Text sum=L"You have selected the following share settings on \\\\"+w->computer+L":\r\n\r\nFolder path: "+w->path+L"\r\nShare name: "+w->name+L"\r\nShare path: \\\\"+w->computer+L"\\"+w->name;
        SetDlgItemTextW(h,9402,sum.c_str());PropSheet_SetWizButtons(GetParent(h),PSWIZB_FINISH);EnableWindow(GetDlgItem(GetParent(h),IDCANCEL),FALSE);return TRUE;}
    case PSN_WIZBACK:SetWindowLongPtrW(h,DWLP_MSGRESULT,-1);return TRUE; // the share exists: no going back
    case PSN_WIZFINISH:w->again=IsDlgButtonChecked(h,9403)==BST_CHECKED;return FALSE;}
    return FALSE;}
// ---- property sheet: General ----
struct General{Target target;Share share;Offline offline=Offline::Manual,original=Offline::Manual;bool changed=false;};
INT_PTR CALLBACK generalProc(HWND h,UINT m,WPARAM wp,LPARAM l){
    auto g=reinterpret_cast<General*>(GetWindowLongPtrW(h,DWLP_USER));
    auto dirty=[&]{PropSheet_Changed(GetParent(h),h);};
    auto sync=[&]{bool n=IsDlgButtonChecked(h,9605)==BST_CHECKED;EnableWindow(GetDlgItem(h,9606),n);EnableWindow(GetDlgItem(h,9607),n);};
    if(m==WM_INITDIALOG){g=reinterpret_cast<General*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(g));
        SetDlgItemTextW(h,9601,g->share.name.c_str());SetDlgItemTextW(h,9602,g->share.path.c_str());SetDlgItemTextW(h,9603,g->share.remark.c_str());
        SendDlgItemMessageW(h,9603,EM_LIMITTEXT,MAXCOMMENTSZ,0);SendDlgItemMessageW(h,9607,UDM_SETRANGE32,1,16777216);
        bool unlimited=g->share.maxUses==DWORD(-1);CheckRadioButton(h,9604,9605,unlimited?9604:9605);SendDlgItemMessageW(h,9607,UDM_SETPOS32,0,unlimited?1:LPARAM(g->share.maxUses));
        bool editable=!g->share.special;for(int id:{9603,9604,9605,9608})EnableWindow(GetDlgItem(h,id),editable);sync();if(!editable)for(int id:{9606,9607})EnableWindow(GetDlgItem(h,id),FALSE);
        return TRUE;}
    if(m==WM_COMMAND){switch(LOWORD(wp)){
        case 9603:case 9606:if(HIWORD(wp)==EN_CHANGE)dirty();return TRUE;
        case 9604:case 9605:sync();dirty();return TRUE;
        case 9608:{OfflineState s{g->offline};if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(115),h,offlineProc,LPARAM(&s))==IDOK&&s.value!=g->offline){g->offline=s.value;dirty();}return TRUE;}}
        return FALSE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){
        try{BOOL ok=FALSE;DWORD n=DWORD(SendDlgItemMessageW(h,9607,UDM_GETPOS32,0,LPARAM(&ok)));
            DWORD limit=IsDlgButtonChecked(h,9604)==BST_CHECKED?DWORD(-1):(n?n:1);Text remark=itemText(h,9603);
            if(!g->share.special&&(remark!=g->share.remark||limit!=g->share.maxUses)){setShareGeneral(g->target,g->share.name,remark,limit);g->share.remark=remark;g->share.maxUses=limit;g->changed=true;}
            if(g->offline!=g->original){setOffline(g->target,g->share.name,g->offline);g->original=g->offline;g->changed=true;}
            SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),(g->share.name+L" Properties").c_str(),MB_ICONERROR);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}
        return TRUE;}
    return FALSE;}
}
HICON shareIcon(int px){
    HICON folder=stockIcon(SIID_FOLDER,px),hand=stockIcon(SIID_SHARE,px),out=nullptr;
    if(folder&&hand){ // the folder, then the share overlay over it, into one 32-bit icon
        BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),px,-px,1,32,BI_RGB};void* bits=nullptr;
        HDC dc=CreateCompatibleDC(nullptr);HBITMAP color=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);std::vector<BYTE> clear(size_t((px+15)/16*2)*px,0);HBITMAP mask=CreateBitmap(px,px,1,1,clear.data()); // alpha decides
        if(dc&&color&&mask&&bits){memset(bits,0,size_t(px)*px*4);HGDIOBJ old=SelectObject(dc,color);
            DrawIconEx(dc,0,0,folder,px,px,0,nullptr,DI_NORMAL);DrawIconEx(dc,0,0,hand,px,px,0,nullptr,DI_NORMAL);GdiFlush();SelectObject(dc,old);
            ICONINFO ii{TRUE,0,0,mask,color};out=CreateIconIndirect(&ii);}
        if(mask)DeleteObject(mask);if(color)DeleteObject(color);if(dc)DeleteDC(dc);}
    if(!out){out=folder;folder=nullptr;}
    if(folder)DestroyIcon(folder);if(hand)DestroyIcon(hand);
    return out;}
bool showOfflineSettings(HWND owner,Offline& value){OfflineState s{value};
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(115),owner,offlineProc,LPARAM(&s))!=IDOK)return false;value=s.value;return true;}
bool showNewShareWizard(HWND owner,const Target& t){
    bool any=false;
    for(bool again=true;again;){
        Wizard w;w.target=t;
        if(t.machine.empty()){wchar_t c[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=MAX_COMPUTERNAME_LENGTH+1;GetComputerNameW(c,&n);w.computer=c;}else w.computer=t.machine;
        struct PageDef{int id;DLGPROC proc;const wchar_t* title;const wchar_t* subtitle;};
        PageDef defs[]={{110,welcomeProc,nullptr,nullptr},{111,folderProc,L"Folder Path",L"Specify the path to the folder you want to share."},
            {112,nameProc,L"Name, Description, and Settings",L"Specify how people see and use this share over the network."},
            {113,permissionsProc,L"Shared Folder Permissions",L"Permissions let you control who can see the folder and the level of access they have."},{114,finishProc,nullptr,nullptr}};
        HPROPSHEETPAGE pages[5]{};
        for(int i=0;i<5;++i){PROPSHEETPAGEW p{sizeof(p)};p.hInstance=GetModuleHandleW(nullptr);p.pszTemplate=MAKEINTRESOURCEW(defs[i].id);p.pfnDlgProc=defs[i].proc;p.lParam=LPARAM(&w);
            if(defs[i].title){p.dwFlags=PSP_USEHEADERTITLE|PSP_USEHEADERSUBTITLE;p.pszHeaderTitle=defs[i].title;p.pszHeaderSubTitle=defs[i].subtitle;}else p.dwFlags=PSP_HIDEHEADER;
            pages[i]=CreatePropertySheetPageW(&p);wincheck(pages[i]!=nullptr,L"Create the wizard");}
        PROPSHEETHEADERW ph{sizeof(ph)};ph.dwFlags=PSH_WIZARD97|PSH_HEADER|PSH_USECALLBACK;ph.pfnCallback=centreOnOwner;ph.hwndParent=owner;
        HBITMAP header=headerBitmap();if(header){ph.dwFlags|=PSH_USEHBMHEADER;ph.hbmHeader=header;}ph.hInstance=GetModuleHandleW(nullptr);ph.pszCaption=L"Create A Shared Folder Wizard";
        ph.nPages=5;ph.phpage=pages;PropertySheetW(&ph);
        if(w.title)DeleteObject(w.title);if(w.icon)DestroyIcon(w.icon);if(header)DeleteObject(header);
        any|=w.created;again=w.created&&w.again;}
    return any;}
bool showShareProperties(HWND owner,const Target& t,const Text& name){
    General g;g.target=t;g.share=share(t,name);
    if(!g.share.special){try{g.offline=g.original=offline(t,name);}catch(const Failure&){}}
    HPROPSHEETPAGE pages[3]{};int n=0;
    PROPSHEETPAGEW p{sizeof(p)};p.hInstance=GetModuleHandleW(nullptr);p.pszTemplate=MAKEINTRESOURCEW(116);p.pfnDlgProc=generalProc;p.lParam=LPARAM(&g);
    pages[n++]=CreatePropertySheetPageW(&p);
    if(!g.share.special){ // the administrative and IPC shares have no editable permissions, as on Windows
        auto sec=new ShareSecurity(t,name,nullptr);if((pages[n]=securityPage(sec)))++n;sec->Release();
        if(!g.share.path.empty()){auto folder=new FolderSecurity(reachable(t,g.share.path),t.machine);if((pages[n]=securityPage(folder)))++n;folder->Release();}}
    Text caption=name+L" Properties";PROPSHEETHEADERW ph{sizeof(ph)};ph.dwFlags=PSH_NOCONTEXTHELP|PSH_USECALLBACK;ph.pfnCallback=centreOnOwner;ph.hwndParent=owner;ph.pszCaption=caption.c_str();
    ph.nPages=UINT(n);ph.phpage=pages;PropertySheetW(&ph);
    return g.changed;}
}
