#include "engine.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cctype>
#include <limits>
#include <cmath>

namespace orosi {
namespace {
bool digit(char c){ return c>='0'&&c<='9'; }
bool letter(char c){ return c>='a'&&c<='z'; }
class Parser {
    const std::string& s;
    std::vector<Node>& nodes;
    size_t p=0;
    bool standard;
    int radix;
    void space(){ while(p<s.size() && std::isspace(static_cast<unsigned char>(s[p]))) ++p; }
    bool take(char c){ space(); if(p<s.size()&&s[p]==c){++p;return true;}return false; }
    size_t emit(std::string op,std::vector<size_t> args={}) {
        if(nodes.size()>=256) throw Error("Expression exceeds 256 terms");
        nodes.push_back({std::move(op),std::move(args)});return nodes.size()-1;
    }
    std::string op() {
        space();
        for(auto v:{">>>","<<",">>","nand","nor","xor","and","rol","ror","mod","or","+","-","*","/","^","&","|","%"})
            if(s.compare(p,strlen(v),v)==0) return v;
        return {};
    }
    int precedence(const std::string& v) const {
        if(v.empty()) return -1;
        if(v=="or"||v=="|"||v=="nor") return 1;
        if(v=="xor"||(radix&&v=="^")) return 2;
        if(v=="and"||v=="&"||v=="nand") return 3;
        if(v=="<<"||v==">>"||v==">>>"||v=="rol"||v=="ror") return 4;
        if(v=="+"||v=="-") return 5;
        if(v=="^") return 8;
        return standard?5:6;
    }
    size_t primary(int depth) {
        if(depth>48) throw Error("Nesting exceeds 48 levels");
        space();
        if(take('-')) return emit("neg",{expression(7,depth+1)});
        if(take('+')) return expression(7,depth+1);
        if(take('~')) return emit("not",{expression(9,depth+1)});
        if(take('(')) {
            auto n=expression(0,depth+1);
            if(!take(')')) throw Error("Missing closing parenthesis");
            return n;
        }
        size_t start=p;
        if(radix) {
            while(p<s.size()&&(digit(s[p])||(s[p]>='a'&&s[p]<='f'))) ++p;
            if(p!=start) return emit(s.substr(start,p-start));
        } else if(p<s.size()&&(digit(s[p])||s[p]=='.')) {
            while(p<s.size()&&digit(s[p])) ++p;
            if(p<s.size()&&s[p]=='.') {++p;while(p<s.size()&&digit(s[p]))++p;}
            if(p<s.size()&&s[p]=='e'&&(p+1==s.size()||digit(s[p+1])||s[p+1]=='+'||s[p+1]=='-')) {
                ++p;if(p<s.size()&&(s[p]=='-'||s[p]=='+'))++p;
                auto exponent=p;while(p<s.size()&&digit(s[p]))++p;
                if(exponent==p) throw Error("Missing exponent");
            }
            return emit(s.substr(start,p-start));
        }
        while(p<s.size()&&(letter(s[p])||digit(s[p]))) ++p;
        if(start==p) throw Error("Expected a number or function");
        auto name=s.substr(start,p-start);
        if(!radix&&(name=="pi"||name=="e"||name=="x"||name=="y"||name=="a"))return emit(name);
        if(!take('(')) {
            if(name=="not" && radix) return emit("not",{expression(9,depth+1)});
            throw Error("Unknown name or missing parenthesis");
        }
        std::vector<size_t> args;
        do {args.push_back(expression(0,depth+1));} while(take(',')||take(';'));
        if(!take(')')) throw Error("Missing closing parenthesis");
        return emit(name,std::move(args));
    }
    size_t expression(int floor,int depth) {
        auto left=primary(depth);
        while(true) {
            if(!radix && take('!')) {left=emit("!",{left});continue;}
            if(!radix && take('%')) {left=emit("%",{left});continue;}
            auto token=op();
            bool implicit=!radix&&token.empty()&&p<s.size()&&(s[p]=='('||letter(s[p]));
            if(implicit)token="*";
            int level=precedence(token);
            if(level<floor) break;
            if(!implicit)p+=token.size();
            auto right=expression(level+((!radix&&token=="^")?0:1),depth+1);
            left=emit(token,{left,right});
        }
        return left;
    }
public:
    Parser(const std::string& input,std::vector<Node>& output,bool chain,int base):
        s(input),nodes(output),standard(chain),radix(base){}
    void parse(){expression(0,0);space();if(p!=s.size())throw Error("Unexpected input");}
};
uint64_t maskFor(int w) {
    if(w!=8&&w!=16&&w!=32&&w!=64) throw Error("Invalid word size");
    return w==64?UINT64_MAX:(uint64_t(1)<<w)-1;
}
int64_t signedWord(uint64_t x,int w){
    auto mask=maskFor(w);x&=mask;
    if(x&(uint64_t(1)<<(w-1))) x|=~mask;
    return std::bit_cast<int64_t>(x);
}
}
Expression::Expression(const std::string& input,bool chain,int base):standard(chain),radix(base) {
    if(input.size()>16384) throw Error("Expression exceeds 16384 characters");
    if(base && base!=2&&base!=8&&base!=10&&base!=16) throw Error("Invalid radix");
    auto text=input;
    for(auto& c:text) if(c>='A'&&c<='Z') c=static_cast<char>(c+32);
    Parser(text,nodes,chain,base).parse();
}
bool Expression::uses(std::string_view variable) const {
    return std::any_of(nodes.begin(),nodes.end(),[&](const Node& n){return n.args.empty()&&n.token==variable;});
}
Real Expression::evaluate(const Real& x,Angle angle,std::string* repeat,const Real* y,const Real* parameter) const {
    if(radix) throw Error("Expected a real expression");
    std::vector<Real> result;result.reserve(nodes.size());
    for(const auto& n:nodes) {
        auto& t=n.token;
        if(n.args.empty()) {
            if(t=="x") result.push_back(x);
            else if(t=="y"||t=="a"){auto ptr=t=="y"?y:parameter;if(!ptr)throw Error("Unbound variable");result.push_back(*ptr);}
            else if(t=="pi") result.push_back(unary("pi",Real(),angle));
            else if(t=="e") result.push_back(unary("exp",Real(1),angle));
            else result.emplace_back(t);
        } else if(t=="sum"||t=="mean"||t=="sd"||t=="sdp") {
            Real sum;
            for(auto i:n.args) sum=binary("+",sum,result[i]);
            if(t=="sum") result.push_back(sum);
            else {
                Real mean=binary("/",sum,Real(double(n.args.size())));
                if(t=="mean") result.push_back(mean);
                else {
                    Real variance;
                    for(auto i:n.args){auto d=binary("-",result[i],mean);variance=binary("+",variance,binary("*",d,d));}
                    result.push_back(unary("sqrt",binary("/",variance,Real(double(n.args.size()-(t=="sd")))),angle));
                }
            }
        } else if(n.args.size()==1) result.push_back(unary(t,result[n.args[0]],angle));
        else if(n.args.size()==2) {
            auto& a=result[n.args[0]];Real b=result[n.args[1]];
            if(standard&&(t=="+"||t=="-")&&nodes[n.args[1]].token=="%") b=binary("*",a,b);
            if(repeat && &n==&nodes.back()) *repeat=" "+t+" ("+b.text(true)+")";
            if(t=="logbase")result.push_back(binary("/",unary("ln",a,angle),unary("ln",b,angle)));
            else if(t=="root")result.push_back(binary("^",a,binary("/",Real(1),b)));
            else result.push_back(binary(t,a,b));
        } else throw Error("Wrong number of arguments");
    }
    return result.back();
}
uint64_t Expression::integer(int w) const {
    if(!radix) throw Error("Expected programmer expression");
    uint64_t mask=maskFor(w);
    std::vector<uint64_t> results;results.reserve(nodes.size());
    for(const auto& n:nodes) {
        uint64_t v=0; auto& t=n.token;
        if(n.args.empty()) {
            auto [p,ec]=std::from_chars(t.data(),t.data()+t.size(),v,radix);
            if(ec!=std::errc{}||p!=t.data()+t.size()||v>mask) throw Error("Digit or value outside word size");
        } else {
            auto a=results[n.args[0]];
            if(n.args.size()==1) {
                if(t=="not") v=~a;
                else if(t=="neg") v=0-a;
                else throw Error("Invalid unary operation");
            } else if(n.args.size()==2) {
                auto b=results[n.args[1]];
                if(t=="+")v=a+b;else if(t=="-")v=a-b;else if(t=="*")v=a*b;
                else if(t=="or"||t=="|")v=a|b;else if(t=="and"||t=="&")v=a&b;
                else if(t=="xor"||t=="^")v=a^b;else if(t=="nand")v=~(a&b);else if(t=="nor")v=~(a|b);
                else if(t=="/"||t=="mod"||t=="%"){
                    if(!b)throw Error("Division by zero");
                    auto x=signedWord(a,w),y=signedWord(b,w);
                    if(x==INT64_MIN&&y==-1)v=t=="/"?a:0;
                    else v=static_cast<uint64_t>(t=="/"?x/y:x%y);
                } else if(t=="rol"||t=="ror"){
                    auto k=b%w;
                    if(t=="ror") k=(w-k)%w;
                    v=k?(a<<k)|(a>>(w-k)):a;
                } else if(t=="<<")v=b>=unsigned(w)?0:a<<b;
                else if(t==">>>")v=b>=unsigned(w)?0:a>>b;
                else if(t==">>")v=static_cast<uint64_t>(signedWord(a,w)>>std::min<uint64_t>(b,w-1));
                else throw Error("Invalid integer operator");
            } else throw Error("Wrong number of arguments");
        }
        results.push_back(v&mask);
    }
    return results.back();
}
std::string integerText(uint64_t n,int base,int w) {
    n&=maskFor(w);
    if(base==10)return std::to_string(signedWord(n,w));
    if(base!=2&&base!=8&&base!=16)throw Error("Invalid radix");
    char buf[66];auto end=std::to_chars(buf,buf+66,n,base).ptr;
    std::string s(buf,end);for(auto& c:s)if(c>='a'&&c<='f')c=static_cast<char>(c-32);
    return s;
}
}
