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
    // Adds a counter by path parts; false when PDH refuses the path.
    bool add(Series s,Text* error=nullptr);
    void remove(size_t index);
    void clear();                                   // drops the samples, keeps the counters
    void sample();                                  // one collection; values appended to every series
    size_t capacity() const {return size_t(std::max(2,settings.duration/std::max(1,settings.interval)));}
    // Statistics over the kept samples of one series (NaN-free); false when there is none.
    bool stats(const Series& s,double& last,double& average,double& minimum,double& maximum) const;
    double reportValue(const Series& s) const;      // the value the report and histogram show
private:
    PDH_HQUERY query{};
};

COLORREF defaultColor(size_t index);
Text scaleText(int power);
Text numberText(double value,bool groupSeparator);
Text localMachine();                                // "\\NAME"

// perfmon_dialogs.cpp
// Add Counters (resource 100): adds the chosen counters to the chart; true when something changed.
bool addCountersDialog(HWND owner,Chart& chart);
// Performance Monitor Properties (resources 101-105); startPage 0 General .. 4 Appearance; true when applied.
bool propertiesDialog(HWND owner,Chart& chart,int startPage,size_t selected);
}
