// The object picker (objsel) for the consoles that add accounts: user rights, group members, memberships.
#pragma once
#include "console.hpp"
namespace orosi {
struct PickedAccount{Text name;std::vector<BYTE> sid;};
enum class PickKind{UsersAndGroups,Groups,UsersAndBuiltin};
std::vector<PickedAccount> pickAccounts(HWND owner,const Target&,PickKind);   // empty when cancelled; throws Failure
Text accountDisplayName(const Target&,PSID);                                   // DOMAIN\name, or the SID text when unresolved
}
