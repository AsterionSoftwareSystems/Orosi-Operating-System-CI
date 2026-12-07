#include <windows.h>
#include <commctrl.h>
#include <string>
#include <iostream>
#include <filesystem>
#include <fstream>
struct App{DWORD pid;HWND hwnd;};
BOOL CALLBACK find(HWND w,LPARAM l){auto& a=*reinterpret_cast<App*>(l);DWORD pid;GetWindowThreadProcessId(w,&pid);wchar_t cls[80]{};GetClassNameW(w,cls,80);
    if(pid==a.pid&&std::wstring(cls)==L"Orosi.ManagementConsole"){a.hwnd=w;return FALSE;}return TRUE;}
int wmain(int argc,wchar_t** argv){
    bool workspace=argc==3&&std::wstring(argv[2])==L"workspace";if(argc!=2&&!workspace)return 2;
    struct Temp{std::filesystem::path path;~Temp(){std::error_code ec;if(!path.empty())std::filesystem::remove(path,ec);}} temp;
    std::wstring cmd=L"\""+std::wstring(argv[1])+L"\" /module services";
    if(workspace){temp.path=std::filesystem::temp_directory_path()/(L"Orosi-workspace-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L".msc");
        std::ofstream out(temp.path);out<<R"(<MMC_ConsoleFile><OrosiWorkspace Version="1" Module="services" Computer="" MachineCertificates="0" Channel="System" Filter="__restored_filter__" Appearance="2" Live="0"/></MMC_ConsoleFile>)";out.close();if(!out)return 6;cmd=L"\""+std::wstring(argv[1])+L"\" \""+temp.path.wstring()+L"\"";}
    STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};if(!CreateProcessW(argv[1],cmd.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi))return 3;
    App a{pi.dwProcessId,nullptr};int rc=1;DWORD_PTR n=0;HWND list=nullptr,filter=nullptr;
    for(int i=0;i<300;++i){if(WaitForSingleObject(pi.hProcess,0)==WAIT_OBJECT_0)break;
        EnumWindows(find,reinterpret_cast<LPARAM>(&a));if(a.hwnd){list=GetDlgItem(a.hwnd,101);filter=GetDlgItem(a.hwnd,102);
            if(list&&filter&&IsWindowVisible(a.hwnd)&&SendMessageTimeoutW(list,LVM_GETITEMCOUNT,0,0,SMTO_ABORTIFHUNG,1500,&n)&&(n>0||workspace))break;}Sleep(100);}
    if(a.hwnd&&list&&filter&&(n>0||workspace)){
        auto send=[](HWND w,UINT m,WPARAM p,LPARAM l){DWORD_PTR v=0;return SendMessageTimeoutW(w,m,p,l,SMTO_ABORTIFHUNG,2000,&v)?LRESULT(v):-1;};
        bool ok=send(GetDlgItem(a.hwnd,100),TVM_GETCOUNT,0,0)==14;
        if(workspace){wchar_t loaded[80]{};send(filter,WM_GETTEXT,80,reinterpret_cast<LPARAM>(loaded));ok&=std::wstring(loaded)==L"__restored_filter__"&&(GetMenuState(GetMenu(a.hwnd),212,MF_BYCOMMAND)&MF_CHECKED)!=0;
            for(int tries=0;tries<100;++tries){send(filter,WM_SETTEXT,0,reinterpret_cast<LPARAM>(L""));if(send(list,LVM_GETITEMCOUNT,0,0)>0)break;Sleep(100);}}
        send(filter,WM_SETTEXT,0,reinterpret_cast<LPARAM>(L"__no_matching_service_12E7__"));ok&=send(list,LVM_GETITEMCOUNT,0,0)==0;
        send(filter,WM_SETTEXT,0,reinterpret_cast<LPARAM>(L""));ok&=send(list,LVM_GETITEMCOUNT,0,0)>0;
        for(int theme:{211,212,210})send(a.hwnd,WM_COMMAND,theme,0);
        SetWindowPos(a.hwnd,nullptr,0,0,680,450,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        rc=ok?0:4;std::cout<<"Service rows "<<n<<", navigation / filtering / themes "<<(ok?"passed":"failed")<<"\n";
    }
    if(a.hwnd)PostMessageW(a.hwnd,WM_CLOSE,0,0);if(WaitForSingleObject(pi.hProcess,5000)!=WAIT_OBJECT_0){TerminateProcess(pi.hProcess,1);rc=5;}
    CloseHandle(pi.hThread);CloseHandle(pi.hProcess);return rc;
}