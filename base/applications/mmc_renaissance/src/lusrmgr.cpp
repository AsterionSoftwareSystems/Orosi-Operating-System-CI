// Local Users and Groups: the NetAPI side (NetUser* / NetLocalGroup*). Language: C++.
#include "lusrmgr.hpp"
#include <lm.h>
#include <sddl.h>
namespace orosi {
namespace {
void netCheck(DWORD e,const wchar_t* where){if(e)throw Failure{where,e,false};}
struct NetBuffer{LPBYTE p{};~NetBuffer(){if(p)NetApiBufferFree(p);}};
const wchar_t* server(const Target& t,Text& storage){if(t.machine.empty())return nullptr;storage=L"\\\\"+t.machine;return storage.c_str();}
Text str(const wchar_t* s){return s?s:L"";}
template<class Info> void setInfo(const Target& t,const Text& name,DWORD level,Info& info,const wchar_t* where){Text storage;DWORD param=0;netCheck(NetUserSetInfo(server(t,storage),name.c_str(),level,reinterpret_cast<LPBYTE>(&info),&param),where);}
// "User must change password at next logon" is the password-expired bit of the level 3 record (no 10xx level carries it).
void setPasswordExpired(const Target& t,const Text& name,bool expired){Text storage;NetBuffer buf;netCheck(NetUserGetInfo(server(t,storage),name.c_str(),3,&buf.p),L"Read user");
    auto u=reinterpret_cast<USER_INFO_3*>(buf.p);u->usri3_password=nullptr;u->usri3_password_expired=expired?1:0;DWORD param=0;netCheck(NetUserSetInfo(server(t,storage),name.c_str(),3,buf.p,&param),L"Set password expiry");}
void validName(const Text& name){if(name.empty()||name.size()>20||name.find_first_of(L"\"/\\[]:;|=,+*?<>")!=Text::npos||name.find_first_not_of(L" .")==Text::npos)throw Failure{L"The name is not valid: up to 20 characters, none of \" / \\ [ ] : ; | = , + * ? < >",ERROR_INVALID_ACCOUNT_NAME,false};}
}
Rows localAccounts(const Target& t,const std::function<bool()>& cancelled){
    Rows out;auto folder=[&](const wchar_t* name){Row r;r.name=name;r.type=L"root";r.value=L"folder";r.cells={r.name};r.identity.assign(reinterpret_cast<const BYTE*>(name),reinterpret_cast<const BYTE*>(name+wcslen(name)));out.push_back(r);};
    folder(L"Users");folder(L"Groups");
    Text storage;const wchar_t* host=server(t,storage);
    DWORD resume=0;do{if(cancelled&&cancelled())break;NetBuffer buf;DWORD count=0,total=0;
        DWORD s=NetUserEnum(host,3,FILTER_NORMAL_ACCOUNT,&buf.p,65536,&count,&total,&resume);if(s!=NERR_Success&&s!=ERROR_MORE_DATA)throw Failure{L"Enumerate users",s,false};
        for(DWORD i=0;i<count;++i){auto& u=reinterpret_cast<USER_INFO_3*>(buf.p)[i];Row r;r.name=str(u.usri3_name);r.type=L"User";r.value=str(u.usri3_comment);r.cells={r.name,str(u.usri3_full_name),r.value};out.push_back(std::move(r));}
        if(s==NERR_Success||!count)break;}while(true);
    DWORD_PTR groupResume=0;do{if(cancelled&&cancelled())break;NetBuffer buf;DWORD count=0,total=0;
        DWORD s=NetLocalGroupEnum(host,1,&buf.p,65536,&count,&total,&groupResume);if(s!=NERR_Success&&s!=ERROR_MORE_DATA)throw Failure{L"Enumerate groups",s,false};
        for(DWORD i=0;i<count;++i){auto& g=reinterpret_cast<LOCALGROUP_INFO_1*>(buf.p)[i];Row r;r.name=str(g.lgrpi1_name);r.type=L"Group";r.value=str(g.lgrpi1_comment);r.cells={r.name,r.value};out.push_back(std::move(r));}
        if(s==NERR_Success||!count)break;}while(true);
    return out;}
LocalUser readUser(const Target& t,const Text& name){
    Text storage;NetBuffer buf;netCheck(NetUserGetInfo(server(t,storage),name.c_str(),3,&buf.p),L"Read user");auto u=reinterpret_cast<USER_INFO_3*>(buf.p);
    LocalUser out;out.name=str(u->usri3_name);out.fullName=str(u->usri3_full_name);out.comment=str(u->usri3_comment);out.profile=str(u->usri3_profile);out.script=str(u->usri3_script_path);
    out.homeDir=str(u->usri3_home_dir);out.homeDrive=str(u->usri3_home_dir_drive);out.flags=u->usri3_flags;out.mustChangePassword=u->usri3_password_expired!=0;out.lockedOut=(u->usri3_flags&UF_LOCKOUT)!=0;return out;}
void writeUser(const Target& t,const LocalUser& a,const LocalUser& b){
    // One level 3 record, as lusrmgr writes it: the record read back from the server with the edited fields.
    Text storage;NetBuffer buf;netCheck(NetUserGetInfo(server(t,storage),a.name.c_str(),3,&buf.p),L"Read user");auto u=reinterpret_cast<USER_INFO_3*>(buf.p);
    DWORD mask=UF_PASSWD_CANT_CHANGE|UF_DONT_EXPIRE_PASSWD|UF_ACCOUNTDISABLE;u->usri3_flags=(u->usri3_flags&~(mask|UF_LOCKOUT))|(b.flags&mask)|(b.lockedOut?(u->usri3_flags&UF_LOCKOUT):0);
    u->usri3_password=nullptr;u->usri3_full_name=const_cast<LPWSTR>(b.fullName.c_str());u->usri3_comment=const_cast<LPWSTR>(b.comment.c_str());u->usri3_profile=const_cast<LPWSTR>(b.profile.c_str());
    u->usri3_script_path=const_cast<LPWSTR>(b.script.c_str());u->usri3_home_dir=const_cast<LPWSTR>(b.homeDir.c_str());u->usri3_home_dir_drive=const_cast<LPWSTR>(b.homeDrive.c_str());u->usri3_password_expired=b.mustChangePassword?1:0;
    DWORD param=0;netCheck(NetUserSetInfo(server(t,storage),a.name.c_str(),3,buf.p,&param),L"Write user");}
std::vector<Text> userGroups(const Target& t,const Text& name){
    Text storage;NetBuffer buf;DWORD n=0,total=0;DWORD s=NetUserGetLocalGroups(server(t,storage),name.c_str(),0,0,&buf.p,MAX_PREFERRED_LENGTH,&n,&total);if(s!=NERR_Success&&s!=ERROR_MORE_DATA)throw Failure{L"Read group memberships",s,false};
    std::vector<Text> out;for(DWORD i=0;i<n;++i)out.push_back(str(reinterpret_cast<LOCALGROUP_USERS_INFO_0*>(buf.p)[i].lgrui0_name));return out;}
std::vector<LocalMember> groupMembers(const Target& t,const Text& group){
    Text storage;std::vector<LocalMember> out;DWORD_PTR resume=0;
    do{NetBuffer buf;DWORD n=0,total=0;DWORD s=NetLocalGroupGetMembers(server(t,storage),group.c_str(),2,&buf.p,65536,&n,&total,&resume);if(s!=NERR_Success&&s!=ERROR_MORE_DATA)throw Failure{L"Read group members",s,false};
        for(DWORD i=0;i<n;++i){auto& m=reinterpret_cast<LOCALGROUP_MEMBERS_INFO_2*>(buf.p)[i];LocalMember lm;lm.name=str(m.lgrmi2_domainandname);if(m.lgrmi2_sid){DWORD k=GetLengthSid(m.lgrmi2_sid);lm.sid.assign(static_cast<BYTE*>(m.lgrmi2_sid),static_cast<BYTE*>(m.lgrmi2_sid)+k);}out.push_back(std::move(lm));}
        if(s==NERR_Success||!n)break;}while(true);
    return out;}
Text groupComment(const Target& t,const Text& group){Text storage;NetBuffer buf;netCheck(NetLocalGroupGetInfo(server(t,storage),group.c_str(),1,&buf.p),L"Read group");return str(reinterpret_cast<LOCALGROUP_INFO_1*>(buf.p)->lgrpi1_comment);}
void setGroupComment(const Target& t,const Text& group,const Text& comment){Text storage;DWORD param=0;LOCALGROUP_INFO_1002 i{const_cast<LPWSTR>(comment.c_str())};netCheck(NetLocalGroupSetInfo(server(t,storage),group.c_str(),1002,reinterpret_cast<LPBYTE>(&i),&param),L"Set group description");}
void addGroupMembers(const Target& t,const Text& group,const std::vector<std::vector<BYTE>>& sids){
    Text storage;for(auto& sid:sids){LOCALGROUP_MEMBERS_INFO_0 m{const_cast<BYTE*>(sid.data())};DWORD s=NetLocalGroupAddMembers(server(t,storage),group.c_str(),0,reinterpret_cast<LPBYTE>(&m),1);if(s&&s!=ERROR_MEMBER_IN_ALIAS)throw Failure{L"Add group member",s,false};}}
void removeGroupMembers(const Target& t,const Text& group,const std::vector<std::vector<BYTE>>& sids){
    Text storage;for(auto& sid:sids){LOCALGROUP_MEMBERS_INFO_0 m{const_cast<BYTE*>(sid.data())};DWORD s=NetLocalGroupDelMembers(server(t,storage),group.c_str(),0,reinterpret_cast<LPBYTE>(&m),1);if(s&&s!=ERROR_MEMBER_NOT_IN_ALIAS)throw Failure{L"Remove group member",s,false};}}
void createUser(const Target& t,const LocalUser& u,const Text& password){
    validName(u.name);Text storage;DWORD param=0;USER_INFO_1 i{};i.usri1_name=const_cast<LPWSTR>(u.name.c_str());i.usri1_password=const_cast<LPWSTR>(password.c_str());i.usri1_priv=USER_PRIV_USER;
    i.usri1_flags=UF_SCRIPT|UF_NORMAL_ACCOUNT|(u.flags&(UF_PASSWD_CANT_CHANGE|UF_DONT_EXPIRE_PASSWD|UF_ACCOUNTDISABLE));i.usri1_comment=const_cast<LPWSTR>(u.comment.c_str());
    netCheck(NetUserAdd(server(t,storage),1,reinterpret_cast<LPBYTE>(&i),&param),L"Create user");
    if(!u.fullName.empty()){USER_INFO_1011 f{const_cast<LPWSTR>(u.fullName.c_str())};setInfo(t,u.name,1011,f,L"Set full name");}
    if(u.mustChangePassword)setPasswordExpired(t,u.name,true);}
void createGroup(const Target& t,const Text& name,const Text& comment,const std::vector<std::vector<BYTE>>& members){
    validName(name);Text storage;DWORD param=0;LOCALGROUP_INFO_1 i{const_cast<LPWSTR>(name.c_str()),const_cast<LPWSTR>(comment.c_str())};netCheck(NetLocalGroupAdd(server(t,storage),1,reinterpret_cast<LPBYTE>(&i),&param),L"Create group");
    if(!members.empty())addGroupMembers(t,name,members);}
void deleteAccount(const Target& t,const Text& name,bool group){Text storage;netCheck(group?NetLocalGroupDel(server(t,storage),name.c_str()):NetUserDel(server(t,storage),name.c_str()),group?L"Delete group":L"Delete user");}
void renameAccount(const Target& t,const Text& name,const Text& next,bool group){validName(next);Text storage;DWORD param=0;
    if(group){LOCALGROUP_INFO_0 i{const_cast<LPWSTR>(next.c_str())};netCheck(NetLocalGroupSetInfo(server(t,storage),name.c_str(),0,reinterpret_cast<LPBYTE>(&i),&param),L"Rename group");}
    else{USER_INFO_0 i{const_cast<LPWSTR>(next.c_str())};netCheck(NetUserSetInfo(server(t,storage),name.c_str(),0,reinterpret_cast<LPBYTE>(&i),&param),L"Rename user");}}
void setPassword(const Target& t,const Text& name,const Text& password){USER_INFO_1003 i{const_cast<LPWSTR>(password.c_str())};setInfo(t,name,1003,i,L"Set password");}
std::vector<BYTE> accountSid(const Target& t,const Text& name){std::vector<BYTE> sid(SECURITY_MAX_SID_SIZE);DWORD n=DWORD(sid.size());wchar_t dom[256]{};DWORD d=256;SID_NAME_USE use{};
    if(!LookupAccountNameW(t.machine.empty()?nullptr:t.machine.c_str(),name.c_str(),sid.data(),&n,dom,&d,&use))throw Failure{L"Account name not found",GetLastError(),false};sid.resize(GetLengthSid(sid.data()));return sid;}
}
