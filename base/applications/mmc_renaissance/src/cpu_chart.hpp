#pragma once
#include "console.hpp"
#include <cwchar>
#include <algorithm>
namespace orosi {
// Performance Monitor's line chart: one series per counter row (name = counter, type = instance,
// value = last sample), 60 samples each, with a legend. Percentage counters use a 0-100 scale;
// other counters are scaled to the largest value in their window, as the Windows chart's autoscale does.
class CpuChart {
    struct Series {Text key;std::vector<double> samples;};
    std::vector<Series> series;
    static bool percent(const Text& key){return !key.empty()&&key[0]==L'%';}
public:
    void reset(){series.clear();}
    void record(const Rows& rows){
        for(auto& row:rows){
            wchar_t* end=nullptr;double value=wcstod(row.value.c_str(),&end);
            if(end==row.value.c_str())continue;   // no sample yet (rate counters need two)
            Text key=row.name+L" ("+row.type+L")";
            auto it=std::find_if(series.begin(),series.end(),[&](const Series& s){return s.key==key;});
            if(it==series.end()){series.push_back({key,{}});it=series.end()-1;}
            if(it->samples.size()==60)it->samples.erase(it->samples.begin());
            it->samples.push_back(value);
        }
    }
    void paint(const DRAWITEMSTRUCT& d,HFONT font,HBRUSH background,bool dark,UINT dpi)const{
        static const COLORREF palette[]={RGB(0,120,215),RGB(232,17,35),RGB(16,137,62),RGB(255,140,0),RGB(136,23,152),RGB(0,153,188)};
        auto dc=d.hDC;int saved=SaveDC(dc);auto r=d.rcItem;FillRect(dc,&r,background);SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
        auto text=dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT);SetTextColor(dc,text);
        int line=MulDiv(18,dpi,96);
        if(series.empty()){DrawTextW(dc,L"Performance Monitor \x00B7 awaiting samples",-1,&r,DT_LEFT|DT_TOP|DT_SINGLELINE);RestoreDC(dc,saved);return;}
        // legend: colour, counter (instance), last value
        RECT legend=r;int x=legend.left;
        for(size_t i=0;i<series.size();++i){
            auto& s=series[i];wchar_t last[48]{};swprintf_s(last,L"%.1f",s.samples.back());
            Text label=s.key+L" "+last;SIZE size{};GetTextExtentPoint32W(dc,label.c_str(),int(label.size()),&size);
            int swatch=MulDiv(12,dpi,96);
            if(x+swatch+size.cx+MulDiv(16,dpi,96)>legend.right&&x>legend.left){x=legend.left;legend.top+=line;}
            RECT box{x,legend.top+line/4,x+swatch,legend.top+line/4+swatch};HBRUSH b=CreateSolidBrush(palette[i%6]);FillRect(dc,&box,b);DeleteObject(b);
            RECT t{x+swatch+4,legend.top,legend.right,legend.top+line};SetTextColor(dc,text);DrawTextW(dc,label.c_str(),-1,&t,DT_LEFT|DT_TOP|DT_SINGLELINE);
            x+=swatch+4+size.cx+MulDiv(16,dpi,96);
        }
        r.top=legend.top+line+MulDiv(4,dpi,96);r.bottom-=5;
        if(r.bottom>r.top){
            SelectObject(dc,GetStockObject(DC_PEN));SetDCPenColor(dc,GetSysColor(COLOR_GRAYTEXT));
            for(int pct:{0,25,50,75,100}){int y=r.bottom-MulDiv(r.bottom-r.top,pct,100);MoveToEx(dc,r.left,y,nullptr);LineTo(dc,r.right,y);}
            for(size_t i=0;i<series.size();++i){
                auto& s=series[i];double top=100.0;
                if(!percent(s.key)){top=*std::max_element(s.samples.begin(),s.samples.end())*1.1;if(top<=0)top=1;}
                HPEN pen=CreatePen(PS_SOLID,MulDiv(2,dpi,96),palette[i%6]);HGDIOBJ old=SelectObject(dc,pen);
                for(size_t k=0;k<s.samples.size();++k){
                    int px=r.right-2-MulDiv(r.right-r.left-2,int(s.samples.size()-1-k),59);
                    double v=std::clamp(s.samples[k]/top,0.0,1.0);int py=r.bottom-int(v*(r.bottom-r.top));
                    if(k)LineTo(dc,px,py);else MoveToEx(dc,px,py,nullptr);
                }
                SelectObject(dc,old);DeleteObject(pen);
            }
        }
        RestoreDC(dc,saved);
    }
};
}
