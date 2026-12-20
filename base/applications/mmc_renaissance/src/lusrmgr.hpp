// Local Users and Groups (lusrmgr.msc): the accounts of the target computer and their property
// sheets, as on Windows 11 26100. Clean-room from the public lusrmgr.msc behaviour and the NetAPI
// user/local group management contract. Language: C++.
#pragma once
#include "console.hpp"
namespace orosi {
struct LocalUser{Text name,fullName,comment,profile,script,homeDir,homeDrive;DWORD flags=0;bool mustChangePassword=false,lockedOut=false;};
struct LocalMember{Text name;std::vector<BYTE> sid;};
Rows localAccounts(const Target&,const std::function<bool()>& cancelled);        // folder rows (root: Users, Groups), user rows (cells Name / Full Name / Description), group rows (Name / Description)
LocalUser readUser(const Target&,const Text& name);
void writeUser(const Target&,const LocalUser& before,const LocalUser& after);      // only the changed fields
std::vector<Text> userGroups(const Target&,const Text& name);                       // direct local group memberships
std::vector<LocalMember> groupMembers(const Target&,const Text& group);
Text groupComment(const Target&,const Text& group);
void setGroupComment(const Target&,const Text& group,const Text& comment);
void addGroupMembers(const Target&,const Text& group,const std::vector<std::vector<BYTE>>& sids);
void removeGroupMembers(const Target&,const Text& group,const std::vector<std::vector<BYTE>>& sids);
void createUser(const Target&,const LocalUser&,const Text& password);
void createGroup(const Target&,const Text& name,const Text& comment,const std::vector<std::vector<BYTE>>& members);
void deleteAccount(const Target&,const Text& name,bool group);
void renameAccount(const Target&,const Text& name,const Text& next,bool group);
void setPassword(const Target&,const Text& name,const Text& password);
std::vector<BYTE> accountSid(const Target&,const Text& name);
// Dialogs (lusrmgr_dialog.cpp). Each returns true when something was written.
bool showUserProperties(HWND,const Target&,const Text& name);
bool showGroupProperties(HWND,const Target&,const Text& name);
bool newUserDialog(HWND,const Target&);
bool newGroupDialog(HWND,const Target&);
bool setPasswordDialog(HWND,const Target&,const Text& name);
bool renameAccountDialog(HWND,const Target&,const Text& name,bool group);
bool deleteAccountDialog(HWND,const Target&,const Text& name,bool group);
bool addToGroupDialog(HWND,const Target&,const Text& group);
}
