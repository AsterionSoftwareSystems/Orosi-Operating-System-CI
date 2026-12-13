#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include "calc.h"

namespace orosi {
struct Error : std::runtime_error { using runtime_error::runtime_error; };
enum class Angle { Degrees, Radians, Gradians };
class Real {
public:
    calc_number_t number{};
#ifdef ENABLE_MULTI_PRECISION
    mpq_t rational;
    bool exact=true;
    void syncRational();
#endif
    Real();
    explicit Real(double value);
    explicit Real(const std::string& literal);
    Real(const Real&);
    Real& operator=(const Real&);
    ~Real();
    void check() const;
    double approximate() const;
    std::string text(bool full=false) const;
};
void initialize();
std::string backend();
Real binary(std::string_view op,const Real& a,const Real& b);
Real unary(std::string_view op,Real value,Angle angle);
struct Node {
    std::string token;
    std::vector<size_t> args;
};
class Expression {
    std::vector<Node> nodes;
    bool standard;
    int radix;
public:
    explicit Expression(const std::string& input,bool standard=false,int radix=0);
    Real evaluate(const Real& x=Real(),Angle angle=Angle::Radians,std::string* repeat=nullptr,
                  const Real* y=nullptr,const Real* parameter=nullptr) const;
    bool uses(std::string_view variable) const;
    uint64_t integer(int width) const;
    size_t cost() const { return nodes.size(); }
};
std::string integerText(uint64_t n,int base,int width);
std::string offsetDate(std::string date,int years,int months,int days);
std::string dateDifference(std::string first,std::string second);
struct Unit { int category,id; std::string from,to; std::wstring label; };
const std::vector<Unit>& units();
Real convert(const Real&,const Unit&,const Unit&);
}
