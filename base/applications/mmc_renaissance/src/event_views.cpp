// Event Viewer: custom views, filters, log properties and log management (Orosi, clean-room from the public winevt API and
// the documented QueryList / ViewerConfig XML shapes).
#include "event_views.hpp"
#include <commdlg.h>
#include <sddl.h>
#include <algorithm>
#include <filesystem>
#include <set>
namespace orosi {
namespace {
struct Handle{EVT_HANDLE p;Handle(EVT_HANDLE h=nullptr):p(h){}~Handle(){if(p)EvtClose(p);}Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;};
Text storeOverride;
EVT_HANDLE openSession(const Target& t){
    if(t.machine.empty())return nullptr;EVT_RPC_LOGIN login{};login.Server=const_cast<LPWSTR>(t.machine.c_str());login.Flags=EvtRpcLoginAuthDefault;
    auto s=EvtOpenSession(EvtRpcLogin,&login,0,0);wincheck(s!=nullptr,L"Connect to event service");return s;}
Text escape(const Text& s,bool quotes=false){Text r;for(auto c:s){switch(c){case L'&':r+=L"&amp;";break;case L'<':r+=L"&lt;";break;case L'>':r+=L"&gt;";break;
    case L'"':r+=quotes?L"&quot;":Text(1,c);break;default:r+=c;}}return r;}
Text unescape(const Text& s){Text r;for(size_t i=0;i<s.size();++i){
    if(s[i]==L'&'){struct{const wchar_t* e;wchar_t c;}t[]={{L"&amp;",L'&'},{L"&lt;",L'<'},{L"&gt;",L'>'},{L"&quot;",L'"'},{L"&apos;",L'\''}};bool done=false;
        for(auto& x:t)if(!s.compare(i,wcslen(x.e),x.e)){r+=x.c;i+=wcslen(x.e)-1;done=true;break;}if(done)continue;}
    r+=s[i];}return r;}
// text between <tag ...> and </tag>, from `from`; npos when absent
bool element(const Text& xml,const wchar_t* tag,Text& inner,size_t from=0,size_t* end=nullptr){
    Text open=L"<"+Text(tag);size_t a=xml.find(open,from);
    while(a!=Text::npos){auto c=xml.size()>a+open.size()?xml[a+open.size()]:L'\0';if(c==L'>'||c==L' '||c==L'/'||c==L'\r'||c==L'\n'||c==L'\t')break;a=xml.find(open,a+1);}
    if(a==Text::npos)return false;size_t gt=xml.find(L'>',a);if(gt==Text::npos)return false;
    if(xml[gt-1]==L'/'){inner.clear();if(end)*end=gt+1;return true;}
    Text close=L"</"+Text(tag)+L">";size_t b=xml.find(close,gt);if(b==Text::npos)return false;inner=xml.substr(gt+1,b-gt-1);if(end)*end=b+close.size();return true;}
Text attribute(const Text& tagText,const wchar_t* name){
    Text key=Text(name)+L"=";size_t a=tagText.find(key);while(a!=Text::npos&&a>0&&!iswspace(tagText[a-1]))a=tagText.find(key,a+1);if(a==Text::npos)return {};
    a+=key.size();if(a>=tagText.size())return {};wchar_t q=tagText[a];if(q!=L'"'&&q!=L'\'')return {};size_t b=tagText.find(q,a+1);return b==Text::npos?Text{}:unescape(tagText.substr(a+1,b-a-1));}
Text trim(Text s){while(!s.empty()&&iswspace(s.back()))s.pop_back();size_t i=0;while(i<s.size()&&iswspace(s[i]))++i;return s.substr(i);}
Text readText(const Text& file){
    HANDLE h=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(h!=INVALID_HANDLE_VALUE,L"Open view file");
    LARGE_INTEGER size{};GetFileSizeEx(h,&size);if(size.QuadPart>4*1024*1024){CloseHandle(h);throw Failure{L"View file size",ERROR_FILE_TOO_LARGE,false};}
    std::string bytes(size_t(size.QuadPart),'\0');DWORD got=0;bool ok=size.QuadPart==0||ReadFile(h,bytes.data(),DWORD(bytes.size()),&got,nullptr);auto e=GetLastError();CloseHandle(h);if(!ok)throw Failure{L"Read view file",e,false};
    bytes.resize(got);
    if(bytes.size()>=2&&BYTE(bytes[0])==0xff&&BYTE(bytes[1])==0xfe)return Text(reinterpret_cast<const wchar_t*>(bytes.data()+2),(bytes.size()-2)/2);
    size_t skip=bytes.size()>=3&&BYTE(bytes[0])==0xef&&BYTE(bytes[1])==0xbb&&BYTE(bytes[2])==0xbf?3:0;if(bytes.size()==skip)return {};
    int n=MultiByteToWideChar(CP_UTF8,0,bytes.data()+skip,int(bytes.size()-skip),nullptr,0);if(n<=0)throw Failure{L"View file encoding",ERROR_NO_UNICODE_TRANSLATION,false};
    Text out(size_t(n),L'\0');MultiByteToWideChar(CP_UTF8,0,bytes.data()+skip,int(bytes.size()-skip),out.data(),n);return out;}
void writeText(const Text& file,const Text& text){
    std::string utf8="\xEF\xBB\xBF";int n=WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    std::string body(size_t(std::max(n,0)),'\0');if(n>0)WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),body.data(),n,nullptr,nullptr);utf8+=body;
    saveBytes(file,utf8.data(),utf8.size());}
