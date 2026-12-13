// Local Security Policy: storage of the policy table (SAM domain parameters, LSA audit and account
// rights, built-in accounts, registry-backed Security Options). Language: C++.
#include "secpol.hpp"
#include <lm.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <algorithm>
namespace orosi {
namespace {
// SAM domain password parameters: the public ntsam.h contract, declared here so the Win32 headers stay the only include.
extern "C"{
typedef PVOID SAM_HANDLE;
struct SAM_DOMAIN_PASSWORD_INFORMATION{USHORT MinPasswordLength;USHORT PasswordHistoryLength;ULONG PasswordProperties;LARGE_INTEGER MaxPasswordAge;LARGE_INTEGER MinPasswordAge;};
NTSTATUS NTAPI SamConnect(PLSA_UNICODE_STRING,SAM_HANDLE*,ACCESS_MASK,PLSA_OBJECT_ATTRIBUTES);
NTSTATUS NTAPI SamOpenDomain(SAM_HANDLE,ACCESS_MASK,PSID,SAM_HANDLE*);
NTSTATUS NTAPI SamQueryInformationDomain(SAM_HANDLE,int,PVOID*);
NTSTATUS NTAPI SamSetInformationDomain(SAM_HANDLE,int,PVOID);
NTSTATUS NTAPI SamFreeMemory(PVOID);
NTSTATUS NTAPI SamCloseHandle(SAM_HANDLE);
}
constexpr int DomainPasswordInformationClass=1;
constexpr ULONG SamServerConnect=0x1,SamServerLookupDomain=0x20,DomainReadPasswordParameters=0x1,DomainWritePasswordParams=0x2;
constexpr NTSTATUS StatusObjectNameNotFound=NTSTATUS(0xC0000034),StatusNoMoreEntries=NTSTATUS(0x8000001A);
void lsaCheck(NTSTATUS s,const wchar_t* where){if(s)throw Failure{where,LsaNtStatusToWinError(s),false};}
void netCheck(DWORD e,const wchar_t* where){if(e)throw Failure{where,e,false};}
struct NetBuffer{LPBYTE p{};~NetBuffer(){if(p)NetApiBufferFree(p);}};
struct Key{HKEY h{};~Key(){if(h)RegCloseKey(h);}};
LSA_UNICODE_STRING lsaString(const wchar_t* s){LSA_UNICODE_STRING u{};u.Buffer=const_cast<PWSTR>(s);u.Length=USHORT(wcslen(s)*sizeof(wchar_t));u.MaximumLength=u.Length+sizeof(wchar_t);return u;}
const wchar_t* server(const Target& t,Text& storage){if(t.machine.empty())return nullptr;storage=L"\\\\"+t.machine;return storage.c_str();}
struct LsaPolicy{LSA_HANDLE h=nullptr;
    LsaPolicy(const Target& t,ACCESS_MASK access,const wchar_t* where){LSA_OBJECT_ATTRIBUTES attr{};attr.Length=sizeof(attr);Text name=L"\\\\"+t.machine;LSA_UNICODE_STRING host=lsaString(name.c_str());
        lsaCheck(LsaOpenPolicy(t.machine.empty()?nullptr:&host,&attr,access,&h),where);}
    ~LsaPolicy(){if(h)LsaClose(h);}};
std::vector<BYTE> accountDomainSid(const Target& t){
    LsaPolicy lsa(t,POLICY_VIEW_LOCAL_INFORMATION,L"Open LSA policy");PVOID info=nullptr;lsaCheck(LsaQueryInformationPolicy(lsa.h,PolicyAccountDomainInformation,&info),L"Read account domain");
    std::vector<BYTE> sid;auto dom=static_cast<POLICY_ACCOUNT_DOMAIN_INFO*>(info);if(dom->DomainSid){DWORD n=GetLengthSid(dom->DomainSid);sid.assign(static_cast<BYTE*>(dom->DomainSid),static_cast<BYTE*>(dom->DomainSid)+n);}LsaFreeMemory(info);
    if(sid.empty())throw Failure{L"Account domain SID",ERROR_INVALID_DOMAIN_STATE,false};return sid;}
// The account domain opened for its password parameters.
struct SamDomain{SAM_HANDLE server=nullptr,domain=nullptr;
    SamDomain(const Target& t,bool write){auto sid=accountDomainSid(t);Text name=L"\\\\"+t.machine;LSA_UNICODE_STRING host=lsaString(name.c_str());LSA_OBJECT_ATTRIBUTES attr{};attr.Length=sizeof(attr);
        lsaCheck(SamConnect(t.machine.empty()?nullptr:&host,&server,SamServerConnect|SamServerLookupDomain,&attr),L"Connect to SAM");
        lsaCheck(SamOpenDomain(server,DomainReadPasswordParameters|(write?DomainWritePasswordParams:0),sid.data(),&domain),L"Open account domain");}
    SAM_DOMAIN_PASSWORD_INFORMATION password(){PVOID p=nullptr;lsaCheck(SamQueryInformationDomain(domain,DomainPasswordInformationClass,&p),L"Read password parameters");auto copy=*static_cast<SAM_DOMAIN_PASSWORD_INFORMATION*>(p);SamFreeMemory(p);return copy;}
    void password(SAM_DOMAIN_PASSWORD_INFORMATION info){lsaCheck(SamSetInformationDomain(domain,DomainPasswordInformationClass,&info),L"Write password parameters");}
    ~SamDomain(){if(domain)SamCloseHandle(domain);if(server)SamCloseHandle(server);}};
unsigned number(const Text& text,unsigned maximum){
    if(text.empty()||text.size()>10)throw Failure{L"Expected a nonnegative integer",ERROR_INVALID_DATA,false};unsigned long long n=0;
    for(wchar_t c:text){if(c<L'0'||c>L'9')throw Failure{L"Expected a nonnegative integer",ERROR_INVALID_DATA,false};n=n*10+unsigned(c-L'0');if(n>maximum)throw Failure{L"Value outside allowed range",ERROR_INVALID_DATA,false};}
    return unsigned(n);}
// Registry-backed options under HKLM of the target.
HKEY machineRoot(const Target& t,Key& remote){if(t.machine.empty())return HKEY_LOCAL_MACHINE;Text name=L"\\\\"+t.machine;LSTATUS s=RegConnectRegistryW(name.c_str(),HKEY_LOCAL_MACHINE,&remote.h);if(s)throw Failure{L"Connect to remote registry",DWORD(s),false};return remote.h;}
Text readRegistry(const Target& t,const SecPolicy& p){
    Key remote;HKEY root=machineRoot(t,remote);Key k;if(RegOpenKeyExW(root,p.key,0,KEY_QUERY_VALUE,&k.h))return {};
    DWORD type=0,size=0;if(RegQueryValueExW(k.h,p.value,nullptr,&type,nullptr,&size))return {};std::vector<BYTE> data(size_t(size)+4);if(RegQueryValueExW(k.h,p.value,nullptr,&type,data.data(),&size))return {};
    if(type==REG_DWORD&&size>=4){DWORD v=0;memcpy(&v,data.data(),4);return std::to_wstring(v);}
    if(type==REG_BINARY)return size&&data[0]?L"1":L"0";
    if(type==REG_SZ||type==REG_EXPAND_SZ)return Text(reinterpret_cast<wchar_t*>(data.data()));
    if(type==REG_MULTI_SZ){Text out;auto w=reinterpret_cast<wchar_t*>(data.data());size_t n=size/sizeof(wchar_t);for(size_t i=0;i<n&&w[i];){Text item(w+i);if(!out.empty())out+=L'\n';out+=item;i+=item.size()+1;}return out;}
    return {};}
void writeRegistry(const Target& t,const SecPolicy& p,const Text& canonical){
    Key remote;HKEY root=machineRoot(t,remote);Key k;LSTATUS s=RegCreateKeyExW(root,p.key,0,nullptr,0,KEY_SET_VALUE,nullptr,&k.h,nullptr);if(s)throw Failure{L"Open policy key",DWORD(s),false};
    if(canonical.empty()){s=RegDeleteValueW(k.h,p.value);if(s&&s!=ERROR_FILE_NOT_FOUND)throw Failure{L"Clear policy value",DWORD(s),false};return;}
    if(p.type==REG_DWORD){DWORD v=number(canonical,0xFFFFFFFFu);s=RegSetValueExW(k.h,p.value,0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),4);}
    else if(p.type==REG_BINARY){BYTE v=canonical==L"1"?1:0;s=RegSetValueExW(k.h,p.value,0,REG_BINARY,&v,1);}
    else if(p.type==REG_MULTI_SZ){std::vector<wchar_t> buf;for(size_t i=0;i<=canonical.size();){size_t e=canonical.find(L'\n',i);Text item=canonical.substr(i,e==Text::npos?Text::npos:e-i);if(!item.empty()&&item!=L"\r"){if(item.back()==L'\r')item.pop_back();buf.insert(buf.end(),item.begin(),item.end());buf.push_back(0);}if(e==Text::npos)break;i=e+1;}
        buf.push_back(0);if(buf.size()<2)buf.push_back(0);s=RegSetValueExW(k.h,p.value,0,REG_MULTI_SZ,reinterpret_cast<const BYTE*>(buf.data()),DWORD(buf.size()*sizeof(wchar_t)));}
    else{if(p.kind==SecKind::Number)number(canonical,0xFFFFFFFFu);s=RegSetValueExW(k.h,p.value,0,REG_SZ,reinterpret_cast<const BYTE*>(canonical.c_str()),DWORD((canonical.size()+1)*sizeof(wchar_t)));}
    if(s)throw Failure{L"Write policy value",DWORD(s),false};}
// Built-in accounts by RID (Administrator 500, Guest 501): name and enabled state.
Text accountName(const Target& t,DWORD rid){
    auto dom=accountDomainSid(t);BYTE n=*GetSidSubAuthorityCount(dom.data());std::vector<BYTE> sid(GetSidLengthRequired(n+1));CopySid(DWORD(sid.size()),sid.data(),dom.data());*GetSidSubAuthorityCount(sid.data())=n+1;*GetSidSubAuthority(sid.data(),n)=rid;
    wchar_t acct[256]{},domain[256]{};DWORD a=256,b=256;SID_NAME_USE use{};if(!LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),sid.data(),acct,&a,domain,&b,&use))throw Failure{L"Resolve built-in account",GetLastError(),false};return acct;}
