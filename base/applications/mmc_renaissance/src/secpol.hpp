// Local Security Policy (secpol.msc): the policy table of Windows 11 26100 and its storage.
// Clean-room from the public secpol.msc behaviour, the documented Security Options registry
// locations, the SAM domain password parameters and the LSA policy/rights API. Language: C++.
#pragma once
#include "console.hpp"
namespace orosi {
enum class SecKind{Number,Toggle,Choice,Text,Multi,Audit,Right,AccountName};
enum class SecSource{Registry,Modals,SamFlag,Account,Audit,Right};
struct SecPolicy{
    const wchar_t* category;   // tree node: Password Policy, Account Lockout Policy, Audit Policy, User Rights Assignment, Security Options
    const wchar_t* name;       // Windows 11 display name
    SecKind kind;SecSource source;
    const wchar_t* key;        // Registry: HKLM subkey; Modals: field; Account: RID; Audit: category index; Right: SeXxx name
    const wchar_t* value;      // Registry: value name
    DWORD type;                // Registry: REG_DWORD / REG_SZ / REG_MULTI_SZ / REG_BINARY; SamFlag: PasswordProperties mask; Number (Modals): maximum
    const wchar_t* prompt;     // dialog label above the control
    const wchar_t* unit;       // Number: unit after the box ("minutes") and in the Security Setting column
    const wchar_t* choices;    // Choice: "key=label|key=label"
    const wchar_t* explain;    // Explain tab
};
const std::vector<SecPolicy>& securityPolicies();
const SecPolicy* findSecurityPolicy(const Row&);                         // by identity (table index)
Text readSecurityPolicy(const Target&,const SecPolicy&);                 // canonical: number, Enabled/Disabled, choice key, text, lines, "Success, Failure", "DOM\\name, ..."; "" = not defined
void writeSecurityPolicy(const Target&,const SecPolicy&,const Text&);    // canonical in; "" clears a registry value (Not Defined)
Text securitySetting(const SecPolicy&,const Text& canonical);            // the Security Setting column
Text choiceLabel(const SecPolicy&,const Text& key);                      // Choice: label of a key ("" when unknown)
Rows securityRows(const Target&,const std::function<bool()>& cancelled); // leaf rows (cells Policy / Security Setting) and the folder rows of the root nodes
bool showSecurityProperties(HWND,const Target&,const Row&);              // the "<name> Properties" sheet; true when a value was written
}
