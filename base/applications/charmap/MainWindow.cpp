// Orosi Character Map. Main dialog derived from Ged Murphy's charmap_new.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <oleacc.h>
#include "MainWindow.h"

namespace {
enum { FontLabel=1100, TextLabel, Scope, Star, Search, Group, Subgroup, Charset, SearchLabel, GroupLabel, CharsetLabel, ScopeLabel, JumpLabel, Jump, JumpButton };
constexpr UINT About=0x100, Help=0x110, SystemTheme=0x120, LightTheme=0x130, DarkTheme=0x140;
constexpr DWORD MaxSaved=256;
const wchar_t* const savedNames[]={L"Favorites",L"Recent"};
void check(HRESULT hr) { if (FAILED(hr)) throw std::runtime_error("Windows operation failed"); }
}

CCharMapWindow::~CCharMapWindow() {
    if (uiFont) DeleteObject(uiFont);
    if (glyphFont) DeleteObject(glyphFont);
    if (previewFont) DeleteObject(previewFont);
    if (background) DeleteObject(background);
}
int CCharMapWindow::Create(HINSTANCE, int show) {
    cmdShow=show;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};
    if (!InitCommonControlsEx(&controls)) return 1;
    HMODULE rich=LoadLibraryW(L"riched20.dll");
    if (!rich) return 1;
    auto result=DoModal();
    FreeLibrary(rich);
    return result==IDOK ? 0 : 1;
}
std::wstring CCharMapWindow::value(int id) const {
    auto hwnd=item(id);
    std::wstring s(static_cast<size_t>(::GetWindowTextLengthW(hwnd))+1,L'\0');
    auto n=::GetWindowTextW(hwnd,&s[0],static_cast<int>(s.size()));
    s.resize(n);
    return s;
}
int CCharMapWindow::add(int id,const std::wstring& text,LPARAM data) {
    int i=static_cast<int>(send(id,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text.c_str())));
    if (i<0) throw std::bad_alloc();
    send(id,CB_SETITEMDATA,i,data);
    return i;
}
static std::wstring resource(UINT id) {
    wchar_t label[256]{};
    LoadStringW(GetModuleHandleW(nullptr),id,label,256);
    return label;
}