Text environment(const wchar_t* name){wchar_t b[32768];DWORD n=GetEnvironmentVariableW(name,b,32768);return n&&n<32768?Text(b,n):Text{};}
Text viewsDirectory(bool allUsers){
    if(!storeOverride.empty())return storeOverride+(allUsers?L"\\all":L"\\user");
    Text root=allUsers?environment(L"ProgramData"):environment(L"APPDATA");if(root.empty())throw Failure{L"Locate view store",ERROR_PATH_NOT_FOUND,false};
    return root+L"\\Microsoft\\Event Viewer\\Views";}
Text levelCondition(unsigned levels){
    Text out;for(int l=1;l<=5;++l)if(levels&(1u<<l)){if(!out.empty())out+=L" or ";out+=l==4?L"Level=4 or Level=0":L"Level="+std::to_wstring(l);}
    return out;}
// "1,3,5-99,-7": a positive list and exclusions
Text idCondition(const Text& list){
    std::vector<Text> include;std::vector<Text> exclude;size_t i=0;
    auto number=[&](size_t& p,unsigned& v)->bool{size_t s=p;v=0;while(p<list.size()&&iswdigit(list[p])){v=v*10+(list[p]-L'0');if(v>65535)throw Failure{L"Event ID out of range",ERROR_INVALID_PARAMETER,false};++p;}return p>s;};
    while(i<list.size()){while(i<list.size()&&(iswspace(list[i])||list[i]==L','))++i;if(i>=list.size())break;
        bool minus=list[i]==L'-';if(minus)++i;unsigned a=0,b=0;if(!number(i,a))throw Failure{L"Event IDs: enter numbers like 1,3,5-99",ERROR_INVALID_PARAMETER,false};
        bool range=false;if(!minus&&i<list.size()&&list[i]==L'-'){++i;if(!number(i,b)||b<a)throw Failure{L"Event IDs: bad range",ERROR_INVALID_PARAMETER,false};range=true;}
        while(i<list.size()&&iswspace(list[i]))++i;if(i<list.size()&&list[i]!=L',')throw Failure{L"Event IDs: enter numbers like 1,3,5-99",ERROR_INVALID_PARAMETER,false};
        Text c=range?L"(EventID>="+std::to_wstring(a)+L" and EventID<="+std::to_wstring(b)+L")":L"EventID="+std::to_wstring(a);
        (minus?exclude:include).push_back(minus?L"EventID!="+std::to_wstring(a):c);}
    Text out;for(auto& c:include)out+=(out.empty()?L"":L" or ")+c;if(!out.empty()&&!exclude.empty())out=L"("+out+L")";
    for(auto& c:exclude)out+=(out.empty()?L"":L" and ")+c;return out;}
std::vector<Text> split(const Text& s,wchar_t sep){std::vector<Text> r;size_t a=0;while(a<=s.size()){size_t b=s.find(sep,a);if(b==Text::npos)b=s.size();auto t=trim(s.substr(a,b-a));if(!t.empty())r.push_back(t);a=b+1;}return r;}
Text userSid(const Text& user,const Text& machine){
    if(user.rfind(L"S-1-",0)==0)return user;
    DWORD sidSize=0,domain=0;SID_NAME_USE use;LookupAccountNameW(machine.empty()?nullptr:machine.c_str(),user.c_str(),nullptr,&sidSize,nullptr,&domain,&use);
    if(!sidSize)throw Failure{L"User not found",ERROR_NONE_MAPPED,false};
    std::vector<BYTE> sid(sidSize);Text d(domain,L'\0');if(!LookupAccountNameW(machine.empty()?nullptr:machine.c_str(),user.c_str(),sid.data(),&sidSize,d.data(),&domain,&use))throw Failure{L"User not found",GetLastError(),false};
    LPWSTR text=nullptr;if(!ConvertSidToStringSidW(sid.data(),&text))throw Failure{L"User SID",GetLastError(),false};Text r=text;LocalFree(text);return r;}
}
void customViewDirectoryOverride(const Text& dir){storeOverride=dir;}
Text eventFilterXPath(const EventFilter& f){
    std::vector<Text> conditions;
    unsigned all=0;for(int l=1;l<=5;++l)all|=1u<<l;
    unsigned lv=f.levels&all;if(lv&&lv!=all)conditions.push_back(L"("+levelCondition(lv)+L")");
    if(!trim(f.ids).empty()){auto c=idCondition(f.ids);if(!c.empty())conditions.push_back(L"("+c+L")");}
    static const long long hour=3600000;const long long span[]={0,hour,12*hour,24*hour,168*hour,720*hour};
    if(f.period>0&&f.period<=5)conditions.push_back(L"TimeCreated[timediff(@SystemTime) <= "+std::to_wstring(span[f.period])+L"]");
    auto sources=split(f.sources,L',');
    if(!sources.empty()){Text c;for(auto& s:sources){if(s.find(L'\'')!=Text::npos||s.find(L'"')!=Text::npos)throw Failure{L"Event source names cannot contain quotes",ERROR_INVALID_PARAMETER,false};
        c+=(c.empty()?L"":L" or ")+Text(L"@Name='")+s+L"'";}conditions.push_back(L"Provider["+c+L"]");}
    if(!trim(f.computer).empty()){Text c;for(auto& s:split(f.computer,L',')){if(s.find(L'\'')!=Text::npos)throw Failure{L"Computer names cannot contain quotes",ERROR_INVALID_PARAMETER,false};c+=(c.empty()?L"":L" or ")+Text(L"Computer='")+s+L"'";}conditions.push_back(L"("+c+L")");}
    if(!trim(f.user).empty()){Text c;for(auto& s:split(f.user,L',')){auto sid=userSid(s,f.machine);if(sid.find(L'\'')!=Text::npos)throw Failure{L"User SID",ERROR_INVALID_PARAMETER,false};c+=(c.empty()?L"":L" or ")+Text(L"@UserID='")+sid+L"'";}conditions.push_back(L"Security["+c+L"]");}
    if(conditions.empty())return L"*";Text out=L"*[System[";for(size_t i=0;i<conditions.size();++i)out+=(i?L" and ":L"")+conditions[i];return out+L"]]";}
