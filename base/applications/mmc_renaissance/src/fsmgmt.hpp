#pragma once
// Orosi: Shared Folders (fsmgmt.msc) as on Windows 11: shares, sessions and open files of a computer,
// the Create A Shared Folder Wizard and the share property sheet. The model has no UI so the VM tests
// drive it (netapi32 NetShare*/NetSession*/NetFile*). Language: C++20.
#include "console.hpp"
namespace orosi::fsmgmt {
// Share access masks of the Share Permissions page (as Windows shows them)
constexpr DWORD ShareFullControl=0x1F01FF,ShareChangeMask=0x1301BF,ShareReadMask=0x1200A9;
// offline settings: the CSC_CACHE_* value inside CSC_MASK of SHARE_INFO_1005
enum class Offline{Manual=0x00,Automatic=0x10,AutomaticOptimized=0x20,None=0x30};
struct Share{Text name,path,remark;DWORD type=0;DWORD maxUses=DWORD(-1);DWORD currentUses=0;bool special=false;};
std::vector<Share> shares(const Target&);
Share share(const Target&,const Text& name);
Text typeText(const Share&); // "Windows" (Type column)
// the three presets of the wizard's Shared Folder Permissions page, or none (custom descriptor given)
enum class Preset{AllRead,AdminFullOthersRead,AdminFullOthersNone};
std::vector<BYTE> presetDescriptor(Preset); // self-relative share security descriptor
void addShare(const Target&,const Text& name,const Text& path,const Text& remark,const std::vector<BYTE>& descriptor);
void setShareGeneral(const Target&,const Text& name,const Text& remark,DWORD maxUses);
Offline offline(const Target&,const Text& name);
void setOffline(const Target&,const Text& name,Offline);
std::vector<BYTE> shareDescriptor(const Target&,const Text& name); // empty: none stored (Everyone Full Control)
void setShareDescriptor(const Target&,const Text& name,const std::vector<BYTE>& descriptor);
struct Session{Text user,computer,type;DWORD openFiles=0,seconds=0,idle=0;bool guest=false;};
std::vector<Session> sessions(const Target&);
void closeSession(const Target&,const Text& computer,const Text& user);
struct OpenFile{DWORD id=0;Text path,user;DWORD locks=0,permissions=0;};
std::vector<OpenFile> openFiles(const Target&);
void closeFile(const Target&,DWORD id);
Text openMode(DWORD permissions); // "Read", "Write", "Read+Write"
Text duration(DWORD seconds);     // hh:mm:ss as the Sessions columns show it
Text computerLabel(const Target&);  // "Shared Folders (Local)" or "Shared Folders (\\name)"
int showSharedFolders(Target);      // fsmgmt_window.cpp
// fsmgmt_dialogs.cpp
HICON shareIcon(int px);                                // a folder with the share overlay, as Windows draws a shared folder
bool showNewShareWizard(HWND owner,const Target&);           // true when a share was created
bool showShareProperties(HWND owner,const Target&,const Text& share);
bool showOfflineSettings(HWND owner,Offline& value);
}
