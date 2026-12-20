#include "graph.hpp"
#include <cmath>
#include <algorithm>
#include <sstream>
#include <iomanip>

namespace orosi {
static std::string trim(std::string s){
    auto p=s.find_first_not_of(" \t");return p==s.npos?"":s.substr(p,s.find_last_not_of(" \t")-p+1);
}
void Graph::plot(const std::string& text) {
    if(text.size()>2048)throw Error("Graph input too long");
    std::vector<Curve> next;
    std::istringstream ss(text);std::string line;
    while(std::getline(ss,line,'|')){
        line=trim(line);if(line.empty())throw Error("Empty curve");
        if(next.size()>=4)throw Error("Up to four curves");
        std::string formula=line;int shade=0;bool vertical=false,implicit=false;
        auto sign=line.find_first_of("=<>");
        if(sign!=line.npos){
            auto axis=trim(line.substr(0,sign));
            char op=line[sign];shade=op=='>'?1:op=='<'?-1:0;
            formula=line.substr(sign+1+(op!='='&&sign+1<line.size()&&line[sign+1]=='='));
            Expression rhs(formula);
            vertical=axis=="x"&&!shade&&!rhs.uses("x")&&!rhs.uses("y");
            implicit=!vertical&&(axis!="y"||rhs.uses("y"));
            if(implicit)formula="("+axis+")-("+formula+")";
        }
        next.push_back({line,Expression(formula),shade,vertical,{},{},implicit,{},{}});
    }
    if(next.empty())throw Error("Enter a graph expression");
    auto previous=std::move(curves);
    curves=std::move(next);
    try {sample();}catch(...){curves=std::move(previous);throw;}
}
void Graph::viewport(double x,double y,double range){
    auto oldX=cx,oldY=cy,oldSpan=span;
    cx=std::clamp(x,-1e9,1e9);cy=std::clamp(y,-1e9,1e9);span=std::clamp(range,1e-6,1e6);
    try{sample();}catch(...){cx=oldX;cy=oldY;span=oldSpan;throw;}
}
void Graph::sample(){
    auto next=curves;
    for(auto& c:next){
        c.samples.clear();c.roots.clear();
        int steps=std::clamp(int(12000/c.expression.cost()),80,512);
        Real a(parameter);
        if(c.implicit){
            c.lines.clear();c.cells.clear();
            int count=std::clamp(int(std::sqrt(26000./c.expression.cost())),20,90);
            double delta=2*span/count;
            std::vector<double> values(size_t(count+1)*(count+1));
            auto at=[&](int i,int j)->double&{return values[size_t(j)*(count+1)+i];};
            for(int j=0;j<=count;++j){
                Real y(cy-span+j*delta);
                for(int i=0;i<=count;++i){
                    try {at(i,j)=c.expression.evaluate(Real(cx-span+i*delta),Angle::Radians,nullptr,&y,&a).approximate();}
                    catch(const Error&){at(i,j)=NAN;}
                }
            }
            if(std::none_of(values.begin(),values.end(),[](double t){return std::isfinite(t);}))
                throw Error("Relation has no finite samples in this range");
            for(int j=0;j<count;++j)for(int i=0;i<count;++i){
                double x=cx-span+i*delta,y=cy-span+j*delta;
                std::array<double,4> v={at(i,j),at(i+1,j),at(i+1,j+1),at(i,j+1)};
                if(!std::all_of(v.begin(),v.end(),[](double t){return std::isfinite(t);}))continue;
                if(c.shade && (v[0]+v[1]+v[2]+v[3])*c.shade>0)c.cells.push_back({x,y,x+delta,y+delta});
                std::array<double,4> px={x,x+delta,x+delta,x},py={y,y,y+delta,y+delta};
                std::array<double,4> segment{};int used=0;
                for(int k=0;k<4;++k){int m=(k+1)%4;
                    if((v[k]<0)==(v[m]<0))continue;
                    double t=v[k]/(v[k]-v[m]);
                    segment[used++]=px[k]+t*(px[m]-px[k]);segment[used++]=py[k]+t*(py[m]-py[k]);
                    if(used==4){c.lines.push_back(segment);used=0;}
                }
            }
            continue;
        }
        if(c.vertical){
            auto x=c.expression.evaluate(Real(),Angle::Radians,nullptr,nullptr,&a).approximate();
            if(!std::isfinite(x))throw Error("Coordinate out of range");
            c.samples={{x,cy-span,false},{x,cy+span,true}};continue;
        }
        auto sampleAt=[&](double x){
            try{return c.expression.evaluate(Real(x),Angle::Radians,nullptr,nullptr,&a).approximate();}
            catch(const Error&){return std::numeric_limits<double>::quiet_NaN();}
        };
        double prev=std::numeric_limits<double>::quiet_NaN(),px=0;
        bool defined=false;
        for(int i=0;i<=steps;++i){
            double x=cx-span+2*span*i/steps,y=sampleAt(x);
            bool join=std::isfinite(y)&&std::isfinite(prev);
            if(join && std::abs(y-prev)>span/3){
                double middle=sampleAt((px+x)/2);
                join=std::isfinite(middle)&&std::abs(middle-(y+prev)/2)<span*.2;
            }
            if(std::isfinite(y)){
                defined=true;c.samples.push_back({x,y,join});
                if(y==0 && prev!=0)c.roots.push_back(x);
                else if(join && ((prev<0&&y>0)||(prev>0&&y<0))) {
                    double a=px,b=x,at=0;bool valid=true;
                    for(int step=0;step<32;++step){at=sampleAt((a+b)/2);
                        if(!std::isfinite(at)){valid=false;break;}
                        if((at<0)==(prev<0))a=(a+b)/2;else b=(a+b)/2;}
                    if(valid&&std::abs(at)<1e-6*(1+std::min(std::abs(prev),std::abs(y))))c.roots.push_back((a+b)/2);
                }
            }
            prev=y;px=x;
        }
        if(!defined)throw Error("Curve has no finite samples in this range");
    }
    curves.swap(next);
}
static std::string compact(double x){std::ostringstream s;s<<std::setprecision(6)<<x;return s.str();}
std::string Graph::describe(double x)const{
    std::string s="x="+compact(x);
    for(auto& c:curves){s+="   "+c.label+" : ";
        if(c.implicit){s+="implicit relation";continue;}
        Real a(parameter);
        try{s+=compact(c.expression.evaluate(Real(x),Angle::Radians,nullptr,nullptr,&a).approximate());}catch(const Error&){s+="undefined";}
        if(!c.roots.empty()){s+="   zeros ";for(size_t i=0;i<std::min<size_t>(3,c.roots.size());++i){if(i)s+=", ";s+=compact(c.roots[i]);}}
        if(!c.vertical&&c.samples.size()>2){
            auto mm=std::minmax_element(c.samples.begin(),c.samples.end(),[](auto p,auto q){return p.y<q.y;});
            s+="   sampled range ["+compact(mm.first->y)+", "+compact(mm.second->y)+"]";
        }
    }
    return s;
}
void Graph::paint(HDC dc,RECT r,bool dark)const{
    auto old=SaveDC(dc);
    auto bg=dark?RGB(27,31,36):RGB(253,253,254);
    SetDCBrushColor(dc,bg);FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    int w=r.right-r.left,h=r.bottom-r.top;if(w<2||h<2){RestoreDC(dc,old);return;}
    auto X=[&](double x){return r.left+int(std::clamp((x-cx)/span,-4.,4.)*w/2+w/2);};
    auto Y=[&](double y){return r.top+int(h/2-std::clamp((y-cy)/span,-4.,4.)*h/2);};
    SelectObject(dc,GetStockObject(DC_PEN));SetBkMode(dc,TRANSPARENT);
    auto line=[&](int x,int y,int a,int b){MoveToEx(dc,x,y,nullptr);LineTo(dc,a,b);};
    double raw=span/3,scale=std::pow(10.,std::floor(std::log10(raw)));
    double step=scale*(raw/scale>=5?5:raw/scale>=2?2:1);
    SetDCPenColor(dc,dark?RGB(60,66,74):RGB(220,226,231));
    SetTextColor(dc,dark?RGB(202,206,213):RGB(70,74,80));
    for(int i=0;i<20;++i){
        double x=(std::ceil((cx-span)/step)+i)*step,y=(std::ceil((cy-span)/step)+i)*step;
        if(x<=cx+span){line(X(x),r.top,X(x),r.bottom);auto s=compact(x);TextOutA(dc,X(x)+2,r.bottom-18,s.c_str(),int(s.size()));}
        if(y<=cy+span){line(r.left,Y(y),r.right,Y(y));auto s=compact(y);TextOutA(dc,r.left+2,Y(y),s.c_str(),int(s.size()));}
    }
    SetDCPenColor(dc,dark?RGB(170,175,180):RGB(100,106,110));
    line(X(0),r.top,X(0),r.bottom);line(r.left,Y(0),r.right,Y(0));
    const COLORREF colors[]={RGB(35,153,222),RGB(224,101,57),RGB(139,109,213),RGB(35,169,126)};
    for(size_t i=0;i<curves.size();++i){
        auto color=colors[i];
        SetDCBrushColor(dc,RGB((GetRValue(bg)*3+GetRValue(color))/4,(GetGValue(bg)*3+GetGValue(color))/4,(GetBValue(bg)*3+GetBValue(color))/4));
        for(auto box:curves[i].cells){RECT cell{X(box[0]),Y(box[3]),X(box[2])+1,Y(box[1])+1};FillRect(dc,&cell,(HBRUSH)GetStockObject(DC_BRUSH));}
        SetDCPenColor(dc,color);
        for(auto s:curves[i].lines)line(X(s[0]),Y(s[1]),X(s[2]),Y(s[3]));
        for(auto p:curves[i].samples){
            if(curves[i].shade){POINT current;GetCurrentPositionEx(dc,&current);
                line(X(p.x),Y(p.y),X(p.x),curves[i].shade>0?r.top:r.bottom);
                MoveToEx(dc,current.x,current.y,nullptr);}
            if(p.joined)LineTo(dc,X(p.x),Y(p.y));else MoveToEx(dc,X(p.x),Y(p.y),nullptr);
        }
    }
    RestoreDC(dc,old);
}
}
