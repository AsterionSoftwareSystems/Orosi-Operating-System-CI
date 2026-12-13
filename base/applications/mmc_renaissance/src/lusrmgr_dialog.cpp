// Local Users and Groups: the <user> Properties sheet (General, Member Of, Profile), the <group>
// Properties sheet (General with Members), New User, New Group, Set Password, Rename and Delete,
// as lusrmgr.msc shows them on Windows 11. Language: C++.
#include "lusrmgr.hpp"
#include "picker.hpp"
#include <lm.h>
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
namespace orosi {
namespace {
Text text(HWND c){int n=GetWindowTextLengthW(c);Text t(size_t(n)+1,L'\0');t.resize(size_t(GetWindowTextW(c,t.data(),n+1)));return t;}
Text crlf(const Text& s){Text o;for(size_t i=0;i<s.size();++i){if(s[i]==L'\n'&&(i==0||s[i-1]!=L'\r'))o+=L'\r';o+=s[i];}return o;}
Text lf(const Text& s){Text o;for(wchar_t c:s)if(c!=L'\r')o+=c;return o;}
HICON accountIcon(bool group){return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(group?21:20),IMAGE_ICON,32,32,LR_DEFAULTCOLOR));}
void fail(HWND h,const Failure& f,const wchar_t* title){MessageBoxW(h,describe(f).c_str(),title,MB_ICONERROR);}
void changed(HWND h){PropSheet_Changed(GetParent(h),h);}
bool sameSid(const std::vector<BYTE>& a,const std::vector<BYTE>& b){return a.size()==b.size()&&EqualSid(const_cast<BYTE*>(a.data()),const_cast<BYTE*>(b.data()));}
// ---- the user sheet ----
struct UserModel{Target target;LocalUser before,now;std::vector<Text> groupsBefore,groups;bool changed=false;HICON icon=nullptr;};
UserModel& user(HWND h){return *reinterpret_cast<UserModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));}
void bind(HWND h,LPARAM l){SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);}
INT_PTR CALLBACK userGeneralProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bind(h,l);auto& m=user(h);SetDlgItemTextW(h,1201,m.now.name.c_str());if(m.icon)SendDlgItemMessageW(h,1200,STM_SETICON,reinterpret_cast<WPARAM>(m.icon),0);
        SetDlgItemTextW(h,1210,m.now.fullName.c_str());SetDlgItemTextW(h,1211,crlf(m.now.comment).c_str());SendDlgItemMessageW(h,1210,EM_LIMITTEXT,256,0);SendDlgItemMessageW(h,1211,EM_LIMITTEXT,256,0);
        CheckDlgButton(h,1220,m.now.mustChangePassword?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,1221,m.now.flags&UF_PASSWD_CANT_CHANGE?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(h,1222,m.now.flags&UF_DONT_EXPIRE_PASSWD?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,1223,m.now.flags&UF_ACCOUNTDISABLE?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,1224,m.now.lockedOut?BST_CHECKED:BST_UNCHECKED);
        EnableWindow(GetDlgItem(h,1224),m.now.lockedOut);bool never=(m.now.flags&UF_DONT_EXPIRE_PASSWD)!=0,cant=(m.now.flags&UF_PASSWD_CANT_CHANGE)!=0;
        EnableWindow(GetDlgItem(h,1220),!never&&!cant);EnableWindow(GetDlgItem(h,1221),!m.now.mustChangePassword);EnableWindow(GetDlgItem(h,1222),!m.now.mustChangePassword);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);
        if((id==1210||id==1211)&&code==EN_CHANGE){changed(h);return TRUE;}
        if(id>=1220&&id<=1224&&code==BN_CLICKED){bool must=IsDlgButtonChecked(h,1220)==BST_CHECKED,cant=IsDlgButtonChecked(h,1221)==BST_CHECKED,never=IsDlgButtonChecked(h,1222)==BST_CHECKED;
            EnableWindow(GetDlgItem(h,1220),!never&&!cant);EnableWindow(GetDlgItem(h,1221),!must);EnableWindow(GetDlgItem(h,1222),!must);changed(h);return TRUE;}
        return FALSE;}
    if(msg==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);auto& m=user(h);
        if(n->code==PSN_APPLY){m.now.fullName=text(GetDlgItem(h,1210));m.now.comment=lf(text(GetDlgItem(h,1211)));m.now.mustChangePassword=IsDlgButtonChecked(h,1220)==BST_CHECKED;
            m.now.flags&=~DWORD(UF_PASSWD_CANT_CHANGE|UF_DONT_EXPIRE_PASSWD|UF_ACCOUNTDISABLE);if(IsDlgButtonChecked(h,1221))m.now.flags|=UF_PASSWD_CANT_CHANGE;if(IsDlgButtonChecked(h,1222))m.now.flags|=UF_DONT_EXPIRE_PASSWD;if(IsDlgButtonChecked(h,1223))m.now.flags|=UF_ACCOUNTDISABLE;
            m.now.lockedOut=IsDlgButtonChecked(h,1224)==BST_CHECKED;
            try{writeUser(m.target,m.before,m.now);m.before=m.now=readUser(m.target,m.before.name);m.changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}
        return FALSE;}
    return FALSE;}
