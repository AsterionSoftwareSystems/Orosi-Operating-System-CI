// Orosi: the Performance Monitor window (perfmon.msc) with the Windows 11 layout: console tree (Performance,
// Monitoring Tools > Performance Monitor, Data Collector Sets, Reports), the overview with its System Summary,
// and the Performance Monitor control: its toolbar, the Line, Histogram bar and Report views, the value bar,
// the legend and the context menu. Language: C++20.
#include "perfmon.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <memory>
#include <limits>
namespace orosi::perfmon {
namespace {
enum Id{TreeId=100,ToolId,StatusId,ViewId,ListId,
    // frame
    CmdExit=600,CmdCustomize,CmdAbout,CmdHelpTopics,CmdBack,CmdForward,CmdUp,CmdShowTree,
    // Data Collector Sets and Reports
    CmdNewSet=608,CmdStartSet,CmdStopSet,CmdDeleteSet,CmdSetProperties,CmdCollectorProperties,CmdRefresh,
    // Performance Monitor control (toolbar, menus and keys)
    CmdCurrent=620,CmdLogData,CmdGraphType,CmdLine,CmdHistogram,CmdReport,CmdAdd,CmdDelete,CmdHighlight,CmdCopy,CmdPaste,CmdProperties,
    CmdZoom,CmdFreeze,CmdUpdate,CmdSaveSettings,CmdSaveImage,CmdSaveData,CmdClear,CmdZoomTo,CmdShowSel,CmdHideSel,CmdScaleSel,CmdRemoveAll};
enum ViewChild{PvTool=700,PvGraph,PvLegend,PvLast,PvAverage,PvMinimum,PvMaximum,PvDuration};
const double NaN=std::numeric_limits<double>::quiet_NaN();
enum Glyph{GCurrent,GLog,GGraph,GAdd,GDelete,GHighlight,GCopy,GPaste,GProps,GZoom,GFreeze,GUpdate,GBack,GForward,GUp,GTree,GHelp,GlyphCount};

// Toolbar glyphs drawn at run time (no image assets): 16x16 on a magenta mask.
HIMAGELIST makeGlyphs(){
    HIMAGELIST list=ImageList_Create(16,16,ILC_COLOR24|ILC_MASK,GlyphCount,0);
    HDC screen=GetDC(nullptr),dc=CreateCompatibleDC(screen);
    for(int g=0;g<GlyphCount;++g){
        HBITMAP bmp=CreateCompatibleBitmap(screen,16,16);auto old=SelectObject(dc,bmp);
        RECT all{0,0,16,16};HBRUSH key=CreateSolidBrush(RGB(255,0,255));FillRect(dc,&all,key);DeleteObject(key);
        auto pen=[&](COLORREF c,int w){return CreatePen(PS_SOLID,w,c);};
        auto line=[&](COLORREF c,int w,int x1,int y1,int x2,int y2){HPEN p=pen(c,w);auto o=SelectObject(dc,p);MoveToEx(dc,x1,y1,nullptr);LineTo(dc,x2,y2);SelectObject(dc,o);DeleteObject(p);};
        auto box=[&](COLORREF fill,COLORREF edge,int l,int t,int r,int b){HBRUSH br=CreateSolidBrush(fill);HPEN p=pen(edge,1);auto ob=SelectObject(dc,br);auto op=SelectObject(dc,p);Rectangle(dc,l,t,r,b);SelectObject(dc,ob);SelectObject(dc,op);DeleteObject(br);DeleteObject(p);};
        switch(g){
        case GCurrent:case GGraph:box(RGB(255,255,255),RGB(64,64,64),1,2,15,14);line(RGB(0,120,215),1,3,11,6,7);line(RGB(0,120,215),1,6,7,9,10);line(RGB(0,120,215),1,9,10,13,4);
            if(g==GGraph)line(RGB(220,0,0),1,3,12,13,12);break;
        case GLog:box(RGB(70,140,210),RGB(30,80,150),3,3,13,14);line(RGB(200,225,250),1,4,6,12,6);line(RGB(200,225,250),1,4,9,12,9);break;
        case GAdd:box(RGB(40,160,40),RGB(20,110,20),6,2,10,14);box(RGB(40,160,40),RGB(20,110,20),2,6,14,10);line(RGB(40,160,40),2,7,7,9,7);break;
        case GDelete:line(RGB(210,30,30),3,3,3,13,13);line(RGB(210,30,30),3,13,3,3,13);break;
        case GHighlight:line(RGB(200,160,30),4,4,12,12,4);line(RGB(90,90,90),1,3,14,5,12);line(RGB(230,120,120),3,12,4,13,3);break;
        case GCopy:box(RGB(255,255,255),RGB(90,90,90),2,1,10,11);box(RGB(255,255,255),RGB(90,90,90),6,5,14,15);break;
        case GPaste:box(RGB(205,170,110),RGB(120,90,40),2,2,13,15);box(RGB(255,255,255),RGB(90,90,90),5,5,14,15);box(RGB(150,150,150),RGB(90,90,90),5,1,10,4);break;
        case GProps:box(RGB(255,255,255),RGB(90,90,90),2,1,14,15);for(int y=4;y<14;y+=3)line(RGB(120,120,120),1,4,y,12,y);break;
        case GZoom:{HPEN p=pen(RGB(90,90,90),2);auto o=SelectObject(dc,p);auto ob=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));Ellipse(dc,2,2,11,11);SelectObject(dc,ob);SelectObject(dc,o);DeleteObject(p);line(RGB(90,90,90),3,10,10,14,14);break;}
        case GFreeze:box(RGB(0,95,184),RGB(0,70,140),3,2,7,14);box(RGB(0,95,184),RGB(0,70,140),9,2,13,14);break;
        case GUpdate:{HBRUSH br=CreateSolidBrush(RGB(90,90,90));auto ob=SelectObject(dc,br);POINT tri[]={{3,2},{10,8},{3,14}};auto op=SelectObject(dc,GetStockObject(NULL_PEN));Polygon(dc,tri,3);SelectObject(dc,op);SelectObject(dc,ob);DeleteObject(br);box(RGB(90,90,90),RGB(90,90,90),11,2,14,14);break;}
        case GBack:case GForward:{bool back=g==GBack;HBRUSH br=CreateSolidBrush(RGB(30,110,200));auto ob=SelectObject(dc,br);auto op=SelectObject(dc,GetStockObject(NULL_PEN));
            POINT tri[]={{back?1:15,8},{back?8:8,1},{back?8:8,15}};Polygon(dc,tri,3);RECT r{back?7:2,5,back?15:10,11};FillRect(dc,&r,br);SelectObject(dc,op);SelectObject(dc,ob);DeleteObject(br);break;}
        case GUp:box(RGB(250,210,90),RGB(180,140,40),1,4,15,14);line(RGB(40,140,40),2,8,12,8,6);line(RGB(40,140,40),2,5,8,8,5);line(RGB(40,140,40),2,11,8,8,5);break;
        case GTree:box(RGB(255,255,255),RGB(90,90,90),1,2,15,14);box(RGB(200,220,240),RGB(90,90,90),1,2,6,14);break;
        case GHelp:{box(RGB(40,90,180),RGB(20,60,140),2,1,14,15);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(255,255,255));HFONT f=CreateFontW(-12,0,0,0,FW_BOLD,0,0,0,0,0,0,0,0,L"Segoe UI");auto of=SelectObject(dc,f);RECT r{2,1,14,15};DrawTextW(dc,L"?",1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);SelectObject(dc,of);DeleteObject(f);break;}
        }
        SelectObject(dc,old);ImageList_AddMasked(list,bmp,RGB(255,0,255));DeleteObject(bmp);
    }
    DeleteDC(dc);ReleaseDC(nullptr,screen);return list;
}

Text timeText(const SYSTEMTIME& t){wchar_t s[64]{};GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,0,&t,nullptr,s,64);return s;}
Text durationText(int seconds){wchar_t s[32];swprintf(s,32,L"%d:%02d",seconds/60,seconds%60);return s;}

// The counters Windows 11 adds to a new Performance Monitor (Processor Information when the system has it).
void addDefaultCounter(Chart& c){
    Series s{};s.object=L"Processor Information";s.instance=L"_Total";s.counter=L"% Processor Time";s.color=defaultColor(0);
    if(!c.add(s)){s.object=L"Processor";c.add(s);}
}

// Windows Imaging Component identifiers (defined here so no GUID library is needed).
const CLSID ClsidWicFactory={0xcacaf262,0x9370,0x4615,{0xa1,0x3b,0x9f,0x55,0x39,0xda,0x4c,0x0a}};
const IID IidWicFactory={0xec5ec8a9,0xc395,0x4314,{0x9c,0x77,0x54,0xd7,0xa9,0x35,0xff,0x70}};
const GUID ContainerPng={0x1b7cfaf4,0x713f,0x473c,{0xbb,0xcd,0x61,0x37,0x42,0x5f,0xae,0xaf}};
// Saves a window's client area as PNG (Windows Imaging Component).
void saveImage(HWND owner,HWND source){
    wchar_t file[MAX_PATH]=L"Performance Monitor.png";OPENFILENAMEW o{sizeof(o)};o.hwndOwner=owner;o.lpstrFilter=L"PNG image (*.png)\0*.png\0";o.lpstrFile=file;o.nMaxFile=MAX_PATH;o.lpstrDefExt=L"png";o.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST;
    if(!GetSaveFileNameW(&o))return;
    RECT r{};GetClientRect(source,&r);HDC wdc=GetDC(source),mdc=CreateCompatibleDC(wdc);HBITMAP bmp=CreateCompatibleBitmap(wdc,r.right,r.bottom);auto old=SelectObject(mdc,bmp);
    BitBlt(mdc,0,0,r.right,r.bottom,wdc,0,0,SRCCOPY);SelectObject(mdc,old);DeleteDC(mdc);ReleaseDC(source,wdc);
    HRESULT hr;IWICImagingFactory* factory=nullptr;IWICBitmap* wic=nullptr;IWICStream* stream=nullptr;IWICBitmapEncoder* encoder=nullptr;IWICBitmapFrameEncode* frame=nullptr;
    hr=CoCreateInstance(ClsidWicFactory,nullptr,CLSCTX_INPROC_SERVER,IidWicFactory,reinterpret_cast<void**>(&factory));
    if(SUCCEEDED(hr))hr=factory->CreateBitmapFromHBITMAP(bmp,nullptr,WICBitmapIgnoreAlpha,&wic);
    if(SUCCEEDED(hr))hr=factory->CreateStream(&stream);
    if(SUCCEEDED(hr))hr=stream->InitializeFromFilename(file,GENERIC_WRITE);
    if(SUCCEEDED(hr))hr=factory->CreateEncoder(ContainerPng,nullptr,&encoder);
    if(SUCCEEDED(hr))hr=encoder->Initialize(stream,WICBitmapEncoderNoCache);
    if(SUCCEEDED(hr))hr=encoder->CreateNewFrame(&frame,nullptr);
    if(SUCCEEDED(hr))hr=frame->Initialize(nullptr);
    if(SUCCEEDED(hr))hr=frame->WriteSource(wic,nullptr);
    if(SUCCEEDED(hr))hr=frame->Commit();
    if(SUCCEEDED(hr))hr=encoder->Commit();
    for(IUnknown* u:std::initializer_list<IUnknown*>{frame,encoder,stream,wic,factory})if(u)u->Release();
    DeleteObject(bmp);
    if(FAILED(hr))MessageBoxW(owner,L"The image could not be saved.",L"Performance Monitor",MB_ICONERROR);
}

