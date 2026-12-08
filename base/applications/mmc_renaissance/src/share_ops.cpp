// Orosi: Shared Folders share permissions and Stop sharing, as on Windows 11 (NetShareGetInfo 502 /
// NetShareSetInfo 1501 / NetShareDel). sharePermissions() has no UI so the VM tests read the same data. Language: C++.
#include "console.hpp"
#include <lm.h>
#include <sddl.h>
#include <commctrl.h>
namespace orosi {
namespace {
struct NetBuf{LPBYTE p=nullptr;~NetBuf(){if(p)NetApiBufferFree(p);}};
Text server(const Target& t){return t.machine.empty()?Text{}:L"\\\\"+t.machine;}
Text accountOf(PSID sid,const Target& t){wchar_t n[256]{},d[256]{};DWORD a=256,b=256;SID_NAME_USE use;
    if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),sid,n,&a,d,&b,&use))return *d?Text(d)+L"\\"+n:Text(n);
    LPWSTR s=nullptr;if(!ConvertSidToStringSidW(sid,&s))return {};Text r=s;LocalFree(s);return r;}
}
// Share access masks shown by the Windows Share Permissions dialog
const DWORD ShareFull=0x1F01FF,ShareChange=0x1301BF,ShareRead=0x1200A9;
Text shareRights(DWORD m){return (m&ShareFull)==ShareFull?L"Full Control":(m&ShareChange)==ShareChange?L"Change":(m&ShareRead)==ShareRead?L"Read":L"Special";}
SharePermissions sharePermissions(const Target& t,const Text& share){
    SharePermissions out;Text host=server(t);NetBuf b;
    DWORD rc=NetShareGetInfo(host.empty()?nullptr:host.data(),const_cast<LPWSTR>(share.c_str()),502,&b.p);
    if(rc!=NERR_Success)throw Failure{L"Read share "+share,rc,false};
    auto sd=reinterpret_cast<SHARE_INFO_502*>(b.p)->shi502_security_descriptor;
    if(!sd){out.defaulted=true;out.aces.push_back({L"Everyone",L"S-1-1-0",true,ShareFull});return out;} // no stored descriptor: no share-level restriction
    BOOL present=FALSE,def=FALSE;PACL dacl=nullptr;
    if(!GetSecurityDescriptorDacl(sd,&present,&dacl,&def))throw Failure{L"Read share permissions",GetLastError(),false};
    if(!present||!dacl){out.aces.push_back({L"Everyone",L"S-1-1-0",true,ShareFull});return out;} // NULL DACL grants everything
    for(DWORD i=0;i<dacl->AceCount;++i){ACE_HEADER* a=nullptr;if(!GetAce(dacl,i,reinterpret_cast<void**>(&a)))continue;
        if(a->AceType!=ACCESS_ALLOWED_ACE_TYPE&&a->AceType!=ACCESS_DENIED_ACE_TYPE)continue;auto x=reinterpret_cast<ACCESS_ALLOWED_ACE*>(a);
        ShareAce e;e.allow=a->AceType==ACCESS_ALLOWED_ACE_TYPE;e.mask=x->Mask;e.account=accountOf(&x->SidStart,t);
        LPWSTR s=nullptr;if(ConvertSidToStringSidW(&x->SidStart,&s)){e.sid=s;LocalFree(s);}out.aces.push_back(e);}
    return out;
}
void setSharePermissions(const Target& t,const Text& share,const std::vector<ShareAce>& aces){
    std::vector<std::vector<BYTE>> sids;DWORD size=sizeof(ACL);
    for(auto& e:aces){PSID sid=nullptr;if(!ConvertStringSidToSidW(e.sid.c_str(),&sid))throw Failure{L"Share permission entry "+e.account,GetLastError(),false};
        DWORD n=GetLengthSid(sid);sids.emplace_back(static_cast<BYTE*>(sid),static_cast<BYTE*>(sid)+n);LocalFree(sid);size+=sizeof(ACCESS_ALLOWED_ACE)+n;}
    std::vector<BYTE> acl(size);auto dacl=reinterpret_cast<PACL>(acl.data());wincheck(InitializeAcl(dacl,size,ACL_REVISION)!=FALSE,L"Build share permissions");
    for(int pass=0;pass<2;++pass)for(size_t i=0;i<aces.size();++i){ // deny entries first, the canonical order
        if(aces[i].allow==(pass==0))continue;PSID sid=sids[i].data();
        wincheck((aces[i].allow?AddAccessAllowedAce(dacl,ACL_REVISION,aces[i].mask,sid):AddAccessDeniedAce(dacl,ACL_REVISION,aces[i].mask,sid))!=FALSE,L"Build share permissions");}
    SECURITY_DESCRIPTOR abs{};InitializeSecurityDescriptor(&abs,SECURITY_DESCRIPTOR_REVISION);SetSecurityDescriptorDacl(&abs,TRUE,dacl,FALSE);
    DWORD rel=0;MakeSelfRelativeSD(&abs,nullptr,&rel);std::vector<BYTE> sd(rel);wincheck(MakeSelfRelativeSD(&abs,sd.data(),&rel)!=FALSE,L"Build share permissions");
    SHARE_INFO_1501 info{rel,sd.data()};DWORD parm=0;Text host=server(t);
    DWORD rc=NetShareSetInfo(host.empty()?nullptr:host.data(),const_cast<LPWSTR>(share.c_str()),1501,reinterpret_cast<LPBYTE>(&info),&parm);
    if(rc!=NERR_Success)throw Failure{L"Set share permissions on "+share,rc,false};
}
void stopSharing(const Target& t,const Text& share){
    Text host=server(t);DWORD rc=NetShareDel(host.empty()?nullptr:host.data(),const_cast<LPWSTR>(share.c_str()),0);
    if(rc!=NERR_Success)throw Failure{L"Stop sharing "+share,rc,false};
}
namespace {
struct Editor{Target target;Text share;std::vector<ShareAce> aces;bool changed=false;};
void fill(HWND h,const Editor& e){HWND v=GetDlgItem(h,4502);ListView_DeleteAllItems(v);
    for(size_t i=0;i<e.aces.size();++i){auto& a=e.aces[i];Text r=shareRights(a.mask);LVITEMW it{LVIF_TEXT};it.iItem=int(i);it.pszText=const_cast<wchar_t*>(a.account.c_str());ListView_InsertItem(v,&it);
        ListView_SetItemText(v,int(i),1,const_cast<wchar_t*>(a.allow?L"Allow":L"Deny"));ListView_SetItemText(v,int(i),2,const_cast<wchar_t*>(r.c_str()));}}
INT_PTR CALLBACK editorProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto e=reinterpret_cast<Editor*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);e=reinterpret_cast<Editor*>(l);SetDlgItemTextW(h,4501,e->share.c_str());
        HWND v=GetDlgItem(h,4502);ListView_SetExtendedListViewStyle(v,LVS_EX_FULLROWSELECT);const wchar_t* heads[]={L"Group or user",L"Type",L"Permission"};int widths[]={150,50,90};
        for(int i=0;i<3;++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<wchar_t*>(heads[i]);c.cx=widths[i];ListView_InsertColumn(v,i,&c);}
        for(auto s:{L"Allow Full Control",L"Allow Change",L"Allow Read",L"Deny Full Control",L"Deny Change",L"Deny Read"})SendDlgItemMessageW(h,4504,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(h,4504,CB_SETCURSEL,2,0);fill(h,*e);return TRUE;}
    if(m!=WM_COMMAND)return FALSE;
    switch(LOWORD(w)){
    case 4505:{wchar_t name[256]{};GetDlgItemTextW(h,4503,name,256);BYTE sid[SECURITY_MAX_SID_SIZE];DWORD sl=sizeof(sid);wchar_t dom[256];DWORD dl=256;SID_NAME_USE use;
        if(!*name||!LookupAccountNameW(e->target.machine.empty()?nullptr:e->target.machine.c_str(),name,sid,&sl,dom,&dl,&use)){MessageBoxW(h,L"The account name could not be resolved.",L"Share Permissions",MB_ICONWARNING);return TRUE;}
        LPWSTR s=nullptr;ConvertSidToStringSidW(sid,&s);Text ss=s?s:L"";if(s)LocalFree(s);int pick=int(SendDlgItemMessageW(h,4504,CB_GETCURSEL,0,0));const DWORD masks[]={ShareFull,ShareChange,ShareRead};
        ShareAce a{accountOf(sid,e->target),ss,pick<3,masks[(pick<0?2:pick)%3]};bool replaced=false;
        for(auto& x:e->aces)if(x.sid==a.sid&&x.allow==a.allow){x=a;replaced=true;}if(!replaced)e->aces.push_back(a);fill(h,*e);SetDlgItemTextW(h,4503,L"");return TRUE;}
    case 4506:{int i=ListView_GetNextItem(GetDlgItem(h,4502),-1,LVNI_SELECTED);if(i>=0&&size_t(i)<e->aces.size()){e->aces.erase(e->aces.begin()+i);fill(h,*e);}return TRUE;}
    case IDOK:if(e->aces.empty()&&MessageBoxW(h,L"No group or user will have access to this share.\r\nContinue?",L"Share Permissions",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return TRUE;
        try{setSharePermissions(e->target,e->share,e->aces);e->changed=true;EndDialog(h,IDOK);}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Share Permissions",MB_ICONERROR);}return TRUE;
    case IDCANCEL:EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;
}
}
bool showSharePermissions(HWND owner,const Target& t,const Text& share){
    Editor e{t,share,sharePermissions(t,share).aces};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(45),owner,editorProc,reinterpret_cast<LPARAM>(&e));return e.changed;
}
}