void fillGroups(HWND h,UserModel& m){HWND box=GetDlgItem(h,1230);ListBox_ResetContent(box);for(auto& g:m.groups)ListBox_AddString(box,g.c_str());EnableWindow(GetDlgItem(h,1232),ListBox_GetCurSel(box)>=0);}
INT_PTR CALLBACK userMemberOfProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bind(h,l);fillGroups(h,user(h));return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);auto& m=user(h);
        if(id==1231&&code==BN_CLICKED){try{for(auto& p:pickAccounts(h,m.target,PickKind::Groups)){Text name=p.name;size_t k=name.find(L'\\');if(k!=Text::npos)name=name.substr(k+1);if(std::find(m.groups.begin(),m.groups.end(),name)==m.groups.end())m.groups.push_back(name);}fillGroups(h,m);changed(h);}
            catch(const Failure& f){fail(h,f,L"Select Groups");}return TRUE;}
        if(id==1232&&code==BN_CLICKED){HWND box=GetDlgItem(h,1230);int i=ListBox_GetCurSel(box);if(i>=0){wchar_t name[512]{};ListBox_GetText(box,i,name);m.groups.erase(std::remove(m.groups.begin(),m.groups.end(),Text(name)),m.groups.end());fillGroups(h,m);changed(h);}return TRUE;}
        if(id==1230&&code==LBN_SELCHANGE){EnableWindow(GetDlgItem(h,1232),ListBox_GetCurSel(GetDlgItem(h,1230))>=0);return TRUE;}
        return FALSE;}
    if(msg==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);auto& m=user(h);
        if(n->code==PSN_APPLY){try{auto sid=accountSid(m.target,m.before.name);
                for(auto& g:m.groupsBefore)if(std::find(m.groups.begin(),m.groups.end(),g)==m.groups.end())removeGroupMembers(m.target,g,{sid});
                for(auto& g:m.groups)if(std::find(m.groupsBefore.begin(),m.groupsBefore.end(),g)==m.groupsBefore.end())addGroupMembers(m.target,g,{sid});
                m.groupsBefore=m.groups=userGroups(m.target,m.before.name);fillGroups(h,m);m.changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}
        return FALSE;}
    return FALSE;}
