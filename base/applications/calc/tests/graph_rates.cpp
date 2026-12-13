#include "graph.hpp"
#include "rates.hpp"
#include <cmath>
#include <algorithm>
#include <iostream>
using namespace orosi;
int main(int argc,char** argv){
try{
    initialize();
    if(argc==2&&std::string(argv[1])=="--live"){
        auto rates=downloadRates();std::cout<<"ECB "<<rates.date<<" "<<rates.units.size()<<" currencies\n";return 0;
    }
    auto check=[](bool b,const char* s){if(!b)throw Error(s);};
    Graph g;g.parameter=2;g.plot("a*x | y=x^2-4 | x=3");
    check(g.curves.size()==3,"overlays");check(g.curves[1].roots.size()==2,"two roots");
    check(std::abs(g.curves[1].roots[0]+2)<1e-8&&std::abs(g.curves[1].roots[1]-2)<1e-8,"root locations");
    check(g.curves[2].vertical,"vertical line");
    g.plot("1/x");check(g.curves[0].roots.empty(),"pole is not a root");
    check(std::count_if(g.curves[0].samples.begin(),g.curves[0].samples.end(),[](auto p){return !p.joined;})>=2,"discontinuity");
    g.plot("x^2+y^2<=4");check(g.curves[0].implicit&&!g.curves[0].lines.empty()&&!g.curves[0].cells.empty(),"implicit disk");
    bool rejected=false;try{g.plot("invalid(x)");}catch(const Error&){rejected=true;}
    check(rejected&&g.curves[0].implicit,"preserve last valid plot");
    auto rates=readRates("<Cube time='2024-02-29'><Cube currency='USD' rate='1.25'/></Cube>");
    check(rates.units.size()==2&&convert(Real(4),rates.units[0],rates.units[1]).text()=="5","ECB direction");
    for(auto bad:{"","<Cube time='2024-02-30'/>","<Cube time='2024-02-29'><Cube currency='USD' rate='0'/>"}){
        bool failed=false;try{readRates(bad);}catch(const Error&){failed=true;}check(failed,"invalid feed");
    }
    std::cout<<"Graph, relation, discontinuity, rollback and currency checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
