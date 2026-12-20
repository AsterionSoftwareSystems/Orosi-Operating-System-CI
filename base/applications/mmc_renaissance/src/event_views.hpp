#pragma once
#include "console.hpp"
#include <winevt.h>
namespace orosi {
// event_views.cpp (Orosi): Event Viewer custom views, filters, log properties and log management.
// Filter Current Log / Create Custom View: the fields of the Windows dialog, turned into an XPath filter.
struct EventFilter{
    unsigned levels=0;       // bit n set: level n (1 Critical, 2 Error, 3 Warning, 4 Information, 5 Verbose); 0 or all five: any level
    int period=0;            // 0 any time, 1 last hour, 2 last 12 hours, 3 last 24 hours, 4 last 7 days, 5 last 30 days
    Text ids,sources,user,computer,machine; // machine: where user names are resolved ("" local) // ids: "1,3,5-99,-76" (a leading minus excludes); sources: names separated by commas; user: account or SID
};
Text eventOverview(const Target&,const std::function<bool()>& stop=nullptr);      // the Overview and Summary page text: event counts by level and period, log summary
Text eventFilterXPath(const EventFilter&);                                          // "*" or "*[System[...]]"; throws Failure on a bad field
Text eventQueryList(const std::vector<Text>& channels,const Text& xpath);            // <QueryList> over one or more channels
bool eventQueryValid(const Text& queryList,Text* reason=nullptr);                    // EvtQuery accepts it
Text eventQueryXPath(const Text& queryList);                                         // the first Select expression, un-escaped
std::vector<Text> eventQueryChannels(const Text& queryList);                        // every Select Path
// Custom views: the Windows file format under ProgramData\Microsoft\Event Viewer\Views (all users) or %AppData% (this user).
struct CustomView{Text file,name,description,queryList;bool allUsers=true;};
std::vector<CustomView> customViews();
Text saveCustomView(const CustomView&);                                             // returns the file written (new name when view.file is empty)
void deleteCustomView(const Text& file);
CustomView readCustomViewFile(const Text& file);                                    // also reads exported files; throws Failure when it is not a view
void exportCustomView(const CustomView&,const Text& file);
CustomView administrativeEvents(const Target&);                                      // the Windows built-in view: Critical, Error and Warning over the Admin channels
inline constexpr wchar_t AdministrativeEventsPending[]=L"@administrative";          // the Administrative Events node until it is selected: its channel scan is deferred
void customViewDirectoryOverride(const Text& dir);                                  // tests: both stores live in dir
// Log properties and management.
struct LogSettings{Text name,path;bool enabled=true;int retention=0;ULONGLONG maxBytes=0,fileBytes=0,records=0;FILETIME created{},modified{},accessed{};bool classic=false;};
// retention: 0 overwrite events as needed, 1 archive the log when full, 2 do not overwrite events (clear manually)
LogSettings readLogSettings(const Target&,const Text& channel);
void writeLogSettings(const Target&,const LogSettings&);                            // max size, retention, enabled
void clearEventLog(const Target&,const Text& channel,const Text& backupFile);       // backupFile empty: discard
void saveEventsAs(const Target&,const Text& channel,const Text& queryList,const Text& file); // .evtx of the events a view or log selects
bool showLogProperties(HWND owner,const Target&,const Text& channel);               // true when the settings were changed
// The Filter / Create Custom View dialog. queryList: in = current query (or empty), out = the chosen query.
bool eventFilterDialog(HWND owner,const Target&,bool createView,Text& queryList,CustomView* view);
}
