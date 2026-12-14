// SPDX-License-Identifier: GPL-3.0-or-later
// Computer Management (Orosi): the Windows 11 frame of compmgmt.msc around the console (File / Action / View / Help,
// toolbar, tree icons, Actions pane, per-node Action menu, status bar) hosting the modules that are on main.
#pragma once
#include "console.hpp"
#include <commctrl.h>
namespace orosi::compmgmt {
// Console command ids 530-549 (management-renaissance/ID-RANGES.md, Computer Management block)
enum Command { Back=530,Forward,Up,ShowTree,ExportList,HelpTopics,ShowActions,Customize,Options,AboutConsole,AboutModule,AddRemoveColumns,ViewLarge,ViewSmall,ViewList,ViewDetail,WmiProperties,ShowToolbar,ShowStatus,MoreActions };
enum class NodeKind { None,Computer,Tools,Tasks,Events,Shares,Users,Performance,Devices,Storage,Disks,Applications,Services,Wmi,Folder,Certificates,Certificate,Crl,Count };
struct ActionItem{Text text;int id=0;int kind=0;}; // kind 0 item, 1 separator, 2 section bar
struct ViewOptions{bool tree=true,toolbar=true,status=true,actions=true;};
bool frame(const Snapin& entry);                                   // compmgmt.msc opens the Windows 11 frame
HMENU frameMenu();                                                 // resource 141: File / Action / View / Help
HWND createToolbar(HWND parent,int id,bool actionsButton,bool editButtons=false);      // back, forward, up, console tree, [cut, copy, delete, properties,] export list, help, [action pane]
HWND createActionsPane(HWND parent,int id);                        // the Actions column
void setActions(HWND pane,const std::vector<ActionItem>&);         // section bars, items and separators, top to bottom
NodeKind kindOf(const std::vector<NavNode>&,size_t);               // the icon of a tree node
HICON nodeIcon(NodeKind,int cx);                                   // stock shell icon of the kind, the console icon otherwise
Text nodeType(const NavNode&);                                     // the Type column of a container row
Text nodeDescription(const Text& title);                           // the Description column of a container row
Text wmiDescription();                                             // the WMI Control page text
const wchar_t* hint(int id);                                       // status bar text while a menu item is highlighted
const wchar_t* tooltip(int id);                                    // toolbar tooltips
bool selectComputerDialog(HWND owner,Text& machine);               // Select Computer (142): true when OK
void wmiPropertiesDialog(HWND owner,const Target&);                // WMI Control Properties (140)
bool optionsDialog(HWND owner,int& appearance);                    // Options (143): the console appearance
bool customizeDialog(HWND owner,ViewOptions&);                     // Customize View (145)
bool columnsDialog(HWND owner,HWND list);                          // Modify Columns (144): true when changed
void helpTopics(HWND owner,const wchar_t* module);                 // Help: what the console does
void about(HWND owner,const wchar_t* module);                                // About Orosi Management Console / About Computer Management
void exportList(HWND owner,HWND list);                             // Export List...: the shown rows as tab or comma separated text
}