Text readAccount(const Target& t,const SecPolicy& p){
    Text name=accountName(t,DWORD(_wtoi(p.key)));if(p.kind==SecKind::AccountName)return name;
    Text storage;NetBuffer buf;netCheck(NetUserGetInfo(server(t,storage),name.c_str(),1,&buf.p),L"Read account");return reinterpret_cast<USER_INFO_1*>(buf.p)->usri1_flags&UF_ACCOUNTDISABLE?L"Disabled":L"Enabled";}
void writeAccount(const Target& t,const SecPolicy& p,const Text& canonical){
    Text name=accountName(t,DWORD(_wtoi(p.key)));Text storage;const wchar_t* host=server(t,storage);DWORD param=0;
    if(p.kind==SecKind::AccountName){if(canonical.empty()||canonical.size()>20||canonical.find_first_of(L"\"/\\[]:;|=,+*?<>")!=Text::npos)throw Failure{L"Invalid account name",ERROR_INVALID_ACCOUNT_NAME,false};
        if(canonical==name)return;USER_INFO_0 info{const_cast<LPWSTR>(canonical.c_str())};netCheck(NetUserSetInfo(host,name.c_str(),0,reinterpret_cast<LPBYTE>(&info),&param),L"Rename account");return;}
    NetBuffer buf;netCheck(NetUserGetInfo(host,name.c_str(),1,&buf.p),L"Read account");DWORD flags=reinterpret_cast<USER_INFO_1*>(buf.p)->usri1_flags;
    if(canonical==L"Enabled")flags&=~DWORD(UF_ACCOUNTDISABLE);else if(canonical==L"Disabled")flags|=UF_ACCOUNTDISABLE;else throw Failure{L"Expected Enabled or Disabled",ERROR_INVALID_DATA,false};
    USER_INFO_1008 info{flags};netCheck(NetUserSetInfo(host,name.c_str(),1008,reinterpret_cast<LPBYTE>(&info),&param),L"Set account state");}
