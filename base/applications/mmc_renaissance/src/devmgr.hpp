#pragma once
// Orosi: Device Manager (devmgmt.msc) as on Windows 11: its eight views, driver operations (update,
// roll back, add drivers, uninstall) and the window. The model has no UI so the VM tests drive it. C++20.
#include "console.hpp"
namespace orosi::devmgr {
enum class View{ByType,ByConnection,ByContainer,ByDriver,DriversByType,DriversByDevice,ResourcesByType,ResourcesByConnection};
// kind: 0 computer, 1 group (class, container, resource type), 2 device, 3 driver package, 4 resource
struct Item{Text label,instance;int parent=-1;int kind=0;GUID classGuid{};bool hidden=false,disabled=false,problem=false;};
std::vector<Item> build(View,bool showHidden);
struct DriverFile{Text path,provider,version,copyright,signer;};
std::vector<DriverFile> driverFiles(const Text& instance);
Text driverSigner(const Text& instance); // Driver tab "Digital Signer"
struct DriverChoice{Text description,manufacturer,provider,version,date,inf,section;};
std::vector<DriverChoice> availableDrivers(const Text& instance,const Text& folder,bool recurse,bool compatibleOnly);
enum class Update{Installed,AlreadyBest,NoneFound};
// folder empty: the system INF folder ("Search automatically"); choice: a driver picked from availableDrivers
Update updateDriver(const Text& instance,const Text& folder,bool recurse,const DriverChoice* choice,bool* restart=nullptr);
bool canRollBack(const Text& instance);
void rollBack(const Text& instance,bool* restart=nullptr);
std::vector<Text> addDrivers(const Text& folder,bool recurse); // staged INF names (oemNN.inf)
void uninstall(const Text& instance,bool removeDriver,bool* restart=nullptr);
int showDeviceManager(Target);  // devmgr_window.cpp
// device_props.cpp: the Windows 11 dialogs; true when the device or driver store changed
bool showAddDrivers(HWND owner);
bool showUpdateDriver(HWND owner,const Text& instance);
bool showUninstall(HWND owner,const Text& instance,const Text& name);
}