Text eventQueryList(const std::vector<Text>& channels,const Text& xpath){
    if(channels.empty())throw Failure{L"Select at least one event log",ERROR_INVALID_PARAMETER,false};
    Text q=L"<QueryList><Query Id=\"0\" Path=\""+escape(channels[0],true)+L"\">";
    for(auto& c:channels)q+=L"<Select Path=\""+escape(c,true)+L"\">"+escape(xpath)+L"</Select>";return q+L"</Query></QueryList>";}
bool eventQueryValid(const Text& queryList,Text* reason){
    Handle q(EvtQuery(nullptr,nullptr,queryList.c_str(),EvtQueryChannelPath));
    if(!q.p){if(reason){auto e=GetLastError();*reason=describe(Failure{L"Query",e,false});}return false;}return true;}
Text eventQueryXPath(const Text& queryList){
    Text inner;if(!element(queryList,L"Select",inner))return L"*";return unescape(trim(inner));}
std::vector<Text> eventQueryChannels(const Text& queryList){
    std::vector<Text> out;size_t at=0;while((at=queryList.find(L"<Select",at))!=Text::npos){size_t gt=queryList.find(L'>',at);if(gt==Text::npos)break;
        auto p=attribute(queryList.substr(at,gt-at),L"Path");if(!p.empty()&&std::find(out.begin(),out.end(),p)==out.end())out.push_back(p);at=gt;}return out;}
static CustomView parseView(const Text& file,const Text& xml){
    CustomView v;v.file=file;Text node,list;
    if(!element(xml,L"QueryNode",node)||!element(node,L"QueryList",list))throw Failure{L"Not an Event Viewer custom view",ERROR_BAD_FORMAT,false};
    Text n,d;element(node,L"Name",n);element(node,L"Description",d);v.name=unescape(trim(n));v.description=unescape(trim(d));
    size_t at=node.find(L"<QueryList");size_t end=node.find(L"</QueryList>");v.queryList=node.substr(at,end-at+12);
    if(v.name.empty())throw Failure{L"The custom view has no name",ERROR_BAD_FORMAT,false};return v;}
static Text viewXml(const CustomView& v){
    return L"<ViewerConfig><QueryConfig><QueryParams><UserQuery /></QueryParams><QueryNode><Name>"+escape(v.name)+L"</Name><Description>"+escape(v.description)+L"</Description>"+v.queryList+L"</QueryNode></QueryConfig></ViewerConfig>";}
std::vector<CustomView> customViews(){
    std::vector<CustomView> out;
    for(bool all:{true,false}){std::error_code ec;auto dir=std::filesystem::path(viewsDirectory(all));
        for(std::filesystem::directory_iterator it(dir,ec),e;!ec&&it!=e;it.increment(ec)){
            auto name=it->path().filename().wstring();if(_wcsnicmp(name.c_str(),L"view_",5)||_wcsicmp(it->path().extension().c_str(),L".xml"))continue;
            try{auto v=parseView(it->path().wstring(),readText(it->path().wstring()));v.allUsers=all;out.push_back(std::move(v));}catch(const Failure&){}}}
    std::sort(out.begin(),out.end(),[](const CustomView& a,const CustomView& b){return _wcsicmp(a.name.c_str(),b.name.c_str())<0;});return out;}
Text saveCustomView(const CustomView& v){
    if(trim(v.name).empty())throw Failure{L"Enter a name for the custom view",ERROR_INVALID_PARAMETER,false};
    Text reason;if(!eventQueryValid(v.queryList,&reason))throw Failure{L"The query is not valid: "+reason,ERROR_INVALID_DATA,false};
    Text file=v.file;
    if(file.empty()){auto dir=viewsDirectory(v.allUsers);std::error_code ec;std::filesystem::create_directories(dir,ec);if(ec)throw Failure{L"Create view store",DWORD(ec.value()),false};
        for(int i=0;i<10000;++i){auto c=dir+L"\\view_"+std::to_wstring(i)+L".xml";if(!std::filesystem::exists(c,ec)){file=c;break;}}
        if(file.empty())throw Failure{L"Too many custom views",ERROR_TOO_MANY_NAMES,false};}
    CustomView w=v;w.name=trim(v.name);writeText(file,viewXml(w));return file;}
