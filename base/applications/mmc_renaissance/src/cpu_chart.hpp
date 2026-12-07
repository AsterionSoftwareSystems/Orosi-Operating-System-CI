#pragma once
#include "console.hpp"
#include <optional>
namespace orosi {
class CpuChart {
    std::vector<unsigned> samples;
public:
    void reset(){samples.clear();}
    void record(const Rows& rows){
        for(auto& row:rows)if(row.name==L"_Total"){
            wchar_t* end=nullptr;auto value=wcstoul(row.type.c_str(),&end,10);
            if(end!=row.type.c_str()&&!*end&&value<=100){if(samples.size()==60)samples.erase(samples.begin());samples.push_back(unsigned(value));}break;
        }
    }
    void paint(const DRAWITEMSTRUCT& d,HFONT font,HBRUSH background,bool dark,UINT dpi)const{
        auto dc=d.hDC;int saved=SaveDC(dc);auto r=d.rcItem;FillRect(dc,&r,background);SelectObject(dc,font);SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,dark?RGB(245,245,245):GetSysColor(COLOR_WINDOWTEXT));Text title=L"Total CPU · "+(samples.empty()?Text(L"awaiting samples"):std::to_wstring(samples.back())+L"%");
        DrawTextW(dc,title.c_str(),-1,&r,DT_LEFT|DT_TOP|DT_SINGLELINE);r.top+=MulDiv(24,dpi,96);r.bottom-=5;
        if(r.bottom>r.top){SelectObject(dc,GetStockObject(DC_PEN));SetDCPenColor(dc,GetSysColor(COLOR_GRAYTEXT));
            for(int pct:{0,50,100}){int y=r.bottom-MulDiv(r.bottom-r.top,pct,100);MoveToEx(dc,r.left,y,nullptr);LineTo(dc,r.right,y);}
            auto color=dark?RGB(105,201,255):GetSysColor(COLOR_HIGHLIGHT);SetDCPenColor(dc,color);
            for(size_t i=0;i<samples.size();++i){int x=r.right-2-MulDiv(r.right-r.left-2,int(samples.size()-1-i),59);
                int y=r.bottom-MulDiv(r.bottom-r.top,samples[i],100);if(i)LineTo(dc,x,y);else MoveToEx(dc,x,y,nullptr);SetPixelV(dc,x,y,color);}}
        RestoreDC(dc,saved);
    }
};
}