// Orosi: Disk Management operations over the documented disk, volume and mount manager contracts. Language: C++20.
#include "disk_ops.hpp"
#include <winioctl.h>
#include <mountmgr.h>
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
    Handle d=openDisk(disk, GENERIC_READ); DiskLayout out{false, 0, 0, {}};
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
    out.initialized=true; out.signature=layout->Mbr.Signature;
    for(DWORD i=0;i<layout->PartitionCount;++i){
        auto& p=layout->PartitionEntry[i];
        if(p.PartitionLength.QuadPart==0||p.Mbr.PartitionType==PARTITION_ENTRY_UNUSED)continue;
        out.partitions.push_back({p.PartitionNumber, ULONGLONG(p.StartingOffset.QuadPart), ULONGLONG(p.PartitionLength.QuadPart), p.Mbr.PartitionType, p.Mbr.BootIndicator!=FALSE});
    }
    return out;
}
void initializeDisk(DWORD disk){
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE); CREATE_DISK create{};
    create.PartitionStyle=PARTITION_STYLE_MBR; create.Mbr.Signature=(DWORD(time(nullptr))^(GetTickCount()<<8))|1;
    wincheck(control(d.h, IOCTL_DISK_CREATE_DISK, &create, sizeof(create), nullptr, 0), L"Initialize disk (MBR)");
    control(d.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0);
}
namespace {
void writeLayout(DWORD disk, const DiskLayout& layout, const std::vector<DiskPartition>& parts){
    if(parts.size()>4)throw Failure{L"MBR disks hold four primary partitions", ERROR_NOT_SUPPORTED, false};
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
void deletePartition(DWORD disk, DWORD number){
    auto layout=readDisk(disk); std::vector<DiskPartition> parts; bool found=false;
    for(auto& p:layout.partitions){if(p.number==number)found=true; else parts.push_back(p);}
    if(!found)throw Failure{L"Partition not found", ERROR_NOT_FOUND, false};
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
namespace {
Text volumeDevice(const Text& volume){
    Text name=volume; if(name.rfind(L"\\\\?\\",0)==0)name=name.substr(4); if(!name.empty()&&name.back()==L'\\')name.pop_back();
    wchar_t target[512]{}; wincheck(QueryDosDeviceW(name.c_str(), target, 512)!=0, L"Resolve volume device"); return target;
}
Handle openMountManager(){
    Handle m{CreateFileW(L"\\\\.\\MountPointManager", GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)};
    wincheck(m.h!=INVALID_HANDLE_VALUE, L"Open mount point manager"); return m;
}
}
void assignDriveLetter(const Text& volume, wchar_t letter){
    wchar_t mount[4]={letter, L':', L'\\', 0};
    if(SetVolumeMountPointW(mount, volume.c_str()))return;
    DWORD api=GetLastError(); Text link=Text(L"\\DosDevices\\")+letter+L":", device=volumeDevice(volume); Handle m=openMountManager();
    std::vector<BYTE> in(sizeof(MOUNTMGR_CREATE_POINT_INPUT)+(link.size()+device.size())*sizeof(wchar_t)); auto p=reinterpret_cast<MOUNTMGR_CREATE_POINT_INPUT*>(in.data());
    p->SymbolicLinkNameOffset=sizeof(*p); p->SymbolicLinkNameLength=USHORT(link.size()*sizeof(wchar_t));
    p->DeviceNameOffset=USHORT(p->SymbolicLinkNameOffset+p->SymbolicLinkNameLength); p->DeviceNameLength=USHORT(device.size()*sizeof(wchar_t));
    std::memcpy(in.data()+p->SymbolicLinkNameOffset, link.data(), p->SymbolicLinkNameLength); std::memcpy(in.data()+p->DeviceNameOffset, device.data(), p->DeviceNameLength);
    if(control(m.h, IOCTL_MOUNTMGR_CREATE_POINT, in.data(), DWORD(in.size()), nullptr, 0))return;
    DWORD mgr=GetLastError(); wchar_t dos[3]={letter, L':', 0};
    if(DefineDosDeviceW(DDD_RAW_TARGET_PATH, dos, device.c_str()))return;
    throw Failure{L"Assign drive letter (SetVolumeMountPoint error "+std::to_wstring(api)+L", mount manager error "+std::to_wstring(mgr)+L" for "+device+L")", GetLastError(), false};
}
void removeDriveLetter(wchar_t letter){
    wchar_t mount[4]={letter, L':', L'\\', 0};
    if(DeleteVolumeMountPointW(mount))return;
    DWORD api=GetLastError(); Text link=Text(L"\\DosDevices\\")+letter+L":"; Handle m=openMountManager();
    std::vector<BYTE> in(sizeof(MOUNTMGR_MOUNT_POINT)+link.size()*sizeof(wchar_t)), out(4096); auto p=reinterpret_cast<MOUNTMGR_MOUNT_POINT*>(in.data());
    p->SymbolicLinkNameOffset=sizeof(*p); p->SymbolicLinkNameLength=USHORT(link.size()*sizeof(wchar_t)); std::memcpy(in.data()+p->SymbolicLinkNameOffset, link.data(), p->SymbolicLinkNameLength);
    if(control(m.h, IOCTL_MOUNTMGR_DELETE_POINTS, in.data(), DWORD(in.size()), out.data(), DWORD(out.size())))return;
    DWORD mgr=GetLastError(); wchar_t dos[3]={letter, L':', 0};
    if(DefineDosDeviceW(DDD_REMOVE_DEFINITION|DDD_RAW_TARGET_PATH, dos, nullptr))return;
    throw Failure{L"Remove drive letter (DeleteVolumeMountPoint error "+std::to_wstring(api)+L", mount manager error "+std::to_wstring(mgr)+L")", GetLastError(), false};
}
void formatVolumeRoot(const Text& rootPath, const Text& fileSystem, const Text& label, bool quick){
    HMODULE lib=LoadLibraryW(L"fmifs.dll"); if(!lib)throw Failure{L"Load fmifs.dll", GetLastError(), false};
    auto format=reinterpret_cast<FormatEx>(GetProcAddress(lib, "FormatEx"));
    if(!format){FreeLibrary(lib); throw Failure{L"fmifs FormatEx", ERROR_PROC_NOT_FOUND, false};}
    Text root=rootPath; Text fs=fileSystem, name=label; FormatResult result; formatResult=&result;
    format(root.data(), 12 /* FMIFS_HARDDISK */, fs.data(), name.data(), quick?TRUE:FALSE, 0, formatCallback);
    formatResult=nullptr; FreeLibrary(lib);
    if(!result.done||!result.ok)throw Failure{L"Format volume", ERROR_WRITE_FAULT, false};
}
void formatVolume(wchar_t letter, const Text& fileSystem, const Text& label, bool quick){formatVolumeRoot(Text(1,letter)+L":\\", fileSystem, label, quick);}
}
