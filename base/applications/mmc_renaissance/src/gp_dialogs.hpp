#pragma once
// Group Policy Editor dialogs beyond the policy setting itself: script lists and filter options.
#include "console.hpp"
namespace orosi {
bool showPolicyProperties(HWND owner,const Target&,std::vector<Row>& rows,size_t index); // policy_dialog.cpp
Text policyDescription(const Row&);                                                        // policy_dialog.cpp
// Scripts (Startup/Shutdown) and (Logon/Logoff) property sheet; section = Startup, Shutdown, Logon or Logoff.
bool showScriptsProperties(HWND owner,const Target&,bool machine,const Text& section);
// Administrative Templates filter (Action > Filter Options...). 0 = Any, 1 = Yes, 2 = No.
struct PolicyFilter {
    bool on=false;int managed=0,configured=0,commented=0;
    bool keyword=false;Text words;int wordMode=0;bool inTitle=true,inHelp=true,inComment=true; // wordMode: 0 any word, 1 all words, 2 exact phrase
    bool requirements=false;std::vector<Text> platforms;bool anyPlatform=true;             // platforms: selected supportedOn display texts
};
bool showFilterOptions(HWND owner,PolicyFilter&);
// A policy row passes the filter. Rows carry cells {title,state,comment,path} and value = "<supported on>\n<help text>".
bool policyFilterMatch(const PolicyFilter&,const Row&);
}
