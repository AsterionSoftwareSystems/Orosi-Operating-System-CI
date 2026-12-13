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
        std::wcout<<L"ADMX parse: "<<b.categories.size()<<L" categories, "<<b.policies.size()<<L" policies from "<<folder<<L"; synthetic store ok\n";
        return 0;
    }catch(const Failure& f){std::wcerr<<describe(f);return 1;}
}
