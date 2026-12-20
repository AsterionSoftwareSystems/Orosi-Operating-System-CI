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
// GPT partition types (UEFI specification and Windows documentation)
constexpr GUID basicData={0xEBD0A0A2,0xB9E5,0x4433,{0x87,0xC0,0x68,0xB6,0xB7,0x26,0x99,0xC7}};
constexpr GUID msReserved={0xE3C9E316,0x0B5C,0x4DB8,{0x81,0x7D,0xF9,0x2D,0xF0,0x02,0x15,0xAE}};
constexpr GUID efiSystem={0xC12A7328,0xF81F,0x11D2,{0xBA,0x4B,0x00,0xA0,0xC9,0x3E,0xC9,0x3B}};
constexpr GUID msRecovery={0xDE94BBA4,0x06D1,0x4D40,{0xA1,0x6A,0xBF,0xD5,0x01,0x79,0xD6,0xAC}};
constexpr ULONGLONG mib = 1024*1024;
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
    if(layout->PartitionStyle==PARTITION_STYLE_GPT){
        out.initialized=true; out.gpt=true; out.diskId=layout->Gpt.DiskId;
        out.firstUsable=ULONGLONG(layout->Gpt.StartingUsableOffset.QuadPart); out.lastUsable=out.firstUsable+ULONGLONG(layout->Gpt.UsableLength.QuadPart);
        for(DWORD i=0;i<layout->PartitionCount;++i){auto& p=layout->PartitionEntry[i]; static const GUID none{};
            if(p.PartitionLength.QuadPart==0||IsEqualGUID(p.Gpt.PartitionType, none))continue;
            DiskPartition d{p.PartitionNumber, ULONGLONG(p.StartingOffset.QuadPart), ULONGLONG(p.PartitionLength.QuadPart), 0, false};
            d.gptType=p.Gpt.PartitionType; d.gptId=p.Gpt.PartitionId; d.name=p.Gpt.Name; d.attributes=p.Gpt.Attributes; out.partitions.push_back(std::move(d));}
        std::sort(out.partitions.begin(), out.partitions.end(), [](auto& a, auto& b){return a.offset<b.offset;});
        return out;}
    if(layout->PartitionStyle==PARTITION_STYLE_RAW)return out;
    if(layout->PartitionStyle!=PARTITION_STYLE_MBR)throw Failure{L"Read disk layout: unknown partition style", ERROR_NOT_SUPPORTED, false};
    if(layout->PartitionCount==0||layout->Mbr.Signature==0){ // a blank disk may still be reported as MBR: no boot signature means not initialized
        std::vector<BYTE> first(4096); DWORD got=0; LARGE_INTEGER zero{};
        if(SetFilePointerEx(d.h, zero, nullptr, FILE_BEGIN)&&ReadFile(d.h, first.data(), DWORD(sector), &got, nullptr)&&got>=512&&!(first[510]==0x55&&first[511]==0xAA))return out;}
    out.initialized=true; out.signature=layout->Mbr.Signature; out.complex=layout->PartitionCount>4; out.firstUsable=sector; out.lastUsable=out.size;
    // Group k of four entries (k >= 1) is the k-th extended boot record: the first sits at the start of the
    // extended partition, each next one where the previous group's link entry points. Keep those positions,
    // so a rewrite puts every record back where it was (layouts from other tools leave 63 sectors, not 1 MiB).
    ULONGLONG ebr=0, nextEbr=0;
    for(DWORD i=0;i<4&&i<layout->PartitionCount;++i)if(IsContainerPartition(layout->PartitionEntry[i].Mbr.PartitionType))nextEbr=ULONGLONG(layout->PartitionEntry[i].StartingOffset.QuadPart);
    for(DWORD i=0;i<layout->PartitionCount;++i){
        if(i>=4&&i%4==0){ebr=nextEbr; nextEbr=0;}
        auto& p=layout->PartitionEntry[i];
        if(p.PartitionLength.QuadPart==0||p.Mbr.PartitionType==PARTITION_ENTRY_UNUSED)continue;
        bool container=IsContainerPartition(p.Mbr.PartitionType);
        if(container)out.complex=true;
        if(container&&i>=4){nextEbr=ULONGLONG(p.StartingOffset.QuadPart); continue;} // a link to the next logical drive's boot record
        DiskPartition d{p.PartitionNumber, ULONGLONG(p.StartingOffset.QuadPart), ULONGLONG(p.PartitionLength.QuadPart), p.Mbr.PartitionType, p.Mbr.BootIndicator!=FALSE};
        d.container=container; d.logical=i>=4; if(d.logical)d.ebr=ebr; out.partitions.push_back(std::move(d));
    }
    std::sort(out.partitions.begin(), out.partitions.end(), [](auto& a, auto& b){return a.offset!=b.offset?a.offset<b.offset:a.container>b.container;});
    return out;
}
void initializeDisk(DWORD disk, bool gpt){
    {auto cur=readDisk(disk); if(cur.initialized&&(!cur.partitions.empty()||cur.complex))throw Failure{L"The disk is already initialized and holds partitions", ERROR_ALREADY_EXISTS, false};}
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE); CREATE_DISK create{};
    if(gpt){create.PartitionStyle=PARTITION_STYLE_GPT; checked(CoCreateGuid(&create.Gpt.DiskId), L"Disk identifier"); create.Gpt.MaxPartitionCount=128;}
    else{create.PartitionStyle=PARTITION_STYLE_MBR; create.Mbr.Signature=(DWORD(time(nullptr))^(GetTickCount()<<8))|1;}
    wincheck(control(d.h, IOCTL_DISK_CREATE_DISK, &create, sizeof(create), nullptr, 0), gpt?L"Initialize disk (GPT)":L"Initialize disk (MBR)");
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
// ---- Disk Management (Windows 11) ----
namespace orosi {
namespace {
bool same(const GUID& a,const GUID& b){return memcmp(&a,&b,sizeof(GUID))==0;}
ULONGLONG alignUp(ULONGLONG v){return (v+mib-1)/mib*mib;}
void writeGpt(DWORD disk, const DiskLayout& layout, const std::vector<DiskPartition>& parts){
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE);
    std::vector<BYTE> buffer(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+std::max<size_t>(parts.size(),1)*sizeof(PARTITION_INFORMATION_EX)); std::memset(buffer.data(), 0, buffer.size());
    auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data()); info->PartitionStyle=PARTITION_STYLE_GPT; info->PartitionCount=DWORD(parts.size());
    info->Gpt.DiskId=layout.diskId; info->Gpt.StartingUsableOffset.QuadPart=LONGLONG(layout.firstUsable); info->Gpt.UsableLength.QuadPart=LONGLONG(layout.lastUsable-layout.firstUsable); info->Gpt.MaxPartitionCount=128;
    for(size_t i=0;i<parts.size();++i){auto& e=info->PartitionEntry[i]; auto& p=parts[i]; e.PartitionStyle=PARTITION_STYLE_GPT; e.RewritePartition=TRUE;
        e.StartingOffset.QuadPart=LONGLONG(p.offset); e.PartitionLength.QuadPart=LONGLONG(p.length); e.PartitionNumber=DWORD(i+1);
        e.Gpt.PartitionType=p.gptType; e.Gpt.PartitionId=p.gptId; e.Gpt.Attributes=p.attributes; lstrcpynW(e.Gpt.Name, p.name.c_str(), int(sizeof(e.Gpt.Name) / sizeof(e.Gpt.Name[0])));}
    wincheck(control(d.h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, buffer.data(), DWORD(buffer.size()), nullptr, 0), L"Write disk layout (GPT)");
    control(d.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0);}
