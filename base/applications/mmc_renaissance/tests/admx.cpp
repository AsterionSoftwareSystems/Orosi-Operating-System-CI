#include "admx.hpp"
#include <iostream>
#include <cstring>
#include <algorithm>
using namespace orosi;
// Clean-room ADMX/ADML parser test. Parses the shipped Orosi templates and checks the model the
// Administrative Templates tree is built from, then a synthetic store (written to %TEMP%) for the
// shapes third-party templates use: cross-file category refs through <using>, nested element
// values, duplicate display names, class="Both", string/delete values and a malformed template
// next to a good one. Host-runnable: no OS contracts, no VM required.
static const AdmxPolicy* find(const AdmxBundle& b,const wchar_t* name){
    for(auto& p:b.policies)if(p.name==name)return &p;return nullptr;}
static const AdmxCategory* category(const AdmxBundle& b,const wchar_t* name){
    for(auto& c:b.categories)if(c.name==name)return &c;return nullptr;}
static const Text core=L"Orosi.Policies.Core";
static void put(const Text& path,const char* utf8){
    HANDLE h=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    wincheck(h!=INVALID_HANDLE_VALUE,L"Write synthetic template");DWORD n=0;WriteFile(h,utf8,DWORD(strlen(utf8)),&n,nullptr);CloseHandle(h);}
