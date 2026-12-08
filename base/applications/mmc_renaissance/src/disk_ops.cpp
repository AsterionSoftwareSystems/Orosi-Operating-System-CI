// Orosi: Disk Management operations over the documented disk, volume and mount manager contracts. Language: C++20.
#include "disk_ops.hpp"
#include <winioctl.h>
#include <cstring>
#include <algorithm>
#include <ctime>
namespace orosi {
namespace {
struct Handle {HANDLE h; ~Handle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}};
constexpr ULONGLONG sector = 512;
Handle openDisk(DWORD disk, DWORD access){
    wchar_t path[64]; wsprintfW(path, L"\\\\.\\PhysicalDrive%lu", disk);
    Handle d{CreateFileW(path, access, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)};
    wincheck(d.h!=INVALID_HANDLE_VALUE, L"Open physical disk"); return d;
}
bool control(HANDLE h, DWORD code, void* in, DWORD inSize, void* out, DWORD outSize, DWORD* returned=nullptr){
    DWORD n=0; BOOL ok=DeviceIoControl(h, code, in, inSize, out, outSize, &n, nullptr); if(returned)*returned=n; return ok!=FALSE;
}
using FormatEx=void(WINAPI*)(PWCHAR, int, PWCHAR, PWCHAR, BOOLEAN, ULONG, BOOLEAN(WINAPI*)(ULONG, ULONG, PVOID));
struct FormatResult {bool done=false, ok=false;};
FormatResult* formatResult=nullptr;
BOOLEAN WINAPI formatCallback(ULONG command, ULONG, PVOID data){
    if(command==11 /* FMIFS_DONE */ && formatResult){formatResult->done=true; formatResult->ok=data&&*static_cast<BOOLEAN*>(data)!=FALSE;}
    return TRUE;
}
}
DiskLayout readDisk(DWORD disk){
    Handle d=openDisk(disk, GENERIC_READ); DiskLayout out{false, 0, 0, {}, false};
    GET_LENGTH_INFORMATION len{}; if(control(d.h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &len, sizeof(len)))out.size=ULONGLONG(len.Length.QuadPart);
    std::vector<BYTE> buffer(4096);
    for(;;){
        DWORD n=0;
        if(control(d.h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, nullptr, 0, buffer.data(), DWORD(buffer.size()), &n))break;
        DWORD error=GetLastError();
        if(error==ERROR_INSUFFICIENT_BUFFER&&buffer.size()<(1u<<20)){buffer.resize(buffer.size()*2); continue;}
        if(error==ERROR_UNRECOGNIZED_MEDIA||error==ERROR_BAD_FORMAT)return out;
        throw Failure{L"Read disk layout", error, false};
    }
    auto layout=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
    if(layout->PartitionStyle!=PARTITION_STYLE_MBR)throw Failure{L"Read disk layout: only MBR disks are supported", ERROR_NOT_SUPPORTED, false};
    out.initialized=true; out.signature=layout->Mbr.Signature; out.complex=layout->PartitionCount>4;
    for(DWORD i=0;i<layout->PartitionCount;++i){
        auto& p=layout->PartitionEntry[i];
        if(p.PartitionLength.QuadPart==0||p.Mbr.PartitionType==PARTITION_ENTRY_UNUSED)continue;
        if(p.Mbr.PartitionType==0x05||p.Mbr.PartitionType==0x0F||p.Mbr.PartitionType==0x85)out.complex=true;
        out.partitions.push_back({p.PartitionNumber, ULONGLONG(p.StartingOffset.QuadPart), ULONGLONG(p.PartitionLength.QuadPart), p.Mbr.PartitionType, p.Mbr.BootIndicator!=FALSE});
    }
    return out;
}
void initializeDisk(DWORD disk){
    {auto cur=readDisk(disk); if(cur.initialized&&(!cur.partitions.empty()||cur.complex))throw Failure{L"The disk is already initialized and holds partitions", ERROR_ALREADY_EXISTS, false};}
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE); CREATE_DISK create{};
    create.PartitionStyle=PARTITION_STYLE_MBR; create.Mbr.Signature=(DWORD(time(nullptr))^(GetTickCount()<<8))|1;
    wincheck(control(d.h, IOCTL_DISK_CREATE_DISK, &create, sizeof(create), nullptr, 0), L"Initialize disk (MBR)");
    control(d.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0);
}
namespace {
void writeLayout(DWORD disk, const DiskLayout& layout, const std::vector<DiskPartition>& parts){
    if(parts.size()>4||layout.complex)throw Failure{L"Only plain primary MBR layouts can be edited (extended and logical partitions are not supported)", ERROR_NOT_SUPPORTED, false};
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE);
    std::vector<BYTE> buffer(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+3*sizeof(PARTITION_INFORMATION_EX)); std::memset(buffer.data(), 0, buffer.size());
    auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
    info->PartitionStyle=PARTITION_STYLE_MBR; info->PartitionCount=4; info->Mbr.Signature=layout.signature;
    for(DWORD i=0;i<4;++i){
        auto& e=info->PartitionEntry[i]; e.PartitionStyle=PARTITION_STYLE_MBR; e.RewritePartition=TRUE;
        if(i<parts.size()){const auto& p=parts[i]; e.StartingOffset.QuadPart=LONGLONG(p.offset); e.PartitionLength.QuadPart=LONGLONG(p.length); e.PartitionNumber=i+1;
            e.Mbr.PartitionType=p.type; e.Mbr.BootIndicator=p.boot?TRUE:FALSE; e.Mbr.RecognizedPartition=TRUE; e.Mbr.HiddenSectors=DWORD(p.offset/sector);}
    }
    wincheck(control(d.h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, buffer.data(), DWORD(buffer.size()), nullptr, 0), L"Write disk layout");
    control(d.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0);
}
}
DWORD createPartition(DWORD disk, ULONGLONG offset, ULONGLONG length, BYTE type){
    auto layout=readDisk(disk); if(!layout.initialized)throw Failure{L"Initialize the disk first", ERROR_UNRECOGNIZED_MEDIA, false};
    if(offset%sector||length%sector||length==0||offset+length>layout.size)throw Failure{L"Partition extent", ERROR_INVALID_PARAMETER, false};
    for(auto& p:layout.partitions)if(offset<p.offset+p.length&&p.offset<offset+length)throw Failure{L"Partition extent overlaps an existing partition", ERROR_INVALID_PARAMETER, false};
    auto parts=layout.partitions; parts.push_back({0, offset, length, type, false});
    std::sort(parts.begin(), parts.end(), [](const DiskPartition& a, const DiskPartition& b){return a.offset<b.offset;});
    writeLayout(disk, layout, parts);
    for(auto& p:readDisk(disk).partitions)if(p.offset==offset)return p.number;
    throw Failure{L"Created partition not found in the layout", ERROR_NOT_FOUND, false};
}
bool volumeExtent(const Text& volume, DWORD& disk, ULONGLONG& offset){
    Text device=volume; if(!device.empty()&&device.back()==L'\\')device.pop_back();
    Handle v{CreateFileW(device.c_str(), 0, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)}; if(v.h==INVALID_HANDLE_VALUE)return false;
    BYTE raw[256]; DWORD n=0; if(!control(v.h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, raw, sizeof(raw), &n))return false;
    auto ext=reinterpret_cast<VOLUME_DISK_EXTENTS*>(raw); if(ext->NumberOfDiskExtents<1)return false;
    disk=ext->Extents[0].DiskNumber; offset=ULONGLONG(ext->Extents[0].StartingOffset.QuadPart); return true;
}
namespace {
Text volumeOfPath(const wchar_t* path){wchar_t name[MAX_PATH]{}; return GetVolumeNameForVolumeMountPointW(path, name, MAX_PATH)?Text(name):Text{};}
bool pagesOn(const Text& volume){
    // PagingFiles entries start with the drive letter of the volume that holds the page file.
    wchar_t data[2048]{}; DWORD size=sizeof(data); if(RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", L"PagingFiles", RRF_RT_REG_MULTI_SZ, nullptr, data, &size)!=ERROR_SUCCESS)return false;
    for(const wchar_t* p=data;*p;p+=wcslen(p)+1)if(p[1]==L':'){wchar_t root[4]={p[0], L':', L'\\', 0}; if(_wcsicmp(volumeOfPath(root).c_str(), volume.c_str())==0)return true;}
    return false;
}
}
bool protectedVolume(const Text& volume){
    if(volume.empty())return false;
    wchar_t windows[MAX_PATH]{}; GetWindowsDirectoryW(windows, MAX_PATH); wchar_t root[4]={windows[0], L':', L'\\', 0};
    Text system=volumeOfPath(root); wchar_t sd[MAX_PATH]{}; if(GetEnvironmentVariableW(L"SystemDrive", sd, MAX_PATH)){Text sroot=Text(sd)+L"\\"; Text other=volumeOfPath(sroot.c_str()); if(_wcsicmp(other.c_str(), volume.c_str())==0)return true;}
    if(_wcsicmp(system.c_str(), volume.c_str())==0||pagesOn(volume))return true;
    // the active (boot) partition holds the boot files; an unreadable layout fails closed
    DWORD disk=0; ULONGLONG offset=0;
    if(volumeExtent(volume, disk, offset)){
        try{for(auto& p:readDisk(disk).partitions)if(p.offset==offset&&p.boot)return true;}catch(const Failure&){return true;}
    }
    return false;
}
void requireUnprotected(const Text& volume){
    if(protectedVolume(volume))throw Failure{L"The volume holds Windows, the boot files or a page file and cannot be changed here", ERROR_ACCESS_DENIED, false};
}
void deletePartition(DWORD disk, ULONGLONG offset){
    auto layout=readDisk(disk); std::vector<DiskPartition> parts; bool found=false;
    for(auto& p:layout.partitions){
        if(p.offset==offset){found=true; if(p.boot)throw Failure{L"The partition is the active (boot) partition", ERROR_ACCESS_DENIED, false};}
        else parts.push_back(p);
    }
    if(!found)throw Failure{L"No partition starts at that offset", ERROR_NOT_FOUND, false};
    try{requireUnprotected(partitionVolume(disk, offset, 0));}catch(const Failure& f){if(f.code!=ERROR_NOT_FOUND)throw;}
    writeLayout(disk, layout, parts);
}
Text partitionVolume(DWORD disk, ULONGLONG offset, DWORD timeoutMs){
    DWORD start=GetTickCount();
    for(;;){
        wchar_t name[MAX_PATH]; HANDLE find=FindFirstVolumeW(name, MAX_PATH);
        if(find!=INVALID_HANDLE_VALUE){
            do{
                Text device=name; if(!device.empty()&&device.back()==L'\\')device.pop_back();
                Handle v{CreateFileW(device.c_str(), 0, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)};
                if(v.h==INVALID_HANDLE_VALUE)continue;
                BYTE raw[256]; DWORD n=0;
                if(!control(v.h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, raw, sizeof(raw), &n))continue;
                auto ext=reinterpret_cast<VOLUME_DISK_EXTENTS*>(raw);
                if(ext->NumberOfDiskExtents==1&&ext->Extents[0].DiskNumber==disk&&ULONGLONG(ext->Extents[0].StartingOffset.QuadPart)==offset){FindVolumeClose(find); return name;}
            }while(FindNextVolumeW(find, name, MAX_PATH));
            FindVolumeClose(find);
        }
        if(GetTickCount()-start>timeoutMs)throw Failure{L"Volume for the partition did not appear", ERROR_NOT_FOUND, false};
        Sleep(500);
    }
}
std::vector<wchar_t> driveLetters(const Text& volume){
    std::vector<wchar_t> letters; DWORD n=0; GetVolumePathNamesForVolumeNameW(volume.c_str(), nullptr, 0, &n);
    std::vector<wchar_t> buffer(n>2?n:2);
    if(n>2&&GetVolumePathNamesForVolumeNameW(volume.c_str(), buffer.data(), DWORD(buffer.size()), &n))
        for(const wchar_t* p=buffer.data();*p;p+=wcslen(p)+1)if(wcslen(p)==3&&p[1]==L':')letters.push_back(towupper(p[0]));
    return letters;
}
void assignDriveLetter(const Text& volume, wchar_t letter){
    requireUnprotected(volume);
    // The mount manager refuses a second letter for a volume, so changing a letter removes the old ones first.
    for(wchar_t old:driveLetters(volume))if(old!=towupper(letter)){wchar_t mp[4]={old, L':', L'\\', 0}; wincheck(DeleteVolumeMountPointW(mp)!=FALSE, L"Remove the previous drive letter");}
    if(!driveLetters(volume).empty())return;
    wchar_t mount[4]={letter, L':', L'\\', 0};
    wincheck(SetVolumeMountPointW(mount, volume.c_str())!=FALSE, L"Assign drive letter");
}
void removeDriveLetter(wchar_t letter){
    wchar_t mount[4]={letter, L':', L'\\', 0};
    requireUnprotected(volumeOfPath(mount));
    wincheck(DeleteVolumeMountPointW(mount)!=FALSE, L"Remove drive letter");
}
void formatVolumeRoot(const Text& rootPath, const Text& fileSystem, const Text& label, bool quick){
    HMODULE lib=LoadLibraryW(L"fmifs.dll"); if(!lib)throw Failure{L"Load fmifs.dll", GetLastError(), false};
    auto format=reinterpret_cast<FormatEx>(GetProcAddress(lib, "FormatEx"));
    if(!format){FreeLibrary(lib); throw Failure{L"fmifs FormatEx", ERROR_PROC_NOT_FOUND, false};}
    requireUnprotected(volumeOfPath(rootPath.c_str()).empty()?rootPath:volumeOfPath(rootPath.c_str()));
    Text root=rootPath; Text fs=fileSystem, name=label; FormatResult result; formatResult=&result;
    format(root.data(), 12 /* FMIFS_HARDDISK */, fs.data(), name.data(), quick?TRUE:FALSE, 0, formatCallback);
    formatResult=nullptr; FreeLibrary(lib);
    if(!result.done||!result.ok)throw Failure{L"Format volume", ERROR_WRITE_FAULT, false};
}
void formatVolume(wchar_t letter, const Text& fileSystem, const Text& label, bool quick){formatVolumeRoot(Text(1,letter)+L":\\", fileSystem, label, quick);}
}
