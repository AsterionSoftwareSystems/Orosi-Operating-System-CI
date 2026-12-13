// Local Security Policy: the "<policy> Properties" sheet (Local Security Setting + Explain, OK /
// Cancel / Apply), as secpol.msc shows it on Windows 11; user rights pick accounts with the object
// picker (objsel). Language: C++.
#include "secpol.hpp"
#include <commctrl.h>
#include <windowsx.h>
#include <objsel.h>
#include <sddl.h>
#include <algorithm>
namespace orosi {
namespace {
struct Holder{Text name;std::vector<BYTE> sid;};
struct Model{Target target;const SecPolicy* policy;Text value;std::vector<Holder> holders;bool changed=false;HICON icon=nullptr;};
Text text(HWND c){int n=GetWindowTextLengthW(c);Text t(size_t(n)+1,L'\0');t.resize(size_t(GetWindowTextW(c,t.data(),n+1)));return t;}
Text crlf(const Text& s){Text o;for(size_t i=0;i<s.size();++i){if(s[i]==L'\n'&&(i==0||s[i-1]!=L'\r'))o+=L'\r';o+=s[i];}return o;}
Text lf(const Text& s){Text o;for(wchar_t c:s)if(c!=L'\r')o+=c;return o;}
Text sidText(const Target& t,PSID sid){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE use{};
    if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),sid,acct,&a,dom,&b,&use))return(*dom?Text(dom)+L"\\":Text{})+acct;
    LPWSTR s=nullptr;Text out=L"(unresolved SID)";if(ConvertSidToStringSidW(sid,&s)){out=s;LocalFree(s);}return out;}
// The holders of a right as the sheet edits them: names from the canonical "a, b" value, SIDs resolved for the write.
std::vector<Holder> parseHolders(const Target& t,const Text& canonical){
    std::vector<Holder> out;for(size_t i=0;i<=canonical.size();){size_t e=canonical.find(L", ",i);Text item=canonical.substr(i,e==Text::npos?Text::npos:e-i);
        if(!item.empty()){Holder h{item,{}};if(item.size()>2&&item[0]==L'S'&&item[1]==L'-'){PSID s=nullptr;if(ConvertStringSidToSidW(item.c_str(),&s)){h.sid.assign(static_cast<BYTE*>(s),static_cast<BYTE*>(s)+GetLengthSid(s));LocalFree(s);}}
            else{h.sid.resize(SECURITY_MAX_SID_SIZE);DWORD n=DWORD(h.sid.size());wchar_t dom[256]{};DWORD d=256;SID_NAME_USE use{};
                if(LookupAccountNameW(t.machine.empty()?nullptr:t.machine.c_str(),item.c_str(),h.sid.data(),&n,dom,&d,&use))h.sid.resize(GetLengthSid(h.sid.data()));else h.sid.clear();}
            out.push_back(std::move(h));}
        if(e==Text::npos)break;i=e+2;}
    return out;}