// ---------------------------------------------------------------------------------------------------------
// The graph area: Line, Histogram bar and Report, double buffered.
struct Painter{
    const Chart& c;int selected;bool highlight;HFONT font,bold;
    Text machine=localMachine();
    COLORREF lineColor(const Series& s,bool sel) const {return sel&&highlight?(GetRValue(c.settings.graphBackground)+GetGValue(c.settings.graphBackground)<200?RGB(255,255,255):RGB(0,0,0)):s.color;}
    double scaled(const Series& s,double v) const {return v*std::pow(10.0,s.scalePower);}
    int yOf(const RECT& p,double v) const {double lo=c.settings.minimum,hi=c.settings.maximum;if(hi<=lo)hi=lo+1;
        double f=(v-lo)/(hi-lo);f=std::clamp(f,0.0,1.0);return p.bottom-int(f*(p.bottom-p.top)+0.5);}
    void paint(HDC dc,const RECT& all){
        HBRUSH back=CreateSolidBrush(c.settings.controlBackground);FillRect(dc,&all,back);DeleteObject(back);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,c.settings.text);auto of=SelectObject(dc,font);
        if(c.settings.type==GraphType::Report){report(dc,all);SelectObject(dc,of);return;}
        TEXTMETRICW tm{};GetTextMetricsW(dc,&tm);int lh=tm.tmHeight;
        RECT p=all;p.left+=c.settings.scaleNumbers?44:12;p.right-=12;p.top+=12+(c.settings.title.empty()?0:lh+4);p.bottom-=c.settings.timeLabels&&c.settings.type==GraphType::Line?lh+10:12;
        if(!c.settings.verticalAxis.empty())p.left+=lh+2;
        if(p.right<=p.left+10||p.bottom<=p.top+10){SelectObject(dc,of);return;}
        if(!c.settings.title.empty()){RECT t{all.left,all.top+4,all.right,all.top+4+lh};DrawTextW(dc,c.settings.title.c_str(),-1,&t,DT_CENTER|DT_SINGLELINE);}
        if(!c.settings.verticalAxis.empty()){LOGFONTW lf{};GetObjectW(font,sizeof(lf),&lf);lf.lfEscapement=lf.lfOrientation=900;HFONT v=CreateFontIndirectW(&lf);auto o=SelectObject(dc,v);
            SIZE sz{};GetTextExtentPoint32W(dc,c.settings.verticalAxis.c_str(),int(c.settings.verticalAxis.size()),&sz);
            TextOutW(dc,all.left+2,(p.top+p.bottom+sz.cx)/2,c.settings.verticalAxis.c_str(),int(c.settings.verticalAxis.size()));SelectObject(dc,o);DeleteObject(v);}
        HBRUSH gb=CreateSolidBrush(c.settings.graphBackground);FillRect(dc,&p,gb);DeleteObject(gb);
        // the hatched band above the plot, as on Windows
        RECT band{p.left,p.top-6,p.right+1,p.top};HBRUSH hatch=CreateHatchBrush(HS_BDIAGONAL,RGB(64,64,64));SetBkColor(dc,c.settings.graphBackground);SetBkMode(dc,OPAQUE);FillRect(dc,&band,hatch);DeleteObject(hatch);SetBkMode(dc,TRANSPARENT);
        HPEN axis=CreatePen(PS_SOLID,1,RGB(0,0,0));auto op=SelectObject(dc,axis);auto ob=SelectObject(dc,GetStockObject(HOLLOW_BRUSH));
        Rectangle(dc,p.left,p.top-6,p.right+1,p.bottom+1);SelectObject(dc,ob);
        // vertical scale numbers and horizontal grid
        HPEN gridPen=CreatePen(PS_SOLID,1,c.settings.grid);
        for(int i=0;i<=10;++i){double v=c.settings.minimum+(c.settings.maximum-c.settings.minimum)*i/10.0;int y=yOf(p,v);
            if(c.settings.horizontalGrid&&i&&i<10){SelectObject(dc,gridPen);MoveToEx(dc,p.left+1,y,nullptr);LineTo(dc,p.right,y);SelectObject(dc,axis);}
            if(c.settings.scaleNumbers){MoveToEx(dc,p.left-4,y,nullptr);LineTo(dc,p.left,y);wchar_t s[32];swprintf(s,32,std::fabs(v-std::round(v))<1e-9?L"%.0f":L"%.1f",v);
                RECT t{all.left,y-lh/2,p.left-6,y+lh/2+1};DrawTextW(dc,s,-1,&t,DT_RIGHT|DT_SINGLELINE);}}
        if(c.settings.type==GraphType::Line)line(dc,p,lh,axis,gridPen);else histogram(dc,p);
        SelectObject(dc,op);DeleteObject(axis);DeleteObject(gridPen);SelectObject(dc,of);
    }
    void line(HDC dc,const RECT& p,int lh,HPEN axis,HPEN gridPen){
        size_t cap=c.capacity();double w=double(p.right-p.left);
        auto xOfSlot=[&](size_t slot){return p.left+int(w*double(slot)/double(cap-1)+0.5);};
        size_t n=c.stamps.size();
        // slot of sample k (0 oldest of the kept ones): Wrap keeps sample positions, Scroll puts the newest at the right edge
        auto slotOf=[&](size_t k)->size_t{size_t absolute=c.position-n+k;return c.settings.wrap?absolute%cap:(cap-n+k);};
        if(c.settings.verticalGrid){SelectObject(dc,gridPen);for(int i=1;i<10;++i){int x=p.left+int(w*i/10.0);MoveToEx(dc,x,p.top,nullptr);LineTo(dc,x,p.bottom);}SelectObject(dc,axis);}
        // time axis labels at the left edge, a third, two thirds and the right edge
        if(c.settings.timeLabels&&n){for(int i=0;i<4;++i){size_t slot=size_t(double(cap-1)*i/3.0+0.5);int x=xOfSlot(slot);
                const SYSTEMTIME* st=nullptr;for(size_t k=0;k<n;++k)if(slotOf(k)==slot){st=&c.stamps[k];break;}
                SYSTEMTIME est{};if(!st){size_t newest=slotOf(n-1);FILETIME f{};SystemTimeToFileTime(&c.stamps.back(),&f);ULARGE_INTEGER u{};u.LowPart=f.dwLowDateTime;u.HighPart=f.dwHighDateTime;
                    long long delta=c.settings.wrap?((long long)slot-(long long)newest-(slot>newest?(long long)cap:0)):((long long)slot-(long long)(cap-1));
                    u.QuadPart+=ULONGLONG(delta*c.settings.interval*10000000LL);f.dwLowDateTime=u.LowPart;f.dwHighDateTime=u.HighPart;FileTimeToSystemTime(&f,&est);st=&est;}
                Text t=timeText(*st);SIZE sz{};GetTextExtentPoint32W(dc,t.c_str(),int(t.size()),&sz);
                int tx=std::max(0,std::min<int>(x-sz.cx/2,int(p.right)+20-sz.cx));
                MoveToEx(dc,x,p.bottom,nullptr);LineTo(dc,x,p.bottom+4);TextOutW(dc,tx,p.bottom+6,t.c_str(),int(t.size()));}}
        // the lines: the highlighted counter is drawn last, thick
        auto draw=[&](size_t index){const Series& s=c.series[index];if(!s.show)return;bool sel=int(index)==selected;
            HPEN pen=CreatePen(sel&&highlight?PS_SOLID:s.style,sel&&highlight?3:s.width,lineColor(s,sel));auto o=SelectObject(dc,pen);
            size_t m=s.values.size();bool down=false;size_t prevSlot=0;
            for(size_t k=0;k<m;++k){double v=s.values[k];size_t slot=slotOf(n-m+k);
                if(std::isnan(v)){down=false;continue;}
                int x=xOfSlot(slot),y=yOf(p,scaled(s,v));
                if(down&&slot==prevSlot+1)LineTo(dc,x,y);else MoveToEx(dc,x,y,nullptr);
                down=true;prevSlot=slot;}
            SelectObject(dc,o);DeleteObject(pen);};
        for(size_t i=0;i<c.series.size();++i)if(!(highlight&&int(i)==selected))draw(i);
        if(highlight&&selected>=0&&size_t(selected)<c.series.size())draw(size_t(selected));
        // the time bar marks the newest sample while Wrap writes over the oldest
        if(c.settings.wrap&&n){int x=xOfSlot(slotOf(n-1));HPEN tb=CreatePen(PS_SOLID,1,c.settings.timeBar);auto o=SelectObject(dc,tb);MoveToEx(dc,x,p.top,nullptr);LineTo(dc,x,p.bottom);SelectObject(dc,o);DeleteObject(tb);}
    }
    void histogram(HDC dc,const RECT& p){
        std::vector<size_t> shown;for(size_t i=0;i<c.series.size();++i)if(c.series[i].show)shown.push_back(i);
        if(shown.empty())return;double slot=double(p.right-p.left)/double(shown.size());
        for(size_t k=0;k<shown.size();++k){const Series& s=c.series[shown[k]];double v=c.reportValue(s);if(std::isnan(v))continue;
            int l=p.left+int(slot*k+slot*0.3),r=p.left+int(slot*(k+1)-slot*0.3);if(r-l<2)r=l+2;
            int top=yOf(p,scaled(s,v));bool sel=int(shown[k])==selected;
            HBRUSH br=CreateSolidBrush(lineColor(s,sel));HPEN pen=CreatePen(PS_SOLID,sel&&highlight?3:1,RGB(0,0,0));auto ob=SelectObject(dc,br);auto op=SelectObject(dc,pen);
            Rectangle(dc,l,top,r,p.bottom+1);SelectObject(dc,ob);SelectObject(dc,op);DeleteObject(br);DeleteObject(pen);}
    }
    // \\COMPUTER, then each object in bold with its instances as columns and its counters as rows.
    void report(HDC dc,const RECT& all){
        TEXTMETRICW tm{};GetTextMetricsW(dc,&tm);int lh=tm.tmHeight+2,x=all.left+10,y=all.top+8;
        struct Obj{Text name;std::vector<Text> instances;std::vector<Text> counters;};std::vector<Obj> objects;
        for(auto& s:c.series){if(!s.show)continue;auto it=std::find_if(objects.begin(),objects.end(),[&](const Obj& o){return o.name==s.object;});
            if(it==objects.end()){objects.push_back({s.object,{},{}});it=objects.end()-1;}
            Text inst=s.instance.empty()?Text():(s.parent.empty()?Text():s.parent+L"/")+s.instance;
            if(std::find(it->instances.begin(),it->instances.end(),inst)==it->instances.end())it->instances.push_back(inst);
            if(std::find(it->counters.begin(),it->counters.end(),s.counter)==it->counters.end())it->counters.push_back(s.counter);}
        if(objects.empty())return;
        SelectObject(dc,bold);TextOutW(dc,x,y,machine.c_str(),int(machine.size()));y+=lh;
        int colStart=x+260,colWidth=170;
        for(auto& o:objects){
            SelectObject(dc,bold);TextOutW(dc,x+14,y,o.name.c_str(),int(o.name.size()));
            for(size_t i=0;i<o.instances.size();++i){RECT r{colStart+int(i)*colWidth,y,colStart+int(i+1)*colWidth-10,y+lh};DrawTextW(dc,o.instances[i].c_str(),-1,&r,DT_RIGHT|DT_SINGLELINE);}
            y+=lh;
            for(auto& counter:o.counters){
                SelectObject(dc,bold);TextOutW(dc,x+40,y,counter.c_str(),int(counter.size()));SelectObject(dc,font);
                for(size_t i=0;i<o.instances.size();++i){
                    const Series* hit=nullptr;for(auto& s:c.series)if(s.show&&s.object==o.name&&s.counter==counter&&((s.instance.empty()?Text():(s.parent.empty()?Text():s.parent+L"/")+s.instance)==o.instances[i])){hit=&s;break;}
                    if(!hit)continue;double v=c.reportValue(*hit);Text t=numberText(v,c.settings.groupSeparator);
                    bool sel=highlight&&&c.series[size_t(std::max(0,selected))]==hit&&selected>=0;
                    if(sel)SetTextColor(dc,RGB(0,0,255));
                    RECT r{colStart+int(i)*colWidth,y,colStart+int(i+1)*colWidth-10,y+lh};DrawTextW(dc,t.c_str(),-1,&r,DT_RIGHT|DT_SINGLELINE);
                    if(sel)SetTextColor(dc,c.settings.text);}
                y+=lh;}
            y+=lh/2;}
    }
};

