// Orosi: Performance Monitor (perfmon.msc) with the Windows 11 layout: the counter model shared by its window,
// the Add Counters dialog and the Properties sheet. Live data comes from PDH. Language: C++20.
#pragma once
#include "console.hpp"
#include <pdh.h>
#include <pdhmsg.h>
#include <deque>
#include <algorithm>
#include <cmath>
namespace orosi::perfmon {
int showPerformanceMonitor(Target);

enum class GraphType {Line,Histogram,Report};
enum class ReportData {Default,Current,Minimum,Maximum,Average};

// One counter of the chart: its path parts, its line, its PDH handle and the samples of the chart duration.
struct Series {
    Text machine,object,parent,instance,counter;   // machine: "\\NAME"
    COLORREF color=RGB(255,0,0);int width=1;int style=PS_SOLID;
    int scalePower=0;                               // displayed value = value * 10^scalePower ("Scale" column)
    bool show=true;
    PDH_HCOUNTER handle{};
    std::deque<double> values;                      // newest last; NaN where no value was available
    double last=0;bool haveLast=false;
    Text path() const;                              // \\machine\object(parent/instance)\counter
};

struct Settings {
    GraphType type=GraphType::Line;
    bool legend=true,valueBar=true,toolbar=true;
    ReportData reportData=ReportData::Default;
    bool sampleAutomatically=true;int interval=1,duration=100;   // seconds
    bool wrap=true;                                 // Scroll style: Wrap (true) or Scroll
    Text title,verticalAxis;
    bool verticalGrid=false,horizontalGrid=false,scaleNumbers=true,timeLabels=true;
    double maximum=100,minimum=0;
    COLORREF graphBackground=RGB(255,255,255),controlBackground=GetSysColor(COLOR_3DFACE),text=RGB(0,0,0),grid=RGB(192,192,192),timeBar=RGB(255,0,0);
    LOGFONTW font{};bool haveFont=false;
    bool border=false,groupSeparator=true;
    bool allowDuplicates=true;
};

// The chart's counters and their sampling (one PDH query).
class Chart {
public:
    Chart();~Chart();
    Chart(const Chart&)=delete;Chart& operator=(const Chart&)=delete;
    Settings settings;
    std::vector<Series> series;
    std::deque<SYSTEMTIME> stamps;                  // one per sample, newest last
    size_t position=0;                              // samples taken since the last clear (wrap position)
    bool frozen=false;
    Text logPath;                                   // set while the chart shows a log file instead of live data
    // Adds a counter by path parts; false when PDH refuses the path.
    bool add(Series s,Text* error=nullptr);
    void remove(size_t index);
    void clear();                                   // drops the samples, keeps the counters
    void sample();                                  // one collection; values appended to every series
    size_t capacity() const {return size_t(std::max(2,settings.duration/std::max(1,settings.interval)));}
    // Statistics over the kept samples of one series (NaN-free); false when there is none.
    bool stats(const Series& s,double& last,double& average,double& minimum,double& maximum) const;
    double reportValue(const Series& s) const;      // the value the report and histogram show
    // Replaces the counters with every counter of a comma or tab separated log and reads all its samples.
    bool loadLog(const Text& path,Text* error=nullptr);
    void live();                                    // back to current activity, without counters
private:
    PDH_HQUERY query{};
};

// Data Collector Sets (perfmon_sets.cpp): the user-defined sets the Performance Logs & Alerts service runs.
struct CollectorSet {
    Text name,description,root,templateName;       // root: may hold environment strings
    int duration=0;                                 // seconds; 0 = until stopped
    Text collector=L"DataCollector01";int interval=15;bool tsv=false;
    std::vector<Text> counters;
};
struct SetState {bool running=false;Text output;DWORD error=0;};
std::vector<Text> collectorSets();
bool loadCollectorSet(const Text& name,CollectorSet& set);
void saveCollectorSet(const CollectorSet& set);    // throws Failure
void deleteCollectorSet(const Text& name);         // throws Failure
SetState collectorSetState(const Text& name);
void runCollectorSet(const Text& name,bool run);   // asks the service to start or stop the set; throws Failure
Text defaultSetRoot(const Text& name);
Text expandedRoot(const CollectorSet& set);
std::vector<Text> collectorSetRuns(const CollectorSet& set);   // run folders, oldest first
Text runLogFile(const Text& folder);                // the log of one run, empty when none
bool validSetName(const Text& name);
// The "Create new Data Collector Set" wizard; action 0 open properties, 1 start now, 2 save and close.
bool newCollectorSetWizard(HWND owner,CollectorSet& set,int& action);
bool collectorSetProperties(HWND owner,CollectorSet& set);
bool collectorProperties(HWND owner,CollectorSet& set);

COLORREF defaultColor(size_t index);
Text scaleText(int power);
Text numberText(double value,bool groupSeparator);
Text localMachine();                                // "\\NAME"

// perfmon_dialogs.cpp
// Add Counters (resource 100): adds the chosen counters to the chart; true when something changed.
bool addCountersDialog(HWND owner,Chart& chart);
// Performance Monitor Properties (resources 101-105); startPage 0 General .. 4 Appearance; true when applied.
bool propertiesDialog(HWND owner,Chart& chart,int startPage,size_t selected);
// PROPSHEETHEADER callback (PSH_USECALLBACK): the sheet opens centered over its owner, as MMC's do.
int CALLBACK centeredSheet(HWND sheet,UINT message,LPARAM);
}