// MBR with an extended partition: four primary slots, then one group of four per logical drive
// (the logical drive and the link to the next extended boot record), as IOCTL_DISK_SET_DRIVE_LAYOUT_EX takes it.
void writeMbr(DWORD disk, const DiskLayout& layout, std::vector<DiskPartition> primaries, std::vector<DiskPartition> logicals){
    std::sort(primaries.begin(), primaries.end(), [](auto& a, auto& b){return a.offset<b.offset;});
    std::sort(logicals.begin(), logicals.end(), [](auto& a, auto& b){return a.offset<b.offset;});
    if(primaries.size()>4)throw Failure{L"An MBR disk holds at most four primary partitions", ERROR_NOT_SUPPORTED, false};
    // an extended partition left with no logical drives keeps one empty group, so its boot record is
    // rewritten empty; without it the old record stays on disk and the deleted drive reads back
    bool extended=std::any_of(primaries.begin(), primaries.end(), [](auto& p){return p.container;});
    size_t count=4+4*std::max<size_t>(logicals.size(), extended?1:0);
    std::vector<BYTE> buffer(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+(count-1)*sizeof(PARTITION_INFORMATION_EX)); std::memset(buffer.data(), 0, buffer.size());
    auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data()); info->PartitionStyle=PARTITION_STYLE_MBR; info->PartitionCount=DWORD(count); info->Mbr.Signature=layout.signature;
    for(size_t i=0;i<count;++i){info->PartitionEntry[i].PartitionStyle=PARTITION_STYLE_MBR; info->PartitionEntry[i].RewritePartition=TRUE;}
    auto fill=[&](PARTITION_INFORMATION_EX& e, ULONGLONG off, ULONGLONG len, BYTE type, bool boot, ULONGLONG hidden){e.StartingOffset.QuadPart=LONGLONG(off); e.PartitionLength.QuadPart=LONGLONG(len);
        e.Mbr.PartitionType=type; e.Mbr.BootIndicator=boot?TRUE:FALSE; e.Mbr.RecognizedPartition=!IsContainerPartition(type); e.Mbr.HiddenSectors=DWORD(hidden/sector);};
    for(size_t i=0;i<primaries.size();++i){auto& p=primaries[i]; fill(info->PartitionEntry[i], p.offset, p.length, p.type, p.boot, p.offset); info->PartitionEntry[i].PartitionNumber=DWORD(i+1);}
    // Each logical drive keeps the boot record it has (readDisk recorded where); a new one gets its record
    // 1 MiB before it, as this console creates them. The first record is always at the start of the extended
    // partition. A chain whose records would land outside the gap before their drive is not rewritten.
    ULONGLONG extStart=0; for(auto& p:primaries)if(p.container)extStart=p.offset;
    std::vector<ULONGLONG> ebrs(logicals.size());
    for(size_t k=0;k<logicals.size();++k){auto& l=logicals[k];
        ULONGLONG e=k==0?extStart:(l.ebr&&l.ebr!=extStart?l.ebr:l.offset-mib);
        ULONGLONG floor=k==0?extStart:logicals[k-1].offset+logicals[k-1].length;
        if(!extStart||e<floor||e>=l.offset||(e-floor)%sector||(l.offset-e)%sector)
            throw Failure{L"This disk layout cannot be changed here", ERROR_NOT_SUPPORTED, false};
        ebrs[k]=e;}
    for(size_t k=0;k<logicals.size();++k){auto& l=logicals[k]; size_t g=4+4*k;
        fill(info->PartitionEntry[g], l.offset, l.length, l.type, false, l.offset-ebrs[k]);
        if(k+1<logicals.size()){ULONGLONG next=ebrs[k+1]; fill(info->PartitionEntry[g+1], next, logicals[k+1].offset+logicals[k+1].length-next, PARTITION_EXTENDED, false, next);}}
    Handle d=openDisk(disk, GENERIC_READ|GENERIC_WRITE);
    wincheck(control(d.h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, buffer.data(), DWORD(buffer.size()), nullptr, 0), L"Write disk layout (MBR)");
    control(d.h, IOCTL_DISK_UPDATE_PROPERTIES, nullptr, 0, nullptr, 0);}