// Account policies: NetUserModals levels 0 (password) and 3 (lockout).
Text readModals(const Target& t,const SecPolicy& p){
    Text storage;const wchar_t* host=server(t,storage);NetBuffer buf;Text k=p.key;
    if(k==L"hist"||k==L"maxage"||k==L"minage"||k==L"minlen"){netCheck(NetUserModalsGet(host,0,&buf.p),L"Read password policy");auto m=reinterpret_cast<USER_MODALS_INFO_0*>(buf.p);
        if(k==L"hist")return std::to_wstring(m->usrmod0_password_hist_len);if(k==L"minlen")return std::to_wstring(m->usrmod0_min_passwd_len);
        DWORD secs=k==L"maxage"?m->usrmod0_max_passwd_age:m->usrmod0_min_passwd_age;return std::to_wstring(secs==TIMEQ_FOREVER?0:secs/86400);}
    netCheck(NetUserModalsGet(host,3,&buf.p),L"Read account lockout policy");auto m=reinterpret_cast<USER_MODALS_INFO_3*>(buf.p);
    if(k==L"lockthr")return std::to_wstring(m->usrmod3_lockout_threshold);DWORD secs=k==L"lockdur"?m->usrmod3_lockout_duration:m->usrmod3_lockout_observation_window;return std::to_wstring(secs==TIMEQ_FOREVER?0:secs/60);}
