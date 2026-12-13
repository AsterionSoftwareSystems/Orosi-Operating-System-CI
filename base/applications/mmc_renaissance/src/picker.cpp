// The object picker (objsel): the target computer's users, groups and built-in principals, multi-select, SIDs fetched. Language: C++.
#include "picker.hpp"
#include <objsel.h>
#include <sddl.h>
namespace orosi {
Text accountDisplayName(const Target& t,PSID sid){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE use{};
    if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),sid,acct,&a,dom,&b,&use))return(*dom?Text(dom)+L"\\":Text{})+acct;
    LPWSTR s=nullptr;Text out=L"(unresolved SID)";if(ConvertSidToStringSidW(sid,&s)){out=s;LocalFree(s);}return out;}
std::vector<PickedAccount> pickAccounts(HWND owner,const Target& t,PickKind kind){
    std::vector<PickedAccount> out;IDsObjectPicker* picker=nullptr;
    checked(CoCreateInstance(CLSID_DsObjectPicker,nullptr,CLSCTX_INPROC_SERVER,IID_IDsObjectPicker,reinterpret_cast<void**>(&picker)),L"Create object picker");
    struct Release{IDsObjectPicker* p;~Release(){if(p)p->Release();}} release{picker};
    DSOP_SCOPE_INIT_INFO scope{};scope.cbSize=sizeof(scope);scope.flType=DSOP_SCOPE_TYPE_TARGET_COMPUTER;
    scope.flScope=DSOP_SCOPE_FLAG_STARTING_SCOPE|DSOP_SCOPE_FLAG_WANT_SID_PATH|(kind==PickKind::Groups?DSOP_SCOPE_FLAG_DEFAULT_FILTER_GROUPS:kind==PickKind::UsersAndBuiltin?DSOP_SCOPE_FLAG_DEFAULT_FILTER_USERS:DSOP_SCOPE_FLAG_DEFAULT_FILTER_USERS|DSOP_SCOPE_FLAG_DEFAULT_FILTER_GROUPS);
    scope.FilterFlags.flDownlevel=kind==PickKind::Groups?DSOP_DOWNLEVEL_FILTER_LOCAL_GROUPS|DSOP_DOWNLEVEL_FILTER_GLOBAL_GROUPS:
        kind==PickKind::UsersAndBuiltin?DSOP_DOWNLEVEL_FILTER_USERS|DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS:
        DSOP_DOWNLEVEL_FILTER_USERS|DSOP_DOWNLEVEL_FILTER_LOCAL_GROUPS|DSOP_DOWNLEVEL_FILTER_GLOBAL_GROUPS|DSOP_DOWNLEVEL_FILTER_ALL_WELLKNOWN_SIDS;
    LPCWSTR attribute=L"ObjectSid";DSOP_INIT_INFO init{};init.cbSize=sizeof(init);init.pwzTargetComputer=t.machine.empty()?nullptr:t.machine.c_str();init.cDsScopeInfos=1;init.aDsScopeInfos=&scope;
    init.flOptions=DSOP_FLAG_MULTISELECT;init.cAttributesToFetch=1;init.apwzAttributeNames=&attribute;
    checked(picker->Initialize(&init),L"Initialize object picker");
    IDataObject* data=nullptr;HRESULT hr=picker->InvokeDialog(owner,&data);checked(hr,L"Select users or groups");if(hr!=S_OK||!data)return out;
    struct ReleaseData{IDataObject* p;~ReleaseData(){if(p)p->Release();}} releaseData{data};
    FORMATETC fmt{CLIPFORMAT(RegisterClipboardFormatW(L"CFSTR_DSOP_DS_SELECTION_LIST")),nullptr,DVASPECT_CONTENT,-1,TYMED_HGLOBAL};STGMEDIUM medium{};
    checked(data->GetData(&fmt,&medium),L"Read the selection");
    auto list=static_cast<DS_SELECTION_LIST*>(GlobalLock(medium.hGlobal));
    if(list){for(ULONG i=0;i<list->cItems;++i){auto& sel=list->aDsSelection[i];PickedAccount h;h.name=sel.pwzName?sel.pwzName:L"";
            if(list->cFetchedAttributes&&sel.pvarFetchedAttributes&&sel.pvarFetchedAttributes[0].vt==(VT_ARRAY|VT_UI1)){SAFEARRAY* sa=sel.pvarFetchedAttributes[0].parray;void* raw=nullptr;
                if(sa&&SUCCEEDED(SafeArrayAccessData(sa,&raw))){LONG lo=0,hi=-1;SafeArrayGetLBound(sa,1,&lo);SafeArrayGetUBound(sa,1,&hi);if(hi>=lo)h.sid.assign(static_cast<BYTE*>(raw),static_cast<BYTE*>(raw)+(hi-lo+1));SafeArrayUnaccessData(sa);}}
            if(h.sid.empty()&&sel.pwzADsPath&&wcsstr(sel.pwzADsPath,L"S-1-")){PSID s=nullptr;if(ConvertStringSidToSidW(wcsstr(sel.pwzADsPath,L"S-1-"),&s)){h.sid.assign(static_cast<BYTE*>(s),static_cast<BYTE*>(s)+GetLengthSid(s));LocalFree(s);}}
            if(!h.sid.empty()){h.name=accountDisplayName(t,h.sid.data());out.push_back(std::move(h));}}
        GlobalUnlock(medium.hGlobal);}
    ReleaseStgMedium(&medium);return out;}
}