// ---------------------------------------------------------------------------------------------------------
// The Performance Monitor control (right pane): toolbar, graph, value bar and legend.
class PerfView{
public:
    HWND h{},tool{},graph{},legend{},values[5]{},labels[5]{};
    Chart chart;bool highlight=false;HFONT font{},bold{};HIMAGELIST glyphs{};HWND owner{};bool report=false; // report: the System Summary of the overview (no toolbar, legend or value bar)
    static PerfView* of(HWND w){return reinterpret_cast<PerfView*>(GetWindowLongPtrW(w,GWLP_USERDATA));}
    int selected(){return legend?ListView_GetNextItem(legend,-1,LVNI_SELECTED):-1;}
    std::vector<int> selectedRows(){std::vector<int> r;if(!legend)return r;for(int i=-1;(i=ListView_GetNextItem(legend,i,LVNI_SELECTED))>=0;)r.push_back(i);return r;}
    bool logView=false;                             // shows a run of a data collector set (Reports)
    void create(HWND parent,bool summary,bool log=false){
        report=summary;logView=log;
        h=CreateWindowExW(0,L"Orosi.PerfView",L"",WS_CHILD|WS_CLIPCHILDREN|(summary?WS_VISIBLE:0),0,0,10,10,parent,HMENU(INT_PTR(ViewId)),GetModuleHandleW(nullptr),this);
    }
    // Loads one log: every counter it holds and all its samples; the graph spans the log.
    bool openLog(const Text& path,Text* error){
        if(!chart.loadLog(path,error))return false;
        highlight=false;fillLegend(chart.series.empty()?-1:0);layout();refresh();return true;
    }
    void build(){
        NONCLIENTMETRICSW m{sizeof(m)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(m),&m,0);font=CreateFontIndirectW(&m.lfMessageFont);
        LOGFONTW bf=m.lfMessageFont;bf.lfWeight=FW_BOLD;bold=CreateFontIndirectW(&bf);
        graph=CreateWindowExW(0,L"Orosi.PerfGraph",L"",WS_CHILD|WS_VISIBLE,0,0,10,10,h,HMENU(INT_PTR(PvGraph)),GetModuleHandleW(nullptr),this);
        if(report){
            for(auto c:{Series{L"",L"Memory",L"",L"",L"% Committed Bytes In Use"},Series{L"",L"Memory",L"",L"",L"Available MBytes"},Series{L"",L"Memory",L"",L"",L"Cache Faults/sec"},
                    Series{L"",L"PhysicalDisk",L"",L"_Total",L"% Idle Time"},Series{L"",L"PhysicalDisk",L"",L"_Total",L"Avg. Disk Queue Length"},
                    Series{L"",L"Processor Information",L"",L"_Total",L"% Interrupt Time"},Series{L"",L"Processor Information",L"",L"_Total",L"% Processor Time"}}){
                if(!chart.add(c)&&c.object==L"Processor Information"){c.object=L"Processor";chart.add(c);}}
            chart.settings.type=GraphType::Report;chart.sample();SetTimer(h,1,1000,nullptr);return;}
        tool=CreateWindowExW(0,TOOLBARCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|TBSTYLE_FLAT|TBSTYLE_TOOLTIPS|CCS_NODIVIDER|CCS_NORESIZE|CCS_NOPARENTALIGN,0,0,10,10,h,HMENU(INT_PTR(PvTool)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(tool,TB_BUTTONSTRUCTSIZE,sizeof(TBBUTTON),0);SendMessageW(tool,TB_SETEXTENDEDSTYLE,0,TBSTYLE_EX_DRAWDDARROWS);
        glyphs=makeGlyphs();SendMessageW(tool,TB_SETIMAGELIST,0,LPARAM(glyphs));
        TBBUTTON b[]={{GCurrent,CmdCurrent,TBSTATE_ENABLED|TBSTATE_CHECKED,BTNS_CHECK},{GLog,CmdLogData,TBSTATE_ENABLED,BTNS_BUTTON},{GGraph,CmdGraphType,TBSTATE_ENABLED,BTNS_DROPDOWN},
            {0,0,0,BTNS_SEP},{GAdd,CmdAdd,TBSTATE_ENABLED,BTNS_BUTTON},{GDelete,CmdDelete,TBSTATE_ENABLED,BTNS_BUTTON},{GHighlight,CmdHighlight,TBSTATE_ENABLED,BTNS_CHECK},
            {0,0,0,BTNS_SEP},{GCopy,CmdCopy,TBSTATE_ENABLED,BTNS_BUTTON},{GPaste,CmdPaste,TBSTATE_ENABLED,BTNS_BUTTON},{GProps,CmdProperties,TBSTATE_ENABLED,BTNS_BUTTON},{GZoom,CmdZoom,0,BTNS_BUTTON},
            {0,0,0,BTNS_SEP},{GFreeze,CmdFreeze,TBSTATE_ENABLED,BTNS_CHECK},{GUpdate,CmdUpdate,0,BTNS_BUTTON}};
        SendMessageW(tool,TB_ADDBUTTONSW,std::size(b),LPARAM(b));
        const wchar_t* names[]={L"Last",L"Average",L"Minimum",L"Maximum",L"Duration"};
        for(int i=0;i<5;++i){labels[i]=CreateWindowExW(0,L"STATIC",names[i],WS_CHILD|WS_VISIBLE|SS_LEFT,0,0,10,10,h,nullptr,nullptr,nullptr);
            values[i]=CreateWindowExW(WS_EX_STATICEDGE,L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_RIGHT,0,0,10,10,h,HMENU(INT_PTR(PvLast+i)),nullptr,nullptr);
            SendMessageW(labels[i],WM_SETFONT,WPARAM(font),TRUE);SendMessageW(values[i],WM_SETFONT,WPARAM(font),TRUE);}
        legend=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,nullptr,WS_CHILD|WS_VISIBLE|LVS_REPORT|LVS_SHOWSELALWAYS,0,0,10,10,h,HMENU(INT_PTR(PvLegend)),nullptr,nullptr);
        ListView_SetExtendedListViewStyle(legend,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        const wchar_t* cols[]={L"Show",L"Color",L"Scale",L"Counter",L"Instance",L"Parent",L"Object",L"Computer"};int widths[]={60,62,60,150,75,75,150,125};
        for(int i=0;i<8;++i){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<wchar_t*>(cols[i]);c.cx=widths[i];ListView_InsertColumn(legend,i,&c);}
        if(logView){chart.settings.wrap=false;return;}  // filled by openLog; a log is not sampled
        addDefaultCounter(chart);chart.sample();fillLegend(0);
        SetTimer(h,1,UINT(chart.settings.interval*1000),nullptr);
    }
    void fillLegend(int select){
        if(!legend)return;ListView_DeleteAllItems(legend);
        for(size_t i=0;i<chart.series.size();++i){auto& s=chart.series[i];
            LVITEMW it{LVIF_TEXT};it.iItem=int(i);it.pszText=const_cast<wchar_t*>(L"");ListView_InsertItem(legend,&it);
            ListView_SetCheckState(legend,int(i),s.show);
            Text scale=scaleText(s.scalePower);Text inst=s.instance.empty()?Text(L"---"):s.instance;Text parent=s.parent.empty()?Text(L"---"):s.parent;
            ListView_SetItemText(legend,int(i),2,scale.data());ListView_SetItemText(legend,int(i),3,s.counter.data());ListView_SetItemText(legend,int(i),4,inst.data());
            ListView_SetItemText(legend,int(i),5,parent.data());ListView_SetItemText(legend,int(i),6,s.object.data());ListView_SetItemText(legend,int(i),7,s.machine.data());}
        if(select>=0&&size_t(select)<chart.series.size()){ListView_SetItemState(legend,select,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);ListView_EnsureVisible(legend,select,FALSE);}
        updateValues();
    }
    void updateValues(){
        if(!legend)return;int sel=selected();double last=NaN,avg=NaN,mn=NaN,mx=NaN;
        if(sel>=0&&size_t(sel)<chart.series.size())chart.stats(chart.series[size_t(sel)],last,avg,mn,mx);
        Text v[]={numberText(last,chart.settings.groupSeparator),numberText(avg,chart.settings.groupSeparator),numberText(mn,chart.settings.groupSeparator),numberText(mx,chart.settings.groupSeparator),durationText(chart.settings.duration)};
        for(int i=0;i<5;++i){Text cur(64,L'\0');cur.resize(GetWindowTextW(values[i],cur.data(),64));if(cur!=v[i])SetWindowTextW(values[i],v[i].c_str());}
    }
    void layout(){
        RECT r{};GetClientRect(h,&r);int y=0;
        if(report){MoveWindow(graph,0,0,r.right,r.bottom,TRUE);return;}
        bool tb=chart.settings.toolbar;ShowWindow(tool,tb?SW_SHOW:SW_HIDE);
        if(tb){SIZE s{};SendMessageW(tool,TB_GETMAXSIZE,0,LPARAM(&s));MoveWindow(tool,2,2,r.right-4,s.cy+2,TRUE);y=s.cy+6;}
        // the report view has neither value bar nor legend, as on Windows 11
        bool listed=chart.settings.type!=GraphType::Report,showLegend=listed&&chart.settings.legend,showValues=listed&&chart.settings.valueBar;
        int legendH=showLegend?std::min<int>(110,r.bottom/3):0,valueH=showValues?24:0;
        int graphBottom=r.bottom-legendH-valueH-(legendH?6:0);
        MoveWindow(graph,0,y,r.right,std::max(0,graphBottom-y),TRUE);
        int vy=graphBottom+2,x=12,step=std::max<int>(150,(r.right-24)/5);
        for(int i=0;i<5;++i){ShowWindow(labels[i],showValues?SW_SHOW:SW_HIDE);ShowWindow(values[i],showValues?SW_SHOW:SW_HIDE);
            MoveWindow(labels[i],x+i*step,vy+3,54,18,TRUE);MoveWindow(values[i],x+i*step+56,vy+2,step-64,19,TRUE);}
        ShowWindow(legend,showLegend?SW_SHOW:SW_HIDE);
        MoveWindow(legend,10,r.bottom-legendH-4,r.right-20,legendH,TRUE);
    }
    void refresh(){InvalidateRect(graph,nullptr,FALSE);updateValues();}
    void tick(){if(chart.frozen||!chart.settings.sampleAutomatically)return;chart.sample();refresh();}
    void restartTimer(){KillTimer(h,1);if(chart.settings.sampleAutomatically)SetTimer(h,1,UINT(std::max(1,chart.settings.interval)*1000),nullptr);}
    void setType(GraphType t){chart.settings.type=t;InvalidateRect(legend,nullptr,FALSE);layout();refresh();}
    void command(int id){
        switch(id){
        case CmdGraphType:setType(GraphType((int(chart.settings.type)+1)%3));break;
        case CmdLine:setType(GraphType::Line);break;
        case CmdHistogram:setType(GraphType::Histogram);break;
        case CmdReport:setType(GraphType::Report);break;
        case CmdAdd:if(addCountersDialog(GetAncestor(h,GA_ROOT),chart)){fillLegend(int(chart.series.size())-1);refresh();}break;
        case CmdDelete:{auto rows=selectedRows();std::sort(rows.rbegin(),rows.rend());for(int r:rows)chart.remove(size_t(r));fillLegend(rows.empty()?-1:std::min<int>(rows.back(),int(chart.series.size())-1));refresh();break;}
        case CmdRemoveAll:while(!chart.series.empty())chart.remove(0);fillLegend(-1);refresh();break;
        case CmdHighlight:highlight=!highlight;SendMessageW(tool,TB_CHECKBUTTON,CmdHighlight,highlight);refresh();break;
        case CmdCopy:copyCounters();break;
        case CmdPaste:pasteCounters();break;
        case CmdProperties:case CmdLogData:{int sel=selected();if(propertiesDialog(GetAncestor(h,GA_ROOT),chart,id==CmdLogData?1:2,sel<0?0:size_t(sel))){restartTimer();fillLegend(sel);layout();refresh();}break;}
        case CmdFreeze:chart.frozen=!chart.frozen;SendMessageW(tool,TB_CHECKBUTTON,CmdFreeze,chart.frozen);SendMessageW(tool,TB_ENABLEBUTTON,CmdUpdate,chart.frozen);break;
        case CmdUpdate:if(chart.frozen||!chart.settings.sampleAutomatically){chart.sample();refresh();}break;
        case CmdClear:chart.clear();refresh();break;
        case CmdShowSel:case CmdHideSel:for(int r:selectedRows()){chart.series[size_t(r)].show=id==CmdShowSel;ListView_SetCheckState(legend,r,id==CmdShowSel);}refresh();break;
        case CmdScaleSel:for(int r:selectedRows())autoScale(chart.series[size_t(r)]);fillLegend(selected());refresh();break;
        case CmdSaveImage:saveImage(GetAncestor(h,GA_ROOT),graph);break;
        }
    }
    // Scale Selected Counters: the power of ten that brings the counter's maximum inside the vertical scale.
    void autoScale(Series& s){double last,avg,mn,mx;if(!chart.stats(s,last,avg,mn,mx)||mx<=0){s.scalePower=0;return;}
        int p=0;double top=chart.settings.maximum;while(p>-7&&mx*std::pow(10.0,p)>top)--p;while(p<7&&mx*std::pow(10.0,p+1)<=top)++p;s.scalePower=p;}
    void copyCounters(){Text text;for(auto& s:chart.series)text+=s.path()+L"\r\n";
        if(!OpenClipboard(h))return;EmptyClipboard();HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,(text.size()+1)*sizeof(wchar_t));
        if(g){memcpy(GlobalLock(g),text.c_str(),(text.size()+1)*sizeof(wchar_t));GlobalUnlock(g);if(!SetClipboardData(CF_UNICODETEXT,g))GlobalFree(g);}CloseClipboard();}
    void pasteCounters(){
        if(!OpenClipboard(h))return;Text text;if(HANDLE g=GetClipboardData(CF_UNICODETEXT)){if(auto p=static_cast<const wchar_t*>(GlobalLock(g))){text=p;GlobalUnlock(g);}}CloseClipboard();
        size_t added=0;for(size_t a=0;a<text.size();){size_t e=text.find_first_of(L"\r\n",a);if(e==Text::npos)e=text.size();Text line=text.substr(a,e-a);a=e+1;
            if(line.size()<4||line[0]!=L'\\')continue;Series s{};Text rest=line;
            if(rest.rfind(L"\\\\",0)==0){size_t m=rest.find(L'\\',2);if(m==Text::npos)continue;s.machine=rest.substr(0,m);rest=rest.substr(m);}
            size_t last=rest.rfind(L'\\');if(last==0||last==Text::npos)continue;s.counter=rest.substr(last+1);Text obj=rest.substr(1,last-1);
            size_t open=obj.find(L'(');if(open!=Text::npos&&obj.back()==L')'){Text inst=obj.substr(open+1,obj.size()-open-2);obj=obj.substr(0,open);size_t slash=inst.find(L'/');if(slash!=Text::npos){s.parent=inst.substr(0,slash);inst=inst.substr(slash+1);}s.instance=inst;}
            s.object=obj;s.color=defaultColor(chart.series.size());if(chart.add(s))++added;}
        if(added){fillLegend(int(chart.series.size())-1);refresh();}}
    void contextMenu(POINT pt){
        HMENU m=CreatePopupMenu();bool any=!chart.series.empty(),sel=selected()>=0;
        AppendMenuW(m,MF_STRING,CmdAdd,L"&Add Counters...");AppendMenuW(m,MF_STRING|MF_GRAYED,CmdSaveSettings,L"Save &Settings As...");
        AppendMenuW(m,MF_STRING,CmdSaveImage,L"Save &Image As...");AppendMenuW(m,MF_STRING|MF_GRAYED,CmdSaveData,L"Save &Data As...");AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        AppendMenuW(m,MF_STRING|(any?0:MF_GRAYED),CmdClear,L"&Clear");AppendMenuW(m,MF_STRING|MF_GRAYED,CmdZoomTo,L"&Zoom To");
        AppendMenuW(m,MF_STRING|(sel?0:MF_GRAYED),CmdShowSel,L"S&how Selected Counters");AppendMenuW(m,MF_STRING|(sel?0:MF_GRAYED),CmdHideSel,L"Hi&de Selected Counters");
        AppendMenuW(m,MF_STRING|(sel?0:MF_GRAYED),CmdScaleSel,L"Sc&ale Selected Counters");AppendMenuW(m,MF_STRING|(any?0:MF_GRAYED),CmdRemoveAll,L"&Remove All Counters");
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,CmdProperties,L"&Properties...");
        int id=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);DestroyMenu(m);if(id)command(id);
    }
    LRESULT notify(NMHDR* n){
        if(n->idFrom==PvTool&&n->code==TBN_DROPDOWN){auto d=reinterpret_cast<NMTOOLBARW*>(n);RECT r{};SendMessageW(tool,TB_GETRECT,d->iItem,LPARAM(&r));MapWindowPoints(tool,nullptr,reinterpret_cast<POINT*>(&r),2);
            HMENU m=CreatePopupMenu();AppendMenuW(m,MF_STRING,CmdLine,L"Line");AppendMenuW(m,MF_STRING,CmdHistogram,L"Histogram bar");AppendMenuW(m,MF_STRING,CmdReport,L"Report");
            CheckMenuRadioItem(m,CmdLine,CmdReport,CmdLine+int(chart.settings.type),MF_BYCOMMAND);
            int id=TrackPopupMenu(m,TPM_RETURNCMD,r.left,r.bottom,0,h,nullptr);DestroyMenu(m);if(id)command(id);return TBDDRET_DEFAULT;}
        if(n->code==TTN_GETDISPINFOW){auto t=reinterpret_cast<NMTTDISPINFOW*>(n);
            static const std::pair<int,const wchar_t*> tips[]={{CmdCurrent,L"View Current Activity (Ctrl+T)"},{CmdLogData,L"View Log Data (Ctrl+L)"},{CmdGraphType,L"Change graph type (Ctrl+G)"},
                {CmdAdd,L"Add (Ctrl+N)"},{CmdDelete,L"Delete (Delete)"},{CmdHighlight,L"Highlight (Ctrl+H)"},{CmdCopy,L"Copy Properties (Ctrl+C)"},{CmdPaste,L"Paste Counter List (Ctrl+V)"},
                {CmdProperties,L"Properties (Ctrl+Q)"},{CmdZoom,L"Zoom (Ctrl+Z)"},{CmdFreeze,L"Freeze Display (Ctrl+F)"},{CmdUpdate,L"Update Data (Ctrl+U)"}};
            for(auto& [id,tip]:tips)if(int(t->hdr.idFrom)==id){t->lpszText=const_cast<wchar_t*>(tip);break;}return 0;}
        if(n->idFrom==PvLegend){
            if(n->code==LVN_ITEMCHANGED){auto l=reinterpret_cast<NMLISTVIEW*>(n);
                if((l->uChanged&LVIF_STATE)&&size_t(l->iItem)<chart.series.size()){
                    if((l->uNewState&LVIS_STATEIMAGEMASK)!=(l->uOldState&LVIS_STATEIMAGEMASK)&&(l->uNewState&LVIS_STATEIMAGEMASK)){chart.series[size_t(l->iItem)].show=ListView_GetCheckState(legend,l->iItem)!=0;refresh();}
                    if((l->uNewState^l->uOldState)&LVIS_SELECTED){updateValues();if(highlight)refresh();}}}
            if(n->code==NM_RCLICK){POINT p;GetCursorPos(&p);contextMenu(p);return 1;}   // handled: no WM_CONTEXTMENU after it
            if(n->code==NM_DBLCLK){command(CmdProperties);return 0;}
            if(n->code==LVN_KEYDOWN&&reinterpret_cast<NMLVKEYDOWN*>(n)->wVKey==VK_DELETE){command(CmdDelete);return 0;}
            if(n->code==NM_CUSTOMDRAW){auto cd=reinterpret_cast<NMLVCUSTOMDRAW*>(n);
                if(cd->nmcd.dwDrawStage==CDDS_PREPAINT)return CDRF_NOTIFYITEMDRAW;
                if(cd->nmcd.dwDrawStage==CDDS_ITEMPREPAINT)return CDRF_NOTIFYSUBITEMDRAW|CDRF_NOTIFYPOSTPAINT;
                if(cd->nmcd.dwDrawStage==CDDS_ITEMPOSTPAINT){size_t i=cd->nmcd.dwItemSpec;if(i>=chart.series.size())return CDRF_DODEFAULT;
                    RECT r{};ListView_GetSubItemRect(legend,int(i),1,LVIR_BOUNDS,&r);auto& s=chart.series[i];int mid=(r.top+r.bottom)/2;
                    if(chart.settings.type==GraphType::Histogram){RECT bar{r.left+6,mid-3,r.right-8,mid+4};HBRUSH br=CreateSolidBrush(s.color);FillRect(cd->nmcd.hdc,&bar,br);DeleteObject(br);}
                    else{HPEN p=CreatePen(s.style,s.width,s.color);auto o=SelectObject(cd->nmcd.hdc,p);MoveToEx(cd->nmcd.hdc,r.left+6,mid,nullptr);LineTo(cd->nmcd.hdc,r.right-8,mid);SelectObject(cd->nmcd.hdc,o);DeleteObject(p);}
                    return CDRF_DODEFAULT;}
                return CDRF_DODEFAULT;}}
        return 0;
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=of(w);
        if(msg==WM_NCCREATE){self=static_cast<PerfView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);self->h=w;SetWindowLongPtrW(w,GWLP_USERDATA,LONG_PTR(self));}
        if(!self)return DefWindowProcW(w,msg,wp,lp);
        try{
            switch(msg){
            case WM_CREATE:self->build();return 0;
            case WM_SIZE:self->layout();return 0;
            case WM_TIMER:self->tick();return 0;
            case WM_COMMAND:self->command(LOWORD(wp));return 0;
            case WM_NOTIFY:return self->notify(reinterpret_cast<NMHDR*>(lp));
            case WM_CONTEXTMENU:if(!self->report){POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};if(p.x==-1){RECT r;GetWindowRect(self->graph,&r);p={r.left+20,r.top+20};}self->contextMenu(p);}return 0;
            case WM_CTLCOLORSTATIC:{HDC dc=HDC(wp);SetBkMode(dc,TRANSPARENT);bool value=false;for(auto v:self->values)if(HWND(lp)==v)value=true;
                if(value){SetBkColor(dc,GetSysColor(COLOR_WINDOW));return LRESULT(GetSysColorBrush(COLOR_WINDOW));}return LRESULT(GetSysColorBrush(COLOR_3DFACE));}
            case WM_DESTROY:KillTimer(w,1);if(self->font)DeleteObject(self->font);if(self->bold)DeleteObject(self->bold);if(self->glyphs)ImageList_Destroy(self->glyphs);return 0;
            }
        }catch(const Failure& f){MessageBoxW(w,describe(f).c_str(),L"Performance Monitor",MB_ICONERROR);}
        return DefWindowProcW(w,msg,wp,lp);
    }
    static LRESULT CALLBACK graphProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=of(w);
        if(msg==WM_NCCREATE){self=static_cast<PerfView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,LONG_PTR(self));}
        if(self&&msg==WM_PAINT){PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);RECT r{};GetClientRect(w,&r);
            HDC mem=CreateCompatibleDC(dc);HBITMAP bmp=CreateCompatibleBitmap(dc,std::max(1L,r.right),std::max(1L,r.bottom));auto old=SelectObject(mem,bmp);
            HFONT f=self->font;HFONT custom=nullptr;if(self->chart.settings.haveFont){custom=CreateFontIndirectW(&self->chart.settings.font);f=custom;}
            Painter p{self->chart,self->highlight?self->selected():(self->report?-1:self->selected()),self->highlight,f,self->bold};p.paint(mem,r);
            if(self->chart.settings.border){HBRUSH e=CreateSolidBrush(RGB(0,0,0));FrameRect(mem,&r,e);DeleteObject(e);}
            BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);SelectObject(mem,old);DeleteObject(bmp);DeleteDC(mem);if(custom)DeleteObject(custom);EndPaint(w,&ps);return 0;}
        if(msg==WM_ERASEBKGND)return 1;
        if(self&&msg==WM_LBUTTONDOWN&&!self->report)SetFocus(self->legend);
        return DefWindowProcW(w,msg,wp,lp);
    }
};

