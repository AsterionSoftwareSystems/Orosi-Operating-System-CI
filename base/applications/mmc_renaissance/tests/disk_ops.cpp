// Orosi: Disk Management operations with disk readback on a disposable blank disk (MR-ACCEPTANCE). Language: C++20.
// Usage: mmc_renaissance_disk_tests.exe disposable-disk <disk number> <32 hex token> | diskmgmt <disk number>
// Refuses any disk that already holds a partition or is larger than 4 GiB.
#include "disk_ops.hpp"
#include <iostream>
#include <vector>
#include <cstring>
#include <winioctl.h>
using namespace orosi;
namespace {
struct Handle2{HANDLE h;~Handle2(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}};
HANDLE openRaw(DWORD disk){wchar_t path[64];wsprintfW(path,L"\\\\.\\PhysicalDrive%lu",disk);return CreateFileW(path,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);}
Text readText(const wchar_t* path){HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);if(f==INVALID_HANDLE_VALUE)return {};char b[256]{};DWORD n=0;ReadFile(f,b,sizeof(b)-1,&n,nullptr);CloseHandle(f);return Text(b,b+n);}
bool wipeLayout(DWORD disk){HANDLE h=openRaw(disk);if(h==INVALID_HANDLE_VALUE)return false;DWORD n=0;bool ok=DeviceIoControl(h,IOCTL_DISK_DELETE_DRIVE_LAYOUT,nullptr,0,nullptr,0,&n,nullptr)!=FALSE;DeviceIoControl(h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0,&n,nullptr);CloseHandle(h);return ok&&!readDisk(disk).initialized;}
// An MBR layout as XP/2003 setup or fdisk leave it: a primary, then an extended partition whose logical
// drives each start 63 sectors after their extended boot record (not 1 MiB as this console makes them).
bool layout63(DWORD disk,ULONGLONG& l1,ULONGLONG& l2,ULONGLONG& ebr2){
    const ULONGLONG s=512,mib=1ull<<20,ext=65*mib,len=80*mib-63*s;l1=ext+63*s;ebr2=l1+len;l2=ebr2+63*s;
    const DWORD count=12;std::vector<BYTE> b(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+(count-1)*sizeof(PARTITION_INFORMATION_EX));
    auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(b.data());info->PartitionStyle=PARTITION_STYLE_MBR;info->PartitionCount=count;info->Mbr.Signature=0x63636363;
    for(DWORD i=0;i<count;++i){info->PartitionEntry[i].PartitionStyle=PARTITION_STYLE_MBR;info->PartitionEntry[i].RewritePartition=TRUE;}
    auto set=[&](DWORD i,ULONGLONG off,ULONGLONG n,BYTE type,ULONGLONG hidden){auto& e=info->PartitionEntry[i];e.StartingOffset.QuadPart=LONGLONG(off);e.PartitionLength.QuadPart=LONGLONG(n);
        e.Mbr.PartitionType=type;e.Mbr.RecognizedPartition=!IsContainerPartition(type);e.Mbr.HiddenSectors=DWORD(hidden/s);};
    set(0,mib,64*mib,0x07,mib);set(1,ext,200*mib,PARTITION_EXTENDED,ext);
    set(4,l1,len,0x07,63*s);set(5,ebr2,l2+len-ebr2,PARTITION_EXTENDED,ebr2);set(8,l2,len,0x07,63*s);
    HANDLE h=openRaw(disk);if(h==INVALID_HANDLE_VALUE)return false;DWORD n=0;
    bool ok=DeviceIoControl(h,IOCTL_DISK_SET_DRIVE_LAYOUT_EX,b.data(),DWORD(b.size()),nullptr,0,&n,nullptr)!=FALSE;DeviceIoControl(h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0,&n,nullptr);CloseHandle(h);return ok;}
// The first entry of the extended boot record at that offset: its start in sectors relative to the record (0 if no record).
DWORD ebrStart(DWORD disk,ULONGLONG at){HANDLE h=openRaw(disk);if(h==INVALID_HANDLE_VALUE)return 0;BYTE sec[512]{};DWORD n=0;LARGE_INTEGER pos;pos.QuadPart=LONGLONG(at);
    bool ok=SetFilePointerEx(h,pos,nullptr,FILE_BEGIN)&&ReadFile(h,sec,512,&n,nullptr)&&n==512;CloseHandle(h);
    if(!ok||sec[510]!=0x55||sec[511]!=0xAA)return 0;DWORD v=0;memcpy(&v,sec+0x1BE+8,4);return v;}