INT_PTR CALLBACK userProfileProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bind(h,l);auto& m=user(h);SetDlgItemTextW(h,1240,m.now.profile.c_str());SetDlgItemTextW(h,1241,m.now.script.c_str());
        HWND combo=GetDlgItem(h,1245);for(wchar_t d=L'C';d<=L'Z';++d){wchar_t s[3]{d,L':',0};ComboBox_AddString(combo,s);}
        bool connect=!m.now.homeDrive.empty();CheckRadioButton(h,1242,1244,connect?1244:1242);
        if(connect){SetDlgItemTextW(h,1246,m.now.homeDir.c_str());ComboBox_SelectString(combo,-1,m.now.homeDrive.c_str());}else{SetDlgItemTextW(h,1243,m.now.homeDir.c_str());ComboBox_SetCurSel(combo,ComboBox_GetCount(combo)-1);}
        EnableWindow(GetDlgItem(h,1243),!connect);EnableWindow(combo,connect);EnableWindow(GetDlgItem(h,1246),connect);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);
        if((id==1242||id==1244)&&code==BN_CLICKED){bool connect=id==1244;EnableWindow(GetDlgItem(h,1243),!connect);EnableWindow(GetDlgItem(h,1245),connect);EnableWindow(GetDlgItem(h,1246),connect);changed(h);return TRUE;}
        if((id==1240||id==1241||id==1243||id==1246)&&code==EN_CHANGE){changed(h);return TRUE;}
        if(id==1245&&code==CBN_SELCHANGE){changed(h);return TRUE;}
        return FALSE;}
    if(msg==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);auto& m=user(h);
        if(n->code==PSN_APPLY){m.now.profile=text(GetDlgItem(h,1240));m.now.script=text(GetDlgItem(h,1241));bool connect=IsDlgButtonChecked(h,1244)==BST_CHECKED;
            if(connect){m.now.homeDrive=text(GetDlgItem(h,1245));m.now.homeDir=text(GetDlgItem(h,1246));}else{m.now.homeDrive.clear();m.now.homeDir=text(GetDlgItem(h,1243));}
            try{writeUser(m.target,m.before,m.now);m.before=m.now=readUser(m.target,m.before.name);m.changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}
        return FALSE;}
    return FALSE;}
// ---- the group sheet and the member list it shares with New Group ----
struct GroupModel{Target target;Text name,commentBefore,comment;std::vector<LocalMember> before,now;bool changed=false;HICON icon=nullptr;};
GroupModel& group(HWND h){return *reinterpret_cast<GroupModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));}
void fillMembers(HWND h,int box,int removeId,const std::vector<LocalMember>& v){HWND b=GetDlgItem(h,box);ListBox_ResetContent(b);for(auto& m:v)ListBox_AddString(b,m.name.c_str());EnableWindow(GetDlgItem(h,removeId),ListBox_GetCurSel(b)>=0);}
bool memberCommands(HWND h,int id,int code,const Target& t,std::vector<LocalMember>& members,int box,int addId,int removeId){
    if(id==addId&&code==BN_CLICKED){try{for(auto& p:pickAccounts(h,t,PickKind::UsersAndBuiltin)){bool have=false;for(auto& x:members)if(sameSid(x.sid,p.sid))have=true;if(!have)members.push_back({p.name,p.sid});}fillMembers(h,box,removeId,members);}
        catch(const Failure& f){fail(h,f,L"Select Users");}return true;}
    if(id==removeId&&code==BN_CLICKED){HWND b=GetDlgItem(h,box);int i=ListBox_GetCurSel(b);if(i>=0){wchar_t name[512]{};ListBox_GetText(b,i,name);members.erase(std::remove_if(members.begin(),members.end(),[&](const LocalMember& x){return x.name==name;}),members.end());fillMembers(h,box,removeId,members);}return true;}
    if(id==box&&code==LBN_SELCHANGE){EnableWindow(GetDlgItem(h,removeId),ListBox_GetCurSel(GetDlgItem(h,box))>=0);return true;}
    return false;}
