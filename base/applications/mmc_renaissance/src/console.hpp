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
Rows bootFileRows(const Text&);
void appendBootRows(Rows&);
Text bootSetting(const Row&,const Text*);
void appendRegistrations(Rows&);
void appendVolumes(Rows&,const std::function<bool()>&);
struct Target {Text machine; bool machineCertificates=false;Text channel=L"System";bool logFile=false;bool hiddenDevices=false;bool byConnection=false;bool certArchived=false;Text query{},view{};}; // query: XPath filter on channel (Filter Current Log); view: QueryList XML (custom view, overrides channel);  logFile: channel is a saved .evtx/.evt path; hiddenDevices: View > Show hidden devices; byConnection: View > Devices by connection
struct Failure {Text where; DWORD code; bool hresult;};
Text describe(const Failure&);
void checked(HRESULT hr,const wchar_t* where);
void wincheck(bool success,const wchar_t* where);
bool validMachine(const Text&);
Rows inspect(Module,const Target&,const std::function<bool()>& cancelled);
// perf_session.cpp: Performance Monitor's live PDH counters, their sample rows and the Add Counters dialog
struct PerfCounter {Text object,instance,counter;};
Rows perfSample();
std::vector<PerfCounter> perfCounters();
void perfAssign(const std::vector<PerfCounter>&);
std::vector<Text> perfObjects();
void perfObjectItems(const Text& object,std::vector<Text>& counters,std::vector<Text>& instances);
bool chooseCounters(HWND owner);
bool hasPermissions(Module);
Text permissions(Module,const Target&,const Text&);
void enableTask(const Target&,const Text&,bool);
void changeService(const Target&,const Text& service,bool start);
void saveRegisteredConsole(const Text&,const Text&);
Rows documentInfo(const Text&);
long countDocumentSnapins(const Text&);
Text modulePath();
Text systemPath(const Text& name);
// Local Administrative Templates store, %SystemRoot%\PolicyDefinitions (the Windows location; admins drop their own ADMX/ADML set there).
Text policyDefinitionsPath();
Text quote(const Text&);
enum ObjectCommand { CreateGroup=223,NewUser,AddToGroup,CreateShare,EnableDevice,DisableDevice,RunTask,EndTask,MountFolder=232,UnmountFolder,NewTask=250,DeleteTask,NewTaskFolder,DeleteTaskFolder,DiskInitialize=270,DiskCreatePartition,DiskDeletePartition,DiskFormat,DiskLetter };
enum AccountCommand { SetPasswordCmd=297,DeleteAccount,RenameAccount }; // 297-299: 270-274 belong to Disk Management, 296 is ServiceHelp (window.cpp enum Id), 300+ is other windows

Text folderMountPath(const Text&);
void manageObject(HWND,int,const Target&,const Row*);
void controlTask(const Target&,const Text&,bool);
void registerTask(const Target&,const Text& path,const Text& xml,bool replace);
void registerTaskAs(const Target&,const Text& path,const Text& xml,bool replace,const Text& user,const Text& password,int logonType); // Create Task / Properties OK
bool showTaskDialog(HWND owner,const Target&,const Text& path,bool create); // task_dialog.cpp: true when the task was saved
void exportTask(HWND owner,const Target&,const Text& path); // Export: the definition as a UTF-16 XML file
void showRunningTasks(HWND owner,const Target&); // Display All Running Tasks
bool showBasicTaskWizard(HWND owner,const Target&,const Text& folder); // Create Basic Task Wizard: true when a task was created
struct TaskHistoryRow{Text level,time,id,category,opcode,correlation,general;};
bool taskHistoryEnabled(const Target&); // Microsoft-Windows-TaskScheduler/Operational is enabled
void setTaskHistoryEnabled(const Target&,bool); // Enable / Disable All Tasks History
std::vector<TaskHistoryRow> taskHistory(const Target&,const Text& path); // the History tab: newest first
HWND createTaskPreview(HWND parent,int id); // the read-only task pages under the Task Scheduler list
void setTaskPreview(HWND preview,const Target&,const Text& path); // empty path: no task selected
void stepTaskPreview(HWND preview,int step); // next (+1) or previous (-1) page, wrapping
struct RunningTask{Text name,path,duration,action;};
std::vector<RunningTask> runningTasks(const Target&);
void endRunningTask(const Target&,const Text& path);
void deleteTask(const Target&,const Text& path);
void createTaskFolder(const Target&,const Text& path);
void deleteTaskFolder(const Target&,const Text& path);
DWORD parsePolicyNumber(const Text&);
void editRegistryPolicy(HWND,const Target&,bool);
Text settingLabel(Module,const Row&);
Text readSetting(Module,const Target&,const Row&);
void writeSetting(Module,const Target&,const Row&,const Text&,const Text&);
Text taskDefinition(const Target&,const Text&);
// task_model.cpp (Orosi): the definition Create Task and the task Properties dialog edit, as Task Scheduler XML 1.2.
struct TaskTrigger{enum Kind{Once,Daily,Weekly,Monthly,Logon,Boot,Idle} kind=Once;bool enabled=true,supported=true,lastDay=false,stopAtDurationEnd=false;
    int interval=1;unsigned days=0,months=0; // days: Sunday=bit 0 (weekly) or day 1=bit 0 (monthly); months: January=bit 0
    Text start,end,delay,repeatInterval,repeatDuration,executionLimit,userId,source;}; // ISO 8601 times and durations, as in the XML
