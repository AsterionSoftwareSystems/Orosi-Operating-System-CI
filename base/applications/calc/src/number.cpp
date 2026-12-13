#include "engine.hpp"
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <algorithm>

calc_t calc{};
namespace orosi {
void initialize() {
    calc.base=IDC_RADIO_DEC; calc.degr=IDC_RADIO_RAD;
#ifdef ENABLE_MULTI_PRECISION
    mpfr_set_default_prec(256);
    mpfr_set_default_rounding_mode(MPFR_RNDN);
#endif
}
std::string backend() {
#ifdef ENABLE_MULTI_PRECISION
    return "MPFR 256-bit";
#else
    return "IEEE binary64";
#endif
}
Real::Real() {
    rpn_alloc(&number);rpn_zero(&number);
#ifdef ENABLE_MULTI_PRECISION
    mpq_init(rational);
#endif
}
Real::~Real() {
#ifdef ENABLE_MULTI_PRECISION
    mpq_clear(rational);
#endif
    rpn_free(&number);
}
#ifdef ENABLE_MULTI_PRECISION
void Real::syncRational(){
    if(mpz_sizeinbase(mpq_numref(rational),2)+mpz_sizeinbase(mpq_denref(rational),2)>16384)
        throw Error("Exact arithmetic exceeds 16384 bits");
    mpfr_set_q(number.mf,rational,MPFR_RNDN);check();
}
static std::string integerString(mpz_srcptr n){
    std::string s(mpz_sizeinbase(n,10)+2,'\0');mpz_get_str(s.data(),10,n);s.resize(strlen(s.c_str()));return s;
}
#endif
Real::Real(const Real& other):Real() { *this=other; }
Real& Real::operator=(const Real& other) {
#ifdef ENABLE_MULTI_PRECISION
    mpfr_set(number.mf,other.number.mf,MPFR_RNDN);
    exact=other.exact;if(exact)mpq_set(rational,other.rational);
#else
    number.f=other.number.f;
#endif
    return *this;
}
Real::Real(double d):Real() {
#ifdef ENABLE_MULTI_PRECISION
    mpfr_set_d(number.mf,d,MPFR_RNDN);
    exact=std::isfinite(d)&&std::trunc(d)==d;
    if(exact)mpq_set_d(rational,d);
#else
    number.f=d;
#endif
    check();
}
Real::Real(const std::string& s):Real() {
    if(s.empty()||s.size()>6000) throw Error("Invalid number");
#ifdef ENABLE_MULTI_PRECISION
    if(s.find('/')!=s.npos){
        if(mpq_set_str(rational,s.c_str(),10)||!mpz_sgn(mpq_denref(rational)))throw Error("Invalid fraction");
        mpq_canonicalize(rational);syncRational();return;
    }
    if(mpfr_set_str(number.mf,s.c_str(),10,MPFR_RNDN))throw Error("Invalid number");
    check();
    auto e=s.find_first_of("eE");
    std::string digits=s.substr(0,e);
    int power=0;
    if(e!=s.npos){
        auto exponent=s.substr(e+1);
        if(!exponent.empty()&&exponent.front()=='+')exponent.erase(0,1);
        auto parsed=std::from_chars(exponent.data(),exponent.data()+exponent.size(),power);
        if(parsed.ec!=std::errc{}||parsed.ptr!=exponent.data()+exponent.size()||power>4900||power< -4900)
            throw Error("Decimal exponent outside exact range");
    }
    auto dot=digits.find('.');
    if(dot!=digits.npos){power-=int(digits.size()-dot-1);digits.erase(dot,1);}
    if(mpz_set_str(mpq_numref(rational),digits.c_str(),10))throw Error("Invalid decimal");
    if(power<0)mpz_ui_pow_ui(mpq_denref(rational),10,static_cast<unsigned long>(-power));
    else if(power>0){mpz_t scale;mpz_init(scale);mpz_ui_pow_ui(scale,10,power);
        mpz_mul(mpq_numref(rational),mpq_numref(rational),scale);mpz_clear(scale);}
    mpq_canonicalize(rational);syncRational();
#else
    auto [p,ec]=std::from_chars(s.data(),s.data()+s.size(),number.f);
    if(ec!=std::errc{}||p!=s.data()+s.size()) throw Error("Invalid or out-of-range number");
#endif
    check();
}
void Real::check() const {
#ifdef ENABLE_MULTI_PRECISION
    if(!mpfr_number_p(number.mf)) throw Error("Undefined or out-of-range result");
    if(!mpfr_zero_p(number.mf) && std::abs(mpfr_get_exp(number.mf))>32768) throw Error("Exponent exceeds calculator range");
#else
    if(!std::isfinite(number.f)) throw Error("Undefined or out-of-range result");
#endif
}
double Real::approximate() const {
#ifdef ENABLE_MULTI_PRECISION
    return mpfr_get_d(number.mf,MPFR_RNDN);
#else
    return number.f;
#endif
}
std::string Real::text(bool full) const {
    char buffer[128]{};
#ifdef ENABLE_MULTI_PRECISION
    if(exact && (full||mpz_cmp_ui(mpq_denref(rational),1)==0)){
        auto numerator=integerString(mpq_numref(rational));
        if(mpz_cmp_ui(mpq_denref(rational),1)!=0)numerator+="/"+integerString(mpq_denref(rational));
        return numerator;
    }
    if(mpfr_zero_p(number.mf)) return "0";
    mpfr_snprintf(buffer,sizeof(buffer),full?"%.79Rg":"%.40Rg",number.mf);
#else
    if(!number.f) return "0";
    auto r=full?std::to_chars(buffer,buffer+127,number.f):
                std::to_chars(buffer,buffer+127,number.f,std::chars_format::general,15);
    if(r.ec!=std::errc{}) throw Error("Formatting failed");
#endif
    return buffer;
}
Real binary(std::string_view op,const Real& a,const Real& b) {
    Real r;
#ifdef ENABLE_MULTI_PRECISION
    if(a.exact&&b.exact&&(op=="+"||op=="-"||op=="*"||op=="/")){
        if(op=="+")mpq_add(r.rational,a.rational,b.rational);
        else if(op=="-")mpq_sub(r.rational,a.rational,b.rational);
        else if(op=="*")mpq_mul(r.rational,a.rational,b.rational);
        else{
            if(!mpq_sgn(b.rational))throw Error("Division by zero");
            mpq_div(r.rational,a.rational,b.rational);
        }
        r.syncRational();return r;
    }
    r.exact=false;
    auto x=a.number.mf,y=b.number.mf; auto z=r.number.mf;
    if(op=="+") mpfr_add(z,x,y,MPFR_RNDN);
    else if(op=="-") mpfr_sub(z,x,y,MPFR_RNDN);
    else if(op=="*") mpfr_mul(z,x,y,MPFR_RNDN);
    else if(op=="/") mpfr_div(z,x,y,MPFR_RNDN);
    else if(op=="mod") mpfr_fmod(z,x,y,MPFR_RNDN);
    else if(op=="^") mpfr_pow(z,x,y,MPFR_RNDN);
    else throw Error("Unknown operator");
#else
    auto x=a.number.f,y=b.number.f; auto& z=r.number.f;
    if(op=="+") z=x+y;
    else if(op=="-") z=x-y;
    else if(op=="*") z=x*y;
    else if(op=="/") z=x/y;
    else if(op=="mod") z=std::fmod(x,y);
    else if(op=="^") z=std::pow(x,y);
    else throw Error("Unknown operator");
#endif
    r.check(); return r;
}
Real unary(std::string_view op,Real v,Angle angle) {
    calc.degr=angle==Angle::Degrees?IDC_RADIO_DEG:angle==Angle::Gradians?IDC_RADIO_GRAD:IDC_RADIO_RAD;
    calc.is_nan=FALSE;
    if(op=="%" ) return binary("/",v,Real(100));
    if(op=="neg") return binary("-",Real(0),v);
    if(op=="sqr")return binary("*",v,v);
    if(op=="cube")return binary("*",binary("*",v,v),v);
    if(op=="recip")return binary("/",Real(1),v);
#ifdef ENABLE_MULTI_PRECISION
    if(op=="abs"&&v.exact){mpq_abs(v.rational,v.rational);v.syncRational();return v;}
    v.exact=false;
#endif
    if(op=="floor"||op=="ceil"||op=="round"){
#ifdef ENABLE_MULTI_PRECISION
        if(op=="floor")mpfr_floor(v.number.mf,v.number.mf);
        else if(op=="ceil")mpfr_ceil(v.number.mf,v.number.mf);
        else mpfr_round(v.number.mf,v.number.mf);
#else
        auto d=v.number.f;v.number.f=op=="floor"?std::floor(d):op=="ceil"?std::ceil(d):std::round(d);
#endif
        return v;
    }
    for(auto [name,inverse]:std::initializer_list<std::pair<std::string_view,std::string_view>>{
        {"sec","cos"},{"csc","sin"},{"cot","tan"},{"sech","cosh"},{"csch","sinh"},{"coth","tanh"}})
        if(op==name)return binary("/",Real(1),unary(inverse,v,angle));
    if(op=="abs") {
#ifdef ENABLE_MULTI_PRECISION
        mpfr_abs(v.number.mf,v.number.mf,MPFR_RNDN);
#else
        v.number.f=std::abs(v.number.f);
#endif
        return v;
    }
    if(op=="!" || op=="fact") {
#ifdef ENABLE_MULTI_PRECISION
        if(!mpfr_integer_p(v.number.mf)||mpfr_sgn(v.number.mf)<0||mpfr_cmp_ui(v.number.mf,2000)>0)
            throw Error("Factorial requires an integer from 0 to 2000");
#else
        if(v.number.f<0 || v.number.f>170 || std::trunc(v.number.f)!=v.number.f)
            throw Error("Factorial requires an integer from 0 to 170");
#endif
        rpn_fact(&v.number);
    } else {
        bool reflect=false;
        if(angle!=Angle::Radians && (op=="sin"||op=="cos"||op=="tan")) {
            Real cycle(angle==Angle::Degrees?360:400);
            v=binary("mod",v,cycle);
            if(std::signbit(v.approximate())){reflect=op!="cos";v=unary("abs",v,angle);}
            int quarter=angle==Angle::Degrees?90:100;
            for(int i=0;i<4;++i){
#ifdef ENABLE_MULTI_PRECISION
                bool equal=mpfr_cmp_ui(v.number.mf,static_cast<unsigned long>(i*quarter))==0;
#else
                bool equal=v.number.f==i*quarter;
#endif
                if(!equal)continue;
                static constexpr int sine[]={0,1,0,-1},cosine[]={1,0,-1,0};
                if(op=="tan"&&!cosine[i])throw Error("Tangent undefined at this angle");
                int value=op=="sin"?sine[i]:op=="cos"?cosine[i]:0;
                return Real(reflect?-value:value);
            }
        }else if(angle==Angle::Radians&&(op=="sin"||op=="cos"||op=="tan")&&std::signbit(v.approximate())){
            reflect=op!="cos";v=unary("abs",v,angle);
        }
        struct Function { std::string_view name; void (*call)(calc_number_t*); };
        static const Function functions[]={
            {"pi",rpn_pi},{"sin",rpn_sin},{"cos",rpn_cos},{"tan",rpn_tan},
            {"asin",rpn_asin},{"acos",rpn_acos},{"atan",rpn_atan},{"sinh",rpn_sinh},
            {"cosh",rpn_cosh},{"tanh",rpn_tanh},{"asinh",rpn_asinh},{"acosh",rpn_acosh},
            {"atanh",rpn_atanh},{"sqrt",rpn_sqrt},{"cbrt",rpn_cbrt},{"ln",rpn_ln},
            {"log",rpn_log},{"exp",rpn_exp},{"exp10",rpn_exp10},{"int",rpn_int},
            {"frac",rpn_frac},{"recip",rpn_reci},{"sqr",rpn_exp2},{"cube",rpn_exp3},
            {"dms",rpn_dec2dms},{"degrees",rpn_dms2dec}};
        auto f=std::find_if(std::begin(functions),std::end(functions),[&](auto& n){return n.name==op;});
        if(f==std::end(functions)) throw Error("Unknown function");
        f->call(&v.number);
        if(reflect&&!calc.is_nan)rpn_sign(&v.number);
    }
    if(calc.is_nan) throw Error("Function outside its domain");
    v.check(); return v;
}
}
