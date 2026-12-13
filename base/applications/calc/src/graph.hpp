#pragma once
#include "engine.hpp"
#include <array>
namespace orosi {
struct Sample { double x,y; bool joined; };
struct Curve {
    std::string label;
    Expression expression;
    int shade=0;
    bool vertical=false;
    std::vector<Sample> samples;
    std::vector<double> roots;
    bool implicit=false;
    std::vector<std::array<double,4>> lines;
    std::vector<std::array<double,4>> cells;
};
class Graph {
public:
    std::vector<Curve> curves;
    double cx=0,cy=0,span=10,parameter=1;
    void plot(const std::string& text);
    void sample();
    void viewport(double x,double y,double range);
    void paint(HDC dc,RECT r,bool dark) const;
    std::string describe(double x) const;
};
}