void writeModals(const Target& t,const SecPolicy& p,const Text& canonical){
    Text storage;const wchar_t* host=server(t,storage);DWORD param=0;unsigned n=number(canonical,p.type);Text k=p.key;
    if(k==L"minlen"){USER_MODALS_INFO_1001 i{n};netCheck(NetUserModalsSet(host,1001,reinterpret_cast<LPBYTE>(&i),&param),L"Set minimum password length");return;}
    if(k==L"hist"){USER_MODALS_INFO_1005 i{n};netCheck(NetUserModalsSet(host,1005,reinterpret_cast<LPBYTE>(&i),&param),L"Set password history length");return;}
    if(k==L"maxage"){USER_MODALS_INFO_1002 i{n?n*86400:TIMEQ_FOREVER};netCheck(NetUserModalsSet(host,1002,reinterpret_cast<LPBYTE>(&i),&param),L"Set maximum password age");return;}
    if(k==L"minage"){USER_MODALS_INFO_1003 i{n*86400};netCheck(NetUserModalsSet(host,1003,reinterpret_cast<LPBYTE>(&i),&param),L"Set minimum password age");return;}
    NetBuffer buf;netCheck(NetUserModalsGet(host,3,&buf.p),L"Read account lockout policy");USER_MODALS_INFO_3 m=*reinterpret_cast<USER_MODALS_INFO_3*>(buf.p);
    if(k==L"lockthr")m.usrmod3_lockout_threshold=n;else if(k==L"lockdur")m.usrmod3_lockout_duration=n*60;else m.usrmod3_lockout_observation_window=n*60;
    netCheck(NetUserModalsSet(host,3,reinterpret_cast<LPBYTE>(&m),&param),L"Set account lockout policy");}
Text readFlag(const Target& t,const SecPolicy& p){SamDomain d(t,false);return d.password().PasswordProperties&p.type?L"Enabled":L"Disabled";}
void writeFlag(const Target& t,const SecPolicy& p,const Text& canonical){SamDomain d(t,true);auto info=d.password();
    if(canonical==L"Enabled")info.PasswordProperties|=p.type;else if(canonical==L"Disabled")info.PasswordProperties&=~p.type;else throw Failure{L"Expected Enabled or Disabled",ERROR_INVALID_DATA,false};d.password(info);}
// Audit categories: LSA PolicyAuditEventsInformation.
Text readAudit(const Target& t,const SecPolicy& p){
    LsaPolicy lsa(t,POLICY_VIEW_AUDIT_INFORMATION,L"Open LSA policy");PVOID data=nullptr;lsaCheck(LsaQueryInformationPolicy(lsa.h,PolicyAuditEventsInformation,&data),L"Read audit policy");
    auto info=static_cast<POLICY_AUDIT_EVENTS_INFO*>(data);ULONG i=ULONG(_wtoi(p.key));DWORD flags=i<info->MaximumAuditEventCount?info->EventAuditingOptions[i]:0;LsaFreeMemory(data);
    return flags&POLICY_AUDIT_EVENT_SUCCESS?(flags&POLICY_AUDIT_EVENT_FAILURE?L"Success, Failure":L"Success"):(flags&POLICY_AUDIT_EVENT_FAILURE?L"Failure":L"No auditing");}