void split(const DiskLayout& l, std::vector<DiskPartition>& primaries, std::vector<DiskPartition>& logicals){
    for(auto& p:l.partitions)(p.logical?logicals:primaries).push_back(p);}
const DiskPartition* container(const DiskLayout& l){for(auto& p:l.partitions)if(p.container)return &p;return nullptr;}
Text volumeDevice(const Text& volume){Text d=volume; if(!d.empty()&&d.back()==L'\\')d.pop_back(); return d;}
struct Extent{DWORD disk; ULONGLONG offset, length;};
Extent extentOf(const Text& volume){DWORD disk=0; ULONGLONG offset=0; if(!volumeExtent(volume, disk, offset))throw Failure{L"Volume extent", ERROR_NOT_FOUND, false};
    for(auto& p:readDisk(disk).partitions)if(p.offset==offset&&!p.container)return {disk, offset, p.length};
    throw Failure{L"Volume partition not found in the layout", ERROR_NOT_FOUND, false};}
}
std::vector<FreeRegion> freeRegions(const DiskLayout& l){
    std::vector<FreeRegion> out; if(!l.initialized)return out;
    auto gaps=[&](ULONGLONG from, ULONGLONG to, std::vector<const DiskPartition*> inside, bool ext){
        std::sort(inside.begin(), inside.end(), [](auto a, auto b){return a->offset<b->offset;}); ULONGLONG at=from;
        for(auto p:inside){if(p->offset>at&&p->offset-at>=mib)out.push_back({alignUp(at), (p->offset-alignUp(at))/mib*mib, ext}); at=std::max(at, p->offset+p->length);}
        if(to>at&&to-alignUp(at)>=mib)out.push_back({alignUp(at), (to-alignUp(at))/mib*mib, ext});};
    std::vector<const DiskPartition*> top, logical; for(auto& p:l.partitions)(p.logical?logical:top).push_back(&p);
    gaps(l.gpt?l.firstUsable:mib, l.gpt?l.lastUsable:l.size, top, false);
    if(auto c=container(l)){std::vector<const DiskPartition*> spaced; std::vector<DiskPartition> pad; pad.reserve(logical.size());
        for(auto p:logical){pad.push_back(*p); pad.back().offset-=mib; pad.back().length+=mib;} for(auto& p:pad)spaced.push_back(&p);
        gaps(c->offset, c->offset+c->length, spaced, true);}
    out.erase(std::remove_if(out.begin(), out.end(), [](auto& r){return r.length<mib;}), out.end());
    return out;}
