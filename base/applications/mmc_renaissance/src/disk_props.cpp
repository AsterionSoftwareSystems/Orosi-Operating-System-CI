// Orosi: Disk Management properties (General, Volumes). diskProperties() has no UI so the VM tests read the same data. Language: C++20.
#include "disk_ops.hpp"
#include <commctrl.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <cstdio>
namespace orosi {
namespace {
struct H{HANDLE h;~H(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}};
Text mib(ULONGLONG v){wchar_t b[48]{};swprintf_s(b,L"%llu MB",v>>20);return b;}
Text busName(STORAGE_BUS_TYPE t){switch(t){case BusTypeAta:return L"ATA";case BusTypeScsi:return L"SCSI";case BusTypeUsb:return L"USB";case BusTypeSata:return L"SATA";case BusTypeNvme:return L"NVMe";case BusTypeVirtual:return L"Virtual";default:return L"Other";}}
Text typeName(BYTE t){switch(t){case 0x07:return L"NTFS/exFAT";case 0x0B:case 0x0C:return L"FAT32";case 0x06:case 0x0E:case 0x04:return L"FAT16";case 0x01:return L"FAT12";case 0x05:case 0x0F:return L"Extended";case 0x83:return L"Linux";default:{wchar_t b[16]{};swprintf_s(b,L"0x%02X",t);return b;}}}
}
DiskProperties diskProperties(DWORD disk){
    DiskProperties out;out.number=disk;out.layout=readDisk(disk);
    wchar_t path[64];wsprintfW(path,L"\\\\.\\PhysicalDrive%lu",disk);H d{CreateFileW(path,0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr)};
    wincheck(d.h!=INVALID_HANDLE_VALUE,L"Open physical disk");
    STORAGE_PROPERTY_QUERY q{};q.PropertyId=StorageDeviceProperty;q.QueryType=PropertyStandardQuery;BYTE raw[1024]{};DWORD n=0;
    if(DeviceIoControl(d.h,IOCTL_STORAGE_QUERY_PROPERTY,&q,sizeof(q),raw,sizeof(raw),&n,nullptr)){
        auto desc=reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(raw);
        auto str=[&](DWORD off){if(!off||off>=n)return Text{};std::string s(reinterpret_cast<char*>(raw)+off);while(!s.empty()&&s.back()==' ')s.pop_back();return Text(s.begin(),s.end());};
        out.model=str(desc->ProductIdOffset);out.bus=busName(desc->BusType);out.removable=desc->RemovableMedia!=FALSE;}
    DISK_GEOMETRY_EX g{};if(DeviceIoControl(d.h,IOCTL_DISK_GET_DRIVE_GEOMETRY_EX,nullptr,0,&g,sizeof(g),&n,nullptr)){out.bytesPerSector=g.Geometry.BytesPerSector;out.sectors=ULONGLONG(g.DiskSize.QuadPart)/(g.Geometry.BytesPerSector?g.Geometry.BytesPerSector:512);}
    for(auto& p:out.layout.partitions){
        DiskVolumeInfo v;v.partition=p.number;v.offset=p.offset;v.length=p.length;v.type=p.type;v.boot=p.boot;
        try{v.volume=partitionVolume(disk,p.offset,0);}catch(const Failure&){}
        if(!v.volume.empty()){v.letters=driveLetters(v.volume);wchar_t label[64]{},fs[32]{};DWORD serial=0;
            if(GetVolumeInformationW(v.volume.c_str(),label,64,&serial,nullptr,nullptr,fs,32)){v.label=label;v.fileSystem=fs;v.hasFileSystem=true;}
            ULARGE_INTEGER total{},freeBytes{};if(GetDiskFreeSpaceExW(v.volume.c_str(),&freeBytes,&total,nullptr)){v.total=total.QuadPart;v.free=freeBytes.QuadPart;}}
        out.volumes.push_back(v);}
    return out;
}
namespace {
struct Sheet{DiskProperties p;};
Sheet* sheet(HWND h){return reinterpret_cast<Sheet*>(GetWindowLongPtrW(h,DWLP_USER));}
void columns(HWND list,const wchar_t* a,int wa,const wchar_t* b,int wb){ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);LVCOLUMNW c{LVCF_TEXT|LVCF_WIDTH};c.pszText=const_cast<LPWSTR>(a);c.cx=wa;ListView_InsertColumn(list,0,&c);c.pszText=const_cast<LPWSTR>(b);c.cx=wb;ListView_InsertColumn(list,1,&c);}
void add(HWND list,const Text& a,const Text& b){int i=ListView_GetItemCount(list);LVITEMW it{LVIF_TEXT};it.iItem=i;it.pszText=const_cast<LPWSTR>(a.c_str());ListView_InsertItem(list,&it);ListView_SetItemText(list,i,1,const_cast<LPWSTR>(b.c_str()));}
INT_PTR CALLBACK generalPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m!=WM_INITDIALOG)return FALSE;SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);auto& p=sheet(h)->p;HWND list=GetDlgItem(h,3401);columns(list,L"Property",120,L"Value",230);
    for(auto& r:diskPropertyRows(p))add(list,r.first,r.second);return TRUE;
}
INT_PTR CALLBACK volumesPage(HWND h,UINT m,WPARAM,LPARAM l){
    if(m!=WM_INITDIALOG)return FALSE;SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);auto& p=sheet(h)->p;HWND list=GetDlgItem(h,3501);columns(list,L"Volume",120,L"Details",230);
    for(auto& r:diskVolumeRows(p))add(list,r.first,r.second);return TRUE;
}
}
std::vector<std::pair<Text,Text>> diskPropertyRows(const DiskProperties& p){
    std::vector<std::pair<Text,Text>> r;r.push_back({L"Disk",L"Disk "+std::to_wstring(p.number)});if(!p.model.empty())r.push_back({L"Model",p.model});
    r.push_back({L"Interface",p.bus});r.push_back({L"Type",p.removable?L"Removable":L"Fixed"});r.push_back({L"Capacity",mib(p.layout.size)+L" ("+std::to_wstring(p.layout.size)+L" bytes)"});
    r.push_back({L"Sectors",std::to_wstring(p.sectors)+L" x "+std::to_wstring(p.bytesPerSector)+L" bytes"});r.push_back({L"Partition style",p.layout.initialized?L"MBR":L"Not initialized"});
    if(p.layout.initialized){wchar_t s[16]{};swprintf_s(s,L"%08X",p.layout.signature);r.push_back({L"Disk signature",s});}
    r.push_back({L"Partitions",std::to_wstring(p.layout.partitions.size())});return r;
}
std::vector<std::pair<Text,Text>> diskVolumeRows(const DiskProperties& p){
    std::vector<std::pair<Text,Text>> r;
    for(auto& v:p.volumes){Text name=L"Partition "+std::to_wstring(v.partition),letters;for(auto c:v.letters){letters+=c;letters+=L": ";}
        Text d=mib(v.length)+L" at "+mib(v.offset)+L", "+typeName(v.type);if(v.boot)d+=L", active";
        if(v.hasFileSystem){d+=L", "+v.fileSystem;if(!v.label.empty())d+=L" \""+v.label+L"\"";d+=L", free "+mib(v.free)+L" of "+mib(v.total);}if(!letters.empty())d+=L", "+letters;
        r.push_back({name,d});}
    if(r.empty())r.push_back({L"Partitions",L"None"});return r;
}
void showDiskProperties(HWND owner,DWORD disk){
    Sheet s{diskProperties(disk)};DLGPROC procs[]={generalPage,volumesPage};PROPSHEETPAGEW pages[2]{};
    for(int i=0;i<2;++i){pages[i].dwSize=sizeof(PROPSHEETPAGEW);pages[i].hInstance=GetModuleHandleW(nullptr);pages[i].pszTemplate=MAKEINTRESOURCEW(34+i);pages[i].pfnDlgProc=procs[i];pages[i].lParam=reinterpret_cast<LPARAM>(&s);}
    Text caption=L"Disk "+std::to_wstring(disk)+L" Properties";PROPSHEETHEADERW hd{sizeof(hd)};hd.dwFlags=PSH_PROPSHEETPAGE|PSH_NOAPPLYNOW|PSH_NOCONTEXTHELP;hd.hwndParent=owner;hd.hInstance=GetModuleHandleW(nullptr);
    hd.pszCaption=caption.c_str();hd.nPages=2;hd.ppsp=pages;PropertySheetW(&hd);
}
}
