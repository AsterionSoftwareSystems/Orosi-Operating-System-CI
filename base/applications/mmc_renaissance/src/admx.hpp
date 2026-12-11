#pragma once
// Clean-room ADMX/ADML reader for the native Group Policy Editor (gpedit) Administrative
// Templates tree, plus the registry-side state read/write the console uses for those policies.
// Reads any standards-conformant PolicyDefinitions folder; no Microsoft PolicyDefinitions text is
// required or assumed. Language: C++ (console host, XmlLite).
#include "console.hpp"
#include <map>
#include <memory>
namespace orosi {
enum class PolicyClass { User, Machine, Both };
// The kind of a registry value an ADMX enabledValue/disabledValue declares.
enum class AdmxValueKind { Decimal, LongDecimal, String, Delete };
struct AdmxValue { AdmxValueKind kind=AdmxValueKind::Decimal; Text text; };
// One <elements> child of a policy (text/decimal/longDecimal/boolean/enum/list/multiText).
// key: the element's own registry key when it overrides the policy key; maxValue only when hasMax.
struct AdmxElement { Text id,type,valueName,key; bool required=false; unsigned maxLength=0; unsigned long long minValue=0,maxValue=0; bool hasMax=false; };
struct AdmxPolicy {
    Text ns;                                        // namespace of the defining template
    Text name,displayName,explainText,presentation;
    PolicyClass policyClass=PolicyClass::Machine;
    Text key,valueName,parentCategory,supportedOn;  // refs normalised to "namespace:name"
    bool hasEnabled=false,hasDisabled=false;        // explicit enabledValue/disabledValue present
    AdmxValue enabledValue,disabledValue;           // meaningful only when hasEnabled/hasDisabled
    std::vector<AdmxElement> elements;              // empty for a plain On/Off policy
    Text identity()const{return ns+L":"+name;}
};
struct AdmxCategory { Text ns,name,displayName,parent; Text identity()const{return ns+L":"+name;} }; // parent: "namespace:name" or empty
struct AdmxLoadError { Text file,where; DWORD code=0; bool hresult=false; };
struct AdmxBundle {
    Text targetPrefix,targetNamespace;
    std::vector<AdmxCategory> categories;
    std::vector<AdmxPolicy> policies;
    std::vector<AdmxLoadError> errors;              // templates that failed to load (the rest are kept)
    const AdmxCategory* category(const Text& identity)const;
    const AdmxPolicy* policy(const Text& identity)const;
};
// Parse one .admx file. Display strings stay as "$(string.ID)" refs until resolveAdmxStrings.
AdmxBundle parseAdmxFile(const Text& admxPath);
// Parse an .adml <stringTable>: id -> localized text.
std::map<Text,Text> parseAdmlStrings(const Text& admlPath);
// Replace "$(string.ID)" refs in category/policy display text with resolved strings.
void resolveAdmxStrings(AdmxBundle&,const std::map<Text,Text>& strings);
// Load every *.admx in folder, resolve each against folder\<language>\<same>.adml (en-US when the
// language has no resources), merge into one. A template that fails to parse is reported in
// errors and skipped; the others load.
AdmxBundle loadPolicyDefinitions(const Text& folder,const Text& language);
// The user's UI language name ("es-ES"), "en-US" when it cannot be determined.
Text uiLanguageName();
// The installed store (policyDefinitionsPath(), UI language), parsed once and re-read only when a
// template file is added, removed or rewritten.
// Callers keep the returned pointer for the duration of their call: a reload on another thread
// swaps in a new bundle and never touches the one held.
std::shared_ptr<const AdmxBundle> policyDefinitions();

// --- Console-side policy state (shared by the rows provider and the setting editor) ---
// A policy the console can edit: an On/Off policy (a value name and no elements) or a policy with
// one text/decimal/longDecimal element.
bool policyEditable(const AdmxPolicy&);
bool policySingleValue(const AdmxPolicy&);            // the single-element form
Text policyEditorLabel(const AdmxPolicy&);            // empty when not editable
// Row identity bytes (UTF-16 of "namespace:name") and the reverse lookup. A row without identity
// falls back to display name + class (section taken from the row's "M:"/"U:" type prefix).
std::vector<BYTE> policyIdentity(const AdmxPolicy&);
const AdmxPolicy* findPolicy(const AdmxBundle&,const Row&);
DWORD policySection(const Row&);                       // GPO_SECTION_MACHINE or GPO_SECTION_USER
// State under a GPO registry section root. forEditor: the editor text (On/Off: "Enabled",
// "Disabled" or ""; single value: the stored value or ""); otherwise the list cell
// ("Not configured", "Enabled", "Disabled", "Enabled: <value>").
Text policyState(HKEY sectionRoot,const AdmxPolicy&,bool forEditor);
// Apply an editor choice: On/Off "Enabled"/"Disabled"/"" (blank removes the value), or the
// single-element value ("" removes it). Validates against the element's limits.
void writePolicy(HKEY sectionRoot,const AdmxPolicy&,const Text& choice);
}