bool writeText(const wchar_t* path,const char* data){HANDLE f=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,0,nullptr);if(f==INVALID_HANDLE_VALUE)return false;DWORD n=0;bool ok=WriteFile(f,data,DWORD(strlen(data)),&n,nullptr)!=FALSE;CloseHandle(f);return ok;}
}
int wmain(int argc,wchar_t** argv){
    try{
        // diskmgmt: the Disk Management operations of the Windows 11 window, read back on a disposable blank disk (<= 4 GiB)
        if(argc==3&&Text(argv[1])==L"diskmgmt"){
            DWORD disk=_wtoi(argv[2]);const ULONGLONG mib=1ull<<20;int step=200;
            auto blank=readDisk(disk);if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30))return 42;
            auto ok=[&](bool c,const wchar_t* what){++step;std::wcout<<(c?L"ok ":L"FAIL ")<<step<<L" "<<what<<L"\n";if(!c)throw Failure{what,ERROR_GEN_FAILURE,false};};
            // GPT: initialize, the first volume brings the 16 MB reserved partition, format, extend, shrink, delete
            (void)wipeLayout(disk);initializeDisk(disk,true);auto g=readDisk(disk);ok(g.initialized&&g.gpt&&g.partitions.empty(),L"Initialize Disk (GPT)");
            auto free0=freeRegions(g);ok(free0.size()==1&&free0[0].length>=g.size-4*mib,L"GPT disk: one unallocated region");
            createVolumePartition(disk,free0[0].offset,96*mib,7);g=readDisk(disk);
            ok(g.partitions.size()==2&&g.partitions[0].length==16*mib&&Text(partitionKind(g,g.partitions[0]))==L"Microsoft Reserved Partition"&&Text(partitionKind(g,g.partitions[1]))==L"Basic Data Partition"&&g.partitions[1].length==80*mib,
                L"New Simple Volume on GPT: reserved 16 MB + 80 MB basic data");
            Text vol=partitionVolume(disk,g.partitions[1].offset,15000);formatVolumeRoot(vol,L"NTFS",L"DMGPT",true);
            wchar_t label[64]{},fs[16]{};ok(GetVolumeInformationW(vol.c_str(),label,64,nullptr,nullptr,nullptr,fs,16)&&Text(label)==L"DMGPT"&&Text(fs)==L"NTFS",L"Format NTFS label DMGPT");
            ok(maxExtend(disk,g.partitions[1].offset)>=64*mib,L"Extend: unallocated space follows the volume");
            extendVolume(vol,32*mib);g=readDisk(disk);ULARGE_INTEGER total{};GetDiskFreeSpaceExW(vol.c_str(),nullptr,&total,nullptr);
            ok(g.partitions[1].length==112*mib&&total.QuadPart>96*mib,L"Extend Volume by 32 MB: partition 112 MB, file system grown");
            ULONGLONG room=shrinkableBytes(vol);ok(room>=16*mib,L"Shrink: available shrink space reported");
            shrinkVolume(vol,16*mib);g=readDisk(disk);GetDiskFreeSpaceExW(vol.c_str(),nullptr,&total,nullptr);
            ok(g.partitions[1].length==96*mib&&total.QuadPart<=96*mib,L"Shrink Volume by 16 MB: partition 96 MB, file system shrunk");
            deleteVolumePartition(disk,g.partitions[1].offset);g=readDisk(disk);ok(g.partitions.size()==1,L"Delete Volume (GPT)");
            {bool refused=false;try{deleteVolumePartition(disk,g.partitions[0].offset);}catch(const Failure& f){refused=f.code==ERROR_ACCESS_DENIED;}
                ok(refused&&readDisk(disk).partitions.size()==1,L"Delete refused on the Microsoft Reserved Partition");}
            convertDisk(disk,false);g=readDisk(disk);ok(g.initialized&&!g.gpt,L"Convert to MBR Disk (empty disk)");
            // MBR: three primaries, the fourth volume becomes a logical drive in an extended partition; active; delete back
            ULONGLONG at=mib;for(int i=0;i<3;++i){createVolumePartition(disk,at,32*mib,7);at+=32*mib;}
            auto m=readDisk(disk);ok(m.partitions.size()==3&&!m.complex,L"Three primary partitions");
            createVolumePartition(disk,at,32*mib,7);m=readDisk(disk);size_t logical=0,containers=0;for(auto& p:m.partitions){logical+=p.logical;containers+=p.container;}
            ok(containers==1&&logical==1,L"Fourth volume: extended partition with one logical drive");
            auto fr=freeRegions(m);bool inside=false;for(auto& r:fr)inside|=r.inExtended;ok(inside,L"Free space inside the extended partition");
            for(auto& r:fr)if(r.inExtended){createVolumePartition(disk,r.offset,32*mib,7);break;}
            m=readDisk(disk);logical=0;for(auto& p:m.partitions)logical+=p.logical;ok(logical==2,L"Second logical drive");
            markActive(disk,mib);m=readDisk(disk);ok(m.partitions[0].boot,L"Mark Partition as Active");
            for(int pass=0;pass<2;++pass)for(auto& p:readDisk(disk).partitions)if(p.logical){deleteVolumePartition(disk,p.offset);break;}
            for(auto& p:readDisk(disk).partitions)if(p.container)deleteVolumePartition(disk,p.offset);
            m=readDisk(disk);ok(m.partitions.size()==3&&!m.complex,L"Logical drives and the extended partition deleted");
            (void)wipeLayout(disk);ok(!readDisk(disk).initialized,L"Disk wiped back to blank");
            // a layout from XP/2003 setup or fdisk: each logical drive 63 sectors after its boot record
            ULONGLONG l1=0,l2=0,ebr2=0;const ULONGLONG ext=65*mib;initializeDisk(disk,false);ok(layout63(disk,l1,l2,ebr2),L"63-sector logical drive layout written");
            auto same63=[&](size_t want){auto x=readDisk(disk);std::vector<DiskPartition> lg;for(auto& p:x.partitions)if(p.logical)lg.push_back(p);
                return lg.size()==want&&lg[0].offset==l1&&lg[0].ebr==ext&&lg[1].offset==l2&&lg[1].ebr==ebr2&&ebrStart(disk,ebr2)==63;};
            ok(same63(2),L"63-sector layout read back with its boot record positions");
            markActive(disk,mib);ok(readDisk(disk).partitions[0].boot&&same63(2),L"Mark Active keeps every boot record where it was");
            for(auto& r:freeRegions(readDisk(disk)))if(r.inExtended){createVolumePartition(disk,r.offset,16*mib,7);break;}
            ok(same63(3),L"New logical drive after them: the existing chain is untouched");
            (void)wipeLayout(disk);ok(!readDisk(disk).initialized,L"Disk wiped back to blank");
            // the disk holding Windows cannot be taken offline; the disposable disk is not such a disk
            {bool refused=false,found=false;for(DWORD n=0;n<16&&!found;++n)if(n!=disk&&systemDisk(n)){found=true;try{setDiskOnline(n,false);}catch(const Failure& f){refused=f.code==ERROR_ACCESS_DENIED;}}
                ok(found&&refused&&!systemDisk(disk),L"Offline refused on the system disk");}
            std::wcout<<L"DISKMGMT PASS\n";return 0;
        }
        if(argc==4&&(Text(argv[1])==L"persist-1"||Text(argv[1])==L"persist-2")){
            DWORD disk=_wtoi(argv[2]);Text token=argv[3];const ULONGLONG mib=1ull<<20;
            wchar_t file[]={L'R',L':',L'\\',L'p',L'.',L't',L'x',L't',0};
            if(Text(argv[1])==L"persist-1"){
                auto blank=readDisk(disk);if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30))return 42;
                (void)wipeLayout(disk);
                initializeDisk(disk);createPartition(disk,mib,64*mib,7);Text volume=partitionVolume(disk,mib,15000);
                assignDriveLetter(volume,L'R');formatVolume(L'R',L"NTFS",L"PERSIST",true);
                if(driveLetters(volume)!=std::vector<wchar_t>{L'R'})return 52;
                std::string data(token.begin(),token.end());if(!writeText(file,data.c_str()))return 53;
                std::wcout<<L"persist-1 set drive letter R: on the new volume and wrote its proof file."<<std::endl;return 0;
            }
            auto layout=readDisk(disk);if(layout.partitions.size()!=1||layout.partitions[0].offset!=mib)return 54;
            Text volume=partitionVolume(disk,mib,15000);
            if(driveLetters(volume)!=std::vector<wchar_t>{L'R'})return 55;
            if(readText(file)!=token)return 56;
            wchar_t labelBuf[64]{};wchar_t root[]={L'R',L':',L'\\',0};
            if(!GetVolumeInformationW(root,labelBuf,64,nullptr,nullptr,nullptr,nullptr,0)||Text(labelBuf)!=L"PERSIST")return 57;
            removeDriveLetter(L'R');deletePartition(disk,layout.partitions[0].offset);
            if(!readDisk(disk).partitions.empty())return 58;
            std::wcout<<L"persist-2 found drive letter R:, label and file after reboot, then removed them."<<std::endl;return 0;
        }
        if(argc!=4||Text(argv[1])!=L"disposable-disk")return 40;
        DWORD disk=_wtoi(argv[2]);Text token=argv[3];
        if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=Text::npos)return 41;
        auto blank=readDisk(disk);
        if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30)){std::wcerr<<L"disk "<<disk<<L" refused: initialized="<<blank.initialized<<L" partitions="<<blank.partitions.size()<<L" size="<<blank.size<<std::endl;return 42;}
        const ULONGLONG mib=1ull<<20;
        (void)wipeLayout(disk);
        initializeDisk(disk);
        if(!readDisk(disk).initialized)return 43;
        DWORD first=createPartition(disk,mib,64*mib,7),second=createPartition(disk,70*mib,32*mib,7);
        auto layout=readDisk(disk);
        if(layout.partitions.size()!=2||layout.partitions[0].offset!=mib||layout.partitions[0].length!=64*mib||layout.partitions[1].offset!=70*mib||layout.partitions[1].length!=32*mib||first==second)return 44;
        try{createPartition(disk,mib,16*mib,7);return 45;}catch(const Failure&){}
        Text volume=partitionVolume(disk,mib,15000);
        wchar_t letter=0;for(wchar_t c=L'R';c<=L'Z'&&!letter;++c){wchar_t root[4]={c,L':',L'\\',0};if(GetDriveTypeW(root)==DRIVE_NO_ROOT_DIR)letter=c;}
        if(!letter)return 46;
        assignDriveLetter(volume,letter);
        formatVolume(letter,L"NTFS",L"OT"+token.substr(0,8),true);
        wchar_t root[4]={letter,L':',L'\\',0},labelBuf[64]{},fsBuf[32]{};
        if(!GetVolumeInformationW(root,labelBuf,64,nullptr,nullptr,nullptr,fsBuf,32)||Text(fsBuf)!=L"NTFS"||Text(labelBuf)!=L"OT"+token.substr(0,8))return 47;
        wchar_t file[]={letter,L':',L'\\',L'p',L'r',L'o',L'o',L'f',L'.',L't',L'x',L't',0};
        if(!writeText(file,"readback")||readText(file)!=L"readback")return 48;
        // properties read back against the raw contracts: capacity, geometry, volume label/file system/letter/space
        {auto dp=diskProperties(disk);
         if(dp.layout.size!=blank.size||dp.bytesPerSector==0||dp.sectors*dp.bytesPerSector!=blank.size)return 106;
         if(dp.volumes.size()!=2||dp.volumes[0].offset!=mib||dp.volumes[0].length!=64*mib||dp.volumes[1].offset!=70*mib)return 107;
         auto& v=dp.volumes[0];if(v.letters!=std::vector<wchar_t>{letter}||v.label!=L"OT"+token.substr(0,8)||v.fileSystem!=L"NTFS"||!v.hasFileSystem)return 108;
         ULARGE_INTEGER freeBytes{},total{};wchar_t rt[4]={letter,L':',L'\\',0};if(!GetDiskFreeSpaceExW(rt,&freeBytes,&total,nullptr))return 109;
         if(v.total!=total.QuadPart||v.free!=freeBytes.QuadPart||v.total==0||v.total>64*mib||v.free>v.total)return 110;
         bool sawCapacity=false,sawVolume=false;for(auto& r:diskPropertyRows(dp))if(r.first==L"Capacity"&&r.second.find(std::to_wstring(blank.size))!=Text::npos)sawCapacity=true;
         for(auto& r:diskVolumeRows(dp))if(r.first==L"Partition 1"&&r.second.find(L"NTFS")!=Text::npos&&r.second.find(Text(1,letter)+L":")!=Text::npos)sawVolume=true;
         if(!sawCapacity||!sawVolume)return 111;}
        removeDriveLetter(letter);
        { wchar_t probe[4]={letter,L':',L'\\',0}; if(GetDriveTypeW(probe)!=DRIVE_NO_ROOT_DIR)return 49; }
        // delete the FIRST partition by its offset: the second must remain, so the offset (not a row index) picks the partition
        deletePartition(disk,mib);
        layout=readDisk(disk);
        if(layout.partitions.size()!=1||layout.partitions[0].offset!=70*mib)return 50;
        try{deletePartition(disk,mib);return 59;}catch(const Failure&){}
        deletePartition(disk,70*mib);
        if(!readDisk(disk).partitions.empty())return 51;
        (void)first;(void)second;
        // an extended layout (written with the raw contract, as another tool would) must be refused, not rewritten
        {
            Handle2 d{openRaw(disk)};if(d.h==INVALID_HANDLE_VALUE)return 66;
            std::vector<BYTE> buffer(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+3*sizeof(PARTITION_INFORMATION_EX),0);auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
            info->PartitionStyle=PARTITION_STYLE_MBR;info->PartitionCount=4;info->Mbr.Signature=readDisk(disk).signature|1;
            for(DWORD i=0;i<4;++i){auto& e=info->PartitionEntry[i];e.PartitionStyle=PARTITION_STYLE_MBR;e.RewritePartition=TRUE;}
            auto& a=info->PartitionEntry[0];a.StartingOffset.QuadPart=LONGLONG(mib);a.PartitionLength.QuadPart=LONGLONG(16*mib);a.PartitionNumber=1;a.Mbr.PartitionType=7;a.Mbr.RecognizedPartition=TRUE;a.Mbr.HiddenSectors=2048;
            auto& x=info->PartitionEntry[1];x.StartingOffset.QuadPart=LONGLONG(20*mib);x.PartitionLength.QuadPart=LONGLONG(20*mib);x.PartitionNumber=2;x.Mbr.PartitionType=5;x.Mbr.RecognizedPartition=TRUE;x.Mbr.HiddenSectors=DWORD(20*mib/512);
            DWORD n=0;if(!DeviceIoControl(d.h,IOCTL_DISK_SET_DRIVE_LAYOUT_EX,buffer.data(),DWORD(buffer.size()),nullptr,0,&n,nullptr))return 67;
            DeviceIoControl(d.h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0,&n,nullptr);
        }
        {auto ext=readDisk(disk);if(!ext.complex||ext.partitions.size()!=2)return 68;
         try{createPartition(disk,50*mib,8*mib,7);return 69;}catch(const Failure& f){if(f.code!=ERROR_NOT_SUPPORTED)return 70;}
         try{deletePartition(disk,mib);return 71;}catch(const Failure& f){if(f.code!=ERROR_NOT_SUPPORTED)return 72;}
         auto after=readDisk(disk);if(after.partitions.size()!=2||after.partitions[0].offset!=mib||after.partitions[1].type!=5)return 73;}
        {Handle2 d{openRaw(disk)};if(d.h==INVALID_HANDLE_VALUE)return 74;CREATE_DISK c{};c.PartitionStyle=PARTITION_STYLE_MBR;c.Mbr.Signature=(readDisk(disk).signature^0x5a5a5a5au)|1;DWORD n=0;
         if(!DeviceIoControl(d.h,IOCTL_DISK_CREATE_DISK,&c,sizeof(c),nullptr,0,&n,nullptr))return 74;DeviceIoControl(d.h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0,&n,nullptr);}
        if(!readDisk(disk).partitions.empty())return 74;
        // initializeDisk refuses an initialized disk and leaves its signature alone
        {createPartition(disk,mib,16*mib,7);auto sig=readDisk(disk).signature;try{initializeDisk(disk);return 87;}catch(const Failure& f){if(f.code!=ERROR_ALREADY_EXISTS)return 88;}if(readDisk(disk).signature!=sig||readDisk(disk).partitions.size()!=1)return 89;deletePartition(disk,mib);if(!readDisk(disk).partitions.empty())return 105;}
        // an active (boot-flag) partition is protected: format, letter assign and letter remove are refused
        {
            auto writeOne=[&](bool boot){Handle2 d{openRaw(disk)};if(d.h==INVALID_HANDLE_VALUE)return false;
                std::vector<BYTE> buffer(sizeof(DRIVE_LAYOUT_INFORMATION_EX)+3*sizeof(PARTITION_INFORMATION_EX),0);auto info=reinterpret_cast<DRIVE_LAYOUT_INFORMATION_EX*>(buffer.data());
                info->PartitionStyle=PARTITION_STYLE_MBR;info->PartitionCount=4;info->Mbr.Signature=readDisk(disk).signature;
                for(DWORD i=0;i<4;++i){auto& e=info->PartitionEntry[i];e.PartitionStyle=PARTITION_STYLE_MBR;e.RewritePartition=TRUE;}
                auto& a=info->PartitionEntry[0];a.StartingOffset.QuadPart=LONGLONG(mib);a.PartitionLength.QuadPart=LONGLONG(16*mib);a.PartitionNumber=1;a.Mbr.PartitionType=7;a.Mbr.BootIndicator=boot?TRUE:FALSE;a.Mbr.RecognizedPartition=TRUE;a.Mbr.HiddenSectors=2048;
                DWORD n=0;bool ok=DeviceIoControl(d.h,IOCTL_DISK_SET_DRIVE_LAYOUT_EX,buffer.data(),DWORD(buffer.size()),nullptr,0,&n,nullptr)!=FALSE;DeviceIoControl(d.h,IOCTL_DISK_UPDATE_PROPERTIES,nullptr,0,nullptr,0,&n,nullptr);return ok;};
            if(!writeOne(true))return 90;
            auto active=readDisk(disk);if(active.partitions.size()!=1||!active.partitions[0].boot)return 91;
            Text bootVolume=partitionVolume(disk,mib,15000);if(!protectedVolume(bootVolume))return 92;
            wchar_t bl=0;for(wchar_t c=L'R';c<=L'Z'&&!bl;++c){wchar_t r[4]={c,L':',L'\\',0};if(GetDriveTypeW(r)==DRIVE_NO_ROOT_DIR)bl=c;}
            if(!bl)return 93;
            wchar_t mp[4]={bl,L':',L'\\',0};if(!SetVolumeMountPointW(mp,bootVolume.c_str()))return 94;
            try{formatVolumeRoot(mp,L"NTFS",L"X",true);return 95;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 96;}
            try{assignDriveLetter(bootVolume,L'Q');return 97;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 98;}
            try{removeDriveLetter(bl);return 99;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 100;}
            if(driveLetters(bootVolume)!=std::vector<wchar_t>{bl})return 101;
            DeleteVolumeMountPointW(mp);
            if(!writeOne(false))return 102;
            deletePartition(disk,mib);if(!readDisk(disk).partitions.empty())return 103;
        }
        // the system volume is protected: delete partition, format and letter change are refused and nothing changes
        {
            wchar_t windows[MAX_PATH]{};GetWindowsDirectoryW(windows,MAX_PATH);wchar_t root[4]={windows[0],L':',L'\\',0},volume[MAX_PATH]{};
            if(!GetVolumeNameForVolumeMountPointW(root,volume,MAX_PATH))return 75;
            DWORD sd=0;ULONGLONG so=0;if(!volumeExtent(volume,sd,so))return 76;
            auto before=readDisk(sd);
            try{deletePartition(sd,so);return 77;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 78;}
            try{formatVolumeRoot(root,L"NTFS",L"X",true);return 79;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 80;}
            try{assignDriveLetter(volume,L'Q');return 81;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 82;}
            try{removeDriveLetter(windows[0]);return 83;}catch(const Failure& f){if(f.code!=ERROR_ACCESS_DENIED)return 84;}
            auto after=readDisk(sd);if(after.partitions.size()!=before.partitions.size()||after.signature!=before.signature)return 85;
            if(!protectedVolume(volume))return 86;
        }
        std::wcout<<L"Disk initialize, partition create/delete, drive letter and NTFS format read back.\n";return 0;
    }catch(const Failure& f){std::wcerr<<describe(f)<<L"\n";return 1;}
}