Text joinHolders(const std::vector<Holder>& v){Text out;for(auto& h:v){if(!out.empty())out+=L", ";Text name=h.name;if(h.sid.size()&&h.name.rfind(L"(unresolved",0)==0){LPWSTR s=nullptr;if(ConvertSidToStringSidW(const_cast<BYTE*>(h.sid.data()),&s)){name=s;LocalFree(s);}}out+=name;}return out;}
// Object picker: users, groups and built-in principals of the target computer, multi-select, SIDs fetched.
std::vector<Holder> pickAccounts(HWND owner,const Target& t){
    std::vector<Holder> out;IDsObjectPicker* picker=nullptr;
    checked(CoCreateInstance(CLSID_DsObjectPicker,nullptr,CLSCTX_INPROC_SERVER,IID_IDsObjectPicker,reinterpret_cast<void**>(&picker)),L"Create object picker");
    struct Release{IDsObjectPicker* p;~Release(){if(p)p->Release();}} release{picker};
    DSOP_SCOPE_INIT_INFO scope{};scope.cbSize=sizeof(scope);scope.flType=DSOP_SCOPE_TYPE_TARGET_COMPUTER;
    scope.flScope=DSOP_SCOPE_FLAG_STARTING_SCOPE|DSOP_SCOPE_FLAG_WANT_SID_PATH|DSOP_SCOPE_FLAG_DEFAULT_FILTER_USERS|DSOP_SCOPE_FLAG_DEFAULT_FILTER_GROUPS;
    scope.FilterFlags.flDownlevel=DSOP_DOWNLEVEL_FILTER_USERS|DSOP_DOWNLEVEL_FILTER_LOCAL_GROUPS|DSOP_DOWNLEVEL_FILTER_GLOBAL_GROUPS|DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS;
    LPCWSTR attribute=L"ObjectSid";DSOP_INIT_INFO init{};init.cbSize=sizeof(init);init.pwzTargetComputer=t.machine.empty()?nullptr:t.machine.c_str();init.cDsScopeInfos=1;init.aDsScopeInfos=&scope;
    init.flOptions=DSOP_FLAG_MULTISELECT;init.cAttributesToFetch=1;init.apwzAttributeNames=&attribute;
    checked(picker->Initialize(&init),L"Initialize object picker");
    IDataObject* data=nullptr;HRESULT hr=picker->InvokeDialog(owner,&data);checked(hr,L"Select users or groups");if(hr!=S_OK||!data)return out;
    struct ReleaseData{IDataObject* p;~ReleaseData(){if(p)p->Release();}} releaseData{data};
    FORMATETC fmt{CLIPFORMAT(RegisterClipboardFormatW(CFSTR_DSOP_DS_SELECTION_LIST)),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};STGMEDIUM medium{};
    checked(data->GetData(&fmt,&medium),L"Read the selection");
    auto list=static_cast<DS_SELECTION_LIST*>(GlobalLock(medium.hGlobal));
    if(list){for(ULONG i=0;i<list->cItems;++i){auto& sel=list->aDsSelection[i];Holder h;h.name=sel.pwzName?sel.pwzName:L"";
            if(list->cFetchedAttributes&&sel.pvarFetchedAttributes&&sel.pvarFetchedAttributes[0].vt==(VT_ARRAY|VT_UI1)){SAFEARRAY* sa=sel.pvarFetchedAttributes[0].parray;void* raw=nullptr;
                if(sa&&SUCCEEDED(SafeArrayAccessData(sa,&raw))){LONG lo=0,hi=-1;SafeArrayGetLBound(sa,1,&lo);SafeArrayGetUBound(sa,1,&hi);if(hi>=lo){h.sid.assign(static_cast<BYTE*>(raw),static_cast<BYTE*>(raw)+(hi-lo+1));h.name=sidText(t,h.sid.data());}SafeArrayUnaccessData(sa);}}
            if(h.sid.empty()&&sel.pwzADsPath&&wcsstr(sel.pwzADsPath,L"S-1-")){PSID s=nullptr;if(ConvertStringSidToSidW(wcsstr(sel.pwzADsPath,L"S-1-"),&s)){h.sid.assign(static_cast<BYTE*>(s),static_cast<BYTE*>(s)+GetLengthSid(s));LocalFree(s);h.name=sidText(t,h.sid.data());}}
            if(!h.sid.empty())out.push_back(std::move(h));}
        GlobalUnlock(medium.hGlobal);}
    ReleaseStgMedium(&medium);return out;}
void show(HWND h,std::initializer_list<int> ids,bool on){for(int id:ids)ShowWindow(GetDlgItem(h,id),on?SW_SHOW:SW_HIDE);}
void fillRights(HWND h,Model& m){HWND box=GetDlgItem(h,1140);ListBox_ResetContent(box);for(auto& holder:m.holders)ListBox_AddString(box,holder.name.c_str());
    EnableWindow(GetDlgItem(h,1142),ListBox_GetCurSel(box)>=0);}