// The result list of MMC says so when a view has no items.
WNDPROC listBaseProc;
LRESULT CALLBACK emptyListProc(HWND w,UINT m,WPARAM wp,LPARAM lp){
    LRESULT r=CallWindowProcW(listBaseProc,w,m,wp,lp);
    if(m==WM_PAINT&&ListView_GetItemCount(w)==0){
        RECT rc{};GetClientRect(w,&rc);HWND header=ListView_GetHeader(w);RECT hr{};if(header&&IsWindowVisible(header))GetWindowRect(header,&hr);rc.top+=(hr.bottom-hr.top)+12;
        HDC dc=GetDC(w);SetBkMode(dc,TRANSPARENT);SetTextColor(dc,GetSysColor(COLOR_WINDOWTEXT));auto old=SelectObject(dc,HFONT(SendMessageW(w,WM_GETFONT,0,0)));
        DrawTextW(dc,L"There are no items to show in this view.",-1,&rc,DT_CENTER|DT_TOP|DT_SINGLELINE);SelectObject(dc,old);ReleaseDC(w,dc);}
    return r;
}

// ---------------------------------------------------------------------------------------------------------
// The frame: menu bar, console toolbar, console tree, right pane and status bar.
class Frame{
public:
    explicit Frame(Target t):target(std::move(t)){}
    HWND h{};
    PerfView monitor,summary;
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<Frame*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Frame*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);self->h=hwnd;SetWindowLongPtrW(hwnd,GWLP_USERDATA,LONG_PTR(self));}
        if(!self)return DefWindowProcW(hwnd,msg,w,l);
        try{return self->dispatch(msg,w,l);}
        catch(const Failure& f){MessageBoxW(hwnd,describe(f).c_str(),L"Performance Monitor",MB_ICONERROR);}
        catch(...){MessageBoxW(hwnd,L"The operation could not complete.",L"Performance Monitor",MB_ICONERROR);}
        return msg==WM_CREATE?-1:0;}
    // Tab moves the focus between the console tree and the result pane, as in MMC.
    bool cycleFocus(){HWND target=pane==Pane::Monitor?monitor.legend:pane==Pane::Log?logView.legend:pane==Pane::Empty?empty:(pane==Pane::Overview?nullptr:list);
        if(!target||!showTree)return false;
        HWND f=GetFocus();SetFocus(f==tree||IsChild(tree,f)?target:tree);return true;}
    PerfView logView;
