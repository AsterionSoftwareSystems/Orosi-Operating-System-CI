#include "engine.hpp"
#include <cmath>
#include <cstdio>
#include <iostream>
using namespace orosi;
namespace {
int count=0;
void expect(bool pass,const std::string& context){++count;if(!pass)throw Error("Failed: "+context);}
auto eval(const std::string& s){return Expression(s).evaluate();}
void expectNear(const std::string& s,double expected,double tol=1e-12){
    auto v=eval(s).approximate();expect(std::abs(v-expected)<=tol*std::max(1.,std::abs(expected)),s);
}
template<class F>void reject(F f,std::string s){try{f();}catch(const Error&){++count;return;}throw Error("Expected rejection: "+s);}
}
int main(){
try{
    initialize();expectNear("2+3*4",14);expect(Expression("2+3*4",true).evaluate().text()=="20","standard chain");
    expect(Expression("200+10%",true).evaluate().text()=="220","percent");
    expectNear("-2^2",-4);expectNear("2^-2",.25);expectNear("2^3^2",512);expectNear("0!",1);expectNear("10!",3628800);
    expectNear("sqrt(9)+cbrt(-27)",0);expectNear("mean(1;2;3)",2);expectNear("sd(1;2;3)",1);expectNear("abs(-3)+int(2.8)+frac(2.25)",5.25);
    expectNear("ln(e)",1);expectNear("asin(.5)",std::asin(.5));expectNear("asinh(-1e10)",std::asinh(-1e10));
    for(auto a:{Angle::Degrees,Angle::Gradians}){
        auto cycle=a==Angle::Degrees?360:400;
        expect(Expression("sin("+std::to_string(cycle)+")").evaluate(Real(),a).text()=="0","full-turn sine");
        expect(Expression("cos("+std::to_string(cycle)+")").evaluate(Real(),a).text()=="1","full-turn cosine");
        reject([&]{Expression("tan("+std::to_string(-cycle/4)+")").evaluate(Real(),a);},"tan pole");
    }
    for(auto s:{"1/0","sqrt(-1)","ln(0)","asin(2)","(-1)!","3.5!","99999999!","1e999999999","1..2","12foo","sin(","1+"})
        reject([&]{eval(s);},s);
    reject([]{eval(std::string(300,'(')+"1"+std::string(300,')'));},"depth");
#ifdef ENABLE_MULTI_PRECISION
    expect(eval("(1e1000+1)-1e1000").text()=="1","exact cancellation");
    expect(eval("1/7*7-1").text()=="0","exact rational arithmetic");
    expect(eval("1/7").text().substr(0,36)=="0.1428571428571428571428571428571428","MPFR digits");
#else
    expect(eval("(1e60+1)-1e60").text()=="0","binary64 rounding");
#endif
    expect(Expression("ffffffffffffffff+1",false,16).integer(64)==0,"64-bit wrap");
    expect(Expression("80 >> 1",false,16).integer(8)==192,"sign extension");
    expect(Expression("80 >>> 1",false,16).integer(8)==64,"logical shift");
    expect(Expression("80 rol 1",false,16).integer(8)==1,"rotate");
    expect(Expression("7 nand 3",false,10).integer(8)==252,"nand");
    expect(Expression("8000000000000000 / ffffffffffffffff",false,16).integer(64)==(uint64_t(1)<<63),"signed limit");
    reject([]{Expression("100",false,16).integer(8);},"word range");
    reject([]{Expression("102",false,2).integer(8);},"base");
    expect(dateDifference("2024-02-28","2024-03-01")=="2 days (0y 0m 2d)","leap difference");
    expect(offsetDate("2024-02-29",1,0,0)=="2025-02-28","clamp");
    expect(offsetDate("2024-01-31",0,1,1)=="2024-03-01","month end");
    reject([]{offsetDate("1900-02-29",0,0,0);},"Gregorian century");
    reject([]{offsetDate("9999-12-31",0,0,1);},"date overflow");
    auto known=[](int a,int b,const char* value,double answer){
        const Unit *from=nullptr,*to=nullptr;for(auto& u:units()){if(u.id==a)from=&u;if(u.id==b)to=&u;}
        expect(from&&to,"fixture units exist");
        expect(std::abs(convert(Real(value),*from,*to).approximate()-answer)<1e-9,"known conversion");
    };
    known(IDS_TEMPERATURE_FAHRENHEIT,IDS_TEMPERATURE_CELSIUS,"32",0);
    known(IDS_TEMPERATURE_CELSIUS,IDS_TEMPERATURE_FAHRENHEIT,"100",212);
    known(IDS_LENGTH_INCHES,IDS_LENGTH_CENTIMETERS,"1",2.54);
    known(IDS_AREA_SQUARE_MILLIMETERS,IDS_AREA_SQUARE_METER,"1000000",1);
    known(IDS_VOLUME_GALLONS_LIQUID_US,IDS_VOLUME_LITERS,"1",3.785411784);
    known(IDS_LENGTH_MILES,IDS_LENGTH_KILOMETERS,"1",1.609344);
    expectNear("2(3+4)",14);expectNear("2pi",2*std::acos(-1.));
    expectNear("logbase(8;2)+root(16;2)",7);
    expect(Expression("sin(-1e-60)").evaluate(Real(),Angle::Degrees).approximate()<0,"small negative angle");
    for(auto& u:units()){
        auto v=Expression(u.from).evaluate(Real(12.345));
        auto r=Expression(u.to).evaluate(v);
        expect(std::abs(r.approximate()-12.345)<1e-8,"unit "+std::to_string(u.id)+" "+u.from+" / "+u.to);
    }
    std::cout<<backend()<<": "<<count<<" checks passed\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
