// Orosi: Disk Management operations with disk readback on a disposable blank disk (MR-ACCEPTANCE). Language: C++20.
// Usage: mmc_renaissance_disk_tests.exe disposable-disk <disk number> <32 hex token>
// Refuses any disk that already holds a partition or is larger than 4 GiB.
#include "disk_ops.hpp"
#include <iostream>
using namespace orosi;
namespace {
Text readText(const wchar_t* path){HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);if(f==INVALID_HANDLE_VALUE)return {};char b[256]{};DWORD n=0;ReadFile(f,b,sizeof(b)-1,&n,nullptr);CloseHandle(f);return Text(b,b+n);}
bool writeText(const wchar_t* path,const char* data){HANDLE f=CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,0,nullptr);if(f==INVALID_HANDLE_VALUE)return false;DWORD n=0;bool ok=WriteFile(f,data,DWORD(strlen(data)),&n,nullptr)!=FALSE;CloseHandle(f);return ok;}
}
int wmain(int argc,wchar_t** argv){
    try{
        if(argc==4&&Text(argv[1])==L"letter-probe"){
            DWORD disk=_wtoi(argv[2]);auto blank=readDisk(disk);
            if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30))return 42;
            const ULONGLONG mib=1ull<<20;initializeDisk(disk);DWORD part=createPartition(disk,mib,64*mib,7);
            Text volume=partitionVolume(disk,mib,15000);std::wcout<<L"volume "<<volume<<std::endl;
            auto say=[&](const wchar_t* what,bool ok){std::wcout<<what<<L": "<<(ok?L"ok":L"FAIL ")<<(ok?0:GetLastError())<<std::endl;};
            wchar_t mount[]={L'R',L':',L'\\',0};
            say(L"SetVolumeMountPoint raw volume",SetVolumeMountPointW(mount,volume.c_str())!=FALSE);
            wchar_t name[MAX_PATH]{};say(L"GetVolumeNameForVolumeMountPoint(R:)",GetVolumeNameForVolumeMountPointW(mount,name,MAX_PATH)!=FALSE);
            try{formatVolumeRoot(volume,L"NTFS",L"PROBE",true);say(L"FormatEx on volume GUID path",true);}catch(const Failure& f){std::wcout<<L"FormatEx on volume GUID path: "<<describe(f)<<std::endl;}
            say(L"SetVolumeMountPoint formatted volume",SetVolumeMountPointW(mount,volume.c_str())!=FALSE);
            wchar_t noSlash[]={L'R',L':',0};say(L"SetVolumeMountPoint R: (no slash)",SetVolumeMountPointW(noSlash,volume.c_str())!=FALSE);
            try{assignDriveLetter(volume,L'R');std::wcout<<L"assignDriveLetter ok"<<std::endl;}catch(const Failure& f){std::wcout<<L"assignDriveLetter: "<<describe(f)<<std::endl;}
            wchar_t dev[512]{};Text vn=volume.substr(4,volume.size()-5);QueryDosDeviceW(vn.c_str(),dev,512);std::wcout<<L"QueryDosDevice "<<vn<<L" = "<<dev<<std::endl;
            DWORD got=GetLogicalDrives();std::wcout<<L"GetLogicalDrives "<<std::hex<<got<<std::dec<<std::endl;
            try{removeDriveLetter(L'R');}catch(const Failure&){}
            deletePartition(disk,part);std::wcout<<L"probe done"<<std::endl;return 0;
        }
        if(argc!=4||Text(argv[1])!=L"disposable-disk")return 40;
        DWORD disk=_wtoi(argv[2]);Text token=argv[3];
        if(token.size()!=32||token.find_first_not_of(L"0123456789abcdef")!=Text::npos)return 41;
        auto blank=readDisk(disk);
        if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30)){std::wcerr<<L"disk "<<disk<<L" refused: initialized="<<blank.initialized<<L" partitions="<<blank.partitions.size()<<L" size="<<blank.size<<std::endl;return 42;}
        const ULONGLONG mib=1ull<<20;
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
        removeDriveLetter(letter);
        { wchar_t probe[4]={letter,L':',L'\\',0}; if(GetDriveTypeW(probe)!=DRIVE_NO_ROOT_DIR)return 49; }
        deletePartition(disk,second);
        layout=readDisk(disk);
        if(layout.partitions.size()!=1||layout.partitions[0].offset!=mib)return 50;
        deletePartition(disk,first);
        if(!readDisk(disk).partitions.empty())return 51;
        std::wcout<<L"Disk initialize, partition create/delete, drive letter and NTFS format read back.\n";return 0;
    }catch(const Failure& f){std::wcerr<<describe(f)<<L"\n";return 1;}
}