private:
    Target target;HWND tree{},tool{},status{},overview{},empty{},list{};HIMAGELIST glyphs{},treeImages{};bool showTree=true;HFONT font{},bold{};HWND lastFocus{};
    HTREEITEM root{},tools{},monitorNode{},sets{},reports{},udSets{},sysSets{},udReports{},sysReports{};int tree_w=190;
    // Sets: User Defined; Set: one set (its collectors); Runs: the reports of one set; Log: one report
    enum class Pane{Overview,Monitor,Empty,Sets,Set,Runs,Log} pane=Pane::Overview;
    struct Node{Pane pane;Text set,run;};
    std::vector<std::pair<HTREEITEM,Node>> nodes;
    Text currentSet;
    const Node* nodeOf(HTREEITEM item) const{for(auto& [i,n]:nodes)if(i==item)return &n;return nullptr;}
    HTREEITEM insert(HTREEITEM parent,const wchar_t* text,int image){TVINSERTSTRUCTW t{};t.hParent=parent;t.hInsertAfter=TVI_LAST;t.item.mask=TVIF_TEXT|TVIF_IMAGE|TVIF_SELECTEDIMAGE;
        t.item.pszText=const_cast<wchar_t*>(text);t.item.iImage=t.item.iSelectedImage=image;return TreeView_InsertItem(tree,&t);}
    void clearChildren(HTREEITEM parent){for(HTREEITEM c=TreeView_GetChild(tree,parent);c;){HTREEITEM next=TreeView_GetNextSibling(tree,c);TreeView_DeleteItem(tree,c);c=next;}}
    // The user-defined sets under Data Collector Sets and, with their runs, under Reports.
    void refreshSets(const Text& reselect=Text()){
        HTREEITEM selected=TreeView_GetSelection(tree);const Node* was=nodeOf(selected);Text keepSet=reselect.empty()&&was?was->set:reselect;Pane keepPane=was?was->pane:pane;Text keepRun=was?was->run:Text();
        bool onSetsRoot=selected==udSets,onReportsRoot=selected==udReports;
        nodes.clear();clearChildren(udSets);clearChildren(udReports);HTREEITEM again=nullptr;
        nodes.push_back({udSets,{Pane::Sets,{},{}}});nodes.push_back({udReports,{Pane::Runs,{},{}}});
        for(auto& name:collectorSets()){
            HTREEITEM s=insert(udSets,name.c_str(),3);nodes.push_back({s,{Pane::Set,name,{}}});
            HTREEITEM r=insert(udReports,name.c_str(),3);nodes.push_back({r,{Pane::Runs,name,{}}});
            if(!reselect.empty()&&!_wcsicmp(name.c_str(),reselect.c_str()))again=s;
            else if(!keepSet.empty()&&!_wcsicmp(name.c_str(),keepSet.c_str()))again=keepPane==Pane::Set?s:(keepPane==Pane::Runs&&keepRun.empty()?r:again);
            CollectorSet set;if(!loadCollectorSet(name,set))continue;
            for(auto& run:collectorSetRuns(set)){Text leaf=run.substr(run.find_last_of(L'\\')+1);HTREEITEM n=insert(r,leaf.c_str(),2);nodes.push_back({n,{Pane::Log,name,run}});
                if(keepPane==Pane::Log&&!_wcsicmp(run.c_str(),keepRun.c_str())&&reselect.empty())again=n;}
        }
        if(onSetsRoot)again=udSets;else if(onReportsRoot)again=udReports;
        if(again){TreeView_EnsureVisible(tree,again);TreeView_SelectItem(tree,again);}
        else if(was&&selected&&!TreeView_GetSelection(tree))TreeView_SelectItem(tree,sets);
        if(TreeView_GetSelection(tree)==again&&again)select(again);
    }
    void columns(std::initializer_list<std::pair<const wchar_t*,int>> cols){
        ListView_DeleteAllItems(list);while(ListView_DeleteColumn(list,0)){}
        int i=0;for(auto& [t,w]:cols){LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<wchar_t*>(t);c.cx=w;ListView_InsertColumn(list,i++,&c);}}
    void row(std::initializer_list<Text> cells){
        int at=ListView_GetItemCount(list);int i=0;for(auto& c:cells){if(!i){LVITEMW it{LVIF_TEXT};it.iItem=at;it.pszText=const_cast<wchar_t*>(c.c_str());ListView_InsertItem(list,&it);}
            else ListView_SetItemText(list,at,i,const_cast<wchar_t*>(c.c_str()));++i;}}
    static Text stateText(const SetState& s){return s.running?L"Running":L"Stopped";}
    void fillList(){
        const Node* n=nodeOf(TreeView_GetSelection(tree));if(!n)return;int keep=ListView_GetNextItem(list,-1,LVNI_SELECTED);SendMessageW(list,WM_SETREDRAW,FALSE,0);
        if(n->pane==Pane::Sets){columns({{L"Name",260},{L"Status",120}});for(auto& name:collectorSets())row({name,stateText(collectorSetState(name))});}
        else if(n->pane==Pane::Set){columns({{L"Name",160},{L"Type",160},{L"Output",360}});CollectorSet set;
            if(loadCollectorSet(n->set,set)){SetState st=collectorSetState(n->set);Text out=st.running&&!st.output.empty()?st.output:expandedRoot(set)+L"\\";
                row({set.collector,L"Performance Counter",out});}}
        else if(n->pane==Pane::Runs){columns({{L"Name",260},{L"Date Created",180}});
            if(n->set.empty()){for(auto& name:collectorSets())row({name,L""});}
            else{CollectorSet set;if(loadCollectorSet(n->set,set))for(auto& run:collectorSetRuns(set)){
                WIN32_FILE_ATTRIBUTE_DATA a{};Text when;if(GetFileAttributesExW(run.c_str(),GetFileExInfoStandard,&a)){FILETIME lt{};SYSTEMTIME st{};FileTimeToLocalFileTime(&a.ftCreationTime,&lt);FileTimeToSystemTime(&lt,&st);
                    wchar_t d[64]{},t[64]{};GetDateFormatW(LOCALE_USER_DEFAULT,DATE_SHORTDATE,&st,nullptr,d,64);GetTimeFormatW(LOCALE_USER_DEFAULT,0,&st,nullptr,t,64);when=Text(d)+L" "+t;}
                row({run.substr(run.find_last_of(L'\\')+1),when});}}}
        if(keep>=0&&keep<ListView_GetItemCount(list))ListView_SetItemState(list,keep,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        SendMessageW(list,WM_SETREDRAW,TRUE,0);InvalidateRect(list,nullptr,TRUE);
    }
    // the set an action applies to: the selected set node, or the selected row of the User Defined list
    Text actionSet(){
        const Node* n=nodeOf(TreeView_GetSelection(tree));if(!n)return Text();
        if(n->pane==Pane::Set||((n->pane==Pane::Runs||n->pane==Pane::Log)&&!n->set.empty()))return n->set;
        if(n->pane==Pane::Sets&&GetFocus()==list){int r=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(r>=0){wchar_t t[256]{};ListView_GetItemText(list,r,0,t,256);return t;}}
        return Text();}
    void setMenu(HMENU m,bool forList){
        const Node* n=nodeOf(TreeView_GetSelection(tree));if(!n)return;Text s=actionSet();
        if(n->pane==Pane::Sets&&(!forList||s.empty())){HMENU sub=CreatePopupMenu();AppendMenuW(sub,MF_STRING,CmdNewSet,L"&Data Collector Set");AppendMenuW(m,MF_POPUP,UINT_PTR(sub),L"&New");}
        if(!s.empty()&&n->pane!=Pane::Log&&!(n->pane==Pane::Runs&&forList)){bool running=collectorSetState(s).running;
            AppendMenuW(m,MF_STRING|(running?MF_GRAYED:0),CmdStartSet,L"&Start");AppendMenuW(m,MF_STRING|(running?0:MF_GRAYED),CmdStopSet,L"S&top");
            AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING|(running?MF_GRAYED:0),CmdDeleteSet,L"&Delete");
            AppendMenuW(m,MF_STRING,CmdSetProperties,L"P&roperties");}
        if(n->pane==Pane::Set&&forList&&ListView_GetNextItem(list,-1,LVNI_SELECTED)>=0){while(GetMenuItemCount(m)>0)DeleteMenu(m,0,MF_BYPOSITION);AppendMenuW(m,MF_STRING,CmdCollectorProperties,L"P&roperties");}
        if(GetMenuItemCount(m)>0)AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        AppendMenuW(m,MF_STRING,CmdRefresh,L"Re&fresh");}
    void popup(HWND from,POINT p,bool forList){
        HMENU m=CreatePopupMenu();setMenu(m,forList);if(GetMenuItemCount(m)>0)AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,CmdHelpTopics,L"&Help");
        if(p.x==-1){RECT r{};GetWindowRect(from,&r);p={r.left+20,r.top+20};}
        TrackPopupMenu(m,TPM_RIGHTBUTTON,p.x,p.y,0,h,nullptr);DestroyMenu(m);}
    void setCommand(int id){
        Text s=actionSet();
        switch(id){
        case CmdRefresh:refreshSets();fillList();return;
        case CmdNewSet:{CollectorSet set;int action=2;if(!newCollectorSetWizard(h,set,action))return;saveCollectorSet(set);refreshSets();   // the selection stays, as on Windows 11
            if(action==0&&collectorSetProperties(h,set))saveCollectorSet(set);
            else if(action==1)runCollectorSet(set.name,true);
            fillList();return;}
        }
        if(s.empty())return;
        switch(id){
        case CmdStartSet:runCollectorSet(s,true);break;
        case CmdStopSet:runCollectorSet(s,false);break;
        case CmdDeleteSet:if(MessageBoxW(h,(L"Are you sure you want to delete \""+s+L"\"?").c_str(),L"Data Collector Set",MB_YESNO|MB_ICONWARNING)!=IDYES)return;
            deleteCollectorSet(s);TreeView_SelectItem(tree,udSets);refreshSets();break;
        case CmdSetProperties:{CollectorSet set;if(loadCollectorSet(s,set)&&collectorSetProperties(h,set))saveCollectorSet(set);break;}
        case CmdCollectorProperties:{CollectorSet set;if(loadCollectorSet(s,set)&&collectorProperties(h,set))saveCollectorSet(set);break;}
        }
        refreshSets();fillList();
    }
    HMENU menus(){
        HMENU bar=CreateMenu(),file=CreatePopupMenu(),action=CreatePopupMenu(),view=CreatePopupMenu(),window=CreatePopupMenu(),help=CreatePopupMenu();
        AppendMenuW(file,MF_STRING,CmdExit,L"E&xit");
        AppendMenuW(view,MF_STRING,CmdCustomize,L"C&ustomize...");
        AppendMenuW(window,MF_STRING|MF_GRAYED,0,L"&New Window from Here");
        AppendMenuW(help,MF_STRING,CmdHelpTopics,L"&Help Topics");AppendMenuW(help,MF_SEPARATOR,0,nullptr);AppendMenuW(help,MF_STRING,CmdAbout,L"&About Microsoft Management Console");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(file),L"&File");AppendMenuW(bar,MF_POPUP,UINT_PTR(action),L"&Action");AppendMenuW(bar,MF_POPUP,UINT_PTR(view),L"&View");
        AppendMenuW(bar,MF_POPUP,UINT_PTR(window),L"&Window");AppendMenuW(bar,MF_POPUP,UINT_PTR(help),L"&Help");return bar;}
    void fillAction(HMENU m){
        while(GetMenuItemCount(m)>0)DeleteMenu(m,0,MF_BYPOSITION);
        if(pane==Pane::Monitor){AppendMenuW(m,MF_STRING,CmdAdd,L"&Add Counters...\tCtrl+N");AppendMenuW(m,MF_STRING,CmdProperties,L"P&roperties\tCtrl+Q");AppendMenuW(m,MF_SEPARATOR,0,nullptr);}
        if(pane==Pane::Sets||pane==Pane::Set||pane==Pane::Runs||pane==Pane::Log){setMenu(m,false);AppendMenuW(m,MF_SEPARATOR,0,nullptr);}
        AppendMenuW(m,MF_STRING,CmdHelpTopics,L"&Help");}
    void build(){
        NONCLIENTMETRICSW m{sizeof(m)};SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(m),&m,0);font=CreateFontIndirectW(&m.lfMessageFont);LOGFONTW b=m.lfMessageFont;b.lfWeight=FW_BOLD;bold=CreateFontIndirectW(&b);
        SetMenu(h,menus());
        tool=CreateWindowExW(0,TOOLBARCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE|TBSTYLE_FLAT|TBSTYLE_TOOLTIPS|CCS_TOP,0,0,0,0,h,HMENU(INT_PTR(ToolId)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(tool,TB_BUTTONSTRUCTSIZE,sizeof(TBBUTTON),0);glyphs=makeGlyphs();SendMessageW(tool,TB_SETIMAGELIST,0,LPARAM(glyphs));
        TBBUTTON bt[]={{GBack,CmdBack,0,BTNS_BUTTON},{GForward,CmdForward,0,BTNS_BUTTON},{0,0,0,BTNS_SEP},{GUp,CmdUp,TBSTATE_ENABLED,BTNS_BUTTON},{GTree,CmdShowTree,TBSTATE_ENABLED|TBSTATE_CHECKED,BTNS_CHECK},
            {0,0,0,BTNS_SEP},{GHelp,CmdHelpTopics,TBSTATE_ENABLED,BTNS_BUTTON}};
        SendMessageW(tool,TB_ADDBUTTONSW,std::size(bt),LPARAM(bt));SendMessageW(tool,TB_AUTOSIZE,0,0);
        status=CreateWindowExW(0,STATUSCLASSNAMEW,nullptr,WS_CHILD|WS_VISIBLE,0,0,0,0,h,HMENU(INT_PTR(StatusId)),nullptr,nullptr);
        tree=CreateWindowExW(WS_EX_CLIENTEDGE,WC_TREEVIEWW,nullptr,WS_CHILD|WS_VISIBLE|TVS_HASBUTTONS|TVS_LINESATROOT|TVS_SHOWSELALWAYS,0,0,10,10,h,HMENU(INT_PTR(TreeId)),nullptr,nullptr);
        SetWindowTheme(tree,L"Explorer",nullptr);
        // tree icons from the shell (folders) and the console's own icon
        treeImages=ImageList_Create(16,16,ILC_COLOR32|ILC_MASK,4,0);
        HICON app=HICON(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),IMAGE_ICON,16,16,0));ImageList_AddIcon(treeImages,app);
        SHSTOCKICONINFO si{sizeof(si)};if(SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER,SHGSI_ICON|SHGSI_SMALLICON,&si))){ImageList_AddIcon(treeImages,si.hIcon);DestroyIcon(si.hIcon);}
        HIMAGELIST g=makeGlyphs();HICON chart=ImageList_GetIcon(g,GCurrent,ILD_NORMAL);ImageList_AddIcon(treeImages,chart);DestroyIcon(chart);
        HICON logIcon=ImageList_GetIcon(g,GLog,ILD_NORMAL);ImageList_AddIcon(treeImages,logIcon);DestroyIcon(logIcon);ImageList_Destroy(g);   // 3: a data collector set
        TreeView_SetImageList(tree,treeImages,TVSIL_NORMAL);
        root=insert(TVI_ROOT,L"Performance",0);tools=insert(root,L"Monitoring Tools",1);monitorNode=insert(tools,L"Performance Monitor",2);
        sets=insert(root,L"Data Collector Sets",1);udSets=insert(sets,L"User Defined",1);sysSets=insert(sets,L"System",1);
        reports=insert(root,L"Reports",1);udReports=insert(reports,L"User Defined",1);sysReports=insert(reports,L"System",1);
        TreeView_Expand(tree,root,TVE_EXPAND);TreeView_Expand(tree,tools,TVE_EXPAND);
        overview=CreateWindowExW(0,L"Orosi.PerfOverview",L"",WS_CHILD|WS_VSCROLL,0,0,10,10,h,nullptr,GetModuleHandleW(nullptr),this);
        empty=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,nullptr,WS_CHILD|LVS_REPORT|LVS_NOCOLUMNHEADER,0,0,10,10,h,nullptr,nullptr,nullptr);
        {LVCOLUMNW c{LVCF_WIDTH};c.cx=400;ListView_InsertColumn(empty,0,&c);}
        list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,nullptr,WS_CHILD|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,0,0,10,10,h,HMENU(INT_PTR(ListId)),nullptr,nullptr);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);SetWindowTheme(list,L"Explorer",nullptr);
        listBaseProc=WNDPROC(SetWindowLongPtrW(list,GWLP_WNDPROC,LONG_PTR(emptyListProc)));
        summary.create(overview,true);
        monitor.create(h,false);
        logView.create(h,false,true);
        refreshSets();
        TreeView_SelectItem(tree,root);select(root);
    }
    void select(HTREEITEM item){
        const Node* n=nodeOf(item);
        pane=item==monitorNode?Pane::Monitor:(item==root?Pane::Overview:(n?n->pane:Pane::Empty));
        KillTimer(h,2);
        if(pane==Pane::Log){Text log=runLogFile(n->run),error;SetState st=collectorSetState(n->set);
            bool collecting=st.running&&!_wcsicmp(st.output.c_str(),n->run.c_str());
            if(collecting||log.empty()||!logView.openLog(log,&error)){pane=Pane::Empty;ListView_DeleteAllItems(empty);
                Text note=collecting?L"Collecting data. The report is available when the data collector set stops.":(log.empty()?L"This report holds no performance counter log.":error);
                LVITEMW it{LVIF_TEXT};it.pszText=note.data();ListView_InsertItem(empty,&it);}}
        else if(pane==Pane::Empty)ListView_DeleteAllItems(empty);
        if(pane==Pane::Sets||pane==Pane::Set||pane==Pane::Runs){fillList();if(pane!=Pane::Runs)SetTimer(h,2,2000,nullptr);}   // the status follows the service
        ShowWindow(monitor.h,pane==Pane::Monitor?SW_SHOW:SW_HIDE);ShowWindow(overview,pane==Pane::Overview?SW_SHOW:SW_HIDE);ShowWindow(empty,pane==Pane::Empty?SW_SHOW:SW_HIDE);
        ShowWindow(logView.h,pane==Pane::Log?SW_SHOW:SW_HIDE);ShowWindow(list,pane==Pane::Sets||pane==Pane::Set||pane==Pane::Runs?SW_SHOW:SW_HIDE);
        SendMessageW(tool,TB_ENABLEBUTTON,CmdUp,item!=root);layout();
        SendMessageW(status,SB_SETTEXTW,0,LPARAM(pane==Pane::Empty?L"":L"Done"));
        PostMessageW(tree,WM_HSCROLL,SB_LEFT,0);           // a long node name is cut, the tree does not scroll sideways (after its own scroll)
    }
    void layout(){
        RECT r{};GetClientRect(h,&r);RECT tr{},sr{};GetWindowRect(tool,&tr);GetWindowRect(status,&sr);SendMessageW(tool,TB_AUTOSIZE,0,0);SendMessageW(status,WM_SIZE,0,0);
        int top=tr.bottom-tr.top+2,bottom=r.bottom-(sr.bottom-sr.top);int left=showTree?tree_w:0;
        ShowWindow(tree,showTree?SW_SHOW:SW_HIDE);if(showTree)MoveWindow(tree,2,top,tree_w-6,bottom-top-2,TRUE);
        for(HWND w:{monitor.h,overview,empty,list,logView.h})MoveWindow(w,left,top,r.right-left-2,bottom-top-2,TRUE);
    }
    LRESULT dispatch(UINT msg,WPARAM w,LPARAM l){
        switch(msg){
        case WM_CREATE:build();return 0;
        case WM_SIZE:layout();return 0;
        // the console tree has the focus first, as in MMC; switching windows keeps the control that had it
        case WM_ACTIVATE:if(LOWORD(w)==WA_INACTIVE){HWND f=GetFocus();if(f&&IsChild(h,f))lastFocus=f;}
            else SetFocus(lastFocus&&IsWindow(lastFocus)&&IsWindowVisible(lastFocus)?lastFocus:tree);return 0;
        case WM_SETFOCUS:if(tree)SetFocus(tree);return 0;
        case WM_INITMENUPOPUP:if(HMENU(w)==GetSubMenu(GetMenu(h),1))fillAction(HMENU(w));return 0;
        case WM_NOTIFY:{auto n=reinterpret_cast<NMHDR*>(l);
            if(n->idFrom==TreeId&&n->code==TVN_SELCHANGEDW){select(reinterpret_cast<NMTREEVIEWW*>(n)->itemNew.hItem);return 0;}
            // context menus of the tree nodes and of the list rows; a double-click opens a set or a collector
            if(n->idFrom==TreeId&&n->code==NM_RCLICK){TVHITTESTINFO hit{};GetCursorPos(&hit.pt);POINT screen=hit.pt;ScreenToClient(tree,&hit.pt);
                if(HTREEITEM at=TreeView_HitTest(tree,&hit)){TreeView_SelectItem(tree,at);if(nodeOf(at))popup(tree,screen,false);}return 1;}
            if(n->idFrom==ListId&&n->code==NM_RCLICK){POINT p{};GetCursorPos(&p);popup(list,p,true);return 1;}
            if(n->idFrom==ListId&&n->code==NM_DBLCLK){int r=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(r<0)return 0;
                if(pane==Pane::Set)setCommand(CmdCollectorProperties);
                else if(pane==Pane::Sets||pane==Pane::Runs){wchar_t t[256]{};ListView_GetItemText(list,r,0,t,256);HTREEITEM sel=TreeView_GetSelection(tree);
                    for(HTREEITEM c=TreeView_GetChild(tree,sel);c;c=TreeView_GetNextSibling(tree,c)){wchar_t name[256]{};TVITEMW it{TVIF_TEXT};it.hItem=c;it.pszText=name;it.cchTextMax=256;
                        if(TreeView_GetItem(tree,&it)&&!_wcsicmp(name,t)){TreeView_Expand(tree,sel,TVE_EXPAND);TreeView_SelectItem(tree,c);break;}}}
                return 0;}
            if(n->idFrom==ListId&&n->code==LVN_KEYDOWN&&reinterpret_cast<NMLVKEYDOWN*>(n)->wVKey==VK_DELETE&&pane==Pane::Sets){setCommand(CmdDeleteSet);return 0;}
            if(n->code==TTN_GETDISPINFOW){auto t=reinterpret_cast<NMTTDISPINFOW*>(n);
                static const std::pair<int,const wchar_t*> tips[]={{CmdBack,L"Back"},{CmdForward,L"Forward"},{CmdUp,L"Up one level"},{CmdShowTree,L"Show/Hide Console Tree"},{CmdHelpTopics,L"Help"}};
                for(auto& [id,tip]:tips)if(int(t->hdr.idFrom)==id){t->lpszText=const_cast<wchar_t*>(tip);break;}return 0;}
            return 0;}
        case WM_COMMAND:{int id=LOWORD(w);
            switch(id){
            case CmdExit:DestroyWindow(h);return 0;
            case CmdShowTree:showTree=!showTree;SendMessageW(tool,TB_CHECKBUTTON,CmdShowTree,showTree);layout();return 0;
            case CmdUp:{HTREEITEM cur=TreeView_GetSelection(tree),parent=cur?TreeView_GetParent(tree,cur):nullptr;if(parent)TreeView_SelectItem(tree,parent);return 0;}
            case CmdAbout:MessageBoxW(h,L"Performance Monitor\nOrosi Management Console",L"About",MB_ICONINFORMATION);return 0;
            case CmdHelpTopics:case CmdCustomize:return 0;
            default:if(id>=CmdNewSet&&id<=CmdRefresh){setCommand(id);return 0;}
                if(id>=CmdCurrent&&id<=CmdRemoveAll&&pane==Pane::Monitor)monitor.command(id);
                else if(id>=CmdCurrent&&id<=CmdRemoveAll&&pane==Pane::Log)logView.command(id);
                return 0;}}
        case WM_TIMER:if(w==2&&(pane==Pane::Sets||pane==Pane::Set)&&GetForegroundWindow()==h)fillList();return 0;
        case WM_CONTEXTMENU:{POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};   // Shift+F10 and the menu key on the tree or the list
            if(HWND(w)==tree&&nodeOf(TreeView_GetSelection(tree))){if(p.x==-1){RECT r{};if(TreeView_GetItemRect(tree,TreeView_GetSelection(tree),&r,TRUE)){p={r.left,r.bottom};ClientToScreen(tree,&p);}}popup(tree,p,false);return 0;}
            if(HWND(w)==list){if(p.x==-1){int r=ListView_GetNextItem(list,-1,LVNI_SELECTED);RECT rc{};if(r>=0&&ListView_GetItemRect(list,r,&rc,LVIR_LABEL)){p={rc.left,rc.bottom};ClientToScreen(list,&p);}}popup(list,p,true);return 0;}
            break;}
        case WM_DESTROY:if(font)DeleteObject(font);if(bold)DeleteObject(bold);if(glyphs)ImageList_Destroy(glyphs);if(treeImages)ImageList_Destroy(treeImages);PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(h,msg,w,l);
    }
