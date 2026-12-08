// Orosi: System Information's /report (text) and /nfo (XML) documents, every page of the category
// tree with System Summary first. Language: C++20.
#include "console.hpp"
namespace orosi {
namespace {
// XML 1.0 Char: tab, CR, LF, U+0020-U+D7FF, U+E000-U+FFFD and paired surrogates; anything else becomes U+FFFD
Text escape(const Text& s){
    Text o;o.reserve(s.size());
    for(size_t i=0;i<s.size();++i){wchar_t ch=s[i];
        if(ch>=0xD800&&ch<=0xDBFF&&i+1<s.size()&&s[i+1]>=0xDC00&&s[i+1]<=0xDFFF){o+=ch;o+=s[++i];continue;}
        if(!xmlChar(ch)){o+=wchar_t(0xFFFD);continue;}
        if(ch==L'&')o+=L"&amp;";else if(ch==L'<')o+=L"&lt;";else if(ch==L'>')o+=L"&gt;";else if(ch==L'"')o+=L"&quot;";else o+=ch;}
    return o;
}
}
bool xmlChar(wchar_t ch){return ch==L'\t'||ch==L'\r'||ch==L'\n'||(ch>=0x20&&ch<0xD800)||(ch>=0xE000&&ch<=0xFFFD);}
InfoDocuments infoDocuments(Target target,const std::function<bool()>& stop){
    InfoDocuments d;d.text.assign(1,wchar_t(0xfeff));
    d.xml=Text(1,wchar_t(0xfeff))+L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n<MsInfo>\r\n";
    auto page=[&](const Text& title,const Rows& rows){
        d.text+=L"["+title+L"]\r\n\r\n";d.xml+=L"<Category name=\""+escape(title)+L"\">\r\n";
        for(auto& r:rows){d.text+=r.name+L"\t"+r.type+L"\t"+r.value+L"\r\n";
            d.xml+=L"<Data><Item>"+escape(r.name)+L"</Item><Category>"+escape(r.type)+L"</Category><Value>"+escape(r.value)+L"</Value></Data>\r\n";}
        d.text+=L"\r\n";d.xml+=L"</Category>\r\n";};
    target.channel=L"summary";page(L"System Summary",inspect(Module::Information,target,stop));
    for(auto& c:infoCategories()){target.channel=c.key;Rows rows;
        try{rows=inspect(Module::Information,target,stop);}catch(const Failure& f){rows.push_back({L"Unavailable",c.title,describe(f)});}
        page(c.title,rows);}
    d.xml+=L"</MsInfo>\r\n";return d;
}
}