DWORD createVolumePartition(DWORD disk, ULONGLONG offset, ULONGLONG length, BYTE mbrType){
    auto l=readDisk(disk); if(!l.initialized)throw Failure{L"Initialize the disk first", ERROR_UNRECOGNIZED_MEDIA, false};
    if(offset%mib||length%sector||!length)throw Failure{L"Partition extent", ERROR_INVALID_PARAMETER, false};
    bool fits=false,inExtended=false;for(auto& r:freeRegions(l))if(offset>=r.offset&&offset+length<=r.offset+r.length){fits=true;inExtended=r.inExtended;}
    if(!fits)throw Failure{L"The size is larger than the unallocated space", ERROR_INVALID_PARAMETER, false};
    if(l.gpt){auto parts=l.partitions;bool reserved=false;for(auto& p:parts)reserved|=same(p.gptType,msReserved);
        // Windows places the 16 MB Microsoft reserved partition first on a disk that has none
        if(!reserved&&offset==alignUp(l.firstUsable)&&length>32*mib){DiskPartition r{0,offset,16*mib,0,false};r.gptType=msReserved;checked(CoCreateGuid(&r.gptId),L"Partition identifier");
            r.name=L"Microsoft reserved partition";parts.push_back(r);offset+=16*mib;length-=16*mib;}
        DiskPartition n{0,offset,length,0,false};n.gptType=basicData;checked(CoCreateGuid(&n.gptId),L"Partition identifier");n.name=L"Basic data partition";parts.push_back(n);
        std::sort(parts.begin(),parts.end(),[](auto& a,auto& b){return a.offset<b.offset;});writeGpt(disk,l,parts);}
    else{std::vector<DiskPartition> primaries,logicals;split(l,primaries,logicals);
        if(inExtended){if(offset<mib)throw Failure{L"Partition extent",ERROR_INVALID_PARAMETER,false};
            DiskPartition n{0,offset+mib,length-mib,mbrType,false};n.logical=true;logicals.push_back(n);offset+=mib;}
        else if(primaries.size()<3||(primaries.size()==3&&container(l))){primaries.push_back({0,offset,length,mbrType,false});}
        else if(primaries.size()==3&&!container(l)){ // the fourth volume: an extended partition over this free space, the volume its first logical drive
            DiskPartition e{0,offset,0,PARTITION_EXTENDED,false};e.container=true;ULONGLONG end=offset+length;for(auto& r:freeRegions(l))if(offset>=r.offset&&offset<r.offset+r.length)end=r.offset+r.length;
            e.length=end-offset;primaries.push_back(e);DiskPartition n{0,offset+mib,length-mib,mbrType,false};n.logical=true;logicals.push_back(n);offset+=mib;}
        else throw Failure{L"The disk already holds four primary partitions",ERROR_NOT_SUPPORTED,false};
        writeMbr(disk,l,primaries,logicals);}
    for(auto& p:readDisk(disk).partitions)if(p.offset==offset&&!p.container)return p.number;
    throw Failure{L"Created partition not found in the layout",ERROR_NOT_FOUND,false};}
