#include <windows.h>
#include <commctrl.h>
#include <oleacc.h>
#include <psapi.h>
#include <set>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
int checks=0;
void check(bool b,const char* message){++checks;if(!b)throw std::runtime_error(message);}
std::wstring name(HANDLE h){wchar_t b[256]{};DWORD bytes;check(GetUserObjectInformationW(h,UOI_NAME,b,sizeof(b),&bytes),"station name");return b;}
BOOL CALLBACK language(HMODULE,LPCWSTR,LPCWSTR,WORD lang,LONG_PTR ctx){
    reinterpret_cast<std::set<LANGID>*>(ctx)->insert(lang);return TRUE;
}
struct Run {
    PROCESS_INFORMATION p{};
    ~Run(){if(p.hProcess){if(WaitForSingleObject(p.hProcess,0)==WAIT_TIMEOUT){TerminateProcess(p.hProcess,1);WaitForSingleObject(p.hProcess,3000);}CloseHandle(p.hProcess);CloseHandle(p.hThread);}}
};
struct Find {DWORD pid;HWND hwnd;};
BOOL CALLBACK enumerate(HWND h,LPARAM param){auto& f=*reinterpret_cast<Find*>(param);DWORD pid;GetWindowThreadProcessId(h,&pid);
    if(pid==f.pid&&GetDlgItem(h,2002))f.hwnd=h;return TRUE;}