Model& model(HWND h){return *reinterpret_cast<Model*>(GetWindowLongPtrW(h,GWLP_USERDATA));}
void changed(HWND h){PropSheet_Changed(GetParent(h),h);}
// The value the page shows, as canonical text; throws Failure on bad input.
Text pageValue(HWND h,Model& m){
    auto& p=*m.policy;
    switch(p.kind){
    case SecKind::Toggle:return IsDlgButtonChecked(h,1110)?L"Enabled":IsDlgButtonChecked(h,1111)?L"Disabled":L"";
    case SecKind::Number:{Text v=text(GetDlgItem(h,1120));if(v.empty()&&p.source==SecSource::Registry)return L"";return v;}
    case SecKind::Choice:{HWND combo=GetDlgItem(h,1160);int i=ComboBox_GetCurSel(combo);if(i<=0)return L"";Text all=p.choices;int k=0;for(size_t a=0;a<=all.size();){size_t e=all.find(L'|',a);if(++k==i){Text item=all.substr(a,e==Text::npos?Text::npos:e-a);return item.substr(0,item.find(L'='));}if(e==Text::npos)break;a=e+1;}return L"";}
    case SecKind::Text:case SecKind::AccountName:return text(GetDlgItem(h,1150));
    case SecKind::Multi:return lf(text(GetDlgItem(h,1150)));
    case SecKind::Audit:{bool s=IsDlgButtonChecked(h,1130)==BST_CHECKED,f=IsDlgButtonChecked(h,1131)==BST_CHECKED;return s?(f?L"Success, Failure":L"Success"):(f?L"Failure":L"No auditing");}
    case SecKind::Right:return joinHolders(m.holders);}
    return {};}
INT_PTR CALLBACK settingProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){auto& m=*reinterpret_cast<Model*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(&m));auto& p=*m.policy;
        SetDlgItemTextW(h,1101,p.name);if(m.icon)SendDlgItemMessageW(h,1100,STM_SETICON,reinterpret_cast<WPARAM>(m.icon),0);
        show(h,{1110,1111,1102,1120,1121,1103,1150,1160,1104,1130,1131,1105,1106,1140,1141,1142},false);
        switch(p.kind){
        case SecKind::Toggle:show(h,{1110,1111},true);if(m.value==L"Enabled")CheckDlgButton(h,1110,BST_CHECKED);else if(m.value==L"Disabled")CheckDlgButton(h,1111,BST_CHECKED);break;
        case SecKind::Number:show(h,{1102,1120,1121,1103},true);SetDlgItemTextW(h,1102,p.prompt?p.prompt:L"");SetDlgItemTextW(h,1103,p.unit?p.unit:L"");
            SendDlgItemMessageW(h,1121,UDM_SETRANGE32,0,p.source==SecSource::Modals?p.type:99999);SetDlgItemTextW(h,1120,m.value.c_str());SendDlgItemMessageW(h,1120,EM_LIMITTEXT,10,0);break;
        case SecKind::Choice:{show(h,{1102,1160},true);SetDlgItemTextW(h,1102,p.prompt?p.prompt:L"");HWND combo=GetDlgItem(h,1160);ComboBox_AddString(combo,L"Not Defined");int sel=0,k=0;Text all=p.choices;
            for(size_t a=0;a<=all.size();){size_t e=all.find(L'|',a);Text item=all.substr(a,e==Text::npos?Text::npos:e-a);size_t eq=item.find(L'=');++k;ComboBox_AddString(combo,item.substr(eq+1).c_str());if(eq!=Text::npos&&item.substr(0,eq)==m.value)sel=k;if(e==Text::npos)break;a=e+1;}
            ComboBox_SetCurSel(combo,sel);break;}
        case SecKind::Text:case SecKind::AccountName:case SecKind::Multi:show(h,{1102,1150},true);SetDlgItemTextW(h,1102,p.prompt?p.prompt:L"");SetDlgItemTextW(h,1150,crlf(m.value).c_str());
            if(p.kind!=SecKind::Multi){SetWindowLongPtrW(GetDlgItem(h,1150),GWL_STYLE,(GetWindowLongPtrW(GetDlgItem(h,1150),GWL_STYLE)&~LONG_PTR(ES_MULTILINE|ES_WANTRETURN|WS_VSCROLL)));SetWindowPos(GetDlgItem(h,1150),nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOZORDER|SWP_FRAMECHANGED|SWP_NOSIZE);
                RECT r{};GetWindowRect(GetDlgItem(h,1150),&r);MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&r),2);SetWindowPos(GetDlgItem(h,1150),nullptr,0,0,r.right-r.left,MulDiv(14,GetDeviceCaps(GetDC(h),LOGPIXELSY),72),SWP_NOMOVE|SWP_NOZORDER);}
            if(p.kind==SecKind::AccountName)SendDlgItemMessageW(h,1150,EM_LIMITTEXT,20,0);break;
        case SecKind::Audit:show(h,{1104,1130,1131,1105,1106},true);SendDlgItemMessageW(h,1105,STM_SETICON,reinterpret_cast<WPARAM>(LoadIconW(nullptr,IDI_WARNING)),0);
            if(m.value.find(L"Success")!=Text::npos)CheckDlgButton(h,1130,BST_CHECKED);if(m.value.find(L"Failure")!=Text::npos)CheckDlgButton(h,1131,BST_CHECKED);break;
        case SecKind::Right:show(h,{1140,1141,1142},true);m.holders=parseHolders(m.target,m.value);fillRights(h,m);break;}
        return TRUE;}
    if(msg==WM_COMMAND){auto& m=model(h);int id=LOWORD(w),code=HIWORD(w);
        if(id==1141&&code==BN_CLICKED){try{for(auto& h2:pickAccounts(h,m.target)){bool have=false;for(auto& x:m.holders)if(x.sid==h2.sid)have=true;if(!have)m.holders.push_back(h2);}fillRights(h,m);changed(h);}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Select Users or Groups",MB_ICONERROR);}return TRUE;}
        if(id==1142&&code==BN_CLICKED){HWND box=GetDlgItem(h,1140);int i=ListBox_GetCurSel(box);if(i>=0){wchar_t name[512]{};ListBox_GetText(box,i,name);m.holders.erase(std::remove_if(m.holders.begin(),m.holders.end(),[&](const Holder& x){return x.name==name;}),m.holders.end());fillRights(h,m);changed(h);}return TRUE;}
        if(id==1140&&code==LBN_SELCHANGE){EnableWindow(GetDlgItem(h,1142),ListBox_GetCurSel(GetDlgItem(h,1140))>=0);return TRUE;}
        if((id==1110||id==1111||id==1130||id==1131)&&code==BN_CLICKED){changed(h);return TRUE;}
        if((id==1120||id==1150)&&code==EN_CHANGE){changed(h);return TRUE;}
        if(id==1160&&code==CBN_SELCHANGE){changed(h);return TRUE;}
        return FALSE;}
    if(msg==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);auto& m=model(h);
        if(n->code==PSN_APPLY){try{Text v=pageValue(h,m);if(v!=m.value||m.policy->kind==SecKind::Right){writeSecurityPolicy(m.target,*m.policy,v);m.value=readSecurityPolicy(m.target,*m.policy);m.changed=true;
                    if(m.policy->kind==SecKind::Right){m.holders=parseHolders(m.target,m.value);fillRights(h,m);}}
                SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),m.policy->name,MB_ICONERROR);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}
            return TRUE;}
        return FALSE;}
    return FALSE;}