void writeAudit(const Target& t,const SecPolicy& p,const Text& canonical){
    LsaPolicy lsa(t,POLICY_VIEW_AUDIT_INFORMATION|POLICY_SET_AUDIT_REQUIREMENTS,L"Open LSA policy");PVOID data=nullptr;lsaCheck(LsaQueryInformationPolicy(lsa.h,PolicyAuditEventsInformation,&data),L"Read audit policy");
    auto info=static_cast<POLICY_AUDIT_EVENTS_INFO*>(data);std::vector<POLICY_AUDIT_EVENT_OPTIONS> options(info->EventAuditingOptions,info->EventAuditingOptions+info->MaximumAuditEventCount);LsaFreeMemory(data);
    ULONG i=ULONG(_wtoi(p.key));if(i>=options.size())options.resize(size_t(i)+1,POLICY_AUDIT_EVENT_NONE);
    DWORD flags=0;if(canonical.find(L"Success")!=Text::npos)flags|=POLICY_AUDIT_EVENT_SUCCESS;if(canonical.find(L"Failure")!=Text::npos)flags|=POLICY_AUDIT_EVENT_FAILURE;options[i]=flags?flags:POLICY_AUDIT_EVENT_NONE;
    POLICY_AUDIT_EVENTS_INFO out{};out.EventAuditingOptions=options.data();out.MaximumAuditEventCount=ULONG(options.size());for(auto o:options)if(o&(POLICY_AUDIT_EVENT_SUCCESS|POLICY_AUDIT_EVENT_FAILURE))out.AuditingMode=TRUE;
    lsaCheck(LsaSetInformationPolicy(lsa.h,PolicyAuditEventsInformation,&out),L"Write audit policy");}
// User rights: the holders of one right as "DOMAIN\name" (SID text when unresolved).
Text sidName(const Target& t,PSID sid){wchar_t acct[256]{},dom[256]{};DWORD a=256,b=256;SID_NAME_USE use{};
    if(LookupAccountSidW(t.machine.empty()?nullptr:t.machine.c_str(),sid,acct,&a,dom,&b,&use))return(*dom?Text(dom)+L"\\":Text{})+acct;
    LPWSTR s=nullptr;Text out=L"(unresolved SID)";if(ConvertSidToStringSidW(sid,&s)){out=s;LocalFree(s);}return out;}
std::vector<std::vector<BYTE>> rightHolders(const Target& t,const SecPolicy& p){
    LsaPolicy lsa(t,POLICY_VIEW_LOCAL_INFORMATION|POLICY_LOOKUP_NAMES,L"Open LSA policy");LSA_UNICODE_STRING right=lsaString(p.key);PVOID list=nullptr;ULONG count=0;
    NTSTATUS s=LsaEnumerateAccountsWithUserRight(lsa.h,&right,&list,&count);std::vector<std::vector<BYTE>> out;
    if(s==StatusObjectNameNotFound||s==StatusNoMoreEntries)return out;lsaCheck(s,L"Enumerate right holders");
    if(list){auto items=static_cast<LSA_ENUMERATION_INFORMATION*>(list);for(ULONG i=0;i<count;++i){DWORD n=GetLengthSid(items[i].Sid);out.emplace_back(static_cast<BYTE*>(items[i].Sid),static_cast<BYTE*>(items[i].Sid)+n);}LsaFreeMemory(list);}
    return out;}
Text readRight(const Target& t,const SecPolicy& p){Text out;for(auto& sid:rightHolders(t,p)){if(!out.empty())out+=L", ";out+=sidName(t,const_cast<BYTE*>(sid.data()));}return out;}
std::vector<BYTE> resolveName(const Target& t,const Text& name){
    std::vector<BYTE> sid;if(name.empty())throw Failure{L"Empty account name",ERROR_INVALID_DATA,false};
    if(name.size()>2&&name[0]==L'S'&&name[1]==L'-'){PSID s=nullptr;if(ConvertStringSidToSidW(name.c_str(),&s)){sid.assign(static_cast<BYTE*>(s),static_cast<BYTE*>(s)+GetLengthSid(s));LocalFree(s);return sid;}}
    sid.resize(SECURITY_MAX_SID_SIZE);DWORD n=DWORD(sid.size());wchar_t dom[256]{};DWORD d=256;SID_NAME_USE use{};
    if(!LookupAccountNameW(t.machine.empty()?nullptr:t.machine.c_str(),name.c_str(),sid.data(),&n,dom,&d,&use))throw Failure{L"Account name not found",GetLastError(),false};sid.resize(GetLengthSid(sid.data()));return sid;}