void deleteCustomView(const Text& file){if(!DeleteFileW(file.c_str()))throw Failure{L"Delete custom view",GetLastError(),false};}
CustomView readCustomViewFile(const Text& file){return parseView(file,readText(file));}
void exportCustomView(const CustomView& v,const Text& file){writeText(file,viewXml(v));}
CustomView administrativeEvents(const Target& t){
    CustomView v;v.name=L"Administrative Events";v.description=L"Critical, Error and Warning events from all administrative logs.";
    std::vector<Text> channels;
    try{Handle server(openSession(t));for(auto& c:eventChannels(t)){Handle cfg(EvtOpenChannelConfig(server.p,c.c_str(),0));if(!cfg.p)continue;
            EVT_VARIANT type{};DWORD used=0;if(!EvtGetChannelConfigProperty(cfg.p,EvtChannelConfigType,0,sizeof(type),&type,&used))continue;
            if(type.UInt32Val==0u&&channels.size()<64)channels.push_back(c);}}catch(const Failure&){}
    if(channels.empty())channels={L"Application",L"System"};
    EventFilter f;f.levels=(1u<<1)|(1u<<2)|(1u<<3);v.queryList=eventQueryList(channels,eventFilterXPath(f));return v;}
// ---- log properties and management ----
LogSettings readLogSettings(const Target& t,const Text& channel){
    LogSettings s;s.name=channel;Handle session(openSession(t));
    {Handle cfg(EvtOpenChannelConfig(session.p,channel.c_str(),0));wincheck(cfg.p!=nullptr,L"Open log configuration");
        auto get=[&](EVT_CHANNEL_CONFIG_PROPERTY_ID id,EVT_VARIANT& v,std::vector<BYTE>& buf)->bool{DWORD used=0;
            if(EvtGetChannelConfigProperty(cfg.p,id,0,DWORD(buf.size()),reinterpret_cast<EVT_VARIANT*>(buf.data()),&used)){v=*reinterpret_cast<EVT_VARIANT*>(buf.data());return true;}
            if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||used>65536)return false;buf.assign(used,0);
            if(!EvtGetChannelConfigProperty(cfg.p,id,0,used,reinterpret_cast<EVT_VARIANT*>(buf.data()),&used))return false;v=*reinterpret_cast<EVT_VARIANT*>(buf.data());return true;};
        std::vector<BYTE> buf(sizeof(EVT_VARIANT)+512);EVT_VARIANT v{};
        if(get(EvtChannelConfigEnabled,v,buf))s.enabled=v.BooleanVal!=FALSE;
        bool retention=false,backup=false;
        if(get(EvtChannelLoggingConfigRetention,v,buf))retention=v.BooleanVal!=FALSE;
        if(get(EvtChannelLoggingConfigAutoBackup,v,buf))backup=v.BooleanVal!=FALSE;
        s.retention=!retention?0:backup?1:2;
        if(get(EvtChannelLoggingConfigMaxSize,v,buf))s.maxBytes=v.UInt64Val;
        if(get(EvtChannelLoggingConfigLogFilePath,v,buf)&&v.Type==EvtVarTypeString&&v.StringVal)s.path=v.StringVal;
        if(get(EvtChannelConfigClassicEventlog,v,buf))s.classic=v.BooleanVal!=FALSE;}
    Handle log(EvtOpenLog(session.p,channel.c_str(),EvtOpenChannelPath));
    if(log.p){std::vector<BYTE> buf(sizeof(EVT_VARIANT)+64);
        auto info=[&](EVT_LOG_PROPERTY_ID id,EVT_VARIANT& v)->bool{DWORD used=0;buf.assign(buf.size(),0);
            if(!EvtGetLogInfo(log.p,id,DWORD(buf.size()),reinterpret_cast<EVT_VARIANT*>(buf.data()),&used))return false;v=*reinterpret_cast<EVT_VARIANT*>(buf.data());return true;};
        EVT_VARIANT v{};auto ft=[&](ULONGLONG q,FILETIME& f){f.dwLowDateTime=DWORD(q);f.dwHighDateTime=DWORD(q>>32);};
        if(info(EvtLogCreationTime,v))ft(v.FileTimeVal,s.created);if(info(EvtLogLastWriteTime,v))ft(v.FileTimeVal,s.modified);if(info(EvtLogLastAccessTime,v))ft(v.FileTimeVal,s.accessed);
        if(info(EvtLogFileSize,v))s.fileBytes=v.UInt64Val;if(info(EvtLogNumberOfLogRecords,v))s.records=v.UInt64Val;}
    return s;}
