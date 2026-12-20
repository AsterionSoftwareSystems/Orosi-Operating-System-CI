// Orosi: Performance Monitor's dialogs with the Windows 11 layout: Add Counters (objects that expand into their
// counters, instances, search, the added list grouped by object, Show description from the counter's explain text)
// and the Performance Monitor Properties sheet (General, Source, Data, Graph, Appearance). Language: C++20.
#include "perfmon.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <cwchar>
#include <cwctype>
namespace orosi::perfmon {
namespace {
enum AddId{AcComputer=901,AcBrowse,AcObjects,AcInstances,AcSearchText,AcSearch,AcAdd,AcAdded,AcRemove,AcDescribe,AcDescLabel,AcDescText};

std::vector<Text> multi(const std::vector<wchar_t>& b){std::vector<Text> out;for(size_t i=0;i<b.size()&&b[i];){Text s(&b[i]);i+=s.size()+1;out.push_back(std::move(s));}return out;}
std::vector<Text> objectsOf(){
    DWORD n=0;auto s=PdhEnumObjectsW(nullptr,nullptr,nullptr,&n,PERF_DETAIL_WIZARD,TRUE);
    if(s!=PDH_MORE_DATA&&s!=ERROR_SUCCESS)return {};
    std::vector<wchar_t> b(n+2);if(PdhEnumObjectsW(nullptr,nullptr,b.data(),&n,PERF_DETAIL_WIZARD,FALSE)!=ERROR_SUCCESS)return {};
    auto out=multi(b);std::sort(out.begin(),out.end(),[](const Text& a,const Text& c){return _wcsicmp(a.c_str(),c.c_str())<0;});return out;
}
void itemsOf(const Text& object,std::vector<Text>& counters,std::vector<Text>& instances){
    counters.clear();instances.clear();DWORD nc=0,ni=0;
    auto s=PdhEnumObjectItemsW(nullptr,nullptr,object.c_str(),nullptr,&nc,nullptr,&ni,PERF_DETAIL_WIZARD,0);
    if(s!=PDH_MORE_DATA&&s!=ERROR_SUCCESS)return;
    std::vector<wchar_t> c(nc+2),i(ni+2);
    if(PdhEnumObjectItemsW(nullptr,nullptr,object.c_str(),c.data(),&nc,ni?i.data():nullptr,&ni,PERF_DETAIL_WIZARD,0)!=ERROR_SUCCESS)return;
    counters=multi(c);instances=multi(i);
    std::sort(counters.begin(),counters.end(),[](const Text& a,const Text& b){return _wcsicmp(a.c_str(),b.c_str())<0;});
    // _Total first, as Windows lists it
    std::stable_sort(instances.begin(),instances.end(),[](const Text& a,const Text& b){bool ta=a==L"_Total",tb=b==L"_Total";if(ta!=tb)return ta;return _wcsicmp(a.c_str(),b.c_str())<0;});
}
// The explain text of a counter (Help table), through a short-lived query.
Text explainOf(const Text& object,const Text& instance,const Text& counter){
    PDH_HQUERY q{};if(PdhOpenQueryW(nullptr,0,&q)!=ERROR_SUCCESS)return {};
    Text path=L"\\"+object+(instance.empty()?Text():L"("+instance+L")")+L"\\"+counter;PDH_HCOUNTER h{};Text out;
    if(PdhAddCounterW(q,path.c_str(),0,&h)==ERROR_SUCCESS){DWORD size=0;PdhGetCounterInfoW(h,TRUE,&size,nullptr);
        if(size>=sizeof(PDH_COUNTER_INFO_W)){std::vector<BYTE> b(size);auto info=reinterpret_cast<PPDH_COUNTER_INFO_W>(b.data());
            if(PdhGetCounterInfoW(h,TRUE,&size,info)==ERROR_SUCCESS&&info->szExplainText)out=info->szExplainText;}}
    PdhCloseQuery(q);return out;
}

// ---------------------------------------------------------------------------------------------------------
// Add Counters
struct Row{bool object;size_t index;Text counter;};   // a line of the object list: an object, or one of its counters
struct Picker{
    Chart& chart;std::vector<Text> objects;std::vector<Row> rows;std::ptrdiff_t expanded=-1;std::vector<Text> counters,instances;size_t instancesOf=size_t(-1);
    std::vector<Series> pending;HFONT bold{};bool described=false;int baseHeight=0;
};
Picker* pickerOf(HWND h){return reinterpret_cast<Picker*>(GetWindowLongPtrW(h,DWLP_USER));}
void fillRows(HWND h,Picker& p,size_t keepTop){
    HWND list=GetDlgItem(h,AcObjects);SendMessageW(list,WM_SETREDRAW,FALSE,0);SendMessageW(list,LB_RESETCONTENT,0,0);p.rows.clear();
    for(size_t i=0;i<p.objects.size();++i){p.rows.push_back({true,i,{}});SendMessageW(list,LB_ADDSTRING,0,LPARAM(p.objects[i].c_str()));
        if(std::ptrdiff_t(i)==p.expanded)for(auto& c:p.counters){p.rows.push_back({false,i,c});SendMessageW(list,LB_ADDSTRING,0,LPARAM(c.c_str()));}}
    SendMessageW(list,LB_SETTOPINDEX,keepTop,0);SendMessageW(list,WM_SETREDRAW,TRUE,0);InvalidateRect(list,nullptr,TRUE);
}
void showInstances(HWND h,Picker& p,size_t object){
    if(p.instancesOf==object)return;p.instancesOf=object;std::vector<Text> counters;itemsOf(p.objects[object],counters,p.instances);
    HWND list=GetDlgItem(h,AcInstances);SendMessageW(list,LB_RESETCONTENT,0,0);
    if(!p.instances.empty()){for(size_t i=0;i<p.instances.size();++i){
            SendMessageW(list,LB_ADDSTRING,0,LPARAM(p.instances[i].c_str()));
            if(i==0&&p.instances[0]==L"_Total")SendMessageW(list,LB_ADDSTRING,0,LPARAM(L"<All instances>"));}
        if(p.instances[0]!=L"_Total")SendMessageW(list,LB_INSERTSTRING,0,LPARAM(L"<All instances>"));
        SendMessageW(list,LB_SETSEL,TRUE,0);}
    EnableWindow(list,!p.instances.empty());
}
void toggle(HWND h,Picker& p,size_t object){
    HWND list=GetDlgItem(h,AcObjects);size_t top=size_t(SendMessageW(list,LB_GETTOPINDEX,0,0));
    if(p.expanded==std::ptrdiff_t(object)){p.expanded=-1;p.counters.clear();}
    else{std::vector<Text> instances;itemsOf(p.objects[object],p.counters,instances);p.expanded=std::ptrdiff_t(object);}
    fillRows(h,p,top);
    for(size_t r=0;r<p.rows.size();++r)if(p.rows[r].object&&p.rows[r].index==object){SendMessageW(list,LB_SETSEL,FALSE,-1);SendMessageW(list,LB_SETSEL,TRUE,LPARAM(r));SendMessageW(list,LB_SETCARETINDEX,r,FALSE);break;}
    showInstances(h,p,object);
}
std::vector<int> selections(HWND list){int n=int(SendMessageW(list,LB_GETSELCOUNT,0,0));std::vector<int> s(n>0?n:0);if(n>0)SendMessageW(list,LB_GETSELITEMS,n,LPARAM(s.data()));return s;}
void describe(HWND h,Picker& p){
    if(!p.described)return;Text text;
    int caret=int(SendDlgItemMessageW(h,AcObjects,LB_GETCARETINDEX,0,0));
    if(caret>=0&&size_t(caret)<p.rows.size()&&!p.rows[size_t(caret)].object){auto& r=p.rows[size_t(caret)];
        std::vector<Text> counters,instances;itemsOf(p.objects[r.index],counters,instances);text=explainOf(p.objects[r.index],instances.empty()?Text():instances[0],r.counter);}
    SetDlgItemTextW(h,AcDescText,text.c_str());
}
void showAdded(HWND h,Picker& p){
    HWND lv=GetDlgItem(h,AcAdded);ListView_DeleteAllItems(lv);int row=0;Text lastObject;
    for(size_t i=0;i<p.pending.size();++i){auto& s=p.pending[i];
        if(s.object!=lastObject){LVITEMW it{LVIF_TEXT|LVIF_PARAM};it.iItem=row++;it.pszText=const_cast<wchar_t*>(s.object.c_str());it.lParam=LPARAM(-1-LPARAM(i));ListView_InsertItem(lv,&it);lastObject=s.object;}
        Text name=L"    "+s.counter,inst=s.instance.empty()?Text(L"---"):s.instance,parent=s.parent.empty()?Text(L"---"):s.parent;
        LVITEMW it{LVIF_TEXT|LVIF_PARAM};it.iItem=row;it.pszText=name.data();it.lParam=LPARAM(i);ListView_InsertItem(lv,&it);
        ListView_SetItemText(lv,row,1,parent.data());ListView_SetItemText(lv,row,2,inst.data());ListView_SetItemText(lv,row,3,s.machine.data());++row;}
    EnableWindow(GetDlgItem(h,AcRemove),!p.pending.empty());
}
bool samePath(const Series& a,const Series& b){return !_wcsicmp(a.path().c_str(),b.path().c_str());}
void addSelected(HWND h,Picker& p){
    auto sel=selections(GetDlgItem(h,AcObjects));if(sel.empty())return;
    // instances: the selected ones; <All instances> stands for every instance; an object without instances has none
    std::vector<Text> chosen;bool all=false;
    for(int i:selections(GetDlgItem(h,AcInstances))){wchar_t t[PDH_MAX_COUNTER_NAME]{};SendDlgItemMessageW(h,AcInstances,LB_GETTEXT,i,LPARAM(t));if(!wcscmp(t,L"<All instances>"))all=true;else chosen.push_back(t);}
    Text machine=localMachine();
    for(int r:sel){if(r<0||size_t(r)>=p.rows.size())continue;auto& row=p.rows[size_t(r)];
        std::vector<Text> counters,instances;itemsOf(p.objects[row.index],counters,instances);
        std::vector<Text> useCounters=row.object?counters:std::vector<Text>{row.counter};
        std::vector<Text> useInstances=instances.empty()?std::vector<Text>{Text()}:(all?instances:chosen);
        if(!instances.empty()&&useInstances.empty())useInstances.push_back(instances[0]);
        for(auto& c:useCounters)for(auto& inst:useInstances){Series s{};s.machine=machine;s.object=p.objects[row.index];s.counter=c;
            Text i=inst;size_t slash=i.find(L'/');if(slash!=Text::npos){s.parent=i.substr(0,slash);i=i.substr(slash+1);}s.instance=i;
            if(std::none_of(p.pending.begin(),p.pending.end(),[&](const Series& e){return samePath(e,s);}))p.pending.push_back(s);}}
    std::stable_sort(p.pending.begin(),p.pending.end(),[](const Series& a,const Series& b){return _wcsicmp(a.object.c_str(),b.object.c_str())<0;});
    showAdded(h,p);
}
void setDescribed(HWND h,Picker& p,bool on){
    p.described=on;ShowWindow(GetDlgItem(h,AcDescLabel),on?SW_SHOW:SW_HIDE);ShowWindow(GetDlgItem(h,AcDescText),on?SW_SHOW:SW_HIDE);
    RECT grow{0,0,0,56};MapDialogRect(h,&grow);RECT w{};GetWindowRect(h,&w);
    SetWindowPos(h,nullptr,0,0,w.right-w.left,p.baseHeight+(on?grow.bottom:0),SWP_NOMOVE|SWP_NOZORDER);describe(h,p);
}
INT_PTR CALLBACK pickerProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto p=pickerOf(h);
    switch(m){
    case WM_INITDIALOG:{SetWindowLongPtrW(h,DWLP_USER,l);p=reinterpret_cast<Picker*>(l);
        RECT wr{};GetWindowRect(h,&wr);p->baseHeight=wr.bottom-wr.top;
        SendDlgItemMessageW(h,AcComputer,CB_ADDSTRING,0,LPARAM(L"<Local computer>"));SendDlgItemMessageW(h,AcComputer,CB_SETCURSEL,0,0);
        EnableWindow(GetDlgItem(h,AcBrowse),FALSE);   // remote computers come with the remote management lane
        LOGFONTW lf{};GetObjectW(HFONT(SendMessageW(h,WM_GETFONT,0,0)),sizeof(lf),&lf);p->bold=CreateFontIndirectW(&lf);
        HWND lv=GetDlgItem(h,AcAdded);ListView_SetExtendedListViewStyle(lv,LVS_EX_FULLROWSELECT);
        const wchar_t* cols[]={L"Counter",L"Parent",L"Inst...",L"Computer"};int widths[]={130,50,50,92};
        for(int i=0;i<4;++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<wchar_t*>(cols[i]);c.cx=widths[i];ListView_InsertColumn(lv,i,&c);}
        p->objects=objectsOf();fillRows(h,*p,0);
        // start on the first processor object, as Windows does
        for(size_t i=0;i<p->objects.size();++i)if(p->objects[i]==L"Processor"){SendDlgItemMessageW(h,AcObjects,LB_SETSEL,TRUE,LPARAM(i));SendDlgItemMessageW(h,AcObjects,LB_SETTOPINDEX,i,0);SendDlgItemMessageW(h,AcObjects,LB_SETCARETINDEX,i,FALSE);showInstances(h,*p,i);break;}
        SetFocus(GetDlgItem(h,AcObjects));return FALSE;}   // the counter list has the focus, as on Windows 11
    case WM_MEASUREITEM:{auto mi=reinterpret_cast<MEASUREITEMSTRUCT*>(l);if(mi->CtlID==AcObjects){mi->itemHeight=18;return TRUE;}return FALSE;}
    case WM_DRAWITEM:{auto di=reinterpret_cast<DRAWITEMSTRUCT*>(l);if(!p||di->CtlID!=AcObjects||di->itemID==UINT(-1)||di->itemID>=p->rows.size())return FALSE;
        auto& row=p->rows[di->itemID];bool sel=(di->itemState&ODS_SELECTED)!=0;HDC dc=di->hDC;RECT r=di->rcItem;
        HBRUSH back=CreateSolidBrush(sel?RGB(229,229,229):GetSysColor(COLOR_WINDOW));FillRect(dc,&r,back);DeleteObject(back);SetBkMode(dc,TRANSPARENT);
        if(row.object){Text name=p->objects[row.index];SetTextColor(dc,RGB(0,51,153));RECT t=r;t.left+=10;t.right-=30;SIZE sz{};GetTextExtentPoint32W(dc,name.c_str(),int(name.size()),&sz);
            DrawTextW(dc,name.c_str(),-1,&t,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
            int mid=(r.top+r.bottom)/2;HPEN line=CreatePen(PS_SOLID,1,RGB(160,180,220));auto o=SelectObject(dc,line);MoveToEx(dc,std::min<int>(t.left+sz.cx+6,r.right-30),mid,nullptr);LineTo(dc,r.right-24,mid);SelectObject(dc,o);DeleteObject(line);
            // the chevron: down while collapsed, up while expanded
            bool open=p->expanded==std::ptrdiff_t(row.index);HPEN cp=CreatePen(PS_SOLID,2,RGB(0,51,153));o=SelectObject(dc,cp);int cx=r.right-14;
            if(open){MoveToEx(dc,cx-4,mid+2,nullptr);LineTo(dc,cx,mid-2);LineTo(dc,cx+5,mid+3);}else{MoveToEx(dc,cx-4,mid-2,nullptr);LineTo(dc,cx,mid+2);LineTo(dc,cx+5,mid-3);}
            SelectObject(dc,o);DeleteObject(cp);}
        else{SetTextColor(dc,GetSysColor(COLOR_WINDOWTEXT));RECT t=r;t.left+=14;DrawTextW(dc,row.counter.c_str(),-1,&t,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);}
        if(di->itemState&ODS_FOCUS)DrawFocusRect(dc,&r);return TRUE;}
    case WM_CHARTOITEM:   // type-ahead (the list keeps no strings): the next line that starts with the typed character
        if(p&&HWND(l)==GetDlgItem(h,AcObjects)&&!p->rows.empty()){wchar_t c=wchar_t(towupper(wchar_t(LOWORD(w))));
            size_t n=p->rows.size(),from=size_t(std::max(0,int(short(HIWORD(w)))));
            for(size_t k=1;k<=n;++k){size_t i=(from+k)%n;const Text& t=p->rows[i].object?p->objects[p->rows[i].index]:p->rows[i].counter;
                if(!t.empty()&&wchar_t(towupper(t[0]))==c){HWND list=HWND(l);SendMessageW(list,LB_SETSEL,FALSE,-1);SendMessageW(list,LB_SETSEL,TRUE,LPARAM(i));
                    SendMessageW(list,LB_SETCARETINDEX,i,FALSE);SendMessageW(h,WM_COMMAND,MAKEWPARAM(AcObjects,LBN_SELCHANGE),LPARAM(list));break;}}
            return -2;}
        return -1;
    case WM_VKEYTOITEM:   // Right expands the object under the caret, Left collapses it
        if(p&&HWND(l)==GetDlgItem(h,AcObjects)&&(LOWORD(w)==VK_RIGHT||LOWORD(w)==VK_LEFT)){int caret=HIWORD(w);
            if(caret>=0&&size_t(caret)<p->rows.size()){size_t obj=p->rows[size_t(caret)].index;bool open=p->expanded==std::ptrdiff_t(obj);
                if((LOWORD(w)==VK_RIGHT)!=open)toggle(h,*p,obj);SetWindowLongPtrW(h,DWLP_MSGRESULT,-2);return -2;}}
        return -1;
    case WM_COMMAND:
        if(!p)return FALSE;
        switch(LOWORD(w)){
        case AcObjects:
            if(HIWORD(w)==LBN_SELCHANGE){int caret=int(SendDlgItemMessageW(h,AcObjects,LB_GETCARETINDEX,0,0));
                if(caret>=0&&size_t(caret)<p->rows.size()){auto& row=p->rows[size_t(caret)];
                    // a click on an object's chevron expands it; any row shows that object's instances
                    POINT pt{};GetCursorPos(&pt);ScreenToClient(GetDlgItem(h,AcObjects),&pt);RECT cr{};GetClientRect(GetDlgItem(h,AcObjects),&cr);
                    if(row.object&&pt.x>=cr.right-28&&(GetKeyState(VK_LBUTTON)&0x8000)){toggle(h,*p,row.index);return TRUE;}
                    showInstances(h,*p,row.index);describe(h,*p);}}
            else if(HIWORD(w)==LBN_DBLCLK){int caret=int(SendDlgItemMessageW(h,AcObjects,LB_GETCARETINDEX,0,0));
                if(caret>=0&&size_t(caret)<p->rows.size()){if(p->rows[size_t(caret)].object)toggle(h,*p,p->rows[size_t(caret)].index);else addSelected(h,*p);}}
            return TRUE;
        case AcSearchText:if(HIWORD(w)==CBN_EDITCHANGE){EnableWindow(GetDlgItem(h,AcSearch),GetWindowTextLengthW(GetDlgItem(h,AcSearchText))>0);}return TRUE;
        case AcSearch:{wchar_t t[256]{};GetDlgItemTextW(h,AcSearchText,t,256);if(!*t)return TRUE;
            if(SendDlgItemMessageW(h,AcSearchText,CB_FINDSTRINGEXACT,WPARAM(-1),LPARAM(t))==CB_ERR)SendDlgItemMessageW(h,AcSearchText,CB_INSERTSTRING,0,LPARAM(t));
            HWND list=GetDlgItem(h,AcInstances);SendMessageW(list,LB_SETSEL,FALSE,-1);int n=int(SendMessageW(list,LB_GETCOUNT,0,0));
            for(int i=0;i<n;++i){wchar_t s[PDH_MAX_COUNTER_NAME]{};SendMessageW(list,LB_GETTEXT,i,LPARAM(s));Text a(s),b(t);auto lower=[](Text& x){for(auto& ch:x)ch=wchar_t(towlower(ch));};lower(a);lower(b);
                if(a!=L"<all instances>"&&a.find(b)!=Text::npos)SendMessageW(list,LB_SETSEL,TRUE,i);}
            return TRUE;}
        case AcAdd:addSelected(h,*p);return TRUE;
        case AcRemove:{HWND lv=GetDlgItem(h,AcAdded);std::vector<size_t> drop;
            for(int i=-1;(i=ListView_GetNextItem(lv,i,LVNI_SELECTED))>=0;){LVITEMW it{LVIF_PARAM};it.iItem=i;ListView_GetItem(lv,&it);
                if(it.lParam<0){size_t first=size_t(-1-it.lParam);Text obj=p->pending[first].object;for(size_t k=0;k<p->pending.size();++k)if(p->pending[k].object==obj)drop.push_back(k);}
                else drop.push_back(size_t(it.lParam));}
            std::sort(drop.begin(),drop.end());drop.erase(std::unique(drop.begin(),drop.end()),drop.end());
            for(auto it=drop.rbegin();it!=drop.rend();++it)p->pending.erase(p->pending.begin()+std::ptrdiff_t(*it));showAdded(h,*p);return TRUE;}
        case AcDescribe:setDescribed(h,*p,IsDlgButtonChecked(h,AcDescribe)==BST_CHECKED);return TRUE;
        case IDOK:{Text errors;
            for(auto& s:p->pending){Series add=s;add.color=defaultColor(p->chart.series.size());Text e;if(!p->chart.add(add,&e)&&errors.find(e)==Text::npos)errors+=e+L"\n";}
            if(!errors.empty())MessageBoxW(h,errors.c_str(),L"Add Counters",MB_ICONWARNING);
            EndDialog(h,p->pending.empty()?IDCANCEL:IDOK);return TRUE;}
        case IDCANCEL:EndDialog(h,IDCANCEL);return TRUE;
        }
        return FALSE;
    case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
        if(p&&n->idFrom==AcAdded&&n->code==NM_CUSTOMDRAW){auto cd=reinterpret_cast<NMLVCUSTOMDRAW*>(n);
            if(cd->nmcd.dwDrawStage==CDDS_PREPAINT){SetWindowLongPtrW(h,DWLP_MSGRESULT,CDRF_NOTIFYITEMDRAW);return TRUE;}
            if(cd->nmcd.dwDrawStage==CDDS_ITEMPREPAINT&&LPARAM(cd->nmcd.lItemlParam)<0){SelectObject(cd->nmcd.hdc,p->bold);cd->clrText=RGB(0,51,153);SetWindowLongPtrW(h,DWLP_MSGRESULT,CDRF_NEWFONT);return TRUE;}}
        if(p&&n->idFrom==AcAdded&&n->code==LVN_ITEMCHANGED)EnableWindow(GetDlgItem(h,AcRemove),ListView_GetSelectedCount(GetDlgItem(h,AcAdded))>0);
        return FALSE;}
    case WM_DESTROY:if(p&&p->bold)DeleteObject(p->bold);return FALSE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------------------------------------
// Performance Monitor Properties
enum PropId{GLegend=9101,GValueBar,GToolbar,GDefault,GMinimum,GAverage,GCurrent,GMaximum,GSampleAuto,GInterval,GDuration,
    DCounters=9301,DAdd,DRemove,DDuplicates,DColor,DWidth,DScale,DStyle,
    GrView=9401,GrScroll,GrWrap,GrTitle,GrAxis,GrVGrid,GrHGrid,GrScaleNumbers,GrTimeLabels,GrMax,GrMin,
    AColorItem=9501,AChangeColor,ASwatch,AChangeFont,ASample,ABorder,AGroupSeparator};
struct Props{Chart& chart;Settings s;size_t selected;bool applied=false;HBRUSH swatch{};HFONT sample{};
    std::vector<COLORREF> custom=std::vector<COLORREF>(16,RGB(255,255,255));};
const int styles[]={PS_SOLID,PS_DASH,PS_DOT,PS_DASHDOT,PS_DASHDOTDOT};
const wchar_t* colorItems[]={L"Graph Background",L"Control",L"Text",L"Grid",L"Time Bar"};
COLORREF& colorField(Settings& s,int item){switch(item){case 1:return s.controlBackground;case 2:return s.text;case 3:return s.grid;case 4:return s.timeBar;default:return s.graphBackground;}}
Props* propsOf(HWND h){return reinterpret_cast<Props*>(GetWindowLongPtrW(h,DWLP_USER));}
bool readNumber(HWND h,int id,double& out){wchar_t t[64]{};GetDlgItemTextW(h,id,t,64);wchar_t* e=nullptr;double v=wcstod(t,&e);if(e==t)return false;out=v;return true;}
// a page reports a change only once shown: filling its edits in WM_INITDIALOG raises EN_CHANGE too
void changed(HWND page){if(IsWindowVisible(page))PropSheet_Changed(GetParent(page),page);}

void fillDataPage(HWND h,Props& p){
    HWND list=GetDlgItem(h,DCounters);SendMessageW(list,LB_RESETCONTENT,0,0);
    // local counters are listed without the computer, as on Windows 11
    Text local=localMachine();
    for(auto& s:p.chart.series){Text path=s.path();if(!_wcsicmp(s.machine.c_str(),local.c_str()))path=path.substr(s.machine.size());SendMessageW(list,LB_ADDSTRING,0,LPARAM(path.c_str()));}
    if(p.selected<p.chart.series.size())SendMessageW(list,LB_SETSEL,TRUE,LPARAM(p.selected));
    SendMessageW(list,LB_SETHORIZONTALEXTENT,1200,0);
}
std::vector<int> dataSelection(HWND h){return selections(GetDlgItem(h,DCounters));}
void showSeriesFields(HWND h,Props& p){
    auto sel=dataSelection(h);bool any=!sel.empty();for(int id:{DColor,DWidth,DScale,DStyle,DRemove})EnableWindow(GetDlgItem(h,id),any);if(!any)return;
    auto& s=p.chart.series[size_t(sel[0])];
    int color=-1;for(int i=0;i<16;++i)if(defaultColor(size_t(i))==s.color)color=i;
    if(color<0){SendDlgItemMessageW(h,DColor,CB_SETITEMDATA,16,LPARAM(s.color));color=16;}
    SendDlgItemMessageW(h,DColor,CB_SETCURSEL,color,0);SendDlgItemMessageW(h,DWidth,CB_SETCURSEL,std::clamp(s.width,1,5)-1,0);
    SendDlgItemMessageW(h,DScale,CB_SETCURSEL,6-s.scalePower+1,0);
    int st=0;for(int i=0;i<5;++i)if(styles[i]==s.style)st=i;SendDlgItemMessageW(h,DStyle,CB_SETCURSEL,st,0);EnableWindow(GetDlgItem(h,DStyle),s.width==1);
}
INT_PTR CALLBACK pageProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto p=propsOf(h);
    if(m==WM_INITDIALOG){p=reinterpret_cast<Props*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,LONG_PTR(p));auto& s=p->s;
        if(GetDlgItem(h,GLegend)){
            CheckDlgButton(h,GLegend,s.legend);CheckDlgButton(h,GValueBar,s.valueBar);CheckDlgButton(h,GToolbar,s.toolbar);
            int radio[]={GDefault,GCurrent,GMinimum,GMaximum,GAverage};CheckRadioButton(h,GDefault,GMaximum,radio[int(s.reportData)]);
            CheckDlgButton(h,GSampleAuto,s.sampleAutomatically);SetDlgItemInt(h,GInterval,UINT(s.interval),FALSE);SetDlgItemInt(h,GDuration,UINT(s.duration),FALSE);
            EnableWindow(GetDlgItem(h,GInterval),s.sampleAutomatically);}
        if(GetDlgItem(h,9201))CheckRadioButton(h,9201,9206,9201);
        if(GetDlgItem(h,DCounters)){
            for(int i=0;i<16;++i)SendDlgItemMessageW(h,DColor,CB_ADDSTRING,0,LPARAM(defaultColor(size_t(i))));SendDlgItemMessageW(h,DColor,CB_ADDSTRING,0,0);   // 16: a custom color
            for(int i=1;i<=5;++i)SendDlgItemMessageW(h,DWidth,CB_ADDSTRING,0,LPARAM(i));
            SendDlgItemMessageW(h,DScale,CB_ADDSTRING,0,LPARAM(L"Default"));for(int pw=6;pw>=-7;--pw){Text t=scaleText(pw);SendDlgItemMessageW(h,DScale,CB_ADDSTRING,0,LPARAM(t.c_str()));}
            for(int i=0;i<5;++i)SendDlgItemMessageW(h,DStyle,CB_ADDSTRING,0,LPARAM(styles[i]));
            CheckDlgButton(h,DDuplicates,s.allowDuplicates);fillDataPage(h,*p);showSeriesFields(h,*p);}
        if(GetDlgItem(h,GrView)){
            for(auto t:{L"Line",L"Histogram bar",L"Report"})SendDlgItemMessageW(h,GrView,CB_ADDSTRING,0,LPARAM(t));SendDlgItemMessageW(h,GrView,CB_SETCURSEL,int(s.type),0);
            CheckRadioButton(h,GrScroll,GrWrap,s.wrap?GrWrap:GrScroll);SetDlgItemTextW(h,GrTitle,s.title.c_str());SetDlgItemTextW(h,GrAxis,s.verticalAxis.c_str());
            CheckDlgButton(h,GrVGrid,s.verticalGrid);CheckDlgButton(h,GrHGrid,s.horizontalGrid);CheckDlgButton(h,GrScaleNumbers,s.scaleNumbers);CheckDlgButton(h,GrTimeLabels,s.timeLabels);
            wchar_t t[32];swprintf(t,32,L"%g",s.maximum);SetDlgItemTextW(h,GrMax,t);swprintf(t,32,L"%g",s.minimum);SetDlgItemTextW(h,GrMin,t);}
        if(GetDlgItem(h,AColorItem)){
            for(auto t:colorItems)SendDlgItemMessageW(h,AColorItem,CB_ADDSTRING,0,LPARAM(t));SendDlgItemMessageW(h,AColorItem,CB_SETCURSEL,0,0);
            for(auto t:{L"None",L"Fixed single"})SendDlgItemMessageW(h,ABorder,CB_ADDSTRING,0,LPARAM(t));SendDlgItemMessageW(h,ABorder,CB_SETCURSEL,s.border?1:0,0);
            CheckDlgButton(h,AGroupSeparator,s.groupSeparator);
            if(s.haveFont){p->sample=CreateFontIndirectW(&s.font);SendDlgItemMessageW(h,ASample,WM_SETFONT,WPARAM(p->sample),TRUE);}}
        return TRUE;}
    if(!p)return FALSE;
    switch(m){
    case WM_MEASUREITEM:{auto mi=reinterpret_cast<MEASUREITEMSTRUCT*>(l);mi->itemHeight=16;return TRUE;}
    case WM_DRAWITEM:{auto di=reinterpret_cast<DRAWITEMSTRUCT*>(l);if(di->itemID==UINT(-1))return TRUE;HDC dc=di->hDC;RECT r=di->rcItem;
        bool sel=(di->itemState&ODS_SELECTED)&&!(di->itemState&ODS_COMBOBOXEDIT);
        HBRUSH back=GetSysColorBrush(sel?COLOR_HIGHLIGHT:COLOR_WINDOW);FillRect(dc,&r,back);InflateRect(&r,-3,-2);
        COLORREF fg=sel?GetSysColor(COLOR_HIGHLIGHTTEXT):RGB(0,0,0);
        if(di->CtlID==DColor){HBRUSH br=CreateSolidBrush(COLORREF(di->itemData));FillRect(dc,&r,br);DeleteObject(br);}
        else{int width=di->CtlID==DWidth?int(di->itemData):1,style=di->CtlID==DStyle?int(di->itemData):PS_SOLID;HPEN pen=CreatePen(style,width,fg);auto o=SelectObject(dc,pen);int mid=(r.top+r.bottom)/2;
            SetBkMode(dc,TRANSPARENT);MoveToEx(dc,r.left,mid,nullptr);LineTo(dc,r.right,mid);SelectObject(dc,o);DeleteObject(pen);}
        return TRUE;}
    case WM_CTLCOLORSTATIC:if(HWND(l)==GetDlgItem(h,ASwatch)){int item=int(SendDlgItemMessageW(h,AColorItem,CB_GETCURSEL,0,0));if(p->swatch)DeleteObject(p->swatch);
            p->swatch=CreateSolidBrush(colorField(p->s,std::max(0,item)));return INT_PTR(p->swatch);}return FALSE;
    case WM_COMMAND:{int id=LOWORD(w),code=HIWORD(w);
        switch(id){
        case GSampleAuto:EnableWindow(GetDlgItem(h,GInterval),IsDlgButtonChecked(h,GSampleAuto));changed(h);return TRUE;
        case GLegend:case GValueBar:case GToolbar:case GDefault:case GMinimum:case GAverage:case GCurrent:case GMaximum:
        case GrScroll:case GrWrap:case GrVGrid:case GrHGrid:case GrScaleNumbers:case GrTimeLabels:case AGroupSeparator:case DDuplicates:changed(h);return TRUE;
        case GInterval:case GDuration:case GrTitle:case GrAxis:case GrMax:case GrMin:if(code==EN_CHANGE)changed(h);return TRUE;
        case GrView:case ABorder:if(code==CBN_SELCHANGE)changed(h);return TRUE;
        case AColorItem:if(code==CBN_SELCHANGE)InvalidateRect(GetDlgItem(h,ASwatch),nullptr,TRUE);return TRUE;
        case AChangeColor:{int item=std::max(0,int(SendDlgItemMessageW(h,AColorItem,CB_GETCURSEL,0,0)));CHOOSECOLORW c{sizeof(c)};c.hwndOwner=h;c.rgbResult=colorField(p->s,item);
            c.lpCustColors=p->custom.data();c.Flags=CC_RGBINIT|CC_FULLOPEN;if(ChooseColorW(&c)){colorField(p->s,item)=c.rgbResult;InvalidateRect(GetDlgItem(h,ASwatch),nullptr,TRUE);changed(h);}return TRUE;}
        case AChangeFont:{LOGFONTW lf=p->s.font;if(!p->s.haveFont){NONCLIENTMETRICSW nm{sizeof(nm)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(nm),&nm,0);lf=nm.lfMessageFont;}
            CHOOSEFONTW f{sizeof(f)};f.hwndOwner=h;f.lpLogFont=&lf;f.Flags=CF_SCREENFONTS|CF_INITTOLOGFONTSTRUCT;
            if(ChooseFontW(&f)){p->s.font=lf;p->s.haveFont=true;if(p->sample)DeleteObject(p->sample);p->sample=CreateFontIndirectW(&lf);SendDlgItemMessageW(h,ASample,WM_SETFONT,WPARAM(p->sample),TRUE);changed(h);}return TRUE;}
        case DCounters:if(code==LBN_SELCHANGE)showSeriesFields(h,*p);return TRUE;
        case DAdd:if(addCountersDialog(h,p->chart)){p->applied=true;fillDataPage(h,*p);showSeriesFields(h,*p);}return TRUE;
        case DRemove:{auto sel=dataSelection(h);std::sort(sel.rbegin(),sel.rend());for(int i:sel)p->chart.remove(size_t(i));p->applied=true;p->selected=0;fillDataPage(h,*p);showSeriesFields(h,*p);return TRUE;}
        case DColor:case DWidth:case DScale:case DStyle:if(code==CBN_SELCHANGE){
            int c=int(SendDlgItemMessageW(h,DColor,CB_GETCURSEL,0,0)),wd=int(SendDlgItemMessageW(h,DWidth,CB_GETCURSEL,0,0))+1,sc=int(SendDlgItemMessageW(h,DScale,CB_GETCURSEL,0,0)),st=int(SendDlgItemMessageW(h,DStyle,CB_GETCURSEL,0,0));
            for(int i:dataSelection(h)){auto& s=p->chart.series[size_t(i)];
                if(id==DColor&&c>=0)s.color=COLORREF(SendDlgItemMessageW(h,DColor,CB_GETITEMDATA,c,0));
                if(id==DWidth){s.width=wd;if(wd>1)s.style=PS_SOLID;}
                if(id==DScale&&sc>=0){if(sc==0){PDH_HCOUNTER x=s.handle;DWORD size=0;PdhGetCounterInfoW(x,FALSE,&size,nullptr);std::vector<BYTE> b(std::max<DWORD>(size,sizeof(PDH_COUNTER_INFO_W)));
                        auto info=reinterpret_cast<PPDH_COUNTER_INFO_W>(b.data());s.scalePower=PdhGetCounterInfoW(x,FALSE,&size,info)==ERROR_SUCCESS?std::clamp<int>(info->lDefaultScale,-7,7):0;}
                    else s.scalePower=6-(sc-1);}
                if(id==DStyle&&st>=0&&s.width==1)s.style=styles[st];}
            EnableWindow(GetDlgItem(h,DStyle),wd==1);p->applied=true;changed(h);}return TRUE;
        }
        return FALSE;}
    case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
        if(n->code==PSN_APPLY){auto& s=p->s;
            if(GetDlgItem(h,GLegend)){s.legend=IsDlgButtonChecked(h,GLegend);s.valueBar=IsDlgButtonChecked(h,GValueBar);s.toolbar=IsDlgButtonChecked(h,GToolbar);
                s.reportData=IsDlgButtonChecked(h,GCurrent)?ReportData::Current:IsDlgButtonChecked(h,GMinimum)?ReportData::Minimum:IsDlgButtonChecked(h,GMaximum)?ReportData::Maximum:
                    IsDlgButtonChecked(h,GAverage)?ReportData::Average:ReportData::Default;
                s.sampleAutomatically=IsDlgButtonChecked(h,GSampleAuto);BOOL ok=FALSE;UINT v=GetDlgItemInt(h,GInterval,&ok,FALSE);if(ok&&v)s.interval=int(std::min(v,3600u));
                v=GetDlgItemInt(h,GDuration,&ok,FALSE);if(ok&&v>=2)s.duration=int(std::min(v,3600u));if(s.duration<s.interval*2)s.duration=s.interval*2;}
            if(GetDlgItem(h,GrView)){s.type=GraphType(std::clamp<int>(int(SendDlgItemMessageW(h,GrView,CB_GETCURSEL,0,0)),0,2));s.wrap=IsDlgButtonChecked(h,GrWrap);
                wchar_t t[256]{};GetDlgItemTextW(h,GrTitle,t,256);s.title=t;GetDlgItemTextW(h,GrAxis,t,256);s.verticalAxis=t;
                s.verticalGrid=IsDlgButtonChecked(h,GrVGrid);s.horizontalGrid=IsDlgButtonChecked(h,GrHGrid);s.scaleNumbers=IsDlgButtonChecked(h,GrScaleNumbers);s.timeLabels=IsDlgButtonChecked(h,GrTimeLabels);
                double mx=s.maximum,mn=s.minimum;readNumber(h,GrMax,mx);readNumber(h,GrMin,mn);if(mx>mn){s.maximum=mx;s.minimum=mn;}}
            if(GetDlgItem(h,AColorItem)){s.border=SendDlgItemMessageW(h,ABorder,CB_GETCURSEL,0,0)==1;s.groupSeparator=IsDlgButtonChecked(h,AGroupSeparator);}
            if(GetDlgItem(h,DCounters))s.allowDuplicates=IsDlgButtonChecked(h,DDuplicates);
            // a shorter duration or a new interval restarts the kept samples, as on Windows
            bool restart=s.interval!=p->chart.settings.interval||s.duration!=p->chart.settings.duration||s.wrap!=p->chart.settings.wrap;
            p->chart.settings=s;if(restart)p->chart.clear();p->applied=true;
            SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
        return FALSE;}
    case WM_DESTROY:if(p->swatch){DeleteObject(p->swatch);p->swatch=nullptr;}if(GetDlgItem(h,ASample)&&p->sample){DeleteObject(p->sample);p->sample=nullptr;}return FALSE;
    }
    return FALSE;
}
}