static int synthetic(){
    wchar_t tmp[MAX_PATH]{};if(!GetTempPathW(MAX_PATH,tmp))return 30;
    Text folder=Text(tmp)+L"orosi-admx-test-"+std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(),nullptr);CreateDirectoryW((folder+L"\\en-US").c_str(),nullptr);
    put(folder+L"\\good.admx",
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<policyDefinitions revision=\"1.0\" schemaVersion=\"1.0\">\n"
        "<policyNamespaces><target prefix=\"third\" namespace=\"Third.Party\"/><using prefix=\"orosi\" namespace=\"Orosi.Policies.Core\"/></policyNamespaces>\n"
        "<categories><category name=\"Vendor\" displayName=\"$(string.Vendor)\"><parentCategory ref=\"orosi:OrosiRoot\"/></category>\n"
        "<category name=\"Other\" displayName=\"$(string.Other)\"><parentCategory ref=\"Vendor\"/></category></categories>\n"
        "<policies>\n"
        "<policy name=\"Switch\" class=\"Both\" displayName=\"Same name\" key=\"Software\\Policies\\Third\" valueName=\"Switch\"><parentCategory ref=\"Vendor\"/></policy>\n"
        "<policy name=\"Mode\" class=\"Machine\" displayName=\"Same name\" key=\"Software\\Policies\\Third\" valueName=\"Mode\"><parentCategory ref=\"Other\"/>\n"
        "<enabledValue><string>fast</string></enabledValue><disabledValue><delete/></disabledValue>\n"
        "<elements><enum id=\"Mode_Level\" valueName=\"Level\"><item displayName=\"$(string.Low)\"><value><decimal value=\"1\"/></value></item></enum>\n"
        "<decimal id=\"Mode_Limit\" valueName=\"Limit\" minValue=\"1\" maxValue=\"99\"/></elements></policy>\n"
        "<policy name=\"Big\" class=\"User\" displayName=\"Big\" key=\"Software\\Policies\\Third\" valueName=\"Big\"><parentCategory ref=\"Vendor\"/>\n"
        "<enabledValue><longDecimal value=\"4294967296\"/></enabledValue><disabledValue><decimal value=\"0\"/></disabledValue></policy>\n"
        "</policies></policyDefinitions>\n");
    put(folder+L"\\en-US\\good.adml",
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<policyDefinitionResources revision=\"1.0\" schemaVersion=\"1.0\"><resources><stringTable>\n"
        "<string id=\"Vendor\">Vendor</string><string id=\"Other\">Other</string><string id=\"Low\">Low</string></stringTable></resources></policyDefinitionResources>\n");
    put(folder+L"\\bad.admx","<?xml version=\"1.0\"?>\n<policyDefinitions><policies><policy name=\"Broken\" class=\"User\"><parentCategory ref=\"x\"/></policies>\n");
    AdmxBundle b=loadPolicyDefinitions(folder,L"xx-XX"); // no xx-XX resources: en-US fallback resolves the strings
    auto cleanup=[&]{DeleteFileW((folder+L"\\good.admx").c_str());DeleteFileW((folder+L"\\bad.admx").c_str());DeleteFileW((folder+L"\\en-US\\good.adml").c_str());RemoveDirectoryW((folder+L"\\en-US").c_str());RemoveDirectoryW(folder.c_str());};
    int rc=0;
    if(b.errors.size()!=1||b.errors[0].file!=L"bad.admx")rc=31;                       // the malformed template is reported, not fatal
    else if(b.policies.size()!=3||b.categories.size()!=2)rc=32;                        // the good one loaded whole
    else if(!category(b,L"Vendor")||category(b,L"Vendor")->parent!=core+L":OrosiRoot")rc=33; // <using> prefix resolved to the namespace
    else if(category(b,L"Other")->parent!=L"Third.Party:Vendor")rc=34;                 // bare ref -> own namespace
    else if(category(b,L"Vendor")->displayName!=L"Vendor")rc=35;                       // en-US fallback
    else{const AdmxPolicy* sw=find(b,L"Switch"),*mode=find(b,L"Mode"),*big=find(b,L"Big");
        if(!sw||!mode||!big)rc=36;
        else if(sw->policyClass!=PolicyClass::Both||sw->hasEnabled||sw->hasDisabled||!policyEditable(*sw))rc=37; // valueName-only On/Off
        else if(mode->elements.size()!=2||mode->elements[0].type!=L"enum"||mode->elements[1].type!=L"decimal")rc=38; // nested <decimal> inside <enum> is not an element
        else if(!mode->elements[1].hasMax||mode->elements[1].maxValue!=99||mode->elements[1].minValue!=1)rc=39;
        else if(mode->enabledValue.kind!=AdmxValueKind::String||mode->enabledValue.text!=L"fast"||mode->disabledValue.kind!=AdmxValueKind::Delete)rc=40;
        else if(big->enabledValue.kind!=AdmxValueKind::LongDecimal||big->enabledValue.text!=L"4294967296")rc=41;
        else if(policyEditable(*mode))rc=42;                                              // two elements: needs the full editor
        else if(sw->identity()!=L"Third.Party:Switch"||mode->identity()!=L"Third.Party:Mode"||sw->displayName!=mode->displayName)rc=43;
        else{ // duplicate display names resolve by identity, and a row without identity falls back to name + class
            Row r{L"Same name",L"M:Third.Party:Other",{}};r.identity=policyIdentity(*mode);
            if(findPolicy(b,r)!=mode)rc=44;
            else{Row u{L"Same name",L"U:Third.Party:Vendor",{}};if(findPolicy(b,u)!=sw)rc=45;}}}
    cleanup();return rc;
}
#include "gpo_files.hpp"
// gpedit parity increment: enum items, boolean values, list attributes, enabledList, supportedOn
// definitions and ADML presentations in the parser; the full-value registry round trip the property
// dialog relies on (scratch HKCU key); comment.cmtx and scripts.ini round trips (%TEMP%).
static int extended(){
    wchar_t tmp[MAX_PATH]{};if(!GetTempPathW(MAX_PATH,tmp))return 50;
    Text folder=Text(tmp)+L"orosi-admx-ext-"+std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(folder.c_str(),nullptr);CreateDirectoryW((folder+L"\\en-US").c_str(),nullptr);
    put(folder+L"\\ext.admx",
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<policyDefinitions revision=\"1.0\" schemaVersion=\"1.0\">\n"
        "<policyNamespaces><target prefix=\"ext\" namespace=\"Ext.Policies\"/></policyNamespaces>\n"
        "<supportedOn><definitions><definition name=\"SUPPORTED_Orosi\" displayName=\"$(string.SupportedOrosi)\"/></definitions></supportedOn>\n"
        "<categories><category name=\"Root\" displayName=\"$(string.Root)\"/></categories>\n"
        "<policies><policy name=\"Full\" class=\"Machine\" displayName=\"$(string.Full)\" explainText=\"$(string.FullHelp)\" presentation=\"$(presentation.Full)\" key=\"Software\\Policies\\OrosiTest\\Ext\" valueName=\"Full\">\n"
        "<parentCategory ref=\"Root\"/><supportedOn ref=\"SUPPORTED_Orosi\"/>\n"
        "<enabledValue><decimal value=\"1\"/></enabledValue><disabledValue><decimal value=\"0\"/></disabledValue>\n"
        "<enabledList><item key=\"Software\\Policies\\OrosiTest\\Ext\" valueName=\"Extra\"><value><string>yes</string></value></item></enabledList>\n"
        "<elements><boolean id=\"Flag\" valueName=\"Flag\"><trueValue><decimal value=\"7\"/></trueValue><falseValue><decimal value=\"3\"/></falseValue></boolean>\n"
        "<enum id=\"Level\" valueName=\"Level\" required=\"true\"><item displayName=\"$(string.Low)\"><value><decimal value=\"1\"/></value></item><item displayName=\"$(string.High)\"><value><string>high</string></value></item></enum>\n"
        "<list id=\"Items\" key=\"Software\\Policies\\OrosiTest\\Ext\\Items\" explicitValue=\"true\"/>\n"
        "<multiText id=\"Lines\" valueName=\"Lines\"/><text id=\"Name\" valueName=\"Name\" maxLength=\"8\"/><decimal id=\"Count\" valueName=\"Count\" minValue=\"1\" maxValue=\"10\"/></elements></policy></policies></policyDefinitions>\n");
    put(folder+L"\\en-US\\ext.adml",
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<policyDefinitionResources revision=\"1.0\" schemaVersion=\"1.0\"><resources><stringTable>\n"
        "<string id=\"Root\">Root</string><string id=\"Full\">Full policy</string><string id=\"FullHelp\">Help text</string><string id=\"SupportedOrosi\">At least Orosi 5</string><string id=\"Low\">Low</string><string id=\"High\">High</string></stringTable>\n"
        "<presentationTable><presentation id=\"Full\"><checkBox refId=\"Flag\" defaultChecked=\"true\">Enable flag</checkBox><dropdownList refId=\"Level\" defaultItem=\"1\">Level:</dropdownList><listBox refId=\"Items\">Items:</listBox>\n"
        "<multiTextBox refId=\"Lines\">Lines:</multiTextBox><textBox refId=\"Name\"><label>Name:</label></textBox><decimalTextBox refId=\"Count\" defaultValue=\"5\">Count:</decimalTextBox></presentation></presentationTable></resources></policyDefinitionResources>\n");
    AdmxBundle b=loadPolicyDefinitions(folder,L"en-US");
    auto cleanup=[&]{for(auto f:{L"\\ext.admx",L"\\en-US\\ext.adml",L"\\comment.cmtx",L"\\Scripts\\scripts.ini",L"\\Scripts\\psscripts.ini"})DeleteFileW((folder+f).c_str());
        for(auto d:{L"\\Scripts\\Startup",L"\\Scripts\\Shutdown",L"\\Scripts",L"\\en-US"})RemoveDirectoryW((folder+d).c_str());RemoveDirectoryW(folder.c_str());};
    const AdmxPolicy* full=find(b,L"Full");
    if(!b.errors.empty()||!full)return 51;
    if(policySupportedOn(b,*full)!=L"At least Orosi 5"||full->explainText!=L"Help text"||policyPath(b,*full)!=L"\\Root")return 52;
    if(full->elements.size()!=6||full->elements[0].type!=L"boolean"||full->elements[0].trueValue.text!=L"7"||full->elements[0].falseValue.text!=L"3")return 53;
    const AdmxElement& level=full->elements[1];
    if(level.items.size()!=2||level.items[0].displayName!=L"Low"||level.items[1].value.kind!=AdmxValueKind::String||level.items[1].value.text!=L"high"||!level.required)return 54;
    if(!full->elements[2].explicitValue||full->elements[2].key!=L"Software\\Policies\\OrosiTest\\Ext\\Items")return 55;
    if(full->enabledList.size()!=1||full->enabledList[0].valueName!=L"Extra"||full->enabledList[0].value.text!=L"yes"||!full->disabledList.empty())return 56;
    auto pres=b.presentations.find(L"Ext.Policies:Full");
    if(pres==b.presentations.end()||pres->second.size()!=6||pres->second[0].kind!=L"checkBox"||pres->second[0].defaultText!=L"1"||pres->second[1].defaultText!=L"1"||pres->second[4].label!=L"Name:"||pres->second[5].label!=L"Count:"||pres->second[5].defaultText!=L"5")return 57;
    // Full-value round trip under a scratch key (the policy keys are relative: Software\Policies\...).
    Text scratch=L"Software\\Orosi\\AdmxTest"+std::to_wstring(GetCurrentProcessId());HKEY root=nullptr;
    if(RegCreateKeyExW(HKEY_CURRENT_USER,scratch.c_str(),0,nullptr,0,KEY_ALL_ACCESS,nullptr,&root,nullptr)!=ERROR_SUCCESS)return 58;
    int rc=0;
    try{
        PolicyValues v;v.state=L"Enabled";v.elements={{L"Flag",L"1"},{L"Level",L"1"},{L"Items",L"a\tx\nb\ty"},{L"Lines",L"one\ntwo"},{L"Name",L"orosi"},{L"Count",L"5"}};
        writePolicyValues(root,*full,v);PolicyValues back=readPolicyValues(root,*full);
        DWORD flag=0,n=sizeof(flag);wchar_t lvl[32]{};DWORD ln=sizeof(lvl);wchar_t extra[32]{};DWORD en=sizeof(extra);
        if(back.state!=L"Enabled"||back.elements[L"Flag"]!=L"1"||back.elements[L"Level"]!=L"1"||back.elements[L"Name"]!=L"orosi"||back.elements[L"Count"]!=L"5")rc=59;
        else if(back.elements[L"Lines"]!=L"one\r\ntwo"||back.elements[L"Items"].find(L"a\tx")==Text::npos||back.elements[L"Items"].find(L"b\ty")==Text::npos)rc=60;
        else if(RegGetValueW(root,L"Software\\Policies\\OrosiTest\\Ext",L"Flag",RRF_RT_REG_DWORD,nullptr,&flag,&n)||flag!=7)rc=61;      // boolean true -> declared trueValue
        else if(RegGetValueW(root,L"Software\\Policies\\OrosiTest\\Ext",L"Level",RRF_RT_REG_SZ,nullptr,lvl,&ln)||Text(lvl)!=L"high")rc=62; // enum item 1 -> its string value
        else if(RegGetValueW(root,L"Software\\Policies\\OrosiTest\\Ext",L"Extra",RRF_RT_REG_SZ,nullptr,extra,&en)||Text(extra)!=L"yes")rc=63; // enabledList item
        else{
            v.state=L"Disabled";writePolicyValues(root,*full,v);back=readPolicyValues(root,*full);en=sizeof(extra);
            if(back.state!=L"Disabled"||back.elements.count(L"Flag")||back.elements.count(L"Items")||RegGetValueW(root,L"Software\\Policies\\OrosiTest\\Ext",L"Extra",RRF_RT_REG_SZ,nullptr,extra,&en)!=ERROR_FILE_NOT_FOUND)rc=64; // Disabled removes elements and the enabledList
            else{v.state.clear();writePolicyValues(root,*full,v);back=readPolicyValues(root,*full);
                if(!back.state.empty()||!back.elements.empty())rc=65;                                                    // Not configured removes everything
                else{v.state=L"Enabled";v.elements[L"Name"]=L"ninechars";bool threw=false;try{writePolicyValues(root,*full,v);}catch(const Failure&){threw=true;}if(!threw)rc=66; // maxLength
                    v.elements[L"Name"]=L"ok";v.elements[L"Count"]=L"11";threw=false;try{writePolicyValues(root,*full,v);}catch(const Failure&){threw=true;}if(!threw&&!rc)rc=67; // maxValue
                    v.elements[L"Count"]=L"5";v.elements[L"Level"]=L"";threw=false;try{writePolicyValues(root,*full,v);}catch(const Failure&){threw=true;}if(!threw&&!rc)rc=68;}}}    // required enum
    }catch(const Failure& f){std::wcerr<<describe(f);rc=69;}
    RegCloseKey(root);RegDeleteTreeW(HKEY_CURRENT_USER,scratch.c_str());
    if(rc){cleanup();return rc;}
    // comment.cmtx round trip (escaping, two namespaces, delete on empty).
    try{
        std::map<Text,Text> c={{L"Ext.Policies:Full",L"hello <&> \"comment\""},{L"Other.Ns:P",L"x"}};writePolicyComments(folder,c);
        auto back=readPolicyComments(folder);if(back!=c)rc=70;
        else{writePolicyComments(folder,{});if(GetFileAttributesW((folder+L"\\comment.cmtx").c_str())!=INVALID_FILE_ATTRIBUTES)rc=71;}
    }catch(const Failure& f){std::wcerr<<describe(f);rc=72;}
    // scripts.ini round trip (order kept, sections independent, UTF-16 BOM + hidden file, psscripts.ini separate).
    if(!rc)try{
        writeScripts(folder,L"scripts.ini",L"Startup",{{L"a.cmd",L"/x"},{L"b.bat",L""}});writeScripts(folder,L"scripts.ini",L"Shutdown",{{L"c.cmd",L""}});writeScripts(folder,L"psscripts.ini",L"Startup",{{L"p.ps1",L"-q"}});
        auto st=readScripts(folder,L"scripts.ini",L"Startup"),sd=readScripts(folder,L"scripts.ini",L"Shutdown"),ps=readScripts(folder,L"psscripts.ini",L"Startup");
        if(st.size()!=2||st[0].command!=L"a.cmd"||st[0].parameters!=L"/x"||st[1].command!=L"b.bat"||sd.size()!=1||sd[0].command!=L"c.cmd"||ps.size()!=1||ps[0].parameters!=L"-q")rc=73;
        else{HANDLE h=CreateFileW((folder+L"\\Scripts\\scripts.ini").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);BYTE bom[2]{};DWORD n=0;if(h!=INVALID_HANDLE_VALUE){ReadFile(h,bom,2,&n,nullptr);CloseHandle(h);}
            if(n!=2||bom[0]!=0xFF||bom[1]!=0xFE||!(GetFileAttributesW((folder+L"\\Scripts\\scripts.ini").c_str())&FILE_ATTRIBUTE_HIDDEN))rc=74;
            else{writeScripts(folder,L"scripts.ini",L"Startup",{});if(!readScripts(folder,L"scripts.ini",L"Startup").empty()||readScripts(folder,L"scripts.ini",L"Shutdown").size()!=1)rc=75;}}
    }catch(const Failure& f){std::wcerr<<describe(f);rc=76;}
    cleanup();return rc;
}
int wmain(int argc,wchar_t** argv){
    try{
        Text folder=argc>=2?Text(argv[1]):policyDefinitionsPath();
        AdmxBundle b=loadPolicyDefinitions(folder,L"en-US");
        if(b.policies.empty())return 2;
        if(b.targetNamespace!=core)return 3;
        if(!b.errors.empty())return 18;
        // Categories: the tree roots and the parentCategory chain must parse (refs are namespace:name).
        const AdmxCategory* control=category(b,L"ControlPanelDisplay");
        const AdmxCategory* conform=category(b,L"Conformance");
        if(!control||!conform)return 4;
        if(control->parent!=core+L":OrosiRoot"||conform->parent!=core+L":OrosiRoot")return 5;
        if(control->displayName!=L"Control Panel / Display")return 6; // ADML resolution worked.
        // ScreenSaverTimeout: a single text-element policy under Control Panel / Display (value editor).
        const AdmxPolicy* ss=find(b,L"ScreenSaverTimeout");
        if(!ss)return 7;
        if(ss->policyClass!=PolicyClass::User)return 8;
        if(ss->displayName!=L"Screen saver timeout")return 9;
        if(ss->parentCategory!=core+L":ControlPanelDisplay")return 10;
        if(ss->key!=L"Software\\Policies\\Microsoft\\Windows\\Control Panel\\Desktop")return 11;
        if(ss->elements.size()!=1||ss->elements[0].type!=L"text"||ss->elements[0].valueName!=L"ScreenSaveTimeOut"||ss->elements[0].maxLength!=5)return 12;
        if(!policySingleValue(*ss)||!policyEditable(*ss)||policyEditorLabel(*ss).empty())return 19;
        // GpTestUserFlag: an On/Off policy with explicit enabled/disabled decimals.
        const AdmxPolicy* flag=find(b,L"GpTestUserFlag");
        if(!flag)return 13;
        if(!flag->hasEnabled||!flag->hasDisabled||flag->enabledValue.text!=L"1"||flag->disabledValue.text!=L"0"||flag->enabledValue.kind!=AdmxValueKind::Decimal)return 14;
        if(flag->policyClass!=PolicyClass::User||flag->key!=L"Software\\Policies\\Orosi\\GPTest"||flag->valueName!=L"UserFlag")return 15;
        if(flag->parentCategory!=core+L":Conformance")return 16;
        // GpTestUserNote: a text policy paired with the flag.
        const AdmxPolicy* note=find(b,L"GpTestUserNote");
        if(!note||note->elements.size()!=1||note->elements[0].valueName!=L"UserNote"||!policySingleValue(*note))return 17;
        // GpTestBothSwitch (Both, no values) and GpTestStringSwitch (string / delete).
        const AdmxPolicy* both=find(b,L"GpTestBothSwitch"),*str=find(b,L"GpTestStringSwitch");
        if(!both||both->policyClass!=PolicyClass::Both||both->hasEnabled||!policyEditable(*both))return 20;
        if(!str||str->enabledValue.kind!=AdmxValueKind::String||str->enabledValue.text!=L"on"||str->disabledValue.kind!=AdmxValueKind::Delete)return 21;
        if(int rc=synthetic())return rc;
        if(int rc=extended())return rc;
        std::wcout<<L"ADMX parse: "<<b.categories.size()<<L" categories, "<<b.policies.size()<<L" policies from "<<folder<<L"; synthetic store ok; extended parser, registry, comments and scripts ok\n";
        return 0;
    }catch(const Failure& f){std::wcerr<<describe(f);return 1;}
}