struct TaskAction{Text path,args,workdir;};
struct TaskModel{Text uri,author,description,date,userId;int logonType=3 /* TASK_LOGON_INTERACTIVE_TOKEN */;bool highest=false,hidden=false;
    std::vector<TaskTrigger> triggers;std::vector<TaskAction> actions;bool otherActions=false;
    bool onlyIfIdle=false,stopOnIdleEnd=true,restartOnIdle=false,disallowOnBatteries=true,stopOnBatteries=true,wakeToRun=false,onlyIfNetwork=false;Text idleDuration=L"PT10M",idleWait=L"PT1H";
    bool allowDemandStart=true,startWhenAvailable=false,allowHardTerminate=true,enabled=true;int restartCount=0;Text restartInterval=L"PT1M",executionLimit=L"PT72H",deleteExpiredAfter,multipleInstances=L"IgnoreNew";};
Text taskToXml(const TaskModel&);
TaskModel taskFromXml(const Text& xml);
Text triggerSummary(const TaskModel&); // the Triggers column: the one trigger in words, or "Multiple triggers defined"
std::vector<Text> taskFolders(const Target&); // every task folder path below the root, depth first, for the navigation tree
Text itemDetails(Module,const Target&,const Row&);
Text eventDetails(const Target&,const Row&);
// views.cpp (Orosi): the Windows layout of each module, its columns and navigation tree.
std::vector<const wchar_t*> columnsFor(Module);
struct NavNode {const Snapin* snapin;Text title,channel;int parent;bool file=false;Text category{};GUID classGuid{};Text view{};Text viewFile{};}; // category: rows of that type only; classGuid: device class of a Device Manager node (its icon)
std::vector<NavNode> navigation(const Snapin& entry,const Target&);
Text eventGeneral(const Target&,const Row&);
Text localTime(const FILETIME& utc);
std::vector<Text> eventChannels(const Target&);
std::vector<Text> eventChannelPath(const Text& channel); // views.cpp: the Applications and Services Logs folders above a channel, then the channel's own parts
// A folder node of the Event Viewer tree carries Target.channel "@folder" (Applications and Services Logs), "@folder|Windows Logs" or "@folder|Microsoft|Windows": providers.cpp lists its contents.
bool chooseChannel(HWND,Target&);
void certificateFile(HWND,const Target&,const Row&,bool);
void nativeAction(HWND,Module,const Target&,const Row*,const Rows&);
void saveBytes(const Text&,const void*,size_t);
const Snapin* openDocument(HWND,const Text&);
void hostSnapin(HWND,const Text&);
const Snapin* recoveredFile(const Text& file,bool& machineCertificates);
struct WorkspaceView {Text filter;int appearance=0;bool live=false;Text selectedName,selectedType,selectedIdentity;int width=0,height=0,columns[3]{};bool maximized=false;int taskPage=0;};
bool loadWorkspace(const Text&,const Snapin*&,Target&,WorkspaceView&);
void saveWorkspace(const Text&,const Snapin&,const Target&,const WorkspaceView&);
int show(const Snapin&,Target,WorkspaceView={});
int showConfiguration(); // msconfig_dialog.cpp: msconfig.exe, the Windows tabbed dialog
// operations.cpp (Orosi): Services and Device Manager operations without UI (window + tests/operations.cpp).
enum class ServiceOp{Start,Stop,Pause,Resume};
struct ServiceRecovery{SC_ACTION_TYPE actions[3]{SC_ACTION_NONE,SC_ACTION_NONE,SC_ACTION_NONE};DWORD delayMs[3]{};DWORD count=3,resetSeconds=0;Text command,rebootMessage;bool onNonCrashFailures=false;};
struct ServiceConfig{DWORD startType=0,serviceType=0;bool delayed=false,triggered=false,interactive=false;Text account;ServiceRecovery recovery;};
struct DeviceState{bool present=false,started=false;ULONG status=0,problem=0;};
void controlService(const Target&,const Text& name,ServiceOp);
void startServiceWithParameters(const Target&,const Text& name,const Text& parameters); // General page: Start parameters
DWORD waitServiceState(const Target&,const Text& name,DWORD wanted,DWORD timeoutMs);
ServiceConfig readServiceConfig(const Target&,const Text& name);
Text startupLabel(const ServiceConfig&);
void setServiceStartup(const Target&,const Text& name,DWORD type,bool delayed);
void setServiceAccount(const Target&,const Text& name,const Text& account,const Text& password,int interactive=-1); // interactive: -1 unchanged
void setServiceRecovery(const Target&,const Text& name,const ServiceRecovery&);
void splitRecoveryCommand(const Text& command,Text& program,Text& parameters,bool& failCount);
Text joinRecoveryCommand(const Text& program,const Text& parameters,bool failCount);
bool setDeviceEnabled(const Text& instance,bool enable); // true: restart needed
bool uninstallDevice(const Text& instance);
void rescanDevices();
DeviceState deviceState(const Text& instance);
// device_props.cpp (Orosi): Device Manager properties (General, Driver, Details, Resources).
struct DeviceInfo{Text instance,name,classDescription,manufacturer,location,status,provider,driverDate,driverVersion,infPath,service,resourceSource;
    bool present=false,started=false;ULONG problem=0;struct Detail{Text name;std::vector<Text> values;};std::vector<Detail> details;std::vector<std::pair<Text,Text>> resources;};