void deleteVolumePartition(DWORD disk, ULONGLONG offset){
    auto l=readDisk(disk);const DiskPartition* target=nullptr;for(auto& p:l.partitions)if(p.offset==offset&&!p.container)target=&p;
    if(!target){for(auto& p:l.partitions)if(p.offset==offset&&p.container)target=&p;}
    if(!target)throw Failure{L"No partition starts at that offset",ERROR_NOT_FOUND,false};
    if(target->boot)throw Failure{L"The partition is the active (boot) partition",ERROR_ACCESS_DENIED,false};
    if(l.gpt&&(same(target->gptType,efiSystem)||same(target->gptType,msReserved)||same(target->gptType,msRecovery))) // Windows offers only Help on these
        throw Failure{L"The EFI System, Microsoft Reserved and Recovery partitions cannot be deleted here",ERROR_ACCESS_DENIED,false};
    if(!target->container){try{requireUnprotected(partitionVolume(disk,offset,0));}catch(const Failure& f){if(f.code!=ERROR_NOT_FOUND)throw;}}
    if(l.gpt){std::vector<DiskPartition> parts;for(auto& p:l.partitions)if(p.offset!=offset)parts.push_back(p);writeGpt(disk,l,parts);return;}
    std::vector<DiskPartition> primaries,logicals;split(l,primaries,logicals);
    if(target->container){if(!logicals.empty())throw Failure{L"Delete the logical drives of the extended partition first",ERROR_DIR_NOT_EMPTY,false};}
    auto drop=[&](std::vector<DiskPartition>& v){v.erase(std::remove_if(v.begin(),v.end(),[&](auto& p){return p.offset==offset&&p.container==target->container;}),v.end());};
    drop(primaries);drop(logicals);writeMbr(disk,l,primaries,logicals);}
void markActive(DWORD disk, ULONGLONG offset){
    auto l=readDisk(disk);if(l.gpt)throw Failure{L"Only MBR primary partitions can be marked active",ERROR_NOT_SUPPORTED,false};
    std::vector<DiskPartition> primaries,logicals;split(l,primaries,logicals);bool found=false;
    for(auto& p:primaries){bool me=p.offset==offset&&!p.container;found|=me;p.boot=me;}
    if(!found)throw Failure{L"Only primary partitions can be marked active",ERROR_NOT_SUPPORTED,false};writeMbr(disk,l,primaries,logicals);}
