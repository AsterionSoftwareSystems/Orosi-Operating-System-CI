// Orosi: Shared Folders model (fsmgmt.msc): shares, offline settings, share security descriptors,
// sessions and open files through netapi32. No UI here so the VM tests read and write the same data.
// Language: C++20.
#include "fsmgmt.hpp"
#include <lm.h>
#include <sddl.h>
#include <algorithm>
namespace orosi::fsmgmt {
namespace {
// SHARE_INFO_1005 and CSC_MASK as Windows' lmshare.h defines them (not in every SDK this builds with)
struct ShareInfo1005{DWORD flags;};constexpr DWORD CscMask=0x30;
struct NetBuf{LPBYTE p=nullptr;~NetBuf(){if(p)NetApiBufferFree(p);}};
Text host(const Target& t){return t.machine.empty()?Text{}:L"\\\\"+t.machine;}
LPWSTR hostArg(Text& h){return h.empty()?nullptr:h.data();}
void net(DWORD rc,const Text& what){if(rc!=NERR_Success)throw Failure{what,rc,false};}
Text text(LPCWSTR s){return s?Text(s):Text{};}
// A self-relative descriptor whose DACL holds the given (SID string, access) allow entries
std::vector<BYTE> descriptor(std::initializer_list<std::pair<const wchar_t*,DWORD>> entries){
    Text sddl=L"D:";for(auto& [sid,mask]:entries){wchar_t ace[96];swprintf(ace,96,L"(A;;0x%lX;;;%ls)",mask,sid);sddl+=ace;}
    PSECURITY_DESCRIPTOR sd=nullptr;ULONG size=0;
    wincheck(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&sd,&size)!=FALSE,L"Build share permissions");
    std::vector<BYTE> out(static_cast<BYTE*>(sd),static_cast<BYTE*>(sd)+size);LocalFree(sd);return out;}
}
std::vector<Share> shares(const Target& t){
    Text h=host(t);std::vector<Share> out;DWORD resume=0,rc=0;
    do{NetBuf b;DWORD read=0,total=0;rc=NetShareEnum(hostArg(h),2,&b.p,MAX_PREFERRED_LENGTH,&read,&total,&resume);
        if(rc==ERROR_ACCESS_DENIED){ // level 2 needs an administrator; level 1 has no path or uses
            NetBuf b1;read=0;resume=0;net(NetShareEnum(hostArg(h),1,&b1.p,MAX_PREFERRED_LENGTH,&read,&total,&resume),L"List shares");
            for(DWORD i=0;i<read;++i){auto& s=reinterpret_cast<SHARE_INFO_1*>(b1.p)[i];Share x;x.name=text(s.shi1_netname);x.remark=text(s.shi1_remark);x.type=s.shi1_type;x.special=(s.shi1_type&STYPE_SPECIAL)!=0;out.push_back(x);}
            break;}
        if(rc!=NERR_Success&&rc!=ERROR_MORE_DATA)net(rc,L"List shares");
        for(DWORD i=0;i<read;++i){auto& s=reinterpret_cast<SHARE_INFO_2*>(b.p)[i];Share x;x.name=text(s.shi2_netname);x.path=text(s.shi2_path);x.remark=text(s.shi2_remark);
            x.type=s.shi2_type;x.maxUses=s.shi2_max_uses;x.currentUses=s.shi2_current_uses;x.special=(s.shi2_type&STYPE_SPECIAL)!=0;out.push_back(x);}
    }while(rc==ERROR_MORE_DATA);
    std::sort(out.begin(),out.end(),[](auto& a,auto& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});
    return out;}
Share share(const Target& t,const Text& name){
    Text h=host(t);NetBuf b;net(NetShareGetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),2,&b.p),L"Read share "+name);
    auto& s=*reinterpret_cast<SHARE_INFO_2*>(b.p);Share x;x.name=text(s.shi2_netname);x.path=text(s.shi2_path);x.remark=text(s.shi2_remark);
    x.type=s.shi2_type;x.maxUses=s.shi2_max_uses;x.currentUses=s.shi2_current_uses;x.special=(s.shi2_type&STYPE_SPECIAL)!=0;return x;}
Text typeText(const Share&){return L"Windows";} // the share is served to Windows (SMB) clients, as the Type column says
std::vector<BYTE> presetDescriptor(Preset p){
    switch(p){
    case Preset::AllRead:return descriptor({{L"WD",ShareReadMask}});
    case Preset::AdminFullOthersRead:return descriptor({{L"BA",ShareFullControl},{L"WD",ShareReadMask}});
    default:return descriptor({{L"BA",ShareFullControl}});}}
void addShare(const Target& t,const Text& name,const Text& path,const Text& remark,const std::vector<BYTE>& sd){
    Text h=host(t);SHARE_INFO_502 info{};info.shi502_netname=const_cast<LPWSTR>(name.c_str());info.shi502_type=STYPE_DISKTREE;
    info.shi502_remark=const_cast<LPWSTR>(remark.c_str());info.shi502_max_uses=DWORD(-1);info.shi502_path=const_cast<LPWSTR>(path.c_str());
    info.shi502_security_descriptor=sd.empty()?nullptr:const_cast<BYTE*>(sd.data());info.shi502_reserved=0;
    DWORD parm=0;net(NetShareAdd(hostArg(h),502,reinterpret_cast<LPBYTE>(&info),&parm),L"Share "+path+L" as "+name);}