DeviceInfo deviceInfo(const Text& instance);
Text deviceStatusText(bool present,bool started,ULONG problem);
bool showDeviceProperties(HWND owner,const Text& instance); // true when the device was changed
// service_props.cpp (Orosi): Services properties (General, Log On, Recovery, Dependencies).
struct ServiceAce{Text account,sid;bool allow=true;DWORD mask=0;};
struct ServiceDetail{Text name,displayName,description,path;ServiceConfig config;DWORD state=0,accepted=0;std::vector<Text> dependsOn,dependents;Text owner,sddl;std::vector<ServiceAce> aces;};
Text serviceRights(DWORD mask); // Security page wording of a service access mask
ServiceDetail serviceDetail(const Target&,const Text& name);
bool showServiceProperties(HWND owner,const Target&,const Text& name); // true when the service was changed
// share_ops.cpp: Shared Folders share permissions and Stop sharing.
struct ShareAce{Text account,sid;bool allow=true;DWORD mask=0;};
struct SharePermissions{std::vector<ShareAce> aces;bool defaulted=false;}; // defaulted: no stored descriptor (Everyone Read)
SharePermissions sharePermissions(const Target&,const Text& share);
void setSharePermissions(const Target&,const Text& share,const std::vector<ShareAce>&);
void stopSharing(const Target&,const Text& share);
Text shareRights(DWORD mask);
bool showSharePermissions(HWND owner,const Target&,const Text& share); // true when written
// cert_ops.cpp: Certificates delete and PFX import/export (row.type = store, row.identity = SHA-1).
void deleteCertificate(const Target&,const Row&);
bool certificateHasKey(const Target&,const Row&);
void exportPfx(const Target&,const Row&,const Text& file,const Text& password,bool withKey);
size_t importPfx(const Target&,const Text& store,const Text& file,const Text& password,bool exportable=false); // keys stay non-exportable unless asked, as the Windows wizard
bool certificateCommand(HWND owner,const Target&,const Row&,int command); // 0 delete, 1 export PFX, 2 import PFX; true when the store changed
// msconfig_dialog.cpp: System Configuration state shared by the dialog and the tests.
struct BootEntryConfig{GUID id;Text description;ULONGLONG safe=~0ull;bool altShell=false,quiet=false,bootlog=false,basevideo=false,sos=false;
    ULONGLONG numproc=0,maxmem=0,port=0,baud=0,channel=0;bool pcilock=false,debug=false;int debugType=-1;Text usbTarget;}; // Advanced options: 0 / -1 / empty = element absent
struct BootConfig{std::vector<BootEntryConfig> entries;GUID def{},current{};bool haveCurrent=false;ULONGLONG timeout=30;Text store;};
BootConfig readBootConfig();
bool writeBootConfig(const BootConfig&); // true when the store changed
// Starts <System32>\program by full path (no ShellExecute); the started image path is returned in image.
DWORD startSystemTool(const wchar_t* program,const wchar_t* args,Text* image=nullptr,HANDLE* process=nullptr);
void msconfigDisableService(const Text& name);
void msconfigRestoreService(const Text& name);
void applyStartupSelection(DWORD mode,bool loadServices,bool loadStartup); // mode 0 normal, 1 diagnostic, 2 selective
}