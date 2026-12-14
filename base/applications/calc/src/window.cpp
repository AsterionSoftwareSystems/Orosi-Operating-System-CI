// SPDX-License-Identifier: LGPL-2.0-or-later
#include "engine.hpp"
#include "graph.hpp"
#include "rates.hpp"
#include <windowsx.h>
#include <objbase.h>
#include <initguid.h>
#include <oleacc.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <vssym32.h>
#if __has_include(<reactos/dwmsettings.h>)
#include <reactos/dwmsettings.h>
#define ORO_DWM_SHARED 1
#endif
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <future>
#include <optional>
#include <sstream>
#include <string_view>

namespace {
using namespace orosi;
#ifndef ORO_DWM_SHARED
// Window properties read by the Orosi compositor for a content backdrop (standalone build); inert elsewhere.
constexpr const wchar_t* kBackdropProps[]={L"ReactOS.Dwm.SystemBackdropType",L"ReactOS.Dwm.BackdropOpacity",L"ReactOS.Dwm.BackdropColor",
    L"ReactOS.Dwm.BackdropColorization",L"ReactOS.Dwm.BackdropRegion",L"ReactOS.Dwm.ContentBackdrop"};
#endif
// Glass opacity per mode. The compositor treats every pixel near the material as glass, so faces cannot be made solid in dark; opacity hides the windows behind.
constexpr int kGlassOpacityLight=246,kGlassOpacityDark=242;
constexpr const wchar_t* kSettingsKey=L"Software\\Orosi\\Calculator";
enum Mode { Standard,Scientific,Programmer,Graphing,Date,Convert };
enum Id { Transparency=110,ModeBox=2001,Expr,Result,Option,From,To,Panel,List,Recall,Remove,ClearList,Copy,Paste,Run,
    GraphView,FirstDate,SecondDate,Years,Months,Days,Theme,Refresh,MS,MR,MPlus,MMinus,MC,
    Prev,Next,ZoomIn,ZoomOut,Reset,BitIndex,Toggle,DateYearLabel,DateMonthLabel,DateDayLabel,
    ModeLabel,ExprLabel,OptionLabel,FromLabel,ToLabel,ResultLabel,FirstDateLabel,SecondDateLabel,PanelLabel,
    Functions,ParameterLabel,Parameter,Pin,Drawer,Actions,ModeMenu,KeyFirst=3000 };
std::wstring wide(const std::string& s){return {s.begin(),s.end()};}
std::string narrow(std::wstring s){
    std::string out;out.reserve(s.size());
    for(auto c:s){
        if(c==L'−')c=L'-';else if(c==L'×')c=L'*';else if(c==L'÷')c=L'/';
        if(c==L'π'){out+="pi";continue;}
        if(c>127)throw Error("Unsupported expression character");
        out+=static_cast<char>(c);
    }return out;
}
std::wstring resource(int id){
    wchar_t b[512]{};int n=LoadStringW(GetModuleHandleW(nullptr),id,b,512);return {b,static_cast<size_t>(n)};
}
std::wstring menuLabel(int id,const wchar_t* fallback){
    HMENU menu=LoadMenuW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDR_MENU_SCIENTIFIC_1));
    wchar_t b[160]{};if(menu){GetMenuStringW(menu,id,b,160,MF_BYCOMMAND);DestroyMenu(menu);}
    std::wstring s=*b?b:fallback;
    s.erase(std::remove(s.begin(),s.end(),L'&'),s.end());auto tab=s.find(L'\t');if(tab!=s.npos)s.resize(tab);return s;
}
std::wstring text(HWND hwnd){
    int n=GetWindowTextLengthW(hwnd);std::wstring s(size_t(n)+1,L'\0');
    s.resize(GetWindowTextW(hwnd,s.data(),n+1));return s;
}
struct Saved {
    std::wstring label;std::string value;bool numeric;
    Mode mode=Standard;
    std::wstring expression;
    int opt=0,from=0,to=0;
    std::array<std::wstring,5> dates{};
};
class Window {
    HWND h{};HFONT ui{},display{},digits{};HBRUSH bg{};IAccPropServices* accessibility{};bool highContrast=false;
    UINT dpi=96;bool dark=false,transparency=true,glass=false,effectsAllowed=true;COLORREF material=0;bool spanish=false,done=false,changing=false,created=false,pinned=false,drawer=false;
    int appearance=0,base=10,width=64;
    Mode mode=Standard;
    std::array<std::wstring,6> drafts{L"",L"",L"0",L"sin(x)",L"",L"1"};
    std::array<std::wstring,6> outputs{L"0",L"0",L"0",L"",L"",L""};
    std::string exact,repeat;
    std::vector<Saved> history,memory;
    std::vector<std::wstring> keys;
    Graph graph;
    Rates fx;
    std::future<Rates> pending;
    std::vector<int> cats;
    std::vector<Unit> choices;
    std::wstring tr(const wchar_t* en,const wchar_t* es)const{return spanish?es:en;}
    HWND get(int id)const{return GetDlgItem(h,id);}
    LRESULT msg(int id,UINT m,WPARAM w=0,LPARAM l=0)const{return SendDlgItemMessageW(h,id,m,w,l);}
    void set(int id,const std::wstring& s)const{SetDlgItemTextW(h,id,s.c_str());}
    int choice(int id)const{return int(msg(id,CB_GETCURSEL));}
    std::wstring val(int id)const{return text(get(id));}
    void combo(int id,const std::vector<std::wstring>& values,int selected=0){
        HWND box=get(id);
        bool visible=(GetWindowLongPtrW(box,GWL_STYLE)&WS_VISIBLE)!=0;
        SendMessageW(box,WM_SETREDRAW,FALSE,0);
        SendMessageW(box,CB_RESETCONTENT,0,0);
        bool ok=true;
        for(const auto& value:values){
            if(SendMessageW(box,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(value.c_str()))<0){ok=false;break;}
        }
        SendMessageW(box,CB_SETCURSEL,selected,0);
        SendMessageW(box,WM_SETREDRAW,TRUE,0);
        if(!visible)ShowWindow(box,SW_HIDE);
        else InvalidateRect(box,nullptr,TRUE);
        if(!ok)throw std::bad_alloc();
    }
    HWND child(int id,const wchar_t* cls,const std::wstring& label,DWORD style){
        HWND win=CreateWindowExW(0,cls,label.c_str(),WS_CHILD|style,0,0,8,8,h,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if(!win)throw Error("Control creation failed");
        return win;
    }
    void status(const std::wstring& s){set(Result,s);NotifyWinEvent(EVENT_OBJECT_NAMECHANGE,get(Result),OBJID_CLIENT,CHILDID_SELF);}
    void fonts(){
        auto make=[&](int size,int weight){return CreateFontW(-MulDiv(size,dpi,72),0,0,0,weight,0,0,0,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");};
        HFONT a=make(10,FW_NORMAL),b=make(30,FW_SEMIBOLD),c=make(15,FW_NORMAL);
        if(!a||!b||!c){if(c)DeleteObject(c);if(a)DeleteObject(a);if(b)DeleteObject(b);throw std::bad_alloc();}
        for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT))
            SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetDlgCtrlID(c)==Result?b:a),TRUE);
        if(ui)DeleteObject(ui);if(display)DeleteObject(display);if(digits)DeleteObject(digits);ui=a;display=b;digits=c;
    }
    bool loadMaterial(COLORREF& fill,int& opacity)const{
        const wchar_t* cls=dark?L"ContentDark::Liquid":L"ContentLight::Liquid";
#ifdef ORO_DWM_SHARED
        return DwmSettingsLoadMaterial(cls,&fill,&opacity)!=FALSE;
#else
        bool ok=false;BOOL composited=FALSE;
        if(HTHEME t=OpenThemeData(nullptr,cls)){
            ok=SUCCEEDED(GetThemeBool(t,0,0,TMT_COMPOSITED,&composited))&&composited&&SUCCEEDED(GetThemeInt(t,0,0,TMT_OPACITY,&opacity))&&
               opacity>=0&&opacity<=255&&SUCCEEDED(GetThemeColor(t,0,0,TMT_FILLCOLOR,&fill));
            CloseThemeData(t);
        }
        return ok;
#endif
    }
    bool setBackdrop(COLORREF fill,int opacity){
#ifdef ORO_DWM_SHARED
        return DwmSettingsSetContentBackdrop(h,fill,opacity)!=FALSE;
#else
        const ULONG_PTR values[]={3,ULONG_PTR(opacity)+1,ULONG_PTR(fill)+1,ULONG_PTR(fill)+1,2,1};
        for(int i=0;i<6;++i)if(!SetPropW(h,kBackdropProps[i],reinterpret_cast<HANDLE>(values[i]))){clearBackdrop();return false;}
        return true;
#endif
    }
    void clearBackdrop(){
#ifdef ORO_DWM_SHARED
        DwmSettingsClearContentBackdrop(h);
#else
        for(auto name:kBackdropProps)RemovePropW(h,name);
#endif
    }
    // Mica on the frame where the system supports it; on Orosi the content area also shows the backdrop, painted in the material key.
    void backdrop(){
        DWORD on=1,n=sizeof(on);
        RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&on,&n);
        BOOL composed=TRUE;if(FAILED(DwmIsCompositionEnabled(&composed)))composed=FALSE;
        effectsAllowed=on!=0&&composed&&!highContrast;
        const bool want=transparency&&effectsAllowed;
        glass=false;
        if(want){
            COLORREF fill=0;int opacity=0;
            if(loadMaterial(fill,opacity)&&setBackdrop(fill,dark?kGlassOpacityDark:kGlassOpacityLight)){glass=true;material=fill;}
        }
        if(!glass)clearBackdrop();
        int type=want?2:1;DwmSetWindowAttribute(h,38,&type,sizeof(type)); // DWMWA_SYSTEMBACKDROP_TYPE: DWMSBT_MAINWINDOW or DWMSBT_NONE
    }
    void loadSettings(){
        DWORD v=1,n=sizeof(v);
        if(RegGetValueW(HKEY_CURRENT_USER,kSettingsKey,L"Transparency",RRF_RT_REG_DWORD,nullptr,&v,&n)==ERROR_SUCCESS)transparency=v!=0;
    }
    void saveSettings()const{
        HKEY k{};
        if(RegCreateKeyExW(HKEY_CURRENT_USER,kSettingsKey,0,nullptr,0,KEY_SET_VALUE,nullptr,&k,nullptr)==ERROR_SUCCESS){
            DWORD v=transparency?1:0;RegSetValueExW(k,L"Transparency",0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),sizeof(v));RegCloseKey(k);
        }
    }
    void theme(){
        DWORD light=1,n=sizeof(light);
        RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&n);
        HIGHCONTRASTW hc{sizeof(hc),0,nullptr};SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0);
        highContrast=(hc.dwFlags&HCF_HIGHCONTRASTON)!=0;
        dark=!highContrast&&(appearance==2||(!appearance&&!light));
        BOOL use=dark;DwmSetWindowAttribute(h,20,&use,sizeof(use));
        backdrop();
        if(bg)DeleteObject(bg);bg=CreateSolidBrush(glass?material:dark?RGB(32,32,32):highContrast?GetSysColor(COLOR_3DFACE):RGB(243,243,243));
        for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT))
            SetWindowTheme(c,dark?L"DarkMode_Explorer":L"Explorer",nullptr);
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
    void init(){
        spanish=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_SPANISH;
        auto title=resource(IDS_CALC_NAME);
        if(title.find(L"Orosi")==title.npos)title=L"Orosi "+title;
        SetWindowTextW(h,title.c_str());
        SendMessageW(h,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_CALC))));
        auto d=reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"),"GetDpiForWindow"));if(d)dpi=d(h);
        auto staticLabel=[&](int id,std::wstring s){child(id,L"STATIC",s,SS_CENTERIMAGE|SS_NOPREFIX);};
        auto drop=[&](int id){child(id,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL);};
        auto edit=[&](int id,DWORD flags){child(id,L"EDIT",L"",WS_TABSTOP|((id==Result||id==Expr)?ES_RIGHT:WS_BORDER)|ES_AUTOHSCROLL|flags);};
        auto button=[&](int id,std::wstring s){child(id,L"BUTTON",s,WS_TABSTOP|BS_OWNERDRAW);};
        staticLabel(ModeLabel,tr(L"Mode",L"Modo"));drop(ModeBox);drop(Theme);
        staticLabel(OptionLabel,L"");drop(Option);drop(Functions);
        combo(Functions,{tr(L"Functions…",L"Funciones…"),L"sqrt",L"cbrt",L"abs",L"floor",L"ceil",L"round",
            L"exp10",L"logbase",L"root",L"sec",L"csc",L"cot",L"asinh",L"acosh",L"atanh",L"sech",L"csch",L"coth",
            L"int",L"frac",L"dms",L"degrees",L"sum",L"mean",L"sd",L"sdp"});
        staticLabel(ParameterLabel,L"a");edit(Parameter,0);msg(Parameter,EM_SETLIMITTEXT,32);set(Parameter,L"1");
        staticLabel(FromLabel,tr(L"From",L"Desde"));drop(From);
        staticLabel(ToLabel,tr(L"To",L"Hasta"));drop(To);
        staticLabel(ExprLabel,tr(L"Expression",L"Expresión"));edit(Expr,0);msg(Expr,EM_SETLIMITTEXT,2048);
        staticLabel(ResultLabel,tr(L"Result",L"Resultado"));edit(Result,ES_READONLY);
        staticLabel(FirstDateLabel,tr(L"Start date",L"Fecha inicial"));child(FirstDate,DATETIMEPICK_CLASSW,L"",DTS_SHORTDATEFORMAT|WS_TABSTOP);
        staticLabel(SecondDateLabel,tr(L"End date",L"Fecha final"));child(SecondDate,DATETIMEPICK_CLASSW,L"",DTS_SHORTDATEFORMAT|WS_TABSTOP);
        staticLabel(DateYearLabel,tr(L"Years",L"Años"));edit(Years,ES_NUMBER);
        staticLabel(DateMonthLabel,tr(L"Months",L"Meses"));edit(Months,ES_NUMBER);
        staticLabel(DateDayLabel,tr(L"Days",L"Días"));edit(Days,ES_NUMBER);
        for(int id:{Years,Months,Days}){msg(id,EM_SETLIMITTEXT,6);set(id,L"0");}
        button(ModeMenu,L"");button(Drawer,tr(L"History",L"Historial"));button(Actions,L"⋯");button(Run,L"=");button(Copy,menuLabel(IDM_EDIT_COPY,L"Copy"));button(Paste,menuLabel(IDM_EDIT_PASTE,L"Paste"));
        button(Refresh,tr(L"Update rates",L"Actualizar tasas"));
        button(MS,L"MS");button(MR,L"MR");button(MPlus,L"M+");button(MMinus,L"M−");button(MC,L"MC");
        button(Prev,L"←");button(Next,L"→");button(ZoomIn,L"Zoom +");button(ZoomOut,L"Zoom −");button(Reset,tr(L"Reset",L"Restablecer"));
        drop(BitIndex);button(Toggle,tr(L"Toggle bit",L"Cambiar bit"));
        child(GraphView,L"STATIC",tr(L"Function plot",L"Gráfica"),SS_OWNERDRAW|SS_NOTIFY|WS_TABSTOP);
        staticLabel(PanelLabel,tr(L"Collection",L"Colección"));drop(Panel);
        child(List,L"LISTBOX",L"",LBS_NOTIFY|WS_TABSTOP|WS_VSCROLL|WS_HSCROLL|WS_BORDER|LBS_NOINTEGRALHEIGHT);
        button(Recall,tr(L"Recall",L"Recuperar"));button(Remove,tr(L"Delete",L"Eliminar"));button(ClearList,tr(L"Clear all",L"Borrar todo"));
        for(int i=0;i<36;++i)button(KeyFirst+i,L"");
        combo(Panel,{tr(L"History",L"Historial"),tr(L"Memory",L"Memoria")});
        combo(Theme,{tr(L"System theme",L"Tema del sistema"),tr(L"Light",L"Claro"),tr(L"Dark",L"Oscuro")});
        combo(ModeBox,{menuLabel(IDM_VIEW_STANDARD,L"Standard"),menuLabel(IDM_VIEW_SCIENTIFIC,L"Scientific"),
            tr(L"Programmer",L"Programador"),tr(L"Graphing",L"Gráficas"),tr(L"Date calculation",L"Cálculo de fechas"),menuLabel(IDM_VIEW_CONVERSION,L"Conversion")});
        auto res=FindResourceW(nullptr,MAKEINTRESOURCEW(800),RT_RCDATA);
        if(!res)throw Error("Missing currency resource");
        auto ptr=static_cast<const char*>(LockResource(LoadResource(nullptr,res)));
        fx=readRates({ptr,SizeofResource(nullptr,res)});
        std::array<char,65536> cached{};DWORD bytes=DWORD(cached.size());
        if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\Orosi\\Calculator",L"EcbXml",RRF_RT_REG_BINARY,nullptr,cached.data(),&bytes)==ERROR_SUCCESS){
            try{auto rates=readRates({cached.data(),bytes});if(rates.date>=fx.date)fx=std::move(rates);}catch(const Error&){}
        }
        if(SUCCEEDED(CoCreateInstance(CLSID_AccPropServices,nullptr,CLSCTX_INPROC_SERVER,IID_IAccPropServices,reinterpret_cast<void**>(&accessibility)))){
            for(auto [id,name]:std::initializer_list<std::pair<int,const wchar_t*>>{
                {ModeBox,L"Mode"},{Actions,L"Options"},{Theme,L"Appearance"},{Expr,L"Expression"},{Result,L"Result"},{Functions,L"Scientific functions"},
                {GraphView,L"Function graph"},{BitIndex,L"Bit position"},{Parameter,L"Graph parameter a"},
                {MS,L"Store in memory"},{MR,L"Recall memory"},{MPlus,L"Add to memory"},{MMinus,L"Subtract from memory"},{MC,L"Clear memory"}})
                accessibility->SetHwndPropStr(get(id),DWORD(OBJID_CLIENT),CHILDID_SELF,PROPID_ACC_NAME,name);
        }
        HMENU system=GetSystemMenu(h,FALSE);AppendMenuW(system,MF_SEPARATOR,0,nullptr);
        AppendMenuW(system,MF_STRING,0x100,menuLabel(IDM_HELP_HELP,L"Help").c_str());
        AppendMenuW(system,MF_STRING,0x110,menuLabel(IDM_HELP_ABOUT,L"About").c_str());
        AppendMenuW(system,MF_STRING,0x120,tr(L"Always on top",L"Siempre visible").c_str());
        SetWindowSubclass(get(Expr),editProc,1,reinterpret_cast<DWORD_PTR>(this));
        SetWindowSubclass(get(GraphView),graphProc,2,reinterpret_cast<DWORD_PTR>(this));
        MONITORINFO monitor{sizeof(monitor)};
        if(GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&monitor)){
            auto r=monitor.rcWork;
            int targetW=std::min<int>(r.right-r.left,MulDiv(432,dpi,96));
            int targetH=std::min<int>(r.bottom-r.top,MulDiv(570,dpi,96));
            SetWindowPos(h,nullptr,r.left+(r.right-r.left-targetW)/2,r.top+(r.bottom-r.top-targetH)/2,
                targetW,targetH,SWP_NOZORDER|SWP_NOACTIVATE);
        }
        loadSettings();fonts();theme();created=true;configure();SetFocus(get(Expr));msg(Expr,EM_SETSEL,-1,-1);
    }
    bool caretHidden=false;
    void caret(HWND w,bool focused){
        if(!focused)caretHidden=false; // the caret is destroyed with the focus
        const bool hide=focused&&(mode==Standard||mode==Scientific)&&GetWindowTextLengthW(w)==0;
        if(hide&&!caretHidden){HideCaret(w);caretHidden=true;}
        else if(!hide&&caretHidden){ShowCaret(w);caretHidden=false;}
    }
    static LRESULT CALLBACK editProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
        auto self=reinterpret_cast<Window*>(data);
        if(m==WM_GETDLGCODE)return DefSubclassProc(w,m,wp,lp)|DLGC_WANTCHARS;
        if(m==WM_CHAR&&(wp=='='||wp==13)){SendMessageW(self->h,WM_COMMAND,Run,0);return 0;}
        if(m==WM_CHAR&&(self->mode==Standard||self->mode==Scientific)&&(wp=='+'||wp=='-'||wp=='*'||wp=='/')){
            try{self->key(wp=='-'?L"−":wp=='*'?L"×":wp=='/'?L"÷":L"+");}
            catch(const std::exception& e){self->status(wide(e.what()));}return 0;
        }
        if(m==WM_CHAR&&self->done&&((wp>='0'&&wp<='9')||wp=='.'||wp=='('))
            SendMessageW(w,EM_SETSEL,0,-1);
        auto r=DefSubclassProc(w,m,wp,lp);
        if(m==WM_SETFOCUS||m==WM_KILLFOCUS||m==WM_SETTEXT||m==WM_CHAR||m==WM_KEYDOWN||m==WM_PASTE||m==WM_CUT||m==WM_CLEAR||m==WM_UNDO||m==EM_REPLACESEL)
            self->caret(w,m!=WM_KILLFOCUS&&GetFocus()==w); // an empty expression line shows no caret, as in Windows Calculator
        return r;
    }
    static LRESULT CALLBACK graphProc(HWND w,UINT m,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
        auto& self=*reinterpret_cast<Window*>(data);
        try{
            if(m==WM_MOUSEWHEEL){self.command(GET_WHEEL_DELTA_WPARAM(wp)>0?ZoomIn:ZoomOut,0);return 0;}
            if(m==WM_LBUTTONDOWN||m==WM_MOUSEMOVE&&(wp&MK_LBUTTON)){
                RECT r{};GetClientRect(w,&r);SetFocus(w);
                double x=self.graph.cx+self.graph.span*(2.*GET_X_LPARAM(lp)/std::max(1L,r.right)-1);
                self.status(wide(self.graph.describe(x)));return 0;
            }
            if(m==WM_GETDLGCODE)return DLGC_WANTARROWS;
            if(m==WM_KEYDOWN){
                if(wp==VK_LEFT||wp==VK_RIGHT){self.command(wp==VK_LEFT?Prev:Next,0);return 0;}
                if(wp==VK_UP||wp==VK_DOWN){self.graph.viewport(self.graph.cx,self.graph.cy+(wp==VK_UP?1:-1)*self.graph.span/2,self.graph.span);
                    InvalidateRect(w,nullptr,TRUE);return 0;}
            }
        }catch(const std::exception& e){self.status(wide(e.what()));return 0;}
        return DefSubclassProc(w,m,wp,lp);
    }
    void configure(){
        // Keep the previous frame visible while controls change captions and positions.
        struct ResumePainting {
            HWND window;
            ~ResumePainting(){
                if(!window)return;
                SendMessageW(window,WM_SETREDRAW,TRUE,0);
                RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME|RDW_ALLCHILDREN);
            }
        } painting{(GetWindowLongPtrW(h,GWL_STYLE)&WS_VISIBLE)?h:nullptr};
        if(painting.window)SendMessageW(h,WM_SETREDRAW,FALSE,0);
        changing=true;
        const auto previousKeys=std::move(keys);
        keys.clear();
        const std::vector<std::wstring> basic={L"%",L"CE",L"C",L"⌫",L"1/x",L"x²",L"√",L"÷",L"7",L"8",L"9",L"×",L"4",L"5",L"6",L"−",L"1",L"2",L"3",L"+",L"±",L"0",L".",L"="};
        if(mode==Standard)keys=basic;
        if(mode==Scientific){
            combo(Option,{menuLabel(IDM_VIEW_DEG,L"Degrees"),menuLabel(IDM_VIEW_RAD,L"Radians"),menuLabel(IDM_VIEW_GRAD,L"Gradians")});
            keys={L"sin",L"cos",L"tan",L"ln",L"log",L"⌫",L"asin",L"acos",L"atan",L"exp",L"^",L"C",L"sinh",L"cosh",L"tanh",L"(",L")",L"÷",
                L"π",L"7",L"8",L"9",L"!",L"×",L"e",L"4",L"5",L"6",L"√",L"−",L"0",L"1",L"2",L"3",L".",L"+"};
        }
        if(mode==Programmer){
            combo(Option,{L"HEX",L"DEC",L"OCT",L"BIN"},base==16?0:base==10?1:base==8?2:3);
            combo(From,{L"64 bit",L"32 bit",L"16 bit",L"8 bit"},width==64?0:width==32?1:width==16?2:3);
            if(msg(BitIndex,CB_GETCOUNT)!=width){
                std::vector<std::wstring> bits;for(int i=0;i<width;++i)bits.push_back(L"Bit "+std::to_wstring(i));
                combo(BitIndex,bits);
            }else msg(BitIndex,CB_SETCURSEL,0);
            keys={L"AND",L"OR",L"XOR",L"NOT",L"<<",L">>",L"A",L"B",L"C",L"D",L"E",L"F",L"7",L"8",L"9",L"ROL",L"ROR",L"÷",
                L"4",L"5",L"6",L"(",L")",L"×",L"1",L"2",L"3",L"mod",L"⌫",L"−",L"0",L"±",L"CE",L"CLR",L"=",L"+"};
        }
        if(mode==Date)combo(Option,{tr(L"Difference",L"Diferencia"),tr(L"Add interval",L"Sumar intervalo"),tr(L"Subtract interval",L"Restar intervalo")});
        if(mode==Convert){
            cats.clear();std::vector<std::wstring> labels;
            for(auto& u:units())if(std::find(cats.begin(),cats.end(),u.category)==cats.end()){
                cats.push_back(u.category);labels.push_back(u.category==9900?tr(L"Data",L"Datos"):resource(u.category));}
            cats.push_back(9901);labels.push_back(tr(L"Currency · ECB",L"Divisas · BCE"));combo(Option,labels);
            unitChoices();keys=basic;
        }
        for(size_t i=0;i<keys.size();++i)
            if(i>=previousKeys.size()||keys[i]!=previousKeys[i])set(KeyFirst+int(i),keys[i]);
        set(ModeMenu,val(ModeBox));set(Expr,drafts[mode]);status(outputs[mode]);caret(get(Expr),GetFocus()==get(Expr));
        set(Run,mode==Graphing?tr(L"Plot",L"Graficar"):L"=");
        set(ExprLabel,mode==Graphing?tr(L"Functions   y=f(x)   ·   separate with |",L"Funciones   y=f(x)   ·   separar con |"):
            mode==Convert?tr(L"Quantity",L"Cantidad"):tr(L"Expression",L"Expresión"));
        set(OptionLabel,mode==Scientific?tr(L"Angle",L"Ángulo"):mode==Programmer?tr(L"Base",L"Base"):
            mode==Date?tr(L"Operation",L"Operación"):tr(L"Dimension",L"Magnitud"));
        set(FromLabel,mode==Programmer?tr(L"Word size",L"Palabra"):tr(L"From",L"Desde"));
        done=false;repeat.clear();exact.clear();changing=false;
        if(mode==Graphing){if(graph.curves.empty())graph.plot("sin(x)");status(wide(graph.describe(graph.cx)));}
        layout();refreshList();
    }
    void unitChoices(){
        choices.clear();std::vector<std::wstring> names;int cat=cats.at(choice(Option));
        for(auto& u:cat==9901?fx.units:units())if(u.category==cat){
            choices.push_back(u);names.push_back(u.label.empty()?resource(u.id):u.label);}
        combo(From,names);combo(To,names,names.size()>1?1:0);
        if(cat==9901)status(L"ECB  "+wide(fx.date));
    }
    void layout(){
        if(!created)return;
        RECT r;GetClientRect(h,&r);int w=MulDiv(r.right,96,dpi),height=MulDiv(r.bottom,96,dpi);
        const int pad=8,gap=3;int y=pad,left=pad,avail=w-2*pad;
        bool side=w>=700;int content=side?avail-238:avail;
        struct Placement { HWND child; int x,y,w,h; UINT flags; };
        std::vector<Placement> placements;
        placements.reserve(80);
        std::vector<int> visible;
        auto place=[&](int id,int x,int top,int widthPx,int ht){
            visible.push_back(id);
            placements.push_back({get(id),MulDiv(x,dpi,96),MulDiv(top,dpi,96),
                MulDiv(std::max(1,widthPx),dpi,96),MulDiv(std::max(1,ht),dpi,96),SWP_SHOWWINDOW});};
        place(ModeMenu,left,y,std::min(300,content-142),34);
        if(!side)place(Drawer,left+content-134,y,88,32);
        place(Actions,left+content-42,y,42,32);y+=44;
        const bool showCalculator=side||!drawer;
        if(showCalculator){
        if(mode==Scientific||mode==Programmer||mode==Convert||mode==Date){
            int half=content/2;
            place(Option,left,y,half-5,320);
            if(mode==Scientific)place(Functions,left+half+4,y,half-4,300);
            if(mode==Programmer){int slot=(content-half)/3;place(From,left+half,y,slot-3,140);place(BitIndex,left+half+slot,y,slot-3,240);place(Toggle,left+half+2*slot,y,slot,27);}
            if(mode==Convert&&cats.at(choice(Option))==9901)place(Refresh,left+half+8,y,half-8,27);
            y+=34;
            if(mode==Convert){place(FromLabel,left,y,46,24);place(From,left+48,y,half-52,320);
                place(ToLabel,left+half,y,42,24);place(To,left+half+44,y,half-44,320);y+=34;}
        }
        if(mode==Date){
            place(FirstDateLabel,left,y,98,26);place(FirstDate,left+100,y,content-100,28);y+=36;
            if(choice(Option)==0){place(SecondDateLabel,left,y,98,26);place(SecondDate,left+100,y,content-100,28);}
            else{int widthPx=content/3;
                for(int i=0;i<3;++i){place(DateYearLabel+i,left+i*widthPx,y,widthPx-4,20);place(Years+i,left+i*widthPx,y+21,widthPx-6,26);}y+=22;}
            y+=38;place(Run,left,y,92,28);y+=35;
        }else{
            if(mode==Graphing){place(ExprLabel,left,y,content,20);y+=22;}
            bool action=mode==Scientific||mode==Graphing;
            place(Expr,left+5,y+3,content-(action?78:10),25);
            if(action)place(Run,left+content-64,y,64,28);
            y+=32;
        }
        const bool large=mode==Standard||mode==Scientific;
        SendMessageW(get(Result),WM_SETFONT,reinterpret_cast<WPARAM>(large?display:digits),FALSE);
        place(Result,left+4,y,content-8,large?54:34);y+=large?64:40;
        if(mode!=Date&&mode!=Graphing){int bw=content/5;
            for(int i=0;i<5;++i)place(MS+i,left+i*bw,y,bw-3,26);y+=32;}
        int bottom=height-pad;
        
        if(mode==Graphing){
            int bw=(content-82)/5;for(int i=0;i<5;++i)place(Prev+i,left+i*bw,y,bw-3,26);
            place(ParameterLabel,left+content-80,y,16,26);place(Parameter,left+content-62,y,62,26);
            y+=31;place(GraphView,left,y,content,bottom-y);
        }else if(!keys.empty()){
            int cols=mode==Scientific||mode==Programmer?6:4;
            int rows=(int(keys.size())+cols-1)/cols;
            for(int i=0;i<int(keys.size());++i){int row=i/cols,col=i%cols;
                int x1=col*content/cols,x2=(col+1)*content/cols;
                int y1=row*(bottom-y)/rows,y2=(row+1)*(bottom-y)/rows;
                place(KeyFirst+i,left+x1,y+y1,x2-x1-gap,y2-y1-gap);}
        }
        }
        if(side||drawer){
        int panelTop=side?pad:y;
        int px=side?left+content+12:left,pw=side?avail-content-12:avail;
        place(Panel,px,panelTop,pw,110);
        int ly=panelTop+29,by=height-pad-26;
        place(List,px,ly,pw,by-ly-5);
        int bw=pw/3;for(int i=0;i<3;++i)place(Recall+i,px+i*bw,by,bw-3,26);
        }
        for(auto c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
            if((GetWindowLongPtrW(c,GWL_STYLE)&WS_VISIBLE)&&
               std::find(visible.begin(),visible.end(),GetDlgCtrlID(c))==visible.end())
                placements.push_back({c,0,0,0,0,SWP_HIDEWINDOW|SWP_NOMOVE|SWP_NOSIZE});
        }
        constexpr UINT flags=SWP_NOZORDER|SWP_NOACTIVATE;
        auto batch=BeginDeferWindowPos(int(placements.size()));
        for(const auto& p:placements){
            if(!batch)break;
            batch=DeferWindowPos(batch,p.child,nullptr,p.x,p.y,p.w,p.h,flags|p.flags);
        }
        if(!batch||!EndDeferWindowPos(batch)){
            for(const auto& p:placements)
                SetWindowPos(p.child,nullptr,p.x,p.y,p.w,p.h,flags|p.flags);
        }
    }
    std::string input(){
        auto s=narrow(val(Expr));
        wchar_t decimal[4]{};GetLocaleInfoW(LOCALE_USER_DEFAULT,LOCALE_SDECIMAL,decimal,4);
        if(decimal[0]==L',')std::replace(s.begin(),s.end(),',','.');
        return s;
    }
    Angle angle()const{return mode!=Scientific?Angle::Radians:choice(Option)==0?Angle::Degrees:choice(Option)==1?Angle::Radians:Angle::Gradians;}
    std::string date(int id){
        SYSTEMTIME s{};if(msg(id,DTM_GETSYSTEMTIME,0,reinterpret_cast<LPARAM>(&s))!=GDT_VALID)throw Error("Invalid date");
        char b[20];snprintf(b,sizeof(b),"%04u-%02u-%02u",s.wYear,s.wMonth,s.wDay);return b;
    }
    int datePart(int id){auto s=narrow(val(id));if(s.empty())return 0;int n=0;auto r=std::from_chars(s.data(),s.data()+s.size(),n);
        if(r.ec!=std::errc{}||r.ptr!=s.data()+s.size()||n<0)throw Error("Invalid interval");return n;}
    void run(){
        if((mode==Standard||mode==Scientific)&&val(Expr).empty())set(Expr,L"0");
        std::string output;std::wstring label=val(Expr);bool numeric=true;auto expr=input();
        Saved entry{};entry.mode=mode;entry.expression=label;entry.opt=choice(Option);entry.from=choice(From);entry.to=choice(To);
        if(mode==Date){int op=choice(Option);auto a=date(FirstDate);
            entry.dates={wide(a),wide(date(SecondDate)),val(Years),val(Months),val(Days)};
            if(!op){auto b=date(SecondDate);output=dateDifference(a,b);label=wide(a+" / "+b);}
            else{int sign=op==1?1:-1;output=offsetDate(a,sign*datePart(Years),sign*datePart(Months),sign*datePart(Days));label=wide(a);}
            exact=output;numeric=false;
        }else if(mode==Graphing){
            auto a=Real(narrow(val(Parameter))).approximate();if(!std::isfinite(a))throw Error("Parameter out of range");
            auto old=graph.parameter;graph.parameter=a;
            try{graph.plot(expr);}catch(...){graph.parameter=old;throw;}
            entry.dates[0]=val(Parameter);output=graph.describe(graph.cx);InvalidateRect(get(GraphView),nullptr,TRUE);exact=expr;numeric=false;
        }else if(mode==Programmer){auto n=Expression(expr,false,base).integer(width);exact=integerText(n,base,width);
            output="HEX "+integerText(n,16,width)+"   DEC "+integerText(n,10,width)+"   OCT "+integerText(n,8,width)+"   BIN "+integerText(n,2,width);
            set(Expr,wide(exact));numeric=false;
        }else{
            if(done&&mode!=Convert){expr="("+exact+")"+repeat;label=wide(expr);entry.expression=label;}
            std::string nextRepeat;
            Expression formula(expr,mode==Standard);
            if(formula.uses("x"))throw Error("x requires graphing mode");
            Real r=formula.evaluate(Real(),angle(),&nextRepeat);
            if(mode==Convert){r=convert(r,choices.at(choice(From)),choices.at(choice(To)));label+=L" "+val(From);repeat.clear();}
            exact=r.text(true);output=r.text();
            if(mode!=Convert){
                set(Expr,wide(output));msg(Expr,EM_SETSEL,output.size(),output.size());repeat=std::move(nextRepeat);
            }
        }
        auto displayValue=wide(output);
        if(mode==Convert){displayValue+=L" "+val(To);if(cats.at(choice(Option))==9901)displayValue+=L"  ECB "+wide(fx.date);}
        status(displayValue);done=true;
        if(mode!=Date&&mode!=Graphing)SetFocus(get(Expr));
        if(history.size()==100)history.pop_back();
        entry.label=label+L" = "+displayValue;entry.value=exact;entry.numeric=numeric;
        history.insert(history.begin(),std::move(entry));
        refreshList();
    }
    void refreshList(){
        msg(List,LB_RESETCONTENT);
        for(auto& row:choice(Panel)==1?memory:history)msg(List,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(row.label.c_str()));
        msg(List,LB_SETHORIZONTALEXTENT,MulDiv(1200,dpi,96));
    }
    void replaceSelection(const std::wstring& s){
        msg(Expr,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(s.c_str()));SetFocus(get(Expr));
    }
    void key(const std::wstring& k){
        if(k==L"="){run();return;}
        if((k==L"C"&&mode!=Programmer)||k==L"CLR"){set(Expr,L"");status(L"");SetFocus(get(Expr));return;}
        DWORD a=0,b=0;msg(Expr,EM_GETSEL,reinterpret_cast<WPARAM>(&a),reinterpret_cast<LPARAM>(&b));
        auto s=val(Expr);a=std::min<DWORD>(a,DWORD(s.size()));b=std::min<DWORD>(b,DWORD(s.size()));
        if(k==L"⌫"){if(a==b&&a)--a;msg(Expr,EM_SETSEL,a,b);replaceSelection(L"");return;}
        bool function=mode==Scientific&&k.size()>1&&iswalpha(k[0])&&k!=L"CE";
        if(function&&a==b&&(a==0||wcschr(L"+-*/^(;",s[a-1]))){replaceSelection(k+L"(");return;}
        if(k==L"CE"||k==L"±"||k==L"√"||k==L"x²"||k==L"1/x"||function){
            if(a==b){while(a>0&&(iswalnum(s[a-1])||s[a-1]==L'.'))--a;
                if(a==b&&a>0&&s[a-1]==L')'){int level=1;--a;while(a&&level){auto c=s[--a];level+=(c==L')')-(c==L'(');}while(a&&iswalpha(s[a-1]))--a;}}
            if(a>=2&&(s[a-1]==L'-'||s[a-1]==L'+')&&(s[a-2]==L'e'||s[a-2]==L'E')){
                a-=2;while(a&&(iswdigit(s[a-1])||s[a-1]==L'.'))--a;
            }
            auto term=s.substr(a,b-a);if(term.empty())term=L"0";
            if(done&&a==0&&b==s.size()&&!exact.empty())term=wide(exact);
            msg(Expr,EM_SETSEL,a,b);
            replaceSelection(k==L"CE"?L"":k==L"±"?L"-("+term+L")":k==L"x²"?L"sqr("+term+L")":k==L"√"?L"sqrt("+term+L")":function?k+L"("+term+L")":L"recip("+term+L")");
            if(k!=L"CE"&&mode!=Programmer){
                try{status(wide(Expression(input(),mode==Standard).evaluate(Real(),angle()).text()));}catch(const Error&){}
            }
            return;
        }
        bool arithmetic=k==L"+"||k==L"−"||k==L"×"||k==L"÷"||k==L"^";
        if(arithmetic&&done&&!exact.empty()&&(mode==Standard||mode==Scientific)){
            auto precise=L"("+wide(exact)+L")";set(Expr,precise);msg(Expr,EM_SETSEL,precise.size(),precise.size());
        }
        if(arithmetic&&mode==Standard&&a==b&&a==s.size()&&!s.empty()&&wcschr(L"+-*/",s.back())){
            msg(Expr,EM_SETSEL,a-1,b);
        }
        if(arithmetic&&mode==Standard&&!val(Expr).empty()){
            try{status(wide(Expression(input(),true).evaluate().text()));}catch(const Error&){}
        }
        bool literal=(k.size()==1&&(iswalnum(k[0])||k==L"."||k==L"π"));
        if(done&&(literal||k==L"("))msg(Expr,EM_SETSEL,0,-1);
        auto token=k;
        if(k==L"÷")token=L"/";else if(k==L"×")token=L"*";else if(k==L"−")token=L"-";
        else if(k==L"π")token=L"pi";
        else if(k==L"AND"||k==L"OR"||k==L"XOR"||k==L"ROL"||k==L"ROR"||k==L"mod")token=L" "+k+L" ";
        else if(k==L"NOT")token=L"~";
        else if(k.size()>1&&iswalpha(k[0])){token=k+L"(";if(done)msg(Expr,EM_SETSEL,0,-1);}
        replaceSelection(token);
    }
    void recallMemory(const Saved& row){
        if(mode==Programmer){
            auto decimal=Real(row.value).text();
            auto n=Expression(decimal,false,10).integer(width);set(Expr,wide(integerText(n,base,width)));
        }else set(Expr,wide(row.value));
        SetFocus(get(Expr));
    }
    void recallHistory(Saved row){
        drafts[mode]=val(Expr);outputs[mode]=val(Result);mode=row.mode;msg(ModeBox,CB_SETCURSEL,mode);
        if(mode==Programmer){static const int bases[]={16,10,8,2};base=bases[row.opt];width=64>>row.from;}
        drafts[mode]=row.expression;configure();
        if(mode==Scientific||mode==Date||mode==Convert)msg(Option,CB_SETCURSEL,row.opt);
        if(mode==Convert){unitChoices();msg(From,CB_SETCURSEL,row.from);msg(To,CB_SETCURSEL,row.to);}
        if(mode==Date){
            for(int i=0;i<2;++i){auto s=row.dates[i];SYSTEMTIME time{};
                time.wYear=WORD(std::stoi(s.substr(0,4)));time.wMonth=WORD(std::stoi(s.substr(5,2)));time.wDay=WORD(std::stoi(s.substr(8,2)));
                msg(FirstDate+i,DTM_SETSYSTEMTIME,GDT_VALID,reinterpret_cast<LPARAM>(&time));}
            for(int i=0;i<3;++i)set(Years+i,row.dates[i+2]);
        }
        if(mode==Graphing){set(Parameter,row.dates[0]);graph.parameter=Real(narrow(row.dates[0])).approximate();graph.plot(narrow(row.expression));}
        layout();status(row.label);SetFocus(get(mode==Date?FirstDate:Expr));
    }
    void store(int id){
        int sel=int(msg(List,LB_GETCURSEL));size_t index=choice(Panel)==1&&sel>=0?size_t(sel):0;
        if(id==MC){memory.clear();refreshList();return;}
        if(id==MR){if(!memory.empty())recallMemory(memory.at(index));return;}
        Real v;
        if(done&&!exact.empty()&&mode!=Programmer)v=Real(exact);
        else if(mode==Programmer)v=Real(integerText(Expression(input(),false,base).integer(width),10,width));
        else {Expression formula(input(),mode==Standard);if(formula.uses("x"))throw Error("x requires graphing mode");
            v=formula.evaluate(Real(),angle());}
        if(id!=MS&&!memory.empty()){
            v=binary(id==MPlus?"+":"-",Real(memory.at(index).value),v);
            memory[index]={wide(v.text()),v.text(true),true};
        }else{
            if(id==MMinus)v=unary("neg",v,angle());
            if(memory.size()==64)memory.pop_back();
            memory.insert(memory.begin(),{wide(v.text()),v.text(true),true});
        }
        refreshList();
    }
    void clipboard(bool copy){
        if(!OpenClipboard(h))throw Error("Clipboard busy");
        struct Close {~Close(){CloseClipboard();}} close;
        if(copy){
            auto s=val(Result);if(s.empty()||(done&&mode==Programmer))s=val(Expr);
            if(done&&mode==Convert)s=wide(Real(exact).text());
            size_t n=(s.size()+1)*sizeof(wchar_t);auto handle=GlobalAlloc(GMEM_MOVEABLE,n);if(!handle)throw std::bad_alloc();
            auto ptr=GlobalLock(handle);if(!ptr){GlobalFree(handle);throw Error("Clipboard storage unavailable");}
            memcpy(ptr,s.c_str(),n);GlobalUnlock(handle);
            if(!EmptyClipboard()||!SetClipboardData(CF_UNICODETEXT,handle)){GlobalFree(handle);throw Error("Copy failed");}
            if(mode==Graphing){
                RECT area{};GetClientRect(get(GraphView),&area);
                auto dc=GetDC(get(GraphView));auto mem=CreateCompatibleDC(dc);
                auto image=CreateCompatibleBitmap(dc,std::clamp(area.right,1L,2048L),std::clamp(area.bottom,1L,2048L));
                if(mem&&image){
                    area.right=std::clamp(area.right,1L,2048L);area.bottom=std::clamp(area.bottom,1L,2048L);
                    auto prev=SelectObject(mem,image);graph.paint(mem,area,dark);SelectObject(mem,prev);
                    if(SetClipboardData(CF_BITMAP,image))image=nullptr;
                }
                if(image)DeleteObject(image);if(mem)DeleteDC(mem);ReleaseDC(get(GraphView),dc);
            }
        }else{
            auto handle=GetClipboardData(CF_UNICODETEXT);if(!handle)return;
            auto ptr=static_cast<const wchar_t*>(GlobalLock(handle));if(!ptr)return;
            struct Unlock {HANDLE h;~Unlock(){GlobalUnlock(h);}} lock{handle};
            auto cap=std::min<size_t>(GlobalSize(handle)/sizeof(wchar_t),2049);
            auto end=std::find(ptr,ptr+cap,L'\0');if(end==ptr+cap)throw Error("Clipboard text too long");
            replaceSelection(std::wstring(ptr,end));
        }
    }
    void command(int id,int event){
        if(!created||changing)return;
        if(id==ModeMenu){
            HMENU menu=CreatePopupMenu();if(!menu)return;
            for(int i=Standard;i<=Convert;++i){
                int length=int(msg(ModeBox,CB_GETLBTEXTLEN,i));
                std::wstring label(size_t(length)+1,L'\0');
                msg(ModeBox,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(label.data()));
                AppendMenuW(menu,MF_STRING|(i==mode?MF_CHECKED:0),i+1,label.c_str());
            }
            RECT r{};GetWindowRect(get(ModeMenu),&r);
            int pick=TrackPopupMenu(menu,TPM_RETURNCMD,r.left,r.bottom,0,h,nullptr);
            DestroyMenu(menu);
            if(pick){msg(ModeBox,CB_SETCURSEL,pick-1);command(ModeBox,CBN_SELCHANGE);}
            return;
        }
        if(id==Drawer){drawer=!drawer;set(Drawer,drawer?tr(L"Back",L"Volver"):tr(L"History",L"Historial"));layout();return;}
        if(id==Actions){
            HMENU menu=CreatePopupMenu();if(!menu)return;
            AppendMenuW(menu,MF_STRING,Copy,val(Copy).c_str());
            AppendMenuW(menu,MF_STRING,Paste,val(Paste).c_str());
            AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
            AppendMenuW(menu,MF_STRING|(transparency?MF_CHECKED:0)|(effectsAllowed?0:MF_GRAYED),Transparency,tr(L"Transparency effects",L"Efectos de transparencia").c_str());
            for(int i=0;i<3;++i){
                wchar_t label[64]{};msg(Theme,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(label));
                AppendMenuW(menu,MF_STRING|(i==appearance?MF_CHECKED:0),100+i,label);
            }
            RECT r{};GetWindowRect(get(Actions),&r);
            int pick=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTALIGN,r.right,r.bottom,0,h,nullptr);
            DestroyMenu(menu);
            if(pick==Copy||pick==Paste)command(pick,BN_CLICKED);
            if(pick==Transparency){transparency=!transparency;saveSettings();theme();}
            if(pick>=100&&pick<103){msg(Theme,CB_SETCURSEL,pick-100);command(Theme,CBN_SELCHANGE);}
            return;
        }
        if(id==Expr&&event==EN_CHANGE){done=false;repeat.clear();return;}
        if(event==CBN_SELCHANGE){
            if(id==ModeBox){drafts[mode]=val(Expr);outputs[mode]=val(Result);mode=Mode(choice(ModeBox));configure();}
            else if(id==Theme){appearance=choice(Theme);theme();}
            else if(id==Panel)refreshList();
            else if(id==Functions&&choice(Functions)>0){auto f=val(Functions);msg(Functions,CB_SETCURSEL,0);replaceSelection(f+L"(");}
            else if(id==Option&&mode==Convert){unitChoices();layout();}
            else if(id==Option&&mode==Date)layout();
            else if((id==Option||id==From)&&mode==Programmer){
                uint64_t n=0;
                try{if(!val(Expr).empty())n=Expression(input(),false,base).integer(width);}
                catch(...){msg(Option,CB_SETCURSEL,base==16?0:base==10?1:base==8?2:3);msg(From,CB_SETCURSEL,width==64?0:width==32?1:width==16?2:3);throw;}
                static const int bases[]={16,10,8,2};base=bases[choice(Option)];width=64>>choice(From);
                drafts[mode]=wide(integerText(n,base,width));configure();
            }return;
        }
        if(id>=KeyFirst&&id<KeyFirst+int(keys.size())&&event==BN_CLICKED){key(keys[id-KeyFirst]);return;}
        if(id==List&&event!=LBN_DBLCLK)return;
        if(id==Run||id==IDOK){run();return;}
        if(id==Copy||id==Paste){if(id==Paste&&mode==Date)throw Error("Select a date using the calendar");clipboard(id==Copy);return;}
        if(id>=MS&&id<=MC){store(id);return;}
        if(id==Toggle){auto n=Expression(input(),false,base).integer(width)^(uint64_t(1)<<choice(BitIndex));set(Expr,wide(integerText(n,base,width)));run();return;}
        if(id==List||id==Recall||id==Remove||id==ClearList){
            auto& rows=choice(Panel)==1?memory:history;
            int i=int(msg(List,LB_GETCURSEL));
            if(id==ClearList)rows.clear();
            else if(i>=0&&size_t(i)<rows.size()){
                if(id==Remove)rows.erase(rows.begin()+i);
                else if(choice(Panel)==1)recallMemory(rows[i]);
                else recallHistory(rows[i]);
            }refreshList();return;
        }
        if(id>=Prev&&id<=Reset){
            if(id==Reset)graph.viewport(0,0,10);
            else if(id==ZoomIn||id==ZoomOut)graph.viewport(graph.cx,graph.cy,graph.span*(id==ZoomIn?.5:2.));
            else graph.viewport(graph.cx+graph.span*(id==Prev?-.5:.5),graph.cy,graph.span);
            InvalidateRect(get(GraphView),nullptr,TRUE);status(wide(graph.describe(graph.cx)));return;
        }
        if(id==Refresh&&!pending.valid()){
            pending=std::async(std::launch::async,downloadRates);EnableWindow(get(Refresh),FALSE);SetTimer(h,9,120,nullptr);
        }
    }
    static INT_PTR CALLBACK proc(HWND hwnd,UINT m,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd,DWLP_USER));
        if(m==WM_INITDIALOG){self=reinterpret_cast<Window*>(lp);self->h=hwnd;SetWindowLongPtrW(hwnd,DWLP_USER,lp);}
        if(!self)return FALSE;
        try{return self->dispatch(m,wp,lp);}
        catch(const std::exception& e){
            if(m==WM_INITDIALOG){MessageBoxA(hwnd,e.what(),"Orosi Calculator",MB_ICONERROR);EndDialog(hwnd,1);}
            else{self->changing=false;self->done=false;self->status(wide(e.what()));}
            return TRUE;
        }
    }
    // The erase-to-the-left glyph is missing from the UI font on some systems, so it is drawn.
    void backspaceGlyph(HDC dc,const RECT& r,COLORREF color)const{
        const int cx=(r.left+r.right)/2,cy=(r.top+r.bottom)/2,w=MulDiv(11,dpi,96),h=MulDiv(7,dpi,96),k=MulDiv(3,dpi,96);
        const POINT shape[]={{cx-w,cy},{cx-w/2,cy-h},{cx+w,cy-h},{cx+w,cy+h},{cx-w/2,cy+h},{cx-w,cy}};
        HPEN pen=CreatePen(PS_SOLID,std::max(1,MulDiv(1,dpi,96)),color);
        auto old=SelectObject(dc,pen);auto brush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        Polyline(dc,shape,6);
        const int x=cx+w/4;
        MoveToEx(dc,x-k,cy-k,nullptr);LineTo(dc,x+k+1,cy+k+1);MoveToEx(dc,x-k,cy+k,nullptr);LineTo(dc,x+k+1,cy-k-1);
        SelectObject(dc,brush);SelectObject(dc,old);DeleteObject(pen);
    }
    void drawButton(const DRAWITEMSTRUCT& d){
        auto label=text(d.hwndItem);int id=int(d.CtlID);
        bool key=id>=KeyFirst,accent=id==Run||label==L"=";
        bool number=key&&label.size()==1&&iswdigit(label[0]);
        COLORREF fill=highContrast?GetSysColor(COLOR_BTNFACE):accent?(dark?RGB(113,196,244):RGB(0,99,157)):
            dark?(number?RGB(86,90,98):RGB(81,85,93)):(number?RGB(255,255,255):RGB(242,245,248));
        COLORREF fg=highContrast?GetSysColor(COLOR_BTNTEXT):accent?(dark?RGB(17,31,41):RGB(255,255,255)):
            dark?RGB(246,248,252):RGB(24,35,44);
        if(d.itemState&ODS_SELECTED)fill=dark?RGB(84,104,118):RGB(206,224,237);
        if(d.itemState&ODS_DISABLED)fg=GetSysColor(COLOR_GRAYTEXT);
        auto dc=d.hDC;auto saved=SaveDC(dc);
        FillRect(dc,&d.rcItem,bg);
        SelectObject(dc,GetStockObject(DC_BRUSH));SelectObject(dc,GetStockObject(DC_PEN));
        SetDCBrushColor(dc,fill);SetDCPenColor(dc,highContrast?fg:dark?RGB(73,77,85):RGB(202,207,213));
        int radius=MulDiv(8,dpi,96);
        if(key||accent||highContrast||(d.itemState&ODS_SELECTED))RoundRect(dc,d.rcItem.left,d.rcItem.top,d.rcItem.right,d.rcItem.bottom,radius,radius);
        SelectObject(dc,key&&(number||label.size()==1)?digits:ui);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,fg);
        RECT r=d.rcItem;
        if(id==ModeMenu){
            int x=MulDiv(7,dpi,96),cy=r.bottom/2;
            SetDCPenColor(dc,fg);
            for(int dy:{-5,0,5}){int y=cy+MulDiv(dy,dpi,96);MoveToEx(dc,x,y,nullptr);LineTo(dc,x+MulDiv(16,dpi,96),y);}
            r.left+=MulDiv(34,dpi,96);SelectObject(dc,digits);
        }
        if(label==L"\u232B")backspaceGlyph(dc,r,fg);
        else DrawTextW(dc,label.c_str(),int(label.size()),&r,(id==ModeMenu?DT_LEFT:DT_CENTER)|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        if(d.itemState&ODS_FOCUS){InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);}
        RestoreDC(dc,saved);
    }
    INT_PTR dispatch(UINT m,WPARAM wp,LPARAM lp){
        switch(m){
        case WM_INITDIALOG:init();return FALSE;
        case WM_COMMAND:command(LOWORD(wp),HIWORD(wp));return TRUE;
        case WM_SIZE:layout();return TRUE;
        case WM_GETMINMAXINFO:{auto p=reinterpret_cast<MINMAXINFO*>(lp);p->ptMinTrackSize={MulDiv(392,dpi,96),MulDiv(495,dpi,96)};return TRUE;}
        case WM_DPICHANGED:{dpi=HIWORD(wp);auto r=reinterpret_cast<RECT*>(lp);
            SetWindowPos(h,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);fonts();layout();return TRUE;}
        case WM_SETTINGCHANGE:case WM_DWMCOMPOSITIONCHANGED:if(created)theme();return FALSE;
        case WM_DRAWITEM:{
            auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if(d->CtlID==GraphView){graph.paint(d->hDC,d->rcItem,dark);return TRUE;}
            if(d->CtlType==ODT_BUTTON){drawButton(*d);return TRUE;}break;}
        case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:case WM_CTLCOLORLISTBOX:case WM_CTLCOLORDLG:
            if(bg&&!highContrast&&(dark||m==WM_CTLCOLORDLG||m==WM_CTLCOLORSTATIC||reinterpret_cast<HWND>(lp)==get(Expr))){auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,dark?RGB(246,246,246):RGB(26,26,26));SetBkColor(dc,glass?material:dark?RGB(32,32,32):RGB(243,243,243));return reinterpret_cast<INT_PTR>(bg);}break;
        case WM_TIMER:if(wp==9&&pending.valid()&&pending.wait_for(std::chrono::seconds(0))==std::future_status::ready){
            KillTimer(h,9);EnableWindow(get(Refresh),TRUE);auto latest=pending.get();
            if(latest.date<fx.date)throw Error("Received older exchange rates");
            fx=std::move(latest);
            HKEY key{};
            if(RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\Orosi\\Calculator",0,nullptr,0,KEY_SET_VALUE,nullptr,&key,nullptr)==ERROR_SUCCESS){
                RegSetValueExW(key,L"EcbXml",0,REG_BINARY,reinterpret_cast<const BYTE*>(fx.xml.data()),DWORD(fx.xml.size()));
                RegCloseKey(key);
            }
            if(mode==Convert&&cats.at(choice(Option))==9901)unitChoices();
        }return TRUE;
        case WM_HELP:help();return TRUE;
        case WM_SYSCOMMAND:
            if(wp==0x120){pinned=!pinned;SetWindowPos(h,pinned?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
                CheckMenuItem(GetSystemMenu(h,FALSE),0x120,MF_BYCOMMAND|(pinned?MF_CHECKED:MF_UNCHECKED));return TRUE;}
            if(wp==0x100){help();return TRUE;}
            if(wp==0x110){MessageBoxW(h,(L"Orosi Calculator · "+wide(backend())+L"\nBased on Carlo Bramini’s ReactOS Calc.\nOrosi Forma © Leeway Open Software").c_str(),L"Orosi Calculator",MB_OK);return TRUE;}break;
        case WM_CLOSE:EndDialog(h,0);return TRUE;
        }
        return FALSE;
    }
    void help(){MessageBoxW(h,L"Enter evaluates an expression. Standard performs chained arithmetic; Scientific uses precedence. Use pi, e, sqrt, cbrt, recip, sqr, cube, abs, sin, asin, sinh, asinh, cos, tan, ln, log, exp, int, frac, dms, degrees and factorial (!). Statistics: sum, mean, sd (sample), sdp (population); separate arguments with semicolons.\n\nProgrammer uses two’s-complement words. >> is arithmetic and >>> logical. Choose a bit to toggle. Graph up to four expressions separated by |. Examples: sin(x) | x^2 or y>=x. The result reports values at the center and detected zeros.\n\nChoose a history or memory entry to recall or delete it. Each list belongs to this session.",L"Orosi Calculator",MB_OK);}
public:
    ~Window(){if(accessibility)accessibility->Release();if(ui)DeleteObject(ui);if(display)DeleteObject(display);if(bg)DeleteObject(bg);if(digits)DeleteObject(digits);}
    int show(){return int(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(801),nullptr,proc,reinterpret_cast<LPARAM>(this)));}
};
}
int WINAPI wWinMain(HINSTANCE,HINSTANCE,LPWSTR,int){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_DATE_CLASSES|ICC_STANDARD_CLASSES};InitCommonControlsEx(&cc);
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 1;
    int code;
    {orosi::initialize();Window app;code=app.show();}
    CoUninitialize();return code;
}
