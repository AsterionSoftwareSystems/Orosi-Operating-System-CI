#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <stdexcept>
namespace orosi {
using Text=std::wstring;
enum class Module { Computer, Devices, Disks, Events, Services, Certificates, Users, Tasks, Performance, Shares, Information, Configuration, Security, Policy };
struct Snapin { Module id; const wchar_t* key; const wchar_t* title; const wchar_t* tool; };
const std::vector<Snapin>& catalog();
const Snapin* lookup(const Text& key);
struct Row {Text name,type,value;std::vector<BYTE> identity{};std::vector<Text> cells{};}; // cells: the module's own columns (views.cpp)
using Rows=std::vector<Row>;
Rows localSummary();
Rows bootFileRows(const Text&);
void appendBootRows(Rows&);
Text bootSetting(const Row&,const Text*);
void appendRegistrations(Rows&);
void appendVolumes(Rows&,const std::function<bool()>&);
struct Target {Text machine; bool machineCertificates=false;Text channel=L"System";};
struct Failure {Text where; DWORD code; bool hresult;};
Text describe(const Failure&);
void checked(HRESULT hr,const wchar_t* where);
void wincheck(bool success,const wchar_t* where);
bool validMachine(const Text&);
Rows inspect(Module,const Target&,const std::function<bool()>& cancelled);
bool hasPermissions(Module);
Text permissions(Module,const Target&,const Text&);
void enableTask(const Target&,const Text&,bool);
void changeService(const Target&,const Text& service,bool start);
void saveRegisteredConsole(const Text&,const Text&);
Rows documentInfo(const Text&);
long countDocumentSnapins(const Text&);
Text modulePath();
Text systemPath(const Text& name);
Text quote(const Text&);
enum ObjectCommand { CreateGroup=223,AddMember,RemoveMember,CreateShare,EnableDevice,DisableDevice,RunTask,EndTask,MountFolder=232,UnmountFolder,NewTask=235,DeleteTask,NewTaskFolder,DeleteTaskFolder };
Text folderMountPath(const Text&);
void manageObject(HWND,int,const Target&,const Row*);
void controlTask(const Target&,const Text&,bool);
void registerTask(const Target&,const Text& path,const Text& xml,bool replace);
void deleteTask(const Target&,const Text& path);
void createTaskFolder(const Target&,const Text& path);
void deleteTaskFolder(const Target&,const Text& path);
DWORD parsePolicyNumber(const Text&);
void editRegistryPolicy(HWND,const Target&,bool);
Text settingLabel(Module,const Row&);
Text readSetting(Module,const Target&,const Row&);
void writeSetting(Module,const Target&,const Row&,const Text&,const Text&);
Text taskDefinition(const Target&,const Text&);
Text itemDetails(Module,const Target&,const Row&);
Text eventDetails(const Target&,const Row&);
// views.cpp (Orosi): the Windows layout of each module, its columns and navigation tree.
std::vector<const wchar_t*> columnsFor(Module);
struct NavNode {const Snapin* snapin;Text title,channel;int parent;};
std::vector<NavNode> navigation(const Snapin& entry,const Target&);
Text eventGeneral(const Target&,const Row&);
Text localTime(const FILETIME& utc);
std::vector<Text> eventChannels(const Target&);
bool chooseChannel(HWND,Target&);
void certificateFile(HWND,const Target&,const Row&,bool);
void nativeAction(HWND,Module,const Target&,const Row*,const Rows&);
void saveBytes(const Text&,const void*,size_t);
const Snapin* openDocument(HWND,const Text&);
void hostSnapin(HWND,const Text&);
const Snapin* recoveredFile(const Text& file,bool& machineCertificates);
struct WorkspaceView {Text filter;int appearance=0;bool live=false;Text selectedName,selectedType,selectedIdentity;int width=0,height=0,columns[3]{};bool maximized=false;};
bool loadWorkspace(const Text&,const Snapin*&,Target&,WorkspaceView&);
void saveWorkspace(const Text&,const Snapin&,const Target&,const WorkspaceView&);
int show(const Snapin&,Target,WorkspaceView={});
}