INT_PTR CALLBACK groupGeneralProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){bind(h,l);auto& m=group(h);SetDlgItemTextW(h,1201,m.name.c_str());if(m.icon)SendDlgItemMessageW(h,1200,STM_SETICON,reinterpret_cast<WPARAM>(m.icon),0);SetDlgItemTextW(h,1211,crlf(m.comment).c_str());SendDlgItemMessageW(h,1211,EM_LIMITTEXT,256,0);fillMembers(h,1250,1252,m.now);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);auto& m=group(h);
        if(id==1211&&code==EN_CHANGE){changed(h);return TRUE;}
        if(memberCommands(h,id,code,m.target,m.now,1250,1251,1252)){if(id!=1250)changed(h);return TRUE;}
        return FALSE;}
    if(msg==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);auto& m=group(h);
        if(n->code==PSN_APPLY){m.comment=lf(text(GetDlgItem(h,1211)));
            try{if(m.comment!=m.commentBefore){setGroupComment(m.target,m.name,m.comment);m.commentBefore=m.comment;}
                std::vector<std::vector<BYTE>> add,remove;for(auto& x:m.before){bool keep=false;for(auto& y:m.now)if(sameSid(x.sid,y.sid))keep=true;if(!keep)remove.push_back(x.sid);}
                for(auto& y:m.now){bool had=false;for(auto& x:m.before)if(sameSid(x.sid,y.sid))had=true;if(!had)add.push_back(y.sid);}
                removeGroupMembers(m.target,m.name,remove);addGroupMembers(m.target,m.name,add);m.before=m.now=groupMembers(m.target,m.name);fillMembers(h,1250,1252,m.now);m.changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID_NOCHANGEPAGE);}return TRUE;}
        return FALSE;}
    return FALSE;}
// ---- New User / New Group / Set Password / Rename ----
struct NewUserModel{Target target;bool created=false;};
INT_PTR CALLBACK newUserProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,GWLP_USERDATA,l);for(int id:{1301,1302,1303})SendDlgItemMessageW(h,id,EM_LIMITTEXT,id==1301?20:256,0);for(int id:{1304,1305})SendDlgItemMessageW(h,id,EM_LIMITTEXT,127,0);
        CheckDlgButton(h,1310,BST_CHECKED);EnableWindow(GetDlgItem(h,1311),FALSE);EnableWindow(GetDlgItem(h,1312),FALSE);EnableWindow(GetDlgItem(h,IDOK),FALSE);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);auto& m=*reinterpret_cast<NewUserModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(id==1301&&code==EN_CHANGE){EnableWindow(GetDlgItem(h,IDOK),GetWindowTextLengthW(GetDlgItem(h,1301))>0);return TRUE;}
        if(id>=1310&&id<=1313&&code==BN_CLICKED){bool must=IsDlgButtonChecked(h,1310)==BST_CHECKED,cant=IsDlgButtonChecked(h,1311)==BST_CHECKED,never=IsDlgButtonChecked(h,1312)==BST_CHECKED;
            EnableWindow(GetDlgItem(h,1310),!never&&!cant);EnableWindow(GetDlgItem(h,1311),!must);EnableWindow(GetDlgItem(h,1312),!must);return TRUE;}
        if(id==IDOK){LocalUser u;u.name=text(GetDlgItem(h,1301));u.fullName=text(GetDlgItem(h,1302));u.comment=text(GetDlgItem(h,1303));Text pw=text(GetDlgItem(h,1304)),confirm=text(GetDlgItem(h,1305));
            if(pw!=confirm){MessageBoxW(h,L"The passwords you typed do not match. Type the new password in both text boxes.",L"Local Users and Groups",MB_ICONEXCLAMATION);return TRUE;}
            u.mustChangePassword=IsDlgButtonChecked(h,1310)==BST_CHECKED;if(IsDlgButtonChecked(h,1311))u.flags|=UF_PASSWD_CANT_CHANGE;if(IsDlgButtonChecked(h,1312))u.flags|=UF_DONT_EXPIRE_PASSWD;if(IsDlgButtonChecked(h,1313))u.flags|=UF_ACCOUNTDISABLE;
            try{createUser(m.target,u,pw);m.created=true;for(int c:{1301,1302,1303,1304,1305})SetDlgItemTextW(h,c,L"");CheckDlgButton(h,1310,BST_CHECKED);for(int c:{1311,1312,1313})CheckDlgButton(h,c,BST_UNCHECKED);EnableWindow(GetDlgItem(h,1311),FALSE);EnableWindow(GetDlgItem(h,1312),FALSE);SetFocus(GetDlgItem(h,1301));}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");}return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
        return FALSE;}
    return FALSE;}