public:
    // The overview: "Overview of Performance Monitor" and "System Summary" bands as on Windows 11.
    static LRESULT CALLBACK overviewProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<Frame*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){self=static_cast<Frame*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,LONG_PTR(self));}
        if(!self)return DefWindowProcW(w,msg,wp,lp);
        auto bands=[&](RECT r,RECT& head1,RECT& text1,RECT& head2,RECT& box2){head1={10,8,r.right-10,30};text1={10,30,r.right-10,240};head2={10,248,r.right-10,270};box2={20,276,r.right-20,r.bottom-12};};
        if(msg==WM_SIZE){RECT r;GetClientRect(w,&r);RECT a,b,c,d;bands(r,a,b,c,d);if(self->summary.h)MoveWindow(self->summary.h,d.left+2,d.top+2,d.right-d.left-4,d.bottom-d.top-4,TRUE);InvalidateRect(w,nullptr,TRUE);return 0;}
        if(msg==WM_PAINT){PAINTSTRUCT ps;HDC dc=BeginPaint(w,&ps);RECT r;GetClientRect(w,&r);RECT h1,t1,h2,b2;bands(r,h1,t1,h2,b2);
            HBRUSH page=CreateSolidBrush(RGB(240,240,240));FillRect(dc,&r,page);DeleteObject(page);
            auto head=[&](RECT hr,const wchar_t* text){int span=std::max<int>(1,hr.bottom-hr.top);   // a light vertical gradient, drawn line by line
                for(int y=hr.top;y<hr.bottom;++y){int k=244-(244-216)*(y-hr.top)/span;HPEN gp=CreatePen(PS_SOLID,1,RGB(k,k,k));auto go=SelectObject(dc,gp);MoveToEx(dc,hr.left,y,nullptr);LineTo(dc,hr.right,y);SelectObject(dc,go);DeleteObject(gp);}
                HBRUSH e=CreateSolidBrush(RGB(160,160,160));FrameRect(dc,&hr,e);DeleteObject(e);SetBkMode(dc,TRANSPARENT);auto o=SelectObject(dc,self->font);RECT tr=hr;tr.left+=6;DrawTextW(dc,text,-1,&tr,DT_SINGLELINE|DT_VCENTER);SelectObject(dc,o);};
            head(h1,L"Overview of Performance Monitor");head(h2,L"System Summary");
            auto o=SelectObject(dc,self->font);SetTextColor(dc,RGB(0,0,0));RECT tx{t1.left+56,t1.top+10,t1.right-10,t1.bottom};
            const wchar_t* body=L"You can use Performance Monitor to view performance data either in real time or from a log file. Create Data Collector Sets to configure and schedule performance counter, event trace, and configuration data collection so that you can analyze the results and view reports.\n\n"
                L"To begin, expand Monitoring Tools and click Performance Monitor, or expand Data Collector Sets or Reports.";
            DrawTextW(dc,body,-1,&tx,DT_WORDBREAK);
            DrawIconEx(dc,t1.left+12,t1.top+12,LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1)),32,32,0,nullptr,DI_NORMAL);
            HBRUSH white=CreateSolidBrush(RGB(255,255,255));FillRect(dc,&b2,white);DeleteObject(white);HBRUSH e=CreateSolidBrush(RGB(160,160,160));FrameRect(dc,&b2,e);DeleteObject(e);
            SelectObject(dc,o);EndPaint(w,&ps);return 0;}
        return DefWindowProcW(w,msg,wp,lp);
    }
};
}

