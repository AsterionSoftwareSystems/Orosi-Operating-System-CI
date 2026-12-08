#include "admx.hpp"
#include <iostream>
#include <algorithm>
using namespace orosi;
// Clean-room ADMX/ADML parser test. Parses the shipped Orosi templates and checks the model the
// Administrative Templates tree is built from. Host-runnable: no OS contracts, no VM required.
static const AdmxPolicy* find(const AdmxBundle& b,const wchar_t* name){
    for(auto& p:b.policies)if(p.name==name)return &p;return nullptr;}
static const AdmxCategory* category(const AdmxBundle& b,const wchar_t* name){
    for(auto& c:b.categories)if(c.name==name)return &c;return nullptr;}
int wmain(int argc,wchar_t** argv){
    try{
        Text folder=argc>=2?Text(argv[1]):systemPath(L"PolicyDefinitions");
        AdmxBundle b=loadPolicyDefinitions(folder,L"en-US");
        if(b.policies.empty())return 2;
        if(b.targetNamespace!=L"Orosi.Policies.Core")return 3;
        // Categories: the tree roots and the parentCategory chain must parse.
        const AdmxCategory* control=category(b,L"ControlPanelDisplay");
        const AdmxCategory* conform=category(b,L"Conformance");
        if(!control||!conform)return 4;
        if(control->parent!=L"OrosiRoot"||conform->parent!=L"OrosiRoot")return 5;
        if(control->displayName!=L"Control Panel / Display")return 6; // ADML resolution worked.
        // ScreenSaverTimeout: a text-element policy under Control Panel / Display.
        const AdmxPolicy* ss=find(b,L"ScreenSaverTimeout");
        if(!ss)return 7;
        if(ss->policyClass!=PolicyClass::User)return 8;
        if(ss->displayName!=L"Screen saver timeout")return 9;
        if(ss->parentCategory!=L"ControlPanelDisplay")return 10;
        if(ss->key!=L"Software\\Policies\\Microsoft\\Windows\\Control Panel\\Desktop")return 11;
        if(ss->elements.size()!=1||ss->elements[0].type!=L"text"||ss->elements[0].valueName!=L"ScreenSaveTimeOut")return 12;
        // GpTestUserFlag: an On/Off policy with explicit enabled/disabled decimals.
        const AdmxPolicy* flag=find(b,L"GpTestUserFlag");
        if(!flag)return 13;
        if(!flag->hasEnabled||!flag->hasDisabled||flag->enabledValue!=L"1"||flag->disabledValue!=L"0")return 14;
        if(flag->policyClass!=PolicyClass::User||flag->key!=L"Software\\Policies\\Orosi\\GPTest"||flag->valueName!=L"UserFlag")return 15;
        if(flag->parentCategory!=L"Conformance")return 16;
        // GpTestUserNote: a text policy paired with the flag.
        const AdmxPolicy* note=find(b,L"GpTestUserNote");
        if(!note||note->elements.size()!=1||note->elements[0].valueName!=L"UserNote")return 17;
        std::wcout<<L"ADMX parse: "<<b.categories.size()<<L" categories, "<<b.policies.size()<<L" policies from "<<folder<<L"\n";
        return 0;
    }catch(const Failure& f){std::wcerr<<describe(f);return 1;}
}