void CCharMapWindow::init() {
    ListView_SetExtendedListViewStyle(item(IDC_FONTMAP),LVS_EX_DOUBLEBUFFER);
    SetWindowSubclass(item(IDC_FONTMAP),gridProc,0,reinterpret_cast<DWORD_PTR>(this));
    if (SUCCEEDED(accessibility.CoCreateInstance(CLSID_AccPropServices,IID_IAccPropServices))) {
        accessibility->SetHwndPropStr(item(Subgroup),static_cast<DWORD>(OBJID_CLIENT),CHILDID_SELF,PROPID_ACC_NAME,L"Character subgroup");
        accessibility->SetHwndPropStr(item(IDC_DISPLAY),static_cast<DWORD>(OBJID_CLIENT),CHILDID_SELF,PROPID_ACC_DESCRIPTION,L"Selected glyph preview");
    }
    send(Search,EM_SETLIMITTEXT,128);
    send(Search,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Name, U+code, block or category"));
    add(Scope,L"All characters"); add(Scope,L"Favorites"); add(Scope,L"Recently used");
    static const wchar_t* const groupLabels[]={L"All",L"Unicode block",L"General category",L"Ideographs by radical",
        L"Traditional Chinese by Bopomofo",L"Simplified Chinese by Pinyin",L"Korean Hanja by Hangul",
        L"Japanese kanji by Hiragana",L"Japanese kanji by radical",L"Japanese Shift-JIS subrange"};
    for (auto label:groupLabels) add(Group,label);
    send(Jump,EM_SETLIMITTEXT,8);
    add(Charset,resource(3011));
    static const UINT pages[]={437,720,737,775,850,852,855,857,862,866,874,932,936,949,950,1250,1251,1252,1253,1254,1255,1256,1257,1258,1361};
    for (UINT page:pages) {
        CPINFOEXW info{};
        if (GetCPInfoExW(page,0,&info)) add(Charset,info.CodePageName,page);
    }
    static const int combos[]={Scope,Group,Charset};
    for (int id:combos) send(id,CB_SETCURSEL,0);
    send(IDC_TEXTBOX,EM_SETEVENTMASK,0,ENM_CHANGE);
    send(IDC_TEXTBOX,EM_EXLIMITTEXT,0,65535);
    std::wstring profile=L"Software\\Orosi\\Character Map";
    wchar_t id[33]{};
    if (GetEnvironmentVariableW(L"OROSI_CHARMAP_PROFILE",id,33)==32 &&
        wcsspn(id,L"0123456789abcdef")==32) profile+=std::wstring(L"\\")+id;
    if (settings.Create(HKEY_CURRENT_USER,profile.c_str(),nullptr,0,KEY_QUERY_VALUE|KEY_SET_VALUE)==ERROR_SUCCESS) {
        favorites=readCollection(0); recent=readCollection(1);
    }
    ATL::CRegKey legacy;
    if (profile==L"Software\\Orosi\\Character Map")
        legacy.Open(HKEY_CURRENT_USER,L"Software\\Microsoft\\CharMap",KEY_QUERY_VALUE);
    DWORD advanced=0, page=0;
    if (legacy) legacy.QueryDWORDValue(L"Advanced",advanced);
    if (settings) {
        DWORD savedAdvanced=0;
        if (settings.QueryDWORDValue(L"Advanced",savedAdvanced)==ERROR_SUCCESS) advanced=savedAdvanced;
        settings.QueryDWORDValue(L"CodePage",page);
        settings.QueryDWORDValue(L"Appearance",appearance);
        if (appearance>2) appearance=0;
    }
    for (int i=0;i<send(Charset,CB_GETCOUNT);++i)
        if (static_cast<DWORD>(send(Charset,CB_GETITEMDATA,i))==page) { send(Charset,CB_SETCURSEL,i); break; }
    send(IDC_CHECK_ADVANCED,BM_SETCHECK,advanced?BST_CHECKED:BST_UNCHECKED);
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&factory.p)));
    check(factory->GetSystemFontCollection(&fonts));
    wchar_t locale[LOCALE_NAME_MAX_LENGTH]=L"en-US";
    GetUserDefaultLocaleName(locale,LOCALE_NAME_MAX_LENGTH);
    for (UINT32 i=0;i<fonts->GetFontFamilyCount();++i) {
        ATL::CComPtr<IDWriteFontFamily> f;
        ATL::CComPtr<IDWriteLocalizedStrings> names;
        check(fonts->GetFontFamily(i,&f)); check(f->GetFamilyNames(&names));
        UINT32 index=0,length=0; BOOL found=FALSE;
        names->FindLocaleName(locale,&index,&found);
        if (!found) names->FindLocaleName(L"en-US",&index,&found);
        if (!found) index=0;
        check(names->GetStringLength(index,&length));
        if (length>1024) continue;
        std::wstring label(length+1,L'\0');
        check(names->GetString(index,&label[0],length+1));
        label.resize(length);
        add(IDC_FONTCOMBO,label,i);
    }
    wchar_t preferred[1025]=L"Segoe UI"; ULONG count=1025;
    if (!settings || settings.QueryStringValue(L"Font",preferred,&count)!=ERROR_SUCCESS) {
        count=1025;
        if (!legacy || legacy.QueryStringValue(L"Font",preferred,&count)!=ERROR_SUCCESS)
            wcscpy_s(preferred,L"Segoe UI");
    }
    int pos=static_cast<int>(send(IDC_FONTCOMBO,CB_FINDSTRINGEXACT,static_cast<WPARAM>(-1),reinterpret_cast<LPARAM>(preferred)));
    send(IDC_FONTCOMBO,CB_SETCURSEL,std::max(0,pos));
    HDC dc=::GetDC(m_hWnd); dpi=GetDeviceCaps(dc,LOGPIXELSY); ::ReleaseDC(m_hWnd,dc);
    auto getDpi=reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"),"GetDpiForWindow"));
    if (getDpi) dpi=getDpi(m_hWnd);
    auto menu=GetSystemMenu(FALSE);
    wchar_t about[128]=L"About";
    LoadStringW(GetModuleHandleW(nullptr),IDS_ABOUT,about,128);
    ::AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    ::AppendMenuW(menu,MF_STRING,Help,(resource(3012)+L" (F1)").c_str());
    ::AppendMenuW(menu,MF_STRING,About,about);
    HMENU modes=::CreatePopupMenu();
    if (modes) {
        ::AppendMenuW(modes,MF_STRING,SystemTheme,L"System");
        ::AppendMenuW(modes,MF_STRING,LightTheme,L"Light");
        ::AppendMenuW(modes,MF_STRING,DarkTheme,L"Dark");
        if (!::AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(modes),L"Appearance")) ::DestroyMenu(modes);
    }
    SendMessage(WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_ICON))));
    RECT bounds{};
    MONITORINFO monitor{sizeof(monitor)};
    if (GetWindowRect(&bounds) && GetMonitorInfoW(MonitorFromWindow(m_hWnd,MONITOR_DEFAULTTONEAREST),&monitor)) {
        auto area=monitor.rcWork;
        auto width=std::min(bounds.right-bounds.left,area.right-area.left);
        auto height=std::min(bounds.bottom-bounds.top,area.bottom-area.top);
        SetWindowPos(nullptr,std::max(area.left,std::min(bounds.left,area.right-width)),
            std::max(area.top,std::min(bounds.top,area.bottom-height)),width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    }
    ready=true;
    groups(); theme(); layout(); fontChanged();
    ::EnableWindow(item(IDC_COPY),FALSE);
    if (cmdShow==SW_SHOWMINIMIZED || cmdShow==SW_SHOWMAXIMIZED) ShowWindow(cmdShow);
}
void CCharMapWindow::layout() {
    if (!ready) return;
    RECT rc{}; GetClientRect(&rc);
    auto px=[this](int n){return MulDiv(n,dpi,96);};
    int w=MulDiv(rc.right,96,dpi), h=MulDiv(rc.bottom,96,dpi);
    auto place=[&](int id,int x,int y,int width,int height) {
        ::MoveWindow(item(id),px(x),px(y),px(std::max(1,width)),px(std::max(1,height)),TRUE);
    };
    bool adv=send(IDC_CHECK_ADVANCED,BM_GETCHECK)==BST_CHECKED;
    int split=w/2;
    place(FontLabel,12,10,80,20); place(IDC_FONTCOMBO,96,6,split-100,260);
    place(ScopeLabel,split+8,10,80,20); place(Scope,split+90,6,w-split-102,170);
    place(IDC_CHECK_ADVANCED,12,40,split-20,23); place(Star,w-150,38,138,26);
    static const int advanced[]={SearchLabel,Search,GroupLabel,Group,Subgroup,CharsetLabel,Charset,JumpLabel,Jump,JumpButton};
    for (int id:advanced)
        ::ShowWindow(item(id),adv?SW_SHOWNA:SW_HIDE);
    if (adv) {
        place(SearchLabel,12,77,80,20); place(Search,96,72,split-100,25);
        place(CharsetLabel,split+8,77,92,20); place(Charset,split+100,72,w-split-112,260);
        place(GroupLabel,12,107,80,20); place(Group,96,102,split-100,150);
        place(Subgroup,split+8,102,w-split-20,260);
        place(JumpLabel,12,139,108,20); place(Jump,120,134,98,25); place(JumpButton,226,133,52,27);
    }
    int top=adv?168:76;
    place(IDC_FONTMAP,12,top,w-24,h-top-124);
    place(IDC_DISPLAY,12,h-114,78,64); place(IDD_STATUSBAR,102,h-104,w-114,58);
    place(TextLabel,12,h-36,120,26); place(IDC_TEXTBOX,136,h-39,w-324,27);
    place(IDC_SELECT,w-180,h-40,80,28); place(IDC_COPY,w-92,h-40,80,28);
}
void CCharMapWindow::theme() {
    DWORD light=1,bytes=sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes);
    HIGHCONTRASTW hc{sizeof(hc)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0);
    dark=(appearance==2 || (!appearance && !light)) && !(hc.dwFlags&HCF_HIGHCONTRASTON);
    CheckMenuRadioItem(GetSystemMenu(FALSE),SystemTheme,DarkTheme,SystemTheme+appearance*16,MF_BYCOMMAND);
    BOOL mode=dark;
    DwmSetWindowAttribute(m_hWnd,20,&mode,sizeof(mode));
    if (background) DeleteObject(background);
    background=CreateSolidBrush(dark?RGB(32,32,32):GetSysColor(COLOR_3DFACE));
    COLORREF bg=dark?RGB(32,32,32):GetSysColor(COLOR_WINDOW);
    COLORREF fg=dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT);
    ListView_SetBkColor(item(IDC_FONTMAP),bg);
    ListView_SetTextBkColor(item(IDC_FONTMAP),bg);
    ListView_SetTextColor(item(IDC_FONTMAP),fg);
    send(IDC_TEXTBOX,EM_SETBKGNDCOLOR,0,bg);
    CHARFORMAT2W cf{}; cf.cbSize=sizeof(cf); cf.dwMask=CFM_COLOR; cf.crTextColor=fg;
    send(IDC_TEXTBOX,EM_SETCHARFORMAT,SCF_ALL,reinterpret_cast<LPARAM>(&cf));
    static const int themed[]={IDC_FONTMAP,IDC_SELECT,IDC_COPY,IDC_CHECK_ADVANCED,JumpButton,Star,Scope,Group,Subgroup,Charset,IDC_FONTCOMBO};
    for (int id:themed)
        SetWindowTheme(item(id),dark?L"DarkMode_Explorer":L"Explorer",nullptr);
    RedrawWindow(nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void CCharMapWindow::scaleFonts() {
    auto make=[&](int points){ return CreateFontW(-MulDiv(points,dpi,72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
        DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,family.c_str()); };
    HFONT ui=CreateFontW(-MulDiv(9,dpi,72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    if (!ui) throw std::bad_alloc();
    for (auto child=::GetWindow(m_hWnd,GW_CHILD);child;child=::GetWindow(child,GW_HWNDNEXT)) {
        int id=::GetDlgCtrlID(child);
        if (id!=IDC_FONTMAP && id!=IDC_DISPLAY && id!=IDC_TEXTBOX)
            ::SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(ui),TRUE);
    }
    if (uiFont) DeleteObject(uiFont);
    uiFont=ui;
    HFONT g=make(18), p=make(35);
    if (!g || !p) { if (g) DeleteObject(g); if (p) DeleteObject(p); throw std::bad_alloc(); }
    send(IDC_FONTMAP,WM_SETFONT,reinterpret_cast<WPARAM>(g),TRUE);
    send(IDC_DISPLAY,WM_SETFONT,reinterpret_cast<WPARAM>(p),TRUE);
    if (glyphFont) DeleteObject(glyphFont);
    if (previewFont) DeleteObject(previewFont);
    glyphFont=g; previewFont=p;
    ListView_SetIconSpacing(item(IDC_FONTMAP),MulDiv(54,dpi,96),MulDiv(48,dpi,96));
}
void CCharMapWindow::fontChanged() {
    auto idx=choice(IDC_FONTCOMBO);
    if (idx<0) throw std::runtime_error("No installed fonts");
    ATL::CComPtr<IDWriteFontFamily> f;
    ATL::CComPtr<IDWriteFont> font;
    ATL::CComPtr<IDWriteFontFace> face;
    check(fonts->GetFontFamily(static_cast<UINT32>(send(IDC_FONTCOMBO,CB_GETITEMDATA,idx)),&f));
    check(f->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL,DWRITE_FONT_STRETCH_NORMAL,DWRITE_FONT_STYLE_NORMAL,&font));
    check(font->CreateFontFace(&face));
    all=coverage(face); family=value(IDC_FONTCOMBO);
    scaleFonts(); filter();
    if (settings) settings.SetStringValue(L"Font",family.c_str());
}
void CCharMapWindow::groups() {
    send(Subgroup,CB_RESETCONTENT); add(Subgroup,resource(3010));
    int group=choice(Group);
    for (auto& s:catalog.groups(group)) add(Subgroup,s);
    send(Subgroup,CB_SETCURSEL,0); ::EnableWindow(item(Subgroup),group!=0);
}
int CCharMapWindow::selected() const {
    int i=ListView_GetNextItem(item(IDC_FONTMAP),-1,LVNI_SELECTED);
    return i>=0 && static_cast<size_t>(i)<shown.size()?i:-1;
}
void CCharMapWindow::filter() {
    if (pendingSearch) { KillTimer(1); pendingSearch=false; }
    int previous=selected(); UINT32 cp=previous<0?UINT_MAX:shown[previous];
    bool adv=send(IDC_CHECK_ADVANCED,BM_GETCHECK)==BST_CHECKED;
    auto q=adv?fold(value(Search)):L"";
    int scope=choice(Scope), group=adv?choice(Group):0;
    UINT page=adv?static_cast<UINT>(send(Charset,CB_GETITEMDATA,choice(Charset))):0;
    auto sub=choice(Subgroup)>0?value(Subgroup):L"";
    std::vector<UINT32> result;
    for (auto c:scope==1?favorites:scope==2?recent:all) {
        if (scope && !std::binary_search(all.begin(),all.end(),c)) continue;
        if (!catalog.inGroup(c,group,sub)) continue;
        if (inCodePage(c,page)) result.push_back(c);
    }
    catalog.search(result,q);
    rebuilding=true; shown.swap(result); hot=-1;
    auto grid=item(IDC_FONTMAP);
    ListView_SetItemState(grid,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
    ListView_SetItemCountEx(grid,static_cast<int>(shown.size()),0);
    if (!shown.empty()) {
        auto it=std::find(shown.begin(),shown.end(),cp);
        int i=it==shown.end()?0:static_cast<int>(it-shown.begin());
        ListView_SetItemState(grid,i,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        ListView_EnsureVisible(grid,i,FALSE);
    }
    ::InvalidateRect(grid,nullptr,TRUE);
    rebuilding=false; preview();

}
void CCharMapWindow::preview() {
    int i=selected();
    wchar_t counts[48];
    swprintf_s(counts,_countof(counts),L"%u / %u glyphs",static_cast<unsigned>(shown.size()),static_cast<unsigned>(all.size()));
    std::wstring desc=counts;
    std::wstring ch;
    bool marked=false;
    if (i>=0) {
        auto cp=shown[i]; ch=glyph(cp);
        desc=code(cp)+L"  "+catalog.name(cp)+L"\r\n"+catalog.blocks.lookup(cp)+L"  ·  "+catalog.category(cp)+L"  ·  "+desc;
        if (cp>=0xa0 && inCodePage(cp,GetACP())) {
            char bytes[8]{};
            if (WideCharToMultiByte(GetACP(),0,ch.data(),static_cast<int>(ch.size()),bytes,8,nullptr,nullptr)==1)
                { wchar_t alt[8]; swprintf_s(alt,_countof(alt),L"%u",static_cast<unsigned>(static_cast<unsigned char>(bytes[0]))); desc+=std::wstring(L"  ·  Alt+0")+alt; }
        }
        marked=std::find(favorites.begin(),favorites.end(),cp)!=favorites.end();
    }
    SetDlgItemTextW(IDC_DISPLAY,ch.c_str()); SetDlgItemTextW(IDD_STATUSBAR,desc.c_str());
    if (accessibility) {
        accessibility->SetHwndPropStr(item(IDC_FONTMAP),static_cast<DWORD>(OBJID_CLIENT),CHILDID_SELF,PROPID_ACC_DESCRIPTION,desc.c_str());
        NotifyWinEvent(EVENT_OBJECT_DESCRIPTIONCHANGE,item(IDC_FONTMAP),OBJID_CLIENT,CHILDID_SELF);
    }
    NotifyWinEvent(EVENT_OBJECT_NAMECHANGE,item(IDD_STATUSBAR),OBJID_CLIENT,CHILDID_SELF);
    SetDlgItemTextW(Star,marked?L"Remove &favorite":L"Add &favorite");
    ::EnableWindow(item(IDC_SELECT),i>=0); ::EnableWindow(item(Star),i>=0);
}
std::vector<UINT32> CCharMapWindow::readCollection(int kind) {
    UINT32 buf[MaxSaved]={};
    ULONG bytes=sizeof(buf);
    std::vector<UINT32> v;
    if (settings && settings.QueryBinaryValue(savedNames[kind],buf,&bytes)==ERROR_SUCCESS && bytes%4==0) {
        for (size_t i=0;i<bytes/4 && v.size()<(kind?64:MaxSaved);++i)
            if (buf[i]>=32 && !glyph(buf[i]).empty() && std::find(v.begin(),v.end(),buf[i])==v.end())
                v.push_back(buf[i]);
    }
    return v;
}
bool CCharMapWindow::changeCollection(int kind,UINT32 cp,bool addPoint) {
    ATL::CHandle lock(CreateMutexW(nullptr,FALSE,L"Local\\Orosi.CharacterMap.Collections"));
    DWORD wait=lock?WaitForSingleObject(lock,500):WAIT_FAILED;
    if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) return false;
    struct Unlock {
        HANDLE handle;
        ~Unlock() { ReleaseMutex(handle); }
    } unlock{lock};
    auto& local=kind?recent:favorites;
    auto list=settings?readCollection(kind):local;
    list.erase(std::remove(list.begin(),list.end(),cp),list.end());
    if (addPoint) {
        if (!kind && list.size()>=MaxSaved) return false;
        if (kind) list.insert(list.begin(),cp);
        else list.push_back(cp);
        if (kind && list.size()>64) list.resize(64);
    }
    bool saved=settings && settings.SetBinaryValue(savedNames[kind],list.data(),static_cast<ULONG>(list.size()*4))==ERROR_SUCCESS;
    local.swap(list);
    return saved;
}
void CCharMapWindow::favorite() {
    if (pendingSearch) filter();
    int i=selected(); if (i<0) return;
    auto cp=shown[i];
    auto it=std::find(favorites.begin(),favorites.end(),cp);
    if (!changeCollection(0,cp,it==favorites.end()))
        MessageBoxW(L"Could not save favorites. The collection holds up to 256 characters.",L"Favorites",MB_ICONWARNING);
    filter();
}
void CCharMapWindow::jump() {
    if (pendingSearch) filter();
    auto s=fold(value(Jump));
    if (s.rfind(L"U+",0)==0 || s.rfind(L"0X",0)==0) s.erase(0,2);
    if (!s.empty() && s.size()<=6 && s.find_first_not_of(L"0123456789ABCDEF")==s.npos) {
        auto cp=wcstoul(s.c_str(),nullptr,16);
        auto it=std::find(shown.begin(),shown.end(),cp);
        if (it!=shown.end()) {
            auto grid=item(IDC_FONTMAP);
            auto i=static_cast<int>(it-shown.begin());
            ListView_SetItemState(grid,i,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_EnsureVisible(grid,i,FALSE); ::SetFocus(grid); return;
        }
    }
    SetDlgItemTextW(IDD_STATUSBAR,L"Code point unavailable in the current view.");
    MessageBeep(MB_ICONINFORMATION);
}
void CCharMapWindow::insert() {
    if (pendingSearch) filter();
    int i=selected(); if (i<0) return;
    auto cp=shown[i]; auto ch=glyph(cp);
    CHARRANGE selection{}; send(IDC_TEXTBOX,EM_EXGETSEL,0,reinterpret_cast<LPARAM>(&selection));
    if (::GetWindowTextLengthW(item(IDC_TEXTBOX))-(selection.cpMax-selection.cpMin)+ch.size()>65535) {
        MessageBeep(MB_ICONWARNING); return;
    }
    CHARFORMAT2W format{}; format.cbSize=sizeof(format); format.dwMask=CFM_FACE;
    wcsncpy_s(format.szFaceName,_countof(format.szFaceName),family.c_str(),_TRUNCATE);
    send(IDC_TEXTBOX,EM_SETCHARFORMAT,SCF_SELECTION,reinterpret_cast<LPARAM>(&format));
    send(IDC_TEXTBOX,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(ch.c_str()));
    if (!changeCollection(1,cp,true))
        SetDlgItemTextW(IDD_STATUSBAR,L"Character inserted. Recent history could not be saved.");
    if (choice(Scope)==2) filter();
}
void CCharMapWindow::copy() {
    if (!::GetWindowTextLengthW(item(IDC_TEXTBOX))) return;
    CHARRANGE previous{}; send(IDC_TEXTBOX,EM_EXGETSEL,0,reinterpret_cast<LPARAM>(&previous));
    DWORD sequence=GetClipboardSequenceNumber();
    send(IDC_TEXTBOX,EM_SETSEL,0,-1); send(IDC_TEXTBOX,WM_COPY);
    send(IDC_TEXTBOX,EM_EXSETSEL,0,reinterpret_cast<LPARAM>(&previous));
    if (sequence==GetClipboardSequenceNumber())
        SetDlgItemTextW(IDD_STATUSBAR,L"Clipboard unavailable. Try Copy again.");
}
void CCharMapWindow::help() {
    MessageBoxW(L"Choose a font and browse with the arrow keys. Double-click a glyph or press Enter in the grid to insert it. Copy transfers the composed text and its formatting.\n\nAdvanced view filters by name, U+1F600, block, category or character set. Collections show favorites or recent characters covered by the selected font.\n\nUse Tab and Shift+Tab to move between controls.",L"Orosi Character Map Help",MB_OK);
}
LRESULT CCharMapWindow::customDraw(LPNMLVCUSTOMDRAW cd) {
    if (cd->nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (cd->nmcd.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    int i=static_cast<int>(cd->nmcd.dwItemSpec);
    if (i<0 || static_cast<size_t>(i)>=shown.size()) return CDRF_DODEFAULT;
    auto grid=item(IDC_FONTMAP);
    RECT rc{};
    if (!ListView_GetItemRect(grid,i,&rc,LVIR_BOUNDS)) return CDRF_DODEFAULT;
    HDC dc=cd->nmcd.hdc;
    bool sel=(ListView_GetItemState(grid,i,LVIS_SELECTED)&LVIS_SELECTED)!=0;
    bool hover=(i==hot) && !sel;
    COLORREF bg=dark?RGB(32,32,32):GetSysColor(COLOR_WINDOW);
    COLORREF text=sel?GetSysColor(COLOR_HIGHLIGHTTEXT):(dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT));
    COLORREF fill=sel?GetSysColor(COLOR_HIGHLIGHT):hover?(dark?RGB(60,60,60):RGB(0xE8,0xE8,0xE8)):bg;
    HBRUSH brush=CreateSolidBrush(fill);
    FillRect(dc,&rc,brush); DeleteObject(brush);
    if (sel) {
        HBRUSH edge=CreateSolidBrush(dark?RGB(255,255,255):GetSysColor(COLOR_HIGHLIGHT));
        RECT f=rc;
        for (int k=0;k<2;++k) { FrameRect(dc,&f,edge); InflateRect(&f,-1,-1); }
        DeleteObject(edge);
    }
    int oldMode=SetBkMode(dc,TRANSPARENT);
    COLORREF oldText=SetTextColor(dc,text);
    HFONT old=static_cast<HFONT>(SelectObject(dc,glyphFont));
    auto s=glyph(shown[i]);
    DrawTextW(dc,s.c_str(),static_cast<int>(s.size()),&rc,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    SelectObject(dc,old); SetTextColor(dc,oldText); SetBkMode(dc,oldMode);
    if ((ListView_GetItemState(grid,i,LVIS_FOCUSED)&LVIS_FOCUSED) && GetFocus()==grid) {
        RECT fr=rc; InflateRect(&fr,-2,-2); DrawFocusRect(dc,&fr);
    }
    return CDRF_SKIPDEFAULT;
}
void CCharMapWindow::track(int itemIdx) {
    if (itemIdx==hot) return;
    auto grid=item(IDC_FONTMAP);
    RECT rc{};
    if (hot>=0 && static_cast<size_t>(hot)<shown.size() && ListView_GetItemRect(grid,hot,&rc,LVIR_BOUNDS))
        ::InvalidateRect(grid,&rc,FALSE);
    hot=itemIdx;
    if (hot>=0 && static_cast<size_t>(hot)<shown.size() && ListView_GetItemRect(grid,hot,&rc,LVIR_BOUNDS))
        ::InvalidateRect(grid,&rc,FALSE);
}
LRESULT CALLBACK CCharMapWindow::gridProc(HWND h,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR ref) {
    auto self=reinterpret_cast<CCharMapWindow*>(ref);
    switch (msg) {
    case WM_MOUSEMOVE: {
        LVHITTESTINFO ht{};
        ht.pt.x=static_cast<short>(LOWORD(l)); ht.pt.y=static_cast<short>(HIWORD(l));
        self->track(ListView_HitTest(h,&ht));
        TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};
        TrackMouseEvent(&tme);
        break;
    }
    case WM_MOUSEWHEEL:
    case WM_VSCROLL:
    case WM_HSCROLL: {
        LRESULT r=DefSubclassProc(h,msg,w,l);
        POINT pt; ::GetCursorPos(&pt); ::ScreenToClient(h,&pt);
        RECT cr; ::GetClientRect(h,&cr);
        LVHITTESTINFO ht{}; ht.pt=pt;
        self->track(PtInRect(&cr,pt)?ListView_HitTest(h,&ht):-1);
        return r;
    }
    case WM_MOUSELEAVE: self->track(-1); break;
    case WM_NCDESTROY: RemoveWindowSubclass(h,gridProc,0); break;
    }
    return DefSubclassProc(h,msg,w,l);
}
LRESULT CCharMapWindow::dispatch(UINT msg,WPARAM w,LPARAM l,BOOL& handled) {
    try {
        switch (msg) {
        case WM_INITDIALOG: init(); return TRUE;
        case WM_SIZE: layout(); return 0;
        case WM_GETMINMAXINFO: {
            auto m=reinterpret_cast<MINMAXINFO*>(l);
            m->ptMinTrackSize={MulDiv(584,dpi,96),MulDiv(420,dpi,96)}; return 0;
        }
        case WM_DPICHANGED: {
            dpi=HIWORD(w); auto r=reinterpret_cast<RECT*>(l);
            SetWindowPos(nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            if (ready) {scaleFonts(); layout();} return 0;
        }
        case WM_SETTINGCHANGE: if (ready) theme(); break;
        case WM_CTLCOLORDLG: case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
            if (dark) {
                HDC dc=reinterpret_cast<HDC>(w); SetTextColor(dc,RGB(245,245,245)); SetBkColor(dc,RGB(32,32,32));
                return reinterpret_cast<LRESULT>(background);
            }
            break;
        case WM_TIMER:
            if (w==1 && pendingSearch) {filter(); return 0;} break;
        case WM_HELP: help(); return TRUE;
        case WM_SYSCOMMAND:
            if (w==About) {
                MessageBoxW(L"Orosi Character Map\nUnicode 17.0\nContains code from the Character Map by Ged Murphy (GPL).\nOrosi Forma © Leeway Open Software\nGPLv3 with additional icon terms under section 7(b) and (e).",L"Orosi Character Map",MB_OK); return 0;
            }
            if (w==Help) {help();return 0;}
            if (w==SystemTheme || w==LightTheme || w==DarkTheme) {
                appearance=static_cast<DWORD>((w-SystemTheme)/16);
                if (settings) settings.SetDWORDValue(L"Appearance",appearance);
                theme(); return 0;
            }
            break;
        case WM_CLOSE: EndDialog(IDOK); return 0;
        case WM_COMMAND: {
            int id=LOWORD(w),event=HIWORD(w);
            if (id==IDCANCEL) {EndDialog(IDOK);return 0;}
            if (!ready) break;
            if (id==IDC_TEXTBOX && event==EN_CHANGE) {
                ::EnableWindow(item(IDC_COPY),::GetWindowTextLengthW(item(IDC_TEXTBOX))>0); return 0;
            }
            if (id==Search && event==EN_CHANGE) {
                pendingSearch=true; if (!SetTimer(1,150)) filter(); return 0;
            }
            if (event==CBN_SELCHANGE) {
                if (id==IDC_FONTCOMBO) fontChanged();
                else {
                    if (id==Group) groups();
                    if (id==Charset && settings) settings.SetDWORDValue(L"CodePage",static_cast<DWORD>(send(Charset,CB_GETITEMDATA,choice(Charset))));
                    if (id==Scope && settings) { favorites=readCollection(0); recent=readCollection(1); }
                    filter();
                }
                return 0;
            }
            if (event==BN_CLICKED) {
                switch(id) {
                case IDC_CHECK_ADVANCED:
                    if (settings) settings.SetDWORDValue(L"Advanced",send(IDC_CHECK_ADVANCED,BM_GETCHECK)==BST_CHECKED);
                    layout(); filter(); return 0;
                case JumpButton: jump(); return 0;
                case IDC_SELECT: case IDOK:
                    if (::GetFocus()==item(Jump)) jump();
                    else insert();
                    return 0;
                case IDC_COPY: copy(); return 0;
                case Star: favorite(); return 0;
                }
            }
            break;
        }
        case WM_NOTIFY: {
            auto hdr=reinterpret_cast<NMHDR*>(l);
            if (hdr->idFrom!=IDC_FONTMAP) break;
            switch(hdr->code) {
            case NM_CUSTOMDRAW: return customDraw(reinterpret_cast<LPNMLVCUSTOMDRAW>(l));
            case LVN_GETDISPINFOW: {
                auto& info=reinterpret_cast<NMLVDISPINFOW*>(l)->item;
                if ((info.mask&LVIF_TEXT) && info.pszText && info.cchTextMax>0 &&
                    info.iItem>=0 && static_cast<size_t>(info.iItem)<shown.size()) {
                    auto s=glyph(shown[info.iItem]); wcsncpy_s(info.pszText,info.cchTextMax,s.c_str(),_TRUNCATE);
                }
                return 0;
            }
            case LVN_GETINFOTIPW: {
                auto tip=reinterpret_cast<NMLVGETINFOTIPW*>(l);
                if (tip->iItem>=0 && static_cast<size_t>(tip->iItem)<shown.size()) {
                    auto cp=shown[tip->iItem];
                    auto s=code(cp)+L"  "+catalog.name(cp);
                    wcsncpy_s(tip->pszText,tip->cchTextMax,s.c_str(),_TRUNCATE);
                }
                return 0;
            }
            case LVN_ITEMCHANGED: {
                auto nlv=reinterpret_cast<NMLISTVIEW*>(l);
                if ((nlv->uChanged&LVIF_STATE) && ((nlv->uOldState^nlv->uNewState)&LVIS_SELECTED) && nlv->iItem>=0) {
                    RECT rc{};
                    if (ListView_GetItemRect(item(IDC_FONTMAP),nlv->iItem,&rc,LVIR_BOUNDS))
                        ::InvalidateRect(item(IDC_FONTMAP),&rc,FALSE);
                }
                if (!rebuilding) preview();
                return 0;
            }
            case NM_DBLCLK:
                if (reinterpret_cast<NMITEMACTIVATE*>(l)->iItem>=0) insert();
                return 0;
            case NM_RETURN: insert(); return 0;
            }
            break;
        }
        }
    } catch (const std::exception& e) {
        ::MessageBoxA(m_hWnd,e.what(),"Orosi Character Map",MB_ICONERROR); EndDialog(IDCANCEL); return 0;
    }
    handled=FALSE; return 0;
}