bool contains(const std::vector<std::vector<BYTE>>& v,const std::vector<BYTE>& sid){for(auto& x:v)if(x.size()==sid.size()&&EqualSid(const_cast<BYTE*>(x.data()),const_cast<BYTE*>(sid.data())))return true;return false;}
void writeRight(const Target& t,const SecPolicy& p,const Text& canonical){
    std::vector<std::vector<BYTE>> wanted;for(size_t i=0;i<=canonical.size();){size_t e=canonical.find(L',',i);Text item=canonical.substr(i,e==Text::npos?Text::npos:e-i);size_t a=item.find_first_not_of(L' '),b=item.find_last_not_of(L' ');
        if(a!=Text::npos)wanted.push_back(resolveName(t,item.substr(a,b-a+1)));if(e==Text::npos)break;i=e+1;}
    auto current=rightHolders(t,p);LsaPolicy lsa(t,POLICY_LOOKUP_NAMES|POLICY_CREATE_ACCOUNT|POLICY_VIEW_LOCAL_INFORMATION,L"Open LSA policy for rights");LSA_UNICODE_STRING right=lsaString(p.key);
    // add first: a failed add leaves every current holder in place
    for(auto& sid:wanted)if(!contains(current,sid))lsaCheck(LsaAddAccountRights(lsa.h,const_cast<BYTE*>(sid.data()),&right,1),L"Add account right");
    for(auto& sid:current)if(!contains(wanted,sid))lsaCheck(LsaRemoveAccountRights(lsa.h,const_cast<BYTE*>(sid.data()),FALSE,&right,1),L"Remove account right");}
}
Text readSecurityPolicy(const Target& t,const SecPolicy& p){
    switch(p.source){case SecSource::Registry:{Text v=readRegistry(t,p);if(p.kind==SecKind::Toggle&&!v.empty())return v==L"0"?L"Disabled":L"Enabled";return v;}
    case SecSource::Modals:return readModals(t,p);case SecSource::SamFlag:return readFlag(t,p);case SecSource::Account:return readAccount(t,p);case SecSource::Audit:return readAudit(t,p);case SecSource::Right:return readRight(t,p);}
    return {};}
void writeSecurityPolicy(const Target& t,const SecPolicy& p,const Text& v){
    switch(p.source){
    case SecSource::Registry:{Text c=v;if(p.kind==SecKind::Toggle&&!c.empty()){if(c!=L"Enabled"&&c!=L"Disabled")throw Failure{L"Expected Enabled or Disabled",ERROR_INVALID_DATA,false};c=c==L"Enabled"?L"1":L"0";}writeRegistry(t,p,c);return;}
    case SecSource::Modals:writeModals(t,p,v);return;case SecSource::SamFlag:writeFlag(t,p,v);return;case SecSource::Account:writeAccount(t,p,v);return;
    case SecSource::Audit:writeAudit(t,p,v);return;case SecSource::Right:writeRight(t,p,v);return;}}
Text securitySetting(const SecPolicy& p,const Text& v){
    switch(p.kind){
    case SecKind::Number:return v.empty()?L"Not Defined":p.unit&&*p.unit?v+L" "+p.unit:v;
    case SecKind::Toggle:return v.empty()?L"Not Defined":v;
    case SecKind::Choice:{Text l=choiceLabel(p,v);return l.empty()?L"Not Defined":l;}
    case SecKind::Text:case SecKind::AccountName:return v.empty()?L"Not Defined":v;
    case SecKind::Multi:{if(v.empty())return L"Not Defined";Text out;for(wchar_t c:v)out+=c==L'\n'?L',':c;return out;}
    case SecKind::Audit:case SecKind::Right:return v;}
    return v;}
Rows securityRows(const Target& t,const std::function<bool()>& cancelled){
    Rows out;auto folder=[&](const wchar_t* parent,const wchar_t* name,const wchar_t* description){Row r;r.name=name;r.type=parent;r.value=L"folder";r.cells={r.name,description};
        r.identity.assign(reinterpret_cast<const BYTE*>(name),reinterpret_cast<const BYTE*>(name+wcslen(name)));out.push_back(r);};
    folder(L"root",L"Account Policies",L"Password and account lockout policies");folder(L"root",L"Local Policies",L"Auditing, user rights and security options policies");
    folder(L"Account Policies",L"Password Policy",L"");folder(L"Account Policies",L"Account Lockout Policy",L"");
    folder(L"Local Policies",L"Audit Policy",L"");folder(L"Local Policies",L"User Rights Assignment",L"");folder(L"Local Policies",L"Security Options",L"");
    auto& table=securityPolicies();
    for(uint32_t i=0;i<table.size();++i){auto& p=table[i];if(cancelled&&(i%16==0)&&cancelled())break;Row r;r.name=p.name;r.type=p.category;
        try{r.value=readSecurityPolicy(t,p);r.cells={r.name,securitySetting(p,r.value)};}catch(const Failure& f){r.cells={r.name,L"Unavailable: "+describe(f)};}
        r.identity.assign(reinterpret_cast<const BYTE*>(&i),reinterpret_cast<const BYTE*>(&i)+sizeof(i));out.push_back(std::move(r));}
    return out;}
}