bool addCountersDialog(HWND owner,Chart& chart){
    Picker p{chart,{},{},-1,{},{},size_t(-1),{},nullptr,false,0};
    auto rc=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(100),owner,pickerProc,LPARAM(&p));
    if(rc==-1)wincheck(false,L"Open Add Counters");return rc==IDOK;
}

bool propertiesDialog(HWND owner,Chart& chart,int startPage,size_t selected){
    Props p{chart,chart.settings,selected};
    PROPSHEETPAGEW pages[5]{};
    for(int i=0;i<5;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(101+i);pages[i].pfnDlgProc=pageProc;pages[i].lParam=LPARAM(&p);}
    PROPSHEETHEADERW sheet{};sheet.dwSize=sizeof(sheet);sheet.dwFlags=PSH_PROPSHEETPAGE|PSH_NOCONTEXTHELP|PSH_USECALLBACK;sheet.pfnCallback=centeredSheet;sheet.hwndParent=owner;sheet.hInstance=GetModuleHandleW(nullptr);
    sheet.pszCaption=L"Performance Monitor Properties";sheet.nPages=5;sheet.nStartPage=UINT(std::clamp(startPage,0,4));sheet.ppsp=pages;
    PropertySheetW(&sheet);return p.applied;
}

int CALLBACK centeredSheet(HWND sheet,UINT message,LPARAM){
    if(message!=PSCB_INITIALIZED)return 0;
    HWND owner=GetWindow(sheet,GW_OWNER);RECT o{},s{};if(!owner||!GetWindowRect(owner,&o)||!GetWindowRect(sheet,&s))return 0;
    MONITORINFO mi{sizeof(mi)};GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi);
    int w=s.right-s.left,h=s.bottom-s.top;
    int x=std::clamp<int>(o.left+(o.right-o.left-w)/2,mi.rcWork.left,std::max<int>(mi.rcWork.left,mi.rcWork.right-w));
    int y=std::clamp<int>(o.top+(o.bottom-o.top-h)/2,mi.rcWork.top,std::max<int>(mi.rcWork.top,mi.rcWork.bottom-h));
    SetWindowPos(sheet,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);return 0;
}
}