void setShareGeneral(const Target& t,const Text& name,const Text& remark,DWORD maxUses){
    Text h=host(t);DWORD parm=0;SHARE_INFO_1004 r{const_cast<LPWSTR>(remark.c_str())};
    net(NetShareSetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1004,reinterpret_cast<LPBYTE>(&r),&parm),L"Set the description of "+name);
    SHARE_INFO_1006 m{maxUses};net(NetShareSetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1006,reinterpret_cast<LPBYTE>(&m),&parm),L"Set the user limit of "+name);}
Offline offline(const Target& t,const Text& name){
    Text h=host(t);NetBuf b;net(NetShareGetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1005,&b.p),L"Read the offline settings of "+name);
    return Offline(reinterpret_cast<ShareInfo1005*>(b.p)->flags&CscMask);}
void setOffline(const Target& t,const Text& name,Offline v){
    Text h=host(t);NetBuf b;DWORD flags=0;
    if(NetShareGetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1005,&b.p)==NERR_Success)flags=reinterpret_cast<ShareInfo1005*>(b.p)->flags&~CscMask;
    ShareInfo1005 info{flags|DWORD(v)};DWORD parm=0;
    net(NetShareSetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1005,reinterpret_cast<LPBYTE>(&info),&parm),L"Set the offline settings of "+name);}
std::vector<BYTE> shareDescriptor(const Target& t,const Text& name){
    Text h=host(t);NetBuf b;net(NetShareGetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),502,&b.p),L"Read the permissions of "+name);
    auto& s=*reinterpret_cast<SHARE_INFO_502*>(b.p);if(!s.shi502_security_descriptor)return {};
    DWORD n=GetSecurityDescriptorLength(s.shi502_security_descriptor);auto p=static_cast<BYTE*>(s.shi502_security_descriptor);return std::vector<BYTE>(p,p+n);}
void setShareDescriptor(const Target& t,const Text& name,const std::vector<BYTE>& sd){
    Text h=host(t);SHARE_INFO_1501 info{DWORD(sd.size()),const_cast<BYTE*>(sd.data())};DWORD parm=0;
    net(NetShareSetInfo(hostArg(h),const_cast<LPWSTR>(name.c_str()),1501,reinterpret_cast<LPBYTE>(&info),&parm),L"Set the permissions of "+name);}
std::vector<Session> sessions(const Target& t){
    Text h=host(t);std::vector<Session> out;DWORD resume=0,rc=0;
    do{NetBuf b;DWORD read=0,total=0;rc=NetSessionEnum(hostArg(h),nullptr,nullptr,502,&b.p,MAX_PREFERRED_LENGTH,&read,&total,&resume);
        if(rc!=NERR_Success&&rc!=ERROR_MORE_DATA)net(rc,L"List sessions");
        for(DWORD i=0;i<read;++i){auto& s=reinterpret_cast<SESSION_INFO_502*>(b.p)[i];Session x;x.user=text(s.sesi502_username);x.computer=text(s.sesi502_cname);
            x.type=text(s.sesi502_cltype_name);x.openFiles=s.sesi502_num_opens;x.seconds=s.sesi502_time;x.idle=s.sesi502_idle_time;x.guest=(s.sesi502_user_flags&SESS_GUEST)!=0;out.push_back(x);}
    }while(rc==ERROR_MORE_DATA);
    return out;}
void closeSession(const Target& t,const Text& computer,const Text& user){
    Text h=host(t),c=computer.rfind(L"\\\\",0)==0?computer:L"\\\\"+computer;
    net(NetSessionDel(hostArg(h),const_cast<LPWSTR>(c.c_str()),user.empty()?nullptr:const_cast<LPWSTR>(user.c_str())),L"Close the session of "+computer);}
std::vector<OpenFile> openFiles(const Target& t){
    Text h=host(t);std::vector<OpenFile> out;DWORD_PTR resume=0;DWORD rc=0;
    do{NetBuf b;DWORD read=0,total=0;rc=NetFileEnum(hostArg(h),nullptr,nullptr,3,&b.p,MAX_PREFERRED_LENGTH,&read,&total,&resume);
        if(rc!=NERR_Success&&rc!=ERROR_MORE_DATA)net(rc,L"List open files");
        for(DWORD i=0;i<read;++i){auto& f=reinterpret_cast<FILE_INFO_3*>(b.p)[i];OpenFile x;x.id=f.fi3_id;x.path=text(f.fi3_pathname);x.user=text(f.fi3_username);
            x.locks=f.fi3_num_locks;x.permissions=f.fi3_permissions;out.push_back(x);}
    }while(rc==ERROR_MORE_DATA);
    return out;}
void closeFile(const Target& t,DWORD id){Text h=host(t);net(NetFileClose(hostArg(h),id),L"Close the open file");}
Text openMode(DWORD p){bool r=(p&PERM_FILE_READ)!=0,w=(p&(PERM_FILE_WRITE|PERM_FILE_CREATE))!=0;return r&&w?L"Read+Write":w?L"Write":L"Read";}
Text duration(DWORD s){wchar_t b[32];swprintf(b,32,L"%02lu:%02lu:%02lu",s/3600,(s/60)%60,s%60);return b;}
Text computerLabel(const Target& t){return t.machine.empty()?Text(L"Shared Folders (Local)"):L"Shared Folders (\\\\"+t.machine+L")";}
}
