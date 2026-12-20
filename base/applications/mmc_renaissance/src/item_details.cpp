#include "console.hpp"
#include <lm.h>
namespace orosi {
Text itemDetails(Module m,const Target& t,const Row& row){
    Text base=row.name+L"\r\n"+row.type+L"\r\n"+row.value;
    if(m==Module::Events)return eventDetails(t,row);
    if(m==Module::Tasks)return taskDefinition(t,row.name);
    if(m==Module::Configuration&&row.type!=L"Service startup")return base;
    if(m==Module::Services||m==Module::Configuration){
        struct Service{SC_HANDLE h;~Service(){if(h)CloseServiceHandle(h);}};
        Service manager{OpenSCManagerW(t.machine.empty()?nullptr:t.machine.c_str(),nullptr,SC_MANAGER_CONNECT)};wincheck(manager.h!=nullptr,L"Connect to SCM");
        Service svc{OpenServiceW(manager.h,row.name.c_str(),SERVICE_QUERY_CONFIG)};wincheck(svc.h!=nullptr,L"Query service configuration");DWORD n=0;
        QueryServiceConfigW(svc.h,nullptr,0,&n);if(!n)wincheck(false,L"Size configuration");std::vector<BYTE> data(n);
        auto cfg=reinterpret_cast<QUERY_SERVICE_CONFIGW*>(data.data());wincheck(QueryServiceConfigW(svc.h,cfg,n,&n)!=FALSE,L"Read service configuration");
        base+=L"\r\n\r\nExecutable: "+Text(cfg->lpBinaryPathName?cfg->lpBinaryPathName:L"")+L"\r\nAccount: "+(cfg->lpServiceStartName?cfg->lpServiceStartName:L"")+L"\r\nDependencies:";
        if(cfg->lpDependencies)for(auto p=cfg->lpDependencies;*p;p+=wcslen(p)+1)base+=L"\r\n  "+Text(p);return base;
    }
    if(m==Module::Users){
        Text host=L"\\\\"+t.machine;auto server=t.machine.empty()?nullptr:host.c_str();bool group=row.type==L"Group";DWORD_PTR resume=0;size_t items=0;
        base+=group?L"\r\n\r\nGroup members:":L"\r\n\r\nLocal group memberships:";
        do{LPBYTE p=nullptr;DWORD n=0,total=0;auto e=group?NetLocalGroupGetMembers(server,row.name.c_str(),3,&p,65536,&n,&total,&resume):
            NetUserGetLocalGroups(server,row.name.c_str(),0,LG_INCLUDE_INDIRECT,&p,MAX_PREFERRED_LENGTH,&n,&total);
            struct Free{LPBYTE p;~Free(){if(p)NetApiBufferFree(p);}} free{p};
            if(e!=ERROR_SUCCESS&&e!=ERROR_MORE_DATA)throw Failure{L"Read group membership",e,false};
            for(DWORD i=0;i<n;++i){if(++items>4096){base+=L"\r\nResult limit reached.";return base;}
                auto name=group?reinterpret_cast<LOCALGROUP_MEMBERS_INFO_3*>(p)[i].lgrmi3_domainandname:reinterpret_cast<LOCALGROUP_USERS_INFO_0*>(p)[i].lgrui0_name;if(name)base+=L"\r\n  "+Text(name);}
            if(e==ERROR_SUCCESS)break;if(!group||!n){base+=L"\r\nResult incomplete.";break;}
        }while(true);
    }return base;
}
}