void writeLogSettings(const Target& t,const LogSettings& s){
    if(s.maxBytes<1024*1024||s.maxBytes>ULONGLONG(1)<<40)throw Failure{L"Maximum log size must be between 1 MB and 1 TB",ERROR_INVALID_PARAMETER,false};
    Handle session(openSession(t));Handle cfg(EvtOpenChannelConfig(session.p,s.name.c_str(),0));wincheck(cfg.p!=nullptr,L"Open log configuration");
    auto put=[&](EVT_CHANNEL_CONFIG_PROPERTY_ID id,EVT_VARIANT v,const wchar_t* what){wincheck(EvtSetChannelConfigProperty(cfg.p,id,0,&v)!=FALSE,what);};
    EVT_VARIANT v{};v.Type=EvtVarTypeUInt64;v.UInt64Val=(s.maxBytes+65535)/65536*65536;put(EvtChannelLoggingConfigMaxSize,v,L"Set maximum log size");
    v={};v.Type=EvtVarTypeBoolean;v.BooleanVal=s.retention!=0;put(EvtChannelLoggingConfigRetention,v,L"Set log retention");
    v={};v.Type=EvtVarTypeBoolean;v.BooleanVal=s.retention==1;put(EvtChannelLoggingConfigAutoBackup,v,L"Set log archiving");
    if(!s.classic){v={};v.Type=EvtVarTypeBoolean;v.BooleanVal=s.enabled;put(EvtChannelConfigEnabled,v,L"Set log enabled");}
    wincheck(EvtSaveChannelConfig(cfg.p,0)!=FALSE,L"Save log configuration");}
void clearEventLog(const Target& t,const Text& channel,const Text& backup){
    Handle session(openSession(t));wincheck(EvtClearLog(session.p,channel.c_str(),backup.empty()?nullptr:backup.c_str(),0)!=FALSE,L"Clear log");}
void saveEventsAs(const Target& t,const Text& channel,const Text& queryList,const Text& file){
    if(!t.machine.empty())throw Failure{L"Local event export only",ERROR_NOT_SUPPORTED,false};
    GUID id{};checked(CoCreateGuid(&id),L"Event export temporary name");wchar_t guid[40]{};StringFromGUID2(id,guid,40);auto tmp=file+guid+L".evtx";
    bool ok=!queryList.empty()?EvtExportLog(nullptr,nullptr,queryList.c_str(),tmp.c_str(),EvtExportLogChannelPath)!=FALSE
        :EvtExportLog(nullptr,channel.c_str(),t.query.empty()?L"*":t.query.c_str(),tmp.c_str(),t.logFile?EvtExportLogFilePath:EvtExportLogChannelPath)!=FALSE;
    if(!ok||!MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){auto e=GetLastError();DeleteFileW(tmp.c_str());throw Failure{L"Save events",e,false};}}