void convertDisk(DWORD disk, bool gpt){
    auto l=readDisk(disk);bool empty=true;for(auto& p:l.partitions)if(!(l.gpt&&same(p.gptType,msReserved)))empty=false; // the reserved partition goes with the conversion
    if(!empty)throw Failure{L"The disk is not empty. Delete its volumes before converting it",ERROR_DIR_NOT_EMPTY,false};
    Handle d=openDisk(disk,GENERIC_READ|GENERIC_WRITE);CREATE_DISK c{};
    if(gpt){c.PartitionStyle=PARTITION_STYLE_GPT;checked(CoCreateGuid(&c.Gpt.DiskId),L"Disk identifier");c.Gpt.MaxPartitionCount=128;}
    else{c.PartitionStyle=PARTITION_STYLE_MBR;c.Mbr.Signature=(DWORD(time(nullptr))^(GetTickCount()<<8))|1;}
    wincheck(control(d.h,IOCTL_DISK_CREATE_DISK,&c,sizeof(c),nullptr,0),gpt?L"Convert to GPT disk":L"Convert to MBR disk");control(d.h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0);}
bool systemDisk(DWORD disk){
    DiskLayout l; try{l=readDisk(disk);}catch(const Failure&){return true;} // unreadable: fail closed
    for(auto& p:l.partitions){if(p.container)continue;if(p.boot||(l.gpt&&same(p.gptType,efiSystem)))return true;
        try{if(protectedVolume(partitionVolume(disk,p.offset,0)))return true;}catch(const Failure&){}}
    return false;}
void setDiskOnline(DWORD disk, bool online){
    if(!online&&systemDisk(disk))throw Failure{L"The disk holds the system, boot or page file volume and cannot be taken offline",ERROR_ACCESS_DENIED,false};
    Handle d=openDisk(disk,GENERIC_READ|GENERIC_WRITE);SET_DISK_ATTRIBUTES a{};a.Version=sizeof(a);a.Persist=TRUE;a.Attributes=online?0:DISK_ATTRIBUTE_OFFLINE;a.AttributesMask=DISK_ATTRIBUTE_OFFLINE;
    wincheck(control(d.h,IOCTL_DISK_SET_DISK_ATTRIBUTES,&a,sizeof(a),nullptr,0),online?L"Bring disk online":L"Take disk offline");}
ULONGLONG maxExtend(DWORD disk, ULONGLONG offset){
    auto l=readDisk(disk);const DiskPartition* p=nullptr;for(auto& x:l.partitions)if(x.offset==offset&&!x.container)p=&x;if(!p)return 0;
    ULONGLONG end=p->offset+p->length;for(auto& r:freeRegions(l))if(r.inExtended==p->logical&&r.offset>=end&&r.offset-end<mib)return r.offset+r.length-end;return 0;}
void extendVolume(const Text& volume, ULONGLONG bytes){
    auto e=extentOf(volume);ULONGLONG room=maxExtend(e.disk,e.offset);if(!bytes||bytes>room)throw Failure{L"There is not enough unallocated space after the volume",ERROR_DISK_FULL,false};
    {Handle d=openDisk(e.disk,GENERIC_READ|GENERIC_WRITE);DWORD number=0;for(auto& p:readDisk(e.disk).partitions)if(p.offset==e.offset)number=p.number;
        DISK_GROW_PARTITION g{number,{}};g.BytesToGrow.QuadPart=LONGLONG(bytes);
        wincheck(control(d.h,IOCTL_DISK_GROW_PARTITION,&g,sizeof(g),nullptr,0),L"Extend the partition");control(d.h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0);}
    Handle v{CreateFileW(volumeDevice(volume).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr)};wincheck(v.h!=INVALID_HANDLE_VALUE,L"Open volume");
    LONGLONG sectors=LONGLONG((e.length+bytes)/sector);
    wincheck(control(v.h,FSCTL_EXTEND_VOLUME,&sectors,sizeof(sectors),nullptr,0),L"Extend the file system");}