int showPerformanceMonitor(Target target){
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_TREEVIEW_CLASSES|ICC_BAR_CLASSES|ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&cc);
    HINSTANCE inst=GetModuleHandleW(nullptr);
    WNDCLASSW view{};view.lpfnWndProc=PerfView::proc;view.hInstance=inst;view.hCursor=LoadCursorW(nullptr,IDC_ARROW);view.hbrBackground=HBRUSH(COLOR_3DFACE+1);view.lpszClassName=L"Orosi.PerfView";
    WNDCLASSW graph{};graph.lpfnWndProc=PerfView::graphProc;graph.hInstance=inst;graph.hCursor=LoadCursorW(nullptr,IDC_ARROW);graph.lpszClassName=L"Orosi.PerfGraph";
    WNDCLASSW over{};over.lpfnWndProc=Frame::overviewProc;over.hInstance=inst;over.hCursor=LoadCursorW(nullptr,IDC_ARROW);over.lpszClassName=L"Orosi.PerfOverview";
    wincheck(RegisterClassW(&view)&&RegisterClassW(&graph)&&RegisterClassW(&over),L"Register Performance Monitor classes");
    Frame app(std::move(target));WNDCLASSW wc{};wc.lpfnWndProc=Frame::proc;wc.hInstance=inst;wc.hIcon=LoadIconW(inst,MAKEINTRESOURCEW(1));
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=HBRUSH(COLOR_3DFACE+1);wc.lpszClassName=L"Orosi.PerformanceMonitor";
    wincheck(RegisterClassW(&wc)!=0,L"Register Performance Monitor window");
    HWND h=CreateWindowW(wc.lpszClassName,L"Performance Monitor",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1000,700,nullptr,nullptr,inst,&app);
    wincheck(h!=nullptr,L"Create Performance Monitor window");ShowWindow(h,SW_SHOWNORMAL);
    // Windows 11 keys of the Performance Monitor control
    ACCEL keys[]={{FVIRTKEY|FCONTROL,'N',CmdAdd},{FVIRTKEY|FCONTROL,'Q',CmdProperties},{FVIRTKEY|FCONTROL,'H',CmdHighlight},{FVIRTKEY|FCONTROL,'G',CmdGraphType},
        {FVIRTKEY|FCONTROL,'F',CmdFreeze},{FVIRTKEY|FCONTROL,'U',CmdUpdate},{FVIRTKEY|FCONTROL,'C',CmdCopy},{FVIRTKEY|FCONTROL,'V',CmdPaste},{FVIRTKEY|FCONTROL,'L',CmdLogData}};
    HACCEL accel=CreateAcceleratorTableW(keys,int(std::size(keys)));MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){
        // the control's keys work while the frame or the control has the focus, not inside dialogs
        if(accel&&GetAncestor(msg.hwnd,GA_ROOT)==h&&TranslateAcceleratorW(h,accel,&msg))continue;
        if(msg.message==WM_KEYDOWN&&msg.wParam==VK_TAB&&GetAncestor(msg.hwnd,GA_ROOT)==h&&app.cycleFocus())continue;
        TranslateMessage(&msg);DispatchMessageW(&msg);}
    if(accel)DestroyAcceleratorTable(accel);return int(msg.wParam);
}
}