INT_PTR CALLBACK explainProc(HWND h,UINT msg,WPARAM,LPARAM l){
    if(msg==WM_INITDIALOG){auto& m=*reinterpret_cast<Model*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetDlgItemTextW(h,1101,m.policy->name);
        Text body=m.policy->explain?m.policy->explain:L"";if(m.policy->source==SecSource::Registry&&m.policy->key)body+=Text(L"\r\n\r\nStored at HKEY_LOCAL_MACHINE\\")+m.policy->key+L"\\"+m.policy->value+L".";
        else if(m.policy->source==SecSource::Right)body+=Text(L"\r\n\r\nRight: ")+m.policy->key+L".";
        SetDlgItemTextW(h,1170,body.c_str());return TRUE;}
    return FALSE;}
}
bool showSecurityProperties(HWND owner,const Target& t,const Row& row){
    const SecPolicy* p=findSecurityPolicy(row);if(!p)return false;
    Model m{t,p,{}};m.value=readSecurityPolicy(t,*p);m.icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
    PROPSHEETPAGEW pages[2]{};for(auto& page:pages){page.dwSize=sizeof(page);page.dwFlags=PSP_DEFAULT;page.hInstance=GetModuleHandleW(nullptr);page.lParam=reinterpret_cast<LPARAM>(&m);}
    pages[0].pszTemplate=MAKEINTRESOURCEW(90);pages[0].pfnDlgProc=settingProc;pages[1].pszTemplate=MAKEINTRESOURCEW(91);pages[1].pfnDlgProc=explainProc;
    PROPSHEETHEADERW sheet{};sheet.dwSize=sizeof(sheet);Text caption=Text(p->name)+L" Properties";sheet.dwFlags=PSH_PROPSHEETPAGE;sheet.hwndParent=owner;sheet.hInstance=GetModuleHandleW(nullptr);sheet.pszCaption=caption.c_str();sheet.nPages=2;sheet.ppsp=pages;
    PropertySheetW(&sheet);return m.changed;}
}