struct NewGroupModel{Target target;std::vector<LocalMember> members;bool created=false;};
INT_PTR CALLBACK newGroupProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,GWLP_USERDATA,l);SendDlgItemMessageW(h,1301,EM_LIMITTEXT,20,0);SendDlgItemMessageW(h,1303,EM_LIMITTEXT,256,0);EnableWindow(GetDlgItem(h,IDOK),FALSE);EnableWindow(GetDlgItem(h,1252),FALSE);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w),code=HIWORD(w);auto& m=*reinterpret_cast<NewGroupModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(id==1301&&code==EN_CHANGE){EnableWindow(GetDlgItem(h,IDOK),GetWindowTextLengthW(GetDlgItem(h,1301))>0);return TRUE;}
        if(memberCommands(h,id,code,m.target,m.members,1250,1251,1252))return TRUE;
        if(id==IDOK){std::vector<std::vector<BYTE>> sids;for(auto& x:m.members)sids.push_back(x.sid);
            try{createGroup(m.target,text(GetDlgItem(h,1301)),text(GetDlgItem(h,1303)),sids);m.created=true;SetDlgItemTextW(h,1301,L"");SetDlgItemTextW(h,1303,L"");m.members.clear();fillMembers(h,1250,1252,m.members);EnableWindow(GetDlgItem(h,IDOK),FALSE);SetFocus(GetDlgItem(h,1301));}
            catch(const Failure& f){fail(h,f,L"Local Users and Groups");}return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
        return FALSE;}
    return FALSE;}
struct PasswordModel{Target target;Text name;bool done=false;};
INT_PTR CALLBACK passwordProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,GWLP_USERDATA,l);auto& m=*reinterpret_cast<PasswordModel*>(l);SetWindowTextW(h,(L"Set Password for "+m.name).c_str());for(int id:{1304,1305})SendDlgItemMessageW(h,id,EM_LIMITTEXT,127,0);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w);auto& m=*reinterpret_cast<PasswordModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(id==IDOK){Text pw=text(GetDlgItem(h,1304)),confirm=text(GetDlgItem(h,1305));if(pw!=confirm){MessageBoxW(h,L"The passwords you typed do not match. Type the new password in both text boxes.",L"Local Users and Groups",MB_ICONEXCLAMATION);return TRUE;}
            try{setPassword(m.target,m.name,pw);m.done=true;EndDialog(h,IDOK);MessageBoxW(GetParent(h),L"The password has been set.",L"Local Users and Groups",MB_ICONINFORMATION);}catch(const Failure& f){fail(h,f,L"Local Users and Groups");}return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
        return FALSE;}
    return FALSE;}
struct RenameModel{Target target;Text name,next;bool group;};
INT_PTR CALLBACK renameProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    if(msg==WM_INITDIALOG){SetWindowLongPtrW(h,GWLP_USERDATA,l);auto& m=*reinterpret_cast<RenameModel*>(l);SetWindowTextW(h,m.group?L"Rename Group":L"Rename User");SetDlgItemTextW(h,1301,m.name.c_str());SendDlgItemMessageW(h,1301,EM_LIMITTEXT,20,0);SendDlgItemMessageW(h,1301,EM_SETSEL,0,-1);return TRUE;}
    if(msg==WM_COMMAND){int id=LOWORD(w);auto& m=*reinterpret_cast<RenameModel*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(id==IDOK){m.next=text(GetDlgItem(h,1301));EndDialog(h,IDOK);return TRUE;}if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;}
    return FALSE;}
