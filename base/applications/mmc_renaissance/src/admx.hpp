#pragma once
// Clean-room ADMX/ADML reader for the native Group Policy Editor (gpedit) Administrative
// Templates tree. Reads any standards-conformant PolicyDefinitions folder; no Microsoft
// PolicyDefinitions text is required or assumed. Language: C++ (console host, XmlLite).
#include "console.hpp"
#include <map>
namespace orosi {
enum class PolicyClass { User, Machine, Both };
// One <elements> child of a policy (text/decimal/boolean/enum/list). Minimal: enough to drive
// the value editor; presentation layout is resolved separately (see loadPolicyDefinitions TODO).
struct AdmxElement { Text id; Text type; Text valueName; bool required=false; };
struct AdmxPolicy {
    Text name, displayName, explainText, presentation;
    PolicyClass policyClass=PolicyClass::Machine;
    Text key, valueName, parentCategory, supportedOn;
    bool hasEnabled=false, hasDisabled=false;      // On/Off policies carry explicit values.
    Text enabledValue, disabledValue;               // Decimal/string written when Enabled/Disabled.
    std::vector<AdmxElement> elements;              // Empty for a plain On/Off policy.
};
struct AdmxCategory { Text name, displayName, parent; }; // parent: ref of parentCategory, or empty.
struct AdmxBundle {
    Text targetPrefix, targetNamespace;
    std::vector<AdmxCategory> categories;
    std::vector<AdmxPolicy> policies;
};
// Parse one .admx file. Display strings stay as "$(string.ID)" refs until resolveAdmxStrings.
AdmxBundle parseAdmxFile(const Text& admxPath);
// Parse an .adml <stringTable>: id -> localized text.
std::map<Text,Text> parseAdmlStrings(const Text& admlPath);
// Replace "$(string.ID)" refs in category/policy display text with resolved strings.
void resolveAdmxStrings(AdmxBundle&, const std::map<Text,Text>& strings);
// Load every *.admx in folder, resolve each against folder\<language>\<same>.adml, merge into one.
AdmxBundle loadPolicyDefinitions(const Text& folder, const Text& language);
}
