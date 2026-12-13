#pragma once
// Orosi: System Information (msinfo32.exe), its Windows 11 category tree, page collectors,
// /report text and .nfo documents and its own window. Language: C++20.
#include "console.hpp"
namespace orosi::msinfo {
using Cancel=std::function<bool()>;
// One page of the Windows 11 tree. columns: tab separated header; nullptr marks a container page.
struct Page{const wchar_t* key;const wchar_t* title;const wchar_t* parent;const wchar_t* columns;};
const std::vector<Page>& pages(); // preorder; [0] is System Summary, the root
std::vector<Text> split(const wchar_t* columns);
struct Table{std::vector<Text> columns;std::vector<std::vector<Text>> rows;};
Table collect(size_t page,const Target&,const Cancel& stop); // local: native APIs; remote: WMI
// A tree of pages with their tables: the live system or an opened .nfo file.
struct Node{Text title;int parent=-1;bool container=false;bool loaded=false;Table table;};
struct Snapshot{Text machine,created;std::vector<Node> nodes;};
Snapshot liveTree(); // the page tree, nothing collected yet
void fill(Snapshot&,size_t node,const Target&,const Cancel& stop); // collects node (live trees only)
void fillAll(Snapshot&,const Target&,const Cancel& stop);
Text reportText(const Snapshot&,size_t root); // Windows /report and File > Export layout of root's subtree
Text nfoXml(const Snapshot&);                  // Windows .nfo (version 8.0) of the whole tree
Snapshot readNfo(const Text& xml);             // tolerant reader (Windows writes some malformed elements)
Text fileText(const Text& path);               // UTF-16 (BOM) or UTF-8 text file
bool xmlChar(wchar_t);
Text sizeText(ULONGLONG bytes,bool exact);     // "69.94 KB (71,616 bytes)" / "4.00 GB"
Text grouped(ULONGLONG);                       // "71,616"
int showInformation(Target,const Text& document={}); // msinfo_window.cpp: the window, optionally on a .nfo file
}