ULONGLONG shrinkableBytes(const Text& volume){
    Handle v{CreateFileW(volumeDevice(volume).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr)};wincheck(v.h!=INVALID_HANDLE_VALUE,L"Open volume");
    NTFS_VOLUME_DATA_BUFFER nd{};DWORD n=0;if(!control(v.h,FSCTL_GET_NTFS_VOLUME_DATA,nullptr,0,&nd,sizeof(nd),&n))return 0; // NTFS volumes shrink, as on Windows
    ULONGLONG clusters=ULONGLONG(nd.TotalClusters.QuadPart),last=0;STARTING_LCN_INPUT_BUFFER in{};std::vector<BYTE> buf(1<<16);
    for(LONGLONG start=0;ULONGLONG(start)<clusters;){in.StartingLcn.QuadPart=start;BOOL ok=DeviceIoControl(v.h,FSCTL_GET_VOLUME_BITMAP,&in,sizeof(in),buf.data(),DWORD(buf.size()),&n,nullptr);
        if(!ok&&GetLastError()!=ERROR_MORE_DATA)break;auto bm=reinterpret_cast<VOLUME_BITMAP_BUFFER*>(buf.data());ULONGLONG bits=std::min<ULONGLONG>(ULONGLONG(bm->BitmapSize.QuadPart),(n-sizeof(VOLUME_BITMAP_BUFFER)+1)*8);
        for(ULONGLONG i=0;i<bits;++i)if(bm->Buffer[i/8]&(1<<(i%8)))last=ULONGLONG(bm->StartingLcn.QuadPart)+i;start=bm->StartingLcn.QuadPart+LONGLONG(bits);if(ok)break;}
    ULONGLONG used=(last+1)*nd.BytesPerCluster,total=clusters*nd.BytesPerCluster;return total>used+mib?(total-used)/mib*mib:0;}
void shrinkVolume(const Text& volume, ULONGLONG bytes){
    auto e=extentOf(volume);if(!bytes||bytes>shrinkableBytes(volume))throw Failure{L"The volume cannot be shrunk by that amount",ERROR_INVALID_PARAMETER,false};
    {Handle v{CreateFileW(volumeDevice(volume).c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr)};wincheck(v.h!=INVALID_HANDLE_VALUE,L"Open volume");
        SHRINK_VOLUME_INFORMATION s{};s.ShrinkRequestType=ShrinkPrepare;s.NewNumberOfSectors=LONGLONG((e.length-bytes)/sector);
        wincheck(control(v.h,FSCTL_SHRINK_VOLUME,&s,sizeof(s),nullptr,0),L"Prepare to shrink the file system");s.ShrinkRequestType=ShrinkCommit;
        wincheck(control(v.h,FSCTL_SHRINK_VOLUME,&s,sizeof(s),nullptr,0),L"Shrink the file system");}
    auto l=readDisk(e.disk);
    if(l.gpt){auto parts=l.partitions;for(auto& p:parts)if(p.offset==e.offset)p.length-=bytes;writeGpt(e.disk,l,parts);}
    else{std::vector<DiskPartition> primaries,logicals;split(l,primaries,logicals);for(auto* v:{&primaries,&logicals})for(auto& p:*v)if(p.offset==e.offset&&!p.container)p.length-=bytes;writeMbr(e.disk,l,primaries,logicals);}}
const wchar_t* partitionKind(const DiskLayout& l, const DiskPartition& p){
    if(l.gpt){if(same(p.gptType,efiSystem))return L"EFI System Partition";if(same(p.gptType,msRecovery))return L"Recovery Partition";if(same(p.gptType,msReserved))return L"Microsoft Reserved Partition";return L"Basic Data Partition";}
    if(p.container)return L"Extended Partition";if(p.logical)return L"Logical Drive";if(p.type==0x27)return L"Recovery Partition";return L"Primary Partition";}
}