bool sheet(HWND owner,const Text& caption,PROPSHEETPAGEW* pages,int count){PROPSHEETHEADERW s{};s.dwSize=sizeof(s);s.dwFlags=PSH_PROPSHEETPAGE;s.hwndParent=owner;s.hInstance=GetModuleHandleW(nullptr);s.pszCaption=caption.c_str();s.nPages=UINT(count);s.ppsp=pages;return PropertySheetW(&s)>=0;}
void page(PROPSHEETPAGEW& p,int id,DLGPROC proc,LPARAM data){p={};p.dwSize=sizeof(p);p.dwFlags=PSP_DEFAULT;p.hInstance=GetModuleHandleW(nullptr);p.pszTemplate=MAKEINTRESOURCEW(id);p.pfnDlgProc=proc;p.lParam=data;}
}
bool showUserProperties(HWND owner,const Target& t,const Text& name){
    UserModel m{t};m.before=m.now=readUser(t,name);m.groupsBefore=m.groups=userGroups(t,name);m.icon=accountIcon(false);
    PROPSHEETPAGEW pages[3];page(pages[0],92,userGeneralProc,reinterpret_cast<LPARAM>(&m));page(pages[1],93,userMemberOfProc,reinterpret_cast<LPARAM>(&m));page(pages[2],94,userProfileProc,reinterpret_cast<LPARAM>(&m));
    sheet(owner,name+L" Properties",pages,3);if(m.icon)DestroyIcon(m.icon);return m.changed;}
bool showGroupProperties(HWND owner,const Target& t,const Text& name){
    GroupModel m{t,name};m.commentBefore=m.comment=groupComment(t,name);m.before=m.now=groupMembers(t,name);m.icon=accountIcon(true);
    PROPSHEETPAGEW pages[1];page(pages[0],95,groupGeneralProc,reinterpret_cast<LPARAM>(&m));sheet(owner,name+L" Properties",pages,1);if(m.icon)DestroyIcon(m.icon);return m.changed;}
bool newUserDialog(HWND owner,const Target& t){NewUserModel m{t};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(96),owner,newUserProc,reinterpret_cast<LPARAM>(&m));return m.created;}
bool newGroupDialog(HWND owner,const Target& t){NewGroupModel m{t};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(97),owner,newGroupProc,reinterpret_cast<LPARAM>(&m));return m.created;}
bool setPasswordDialog(HWND owner,const Target& t,const Text& name){
    Text warn=L"Resetting this password might cause irreversible loss of information for this user account. For security reasons, Windows protects certain information by making it impossible to access if the user's password is reset.\n\nThis data loss will occur the next time the user logs off.\n\nYou should use this command only if a user has forgotten his or her password and does not have a password reset disk. If this user has created a password reset disk, then he or she should use that disk to set the password.\n\nIf the user knows the password and wants to change it, he or she should log in, then press CTRL+ALT+DELETE and click Change Password.";
    if(MessageBoxW(owner,warn.c_str(),(L"Set Password for "+name).c_str(),MB_OKCANCEL|MB_ICONWARNING|MB_DEFBUTTON2)!=IDOK)return false;
    PasswordModel m{t,name};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(98),owner,passwordProc,reinterpret_cast<LPARAM>(&m));return m.done;}
bool renameAccountDialog(HWND owner,const Target& t,const Text& name,bool group){
    RenameModel m{t,name,{},group};if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(99),owner,renameProc,reinterpret_cast<LPARAM>(&m))!=IDOK||m.next==name||m.next.empty())return false;
    renameAccount(t,name,m.next,group);return true;}
bool deleteAccountDialog(HWND owner,const Target& t,const Text& name,bool group){
    Text question=group?L"Each group has a unique identifier that is independent of the group name. Once the group is deleted, even creating an identically named group in the future will not restore access to resources which currently name this group in the access control list.\n\nAre you sure you want to delete the group "+name+L"?"
        :L"Each user account has a unique identifier in addition to their user name. Deleting a user account deletes this identifier and it cannot be restored, even if you create a new account with the same user name.\n\nThis can prevent the user from accessing resources they currently have permission to access.\n\nAre you sure you want to delete the user "+name+L"?";
    if(MessageBoxW(owner,question.c_str(),L"Local Users and Groups",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return false;deleteAccount(t,name,group);return true;}
bool addToGroupDialog(HWND owner,const Target& t,const Text& group){return showGroupProperties(owner,t,group);}
}