LRESULT send(HWND h,UINT msg,WPARAM w=0,LPARAM l=0){
    DWORD_PTR r=0;if(!SendMessageTimeoutW(h,msg,w,l,SMTO_ABORTIFHUNG,6000,&r))throw std::runtime_error("GUI message timed out");
    return static_cast<LRESULT>(r);
}
struct App {
    HWND h;
    bool shown(int id){return (GetWindowLongW(item(id),GWL_STYLE)&WS_VISIBLE)!=0;}
    HWND item(int id){auto c=GetDlgItem(h,id);check(c!=nullptr,"missing control");return c;}
    void edit(int id,const wchar_t* s){send(item(id),WM_SETTEXT,0,reinterpret_cast<LPARAM>(s));}
    std::wstring text(int id){wchar_t b[4096]{};send(item(id),WM_GETTEXT,4096,reinterpret_cast<LPARAM>(b));return b;}
    void click(int id){send(item(id),BM_CLICK);}
    void choose(int id,int i){check(send(item(id),CB_SETCURSEL,i)==i,"invalid selection");send(h,WM_COMMAND,MAKEWPARAM(id,CBN_SELCHANGE),reinterpret_cast<LPARAM>(item(id)));}
    void label(int id,const wchar_t* s){auto i=send(item(id),CB_FINDSTRINGEXACT,-1,reinterpret_cast<LPARAM>(s));check(i>=0,"missing option");choose(id,int(i));}
    void expr(const wchar_t* s){edit(2002,s);send(item(2002),WM_CHAR,13);}
};
}
int wmain(int argc,wchar_t** argv){
try{
    check(argc==2,"executable argument");
    auto dpiContext=reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(GetProcAddress(GetModuleHandleW(L"user32"),"SetProcessDpiAwarenessContext"));
    if(dpiContext)dpiContext(reinterpret_cast<HANDLE>(INT_PTR(-4)));
    auto pe=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_AS_DATAFILE|LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    check(pe,"PE resources");std::set<LANGID> languages;
    check(EnumResourceLanguagesW(pe,RT_DIALOG,MAKEINTRESOURCEW(102),language,reinterpret_cast<LONG_PTR>(&languages))&&languages.size()==30,"30 original dialog languages");
    check(FindResourceW(pe,MAKEINTRESOURCEW(1),RT_MANIFEST)!=nullptr,"embedded DPI manifest");
    check(FindResourceW(pe,MAKEINTRESOURCEW(1),RT_VERSION)!=nullptr,"version resource");
    FreeLibrary(pe);
    auto orig=name(GetProcessWindowStation());
    auto station=CreateWindowStationW(nullptr,0,WINSTA_ALL_ACCESS,nullptr);
    check(station!=nullptr,"test station unavailable");
    auto sname=name(station);
    check(sname!=orig&&_wcsicmp(sname.c_str(),L"WinSta0"),"clipboard isolation unavailable");
    check(SetProcessWindowStation(station),"station selection");
    auto dname=L"OrosiCalc"+std::to_wstring(GetCurrentProcessId());
    auto desk=CreateDesktopW(dname.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    check(desk&&SetThreadDesktop(desk),"desktop creation");
    STARTUPINFOW si{};si.cb=sizeof(si);auto path=sname+L"\\"+dname;si.lpDesktop=path.data();
    Run child;std::wstring args=L"\""+std::wstring(argv[1])+L"\"";
    check(CreateProcessW(argv[1],args.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&child.p),"launch failed");
    Find f{child.p.dwProcessId,nullptr};
    for(int i=0;i<200&&!f.hwnd;i++){EnumDesktopWindows(desk,enumerate,reinterpret_cast<LPARAM>(&f));Sleep(35);}
    check(f.hwnd,"calculator window missing");App app{f.hwnd};
    check(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"accessibility apartment");
    IAccessible* accessible=nullptr;
    check(SUCCEEDED(AccessibleObjectFromWindow(app.item(2003),DWORD(OBJID_CLIENT),IID_IAccessible,reinterpret_cast<void**>(&accessible))),"MSAA result");
    VARIANT self{};self.vt=VT_I4;self.lVal=CHILDID_SELF;BSTR accessibleName=nullptr;
    check(SUCCEEDED(accessible->get_accName(self,&accessibleName))&&accessibleName&&*accessibleName,"accessible result name");
    SysFreeString(accessibleName);accessible->Release();CoUninitialize();
    for(unsigned dpi:{96,144,192,96}){
        RECT rect{0,0,int(800*dpi/96),int(680*dpi/96)};
        send(f.hwnd,WM_DPICHANGED,MAKELONG(dpi,dpi),reinterpret_cast<LPARAM>(&rect));
        check(SetWindowPos(f.hwnd,nullptr,0,0,rect.right,rect.bottom,SWP_NOACTIVATE|SWP_NOZORDER),"resize test window");
        RECT first{},next{};GetWindowRect(app.item(3000),&first);GetWindowRect(app.item(3001),&next);
        check(abs((next.left-first.right)-int(3*dpi/96))<=1,"DPI keypad gap");
        check(app.shown(2008)&&!app.shown(2014),"wide layout");
        rect.right=int(432*dpi/96);rect.bottom=int(570*dpi/96);
        send(f.hwnd,WM_DPICHANGED,MAKELONG(dpi,dpi),reinterpret_cast<LPARAM>(&rect));
        check(SetWindowPos(f.hwnd,nullptr,0,0,rect.right,rect.bottom,SWP_NOACTIVATE|SWP_NOZORDER),"resize test window");
        check(!app.shown(2008)&&app.shown(3023),"compact keypad");
        HWND drawer=FindWindowExW(f.hwnd,nullptr,L"Button",L"History");
        if(!drawer)drawer=FindWindowExW(f.hwnd,nullptr,L"Button",L"Historial");
        check(drawer!=nullptr,"history drawer button");send(drawer,BM_CLICK);
        check(app.shown(2008)&&!app.shown(3023),"compact history");
        send(drawer,BM_CLICK);
    }
    app.edit(2002,L"9");send(app.item(2002),EM_SETSEL,1,1);app.click(3006);check(app.text(2003)==L"3","keypad square root");
    app.expr(L"2+3*4");check(app.text(2003)==L"20","standard chain GUI");app.click(3023);check(app.text(2003)==L"80","repeat equals");
    app.click(2023);app.choose(2007,1);check(send(app.item(2008),LB_GETCOUNT)==1,"memory store");
    app.edit(2002,L"5");app.click(2025);app.click(2024);check(app.text(2002)==L"85","memory add / recall");
    app.choose(2001,1);app.edit(2002,L"30");send(app.item(2002),EM_SETSEL,2,2);app.click(3000);
    check(app.text(2003)==L"0.5","scientific keypad sine");
    app.expr(L"2+3*4");check(app.text(2003)==L"14","scientific precedence");
    send(f.hwnd,WM_COMMAND,2012);check(OpenClipboard(nullptr),"test clipboard open");
    auto handle=GetClipboardData(CF_UNICODETEXT);check(handle,"Unicode clipboard");auto ptr=static_cast<const wchar_t*>(GlobalLock(handle));
    bool copied=ptr&&std::wstring(ptr)==L"14";if(ptr)GlobalUnlock(handle);CloseClipboard();check(copied,"clipboard contents");
    app.edit(2002,L"");send(f.hwnd,WM_COMMAND,2013);check(app.text(2002)==L"14","clipboard paste");
    app.expr(L"sqrt(-2)");check(!app.text(2003).empty()&&app.text(2003)!=L"14","invalid input feedback");
    app.choose(2001,2);app.choose(2004,0);app.choose(2005,3);app.expr(L"FF+1");check(app.text(2002)==L"0","8-bit wrap");
    app.click(2034);check(app.text(2002)==L"1","bit toggling");
    app.choose(2001,3);app.expr(L"sin(x) | y=x^2");check(app.text(2003).find(L"zeros")!=std::wstring::npos,"graph analysis");
    app.click(2030);app.click(2029);check(app.text(2003).find(L"x=2.5")!=std::wstring::npos,"graph pan/zoom");
    app.expr(L"x^2+y^2<=4");check(app.text(2003).find(L"implicit relation")!=std::wstring::npos,"implicit graph");
    send(f.hwnd,WM_COMMAND,2012);check(IsClipboardFormatAvailable(CF_BITMAP),"graph bitmap clipboard");
    app.choose(2001,4);app.click(2014);check(app.text(2003).find(L"0 days")!=std::wstring::npos,"date difference GUI");
    app.choose(2004,1);app.edit(2020,L"1");app.click(2014);check(app.text(2003).size()==10,"date offset GUI");
    app.choose(2001,5);app.choose(2004,int(send(app.item(2004),CB_GETCOUNT))-2);app.label(2005,L"Kibibyte (KiB)");app.label(2006,L"Byte");
    app.expr(L"2");check(app.text(2003).find(L"2048")==0,"data conversion");
    app.choose(2004,int(send(app.item(2004),CB_GETCOUNT))-1);app.label(2005,L"EUR");app.label(2006,L"USD");app.expr(L"1");
    check(app.text(2003).find(L"ECB ")!=std::wstring::npos,"dated currency result");
    RECT wideRect{0,0,850,660};SetWindowPos(f.hwnd,nullptr,0,0,wideRect.right,wideRect.bottom,SWP_NOACTIVATE|SWP_NOZORDER);
    app.choose(2021,1);app.choose(2021,2);app.choose(2007,0);check(send(app.item(2008),LB_GETCOUNT)>=8,"history");
    send(app.item(2008),LB_SETCURSEL,0);app.click(2009);
    check(send(app.item(2001),CB_GETCURSEL)==5,"history context");send(app.item(2002),WM_CHAR,13);
    app.click(2011);check(send(app.item(2008),LB_GETCOUNT)==0,"clear history");
    PROCESS_MEMORY_COUNTERS memory{};memory.cb=sizeof(memory);
    check(GetProcessMemoryInfo(child.p.hProcess,&memory,sizeof(memory)),"working set inspection");
    std::cout<<"Peak working set "<<memory.PeakWorkingSetSize/1024<<" KiB\n";
    SendMessageW(f.hwnd,WM_CLOSE,0,0);check(WaitForSingleObject(child.p.hProcess,6000)==WAIT_OBJECT_0,"clean exit");
    DWORD exitCode=1;GetExitCodeProcess(child.p.hProcess,&exitCode);check(exitCode==0,"application exit code");
    std::cout<<checks<<" GUI assertions passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<" (Win32 "<<GetLastError()<<")\n";return 1;}
}