// ---- dialogs ----
namespace {
enum{Logged=300,Critical,Error,Warning,Information,Verbose,Ids,Sources,User,Computer,Name,Description,Logs,Xml,Manual,AllUsers,Summary};
struct FilterModel{const Target* target;bool create;Text query;CustomView* view;bool manual=false;};
const wchar_t* periods[]={L"Any time",L"Last hour",L"Last 12 hours",L"Last 24 hours",L"Last 7 days",L"Last 30 days"};
Text readEdit(HWND h,int id){int n=GetWindowTextLengthW(GetDlgItem(h,id));Text s(size_t(n)+1,L'\0');s.resize(size_t(GetDlgItemTextW(h,id,s.data(),n+1)));return s;}
void manualMode(HWND h,bool on){
    for(int id:{Logged,Critical,Error,Warning,Information,Verbose,Ids,Sources,User,Computer,Logs})EnableWindow(GetDlgItem(h,id),!on);EnableWindow(GetDlgItem(h,Xml),on);}
struct FilterShift{HWND dlg;int top,list,limit,logged;};
BOOL CALLBACK shiftFilterChild(HWND c,LPARAM p){auto* s=reinterpret_cast<FilterShift*>(p);HWND dlg=s->dlg;if(GetParent(c)!=dlg)return TRUE;
    RECT r;GetWindowRect(c,&r);MapWindowPoints(nullptr,dlg,reinterpret_cast<POINT*>(&r),2);int dy=0;
    if(r.top>=s->limit)dy=s->top+s->list;else if(r.top>=s->logged-2&&(GetWindowLongPtrW(c,GWL_STYLE)&WS_VISIBLE))dy=s->top;
    if(dy)SetWindowPos(c,nullptr,r.left,r.top-dy,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);return TRUE;}
INT_PTR CALLBACK filterProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto model=reinterpret_cast<FilterModel*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){model=reinterpret_cast<FilterModel*>(l);SetWindowLongPtrW(h,DWLP_USER,l);
        SetWindowTextW(h,model->create?L"Create Custom View":L"Filter Current Log");
        for(auto p:periods)SendDlgItemMessageW(h,Logged,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(p));SendDlgItemMessageW(h,Logged,CB_SETCURSEL,0,0);
        for(int id:{Critical,Error,Warning,Information,Verbose})CheckDlgButton(h,id,BST_CHECKED);
        for(int id:{int(Name),int(Description),int(Logs),int(AllUsers),320,321,322})ShowWindow(GetDlgItem(h,id),model->create?SW_SHOW:SW_HIDE);
        if(!model->create){ // Filter Current Log has no name, description, log list or All Users: close the gaps they leave
            RECT u1{0,0,0,36},u2{0,0,0,58};MapDialogRect(h,&u1);MapDialogRect(h,&u2);int top=u1.bottom,list=u2.bottom;
            RECT cap{0,0,0,236};MapDialogRect(h,&cap);RECT logged{0,0,0,43};MapDialogRect(h,&logged);
            FilterShift s{h,top,list,cap.bottom,logged.bottom};
            EnumChildWindows(h,shiftFilterChild,reinterpret_cast<LPARAM>(&s));
            RECT w;GetWindowRect(h,&w);SetWindowPos(h,nullptr,0,0,w.right-w.left,w.bottom-w.top-top-list,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);}
        if(model->create){CheckDlgButton(h,AllUsers,BST_CHECKED);
            try{auto channels=eventChannels(*model->target);for(auto& c:channels){auto i=SendDlgItemMessageW(h,Logs,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(c.c_str()));if(c==model->target->channel)SendDlgItemMessageW(h,Logs,LB_SETSEL,TRUE,i);}}catch(const Failure&){}}
        if(model->view&&!model->view->name.empty()){SetDlgItemTextW(h,Name,model->view->name.c_str());SetDlgItemTextW(h,Description,model->view->description.c_str());CheckDlgButton(h,AllUsers,model->view->allUsers?BST_CHECKED:BST_UNCHECKED);}
        if(!model->query.empty()&&model->query!=L"*"){SetDlgItemTextW(h,Xml,model->query.c_str());CheckDlgButton(h,Manual,BST_CHECKED);model->manual=true;manualMode(h,true);}
        return TRUE;}
    if(m==WM_COMMAND){
        if(LOWORD(w)==317){ // Clear: back to the unfiltered state (name, description and the log list of Create Custom View stay)
            SendDlgItemMessageW(h,Logged,CB_SETCURSEL,0,0);for(int id:{Critical,Error,Warning,Information,Verbose})CheckDlgButton(h,id,BST_CHECKED);
            for(int id:{Ids,Sources,User,Computer,Xml})SetDlgItemTextW(h,id,L"");CheckDlgButton(h,Manual,BST_UNCHECKED);model->manual=false;manualMode(h,false);return TRUE;}
        if(LOWORD(w)==Manual){model->manual=IsDlgButtonChecked(h,Manual)==BST_CHECKED;
            if(model->manual&&readEdit(h,Xml).empty()){try{EventFilter f;f.levels=0;
                    unsigned lv=0;for(int i=0;i<5;++i)if(IsDlgButtonChecked(h,Critical+i)==BST_CHECKED)lv|=1u<<(i+1);f.levels=lv;f.period=int(SendDlgItemMessageW(h,Logged,CB_GETCURSEL,0,0));f.ids=readEdit(h,Ids);f.sources=readEdit(h,Sources);f.user=readEdit(h,User);f.computer=readEdit(h,Computer);f.machine=model->target->machine;
                    auto x=eventFilterXPath(f);std::vector<Text> ch{model->target->channel};
                    SetDlgItemTextW(h,Xml,(model->create?eventQueryList(ch,x):x).c_str());}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Event Viewer",MB_ICONWARNING);}}
            manualMode(h,model->manual);return TRUE;}
        if(LOWORD(w)==IDOK){
            try{Text query;std::vector<Text> channels;
                if(model->create){int n=int(SendDlgItemMessageW(h,Logs,LB_GETCOUNT,0,0));for(int i=0;i<n;++i)if(SendDlgItemMessageW(h,Logs,LB_GETSEL,i,0)>0){
                        Text c(size_t(SendDlgItemMessageW(h,Logs,LB_GETTEXTLEN,i,0))+1,L'\0');SendDlgItemMessageW(h,Logs,LB_GETTEXT,i,reinterpret_cast<LPARAM>(c.data()));c.resize(wcslen(c.c_str()));channels.push_back(c);}
                    if(model->view){model->view->name=trim(readEdit(h,Name));model->view->description=readEdit(h,Description);model->view->allUsers=IsDlgButtonChecked(h,AllUsers)==BST_CHECKED;}}
                else channels.push_back(model->target->channel);
                if(IsDlgButtonChecked(h,Manual)==BST_CHECKED)query=trim(readEdit(h,Xml));
                else{EventFilter f;unsigned lv=0;for(int i=0;i<5;++i)if(IsDlgButtonChecked(h,Critical+i)==BST_CHECKED)lv|=1u<<(i+1);f.levels=lv;f.period=int(SendDlgItemMessageW(h,Logged,CB_GETCURSEL,0,0));
                    f.ids=readEdit(h,Ids);f.sources=readEdit(h,Sources);f.user=readEdit(h,User);f.computer=readEdit(h,Computer);f.machine=model->target->machine;
                    auto x=eventFilterXPath(f);query=model->create?eventQueryList(channels,x):x;}
                if(model->create){if(model->view&&model->view->name.empty()){MessageBoxW(h,L"Enter a name for the custom view.",L"Create Custom View",MB_ICONWARNING);return TRUE;}
                    Text reason;if(!eventQueryValid(query,&reason)){MessageBoxW(h,(L"The query is not valid.\r\n"+reason).c_str(),L"Create Custom View",MB_ICONWARNING);return TRUE;}}
                else if(!query.empty()&&query!=L"*"){
                    Handle server(openSession(*model->target));Handle q(EvtQuery(server.p,model->target->channel.c_str(),query.c_str(),model->target->logFile?EvtQueryFilePath:EvtQueryChannelPath));
                    if(!q.p){MessageBoxW(h,describe(Failure{L"The filter is not valid",GetLastError(),false}).c_str(),L"Filter Current Log",MB_ICONWARNING);return TRUE;}}
                model->query=query;EndDialog(h,IDOK);}
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Event Viewer",MB_ICONWARNING);}
            return TRUE;}
        if(LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    return FALSE;}
struct PropsModel{const Target* target;LogSettings s,saved;bool applied=false;};
Text bytesText(ULONGLONG b){wchar_t t[64]{};if(b>=1024*1024)_snwprintf(t,64,L"%.2f MB (%I64u bytes)",double(b)/1048576.0,b);else _snwprintf(t,64,L"%.1f KB (%I64u bytes)",double(b)/1024.0,b);return t;}
INT_PTR CALLBACK propsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto model=reinterpret_cast<PropsModel*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){model=reinterpret_cast<PropsModel*>(l);SetWindowLongPtrW(h,DWLP_USER,l);auto& s=model->s;
        SetWindowTextW(h,(L"Log Properties - "+s.name).c_str());SetDlgItemTextW(h,401,s.name.c_str());SetDlgItemTextW(h,402,s.path.c_str());
        SetDlgItemTextW(h,403,(bytesText(s.fileBytes)+L"\r\n"+std::to_wstring(s.records)+L" events").c_str());
        auto date=[&](const FILETIME& f){return (f.dwLowDateTime||f.dwHighDateTime)?localTime(f):Text{};};
        SetDlgItemTextW(h,404,(L"Created: "+date(s.created)+L"\r\nModified: "+date(s.modified)+L"\r\nAccessed: "+date(s.accessed)).c_str());
        SetDlgItemInt(h,405,UINT(s.maxBytes/1024),FALSE);CheckDlgButton(h,406,s.enabled?BST_CHECKED:BST_UNCHECKED);
        CheckRadioButton(h,407,409,407+s.retention);if(s.classic)EnableWindow(GetDlgItem(h,406),FALSE);EnableWindow(GetDlgItem(h,411),FALSE);return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==405||LOWORD(w)==406||(LOWORD(w)>=407&&LOWORD(w)<=409))&&(HIWORD(w)==EN_CHANGE||HIWORD(w)==BN_CLICKED))EnableWindow(GetDlgItem(h,411),TRUE);
    if(m==WM_COMMAND){
        if(LOWORD(w)==IDOK||LOWORD(w)==411){BOOL ok=FALSE;UINT kb=GetDlgItemInt(h,405,&ok,FALSE);if(!ok||kb<1024||kb>1073741824u){MessageBoxW(h,L"Maximum log size must be between 1024 KB and 1073741824 KB.",L"Log Properties",MB_ICONWARNING);return TRUE;}
            model->s.maxBytes=ULONGLONG(kb)*1024;model->s.enabled=IsDlgButtonChecked(h,406)==BST_CHECKED;
            for(int i=0;i<3;++i)if(IsDlgButtonChecked(h,407+i)==BST_CHECKED)model->s.retention=i;
            if(LOWORD(w)==411){try{writeLogSettings(*model->target,model->s);model->saved=model->s;model->applied=true;EnableWindow(GetDlgItem(h,411),FALSE);}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Log Properties",MB_ICONERROR);}return TRUE;}
            EndDialog(h,IDOK);return TRUE;}
        if(LOWORD(w)==410){model->s.retention=0;auto answer=MessageBoxW(h,L"Save the events in this log before clearing it?",(L"Clear Log - "+model->s.name).c_str(),MB_YESNOCANCEL|MB_ICONQUESTION);if(answer!=IDCANCEL){
                try{Text backup;if(answer==IDYES){wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=L"Event log (*.evtx)\0*.evtx\0";of.lpstrDefExt=L"evtx";of.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_OVERWRITEPROMPT;
                    if(!GetSaveFileNameW(&of))return TRUE;backup=path;}
                    clearEventLog(*model->target,model->s.name,backup);SetDlgItemTextW(h,403,L"0 events");}catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Log Properties",MB_ICONERROR);}}
            for(int i=0;i<3;++i)if(IsDlgButtonChecked(h,407+i)==BST_CHECKED)model->s.retention=i;return TRUE;}
        if(LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    return FALSE;}
}
// Overview and Summary: what the Event Viewer root shows. Counts come from the logs themselves (EvtQuery with a timediff filter), nothing is cached.
struct Tally{unsigned n[6][3]{};bool ok=true;};
static void tallyChannel(const Target& t,const Text& channel,bool audit,Tally& tally,const std::function<bool()>& stop){
    try{Handle server(openSession(t));Text xpath=L"*[System[TimeCreated[timediff(@SystemTime) <= 604800000]]]";
        Handle q(EvtQuery(server.p,channel.c_str(),xpath.c_str(),EvtQueryChannelPath));if(!q.p){if(GetLastError()!=ERROR_EVT_CHANNEL_NOT_FOUND)tally.ok=false;return;}
        const wchar_t* paths[]={L"Event/System/Level",L"Event/System/Keywords",L"Event/System/TimeCreated/@SystemTime"};
        Handle context(EvtCreateRenderContext(3,paths,EvtRenderContextValues));if(!context.p){tally.ok=false;return;}
        FILETIME now{};GetSystemTimeAsFileTime(&now);ULARGE_INTEGER n0{};n0.LowPart=now.dwLowDateTime;n0.HighPart=now.dwHighDateTime;
        unsigned total=0;EVT_HANDLE batch[64];DWORD got=0;
        while(total<100000&&!(stop&&stop())&&EvtNext(q.p,64,batch,2000,0,&got)){
            for(DWORD i=0;i<got;++i){Handle e(batch[i]);++total;
                BYTE buffer[3*sizeof(EVT_VARIANT)];DWORD bytes=0,count=0;if(!EvtRender(context.p,e.p,EvtRenderEventValues,sizeof(buffer),buffer,&bytes,&count)||count<3)continue;
                auto v=reinterpret_cast<EVT_VARIANT*>(buffer);
                unsigned long long age=0;if(v[2].Type==EvtVarTypeFileTime){ULARGE_INTEGER c{};c.QuadPart=v[2].FileTimeVal;if(n0.QuadPart>c.QuadPart)age=(n0.QuadPart-c.QuadPart)/10000;}
                int kind=-1;
                if(audit){unsigned long long kw=v[1].Type==EvtVarTypeUInt64?v[1].UInt64Val:0;if(kw&0x20000000000000ull)kind=4;else if(kw&0x10000000000000ull)kind=5;}
                else if(v[0].Type==EvtVarTypeByte&&v[0].ByteVal>=1&&v[0].ByteVal<=4)kind=v[0].ByteVal-1;
                if(kind<0)continue;
                if(age<=3600000ull)++tally.n[kind][0];if(age<=86400000ull)++tally.n[kind][1];if(age<=604800000ull)++tally.n[kind][2];}}}
    catch(const Failure&){tally.ok=false;}}
Text eventOverview(const Target& t,const std::function<bool()>& stop){
    Text out=L"Overview\r\n\r\nSelect a log or a custom view in the console tree to see its events. The Administrative Events custom view lists the Critical, Error and Warning events of the administrative logs. The tables below count the events of the Application and System logs and the audit events of the Security log.\r\n\r\n";
    out+=L"Summary of Administrative Events\r\n\r\nEvent Type\tLast hour\tLast 24 hours\tLast 7 days\r\n";
    Tally apps,system,security;auto cancelled=[&]{if(stop&&stop())throw Failure{L"Query cancelled",ERROR_CANCELLED,false};};
    tallyChannel(t,L"Application",false,apps,stop);cancelled();tallyChannel(t,L"System",false,system,stop);cancelled();tallyChannel(t,L"Security",true,security,stop);cancelled();
    const wchar_t* names[6]={L"Critical",L"Error",L"Warning",L"Information",L"Audit Success",L"Audit Failure"};
    for(int k=0;k<6;++k){out+=Text(names[k])+L"\t";
        for(int p=0;p<3;++p){
            if(k<4){if(apps.ok&&system.ok)out+=std::to_wstring(apps.n[k][p]+system.n[k][p]);else out+=L"n/a";}
            else{if(security.ok)out+=std::to_wstring(security.n[k][p]);else out+=L"n/a";}
            out+=p<2?L"\t":L"\r\n";}}
    out+=L"\r\nLog Summary\r\n\r\nLog Name\tSize (Cur/Max)\tModified\tEnabled\tRetention Policy\r\n";
    for(auto name:{L"Application",L"Security",L"Setup",L"System",L"ForwardedEvents"}){
        Text shown=wcscmp(name,L"ForwardedEvents")?Text(name):Text(L"Forwarded Events");out+=shown+L"\t";
        try{auto s=readLogSettings(t,name);auto kb=[](ULONGLONG b){return std::to_wstring((b+1023)/1024)+L" KB";};
            out+=kb(s.fileBytes)+L" / "+kb(s.maxBytes)+L"\t"+((s.modified.dwLowDateTime||s.modified.dwHighDateTime)?localTime(s.modified):Text(L"-"))+L"\t"+(s.enabled?L"Enabled":L"Disabled")+L"\t"
                +(s.retention==0?L"Overwrite events as needed":s.retention==1?L"Archive the log when full":L"Do not overwrite events");}
        catch(const Failure&){out+=L"n/a\t-\t-\t-";}
        out+=L"\r\n";}
    return out;}
bool eventFilterDialog(HWND owner,const Target& t,bool createView,Text& query,CustomView* view){
    FilterModel model{&t,createView,query,view};
    if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(11),owner,filterProc,reinterpret_cast<LPARAM>(&model))!=IDOK)return false;query=model.query;return true;}
bool showLogProperties(HWND owner,const Target& t,const Text& channel){
    PropsModel model{&t,readLogSettings(t,channel)};model.saved=model.s;
    if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(12),owner,propsProc,reinterpret_cast<LPARAM>(&model))!=IDOK)return model.applied;
    if(model.s.maxBytes==model.saved.maxBytes&&model.s.enabled==model.saved.enabled&&model.s.retention==model.saved.retention)return model.applied;
    writeLogSettings(t,model.s);return true;}
}
