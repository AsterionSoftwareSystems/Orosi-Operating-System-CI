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
        if(argc==4&&(Text(argv[1])==L"persist-1"||Text(argv[1])==L"persist-2")){
            DWORD disk=_wtoi(argv[2]);Text token=argv[3];const ULONGLONG mib=1ull<<20;
            wchar_t file[]={L'R',L':',L'\\',L'p',L'.',L't',L'x',L't',0};
            if(Text(argv[1])==L"persist-1"){
                auto blank=readDisk(disk);if(!blank.partitions.empty()||blank.size==0||blank.size>(4ull<<30))return 42;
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
            removeDriveLetter(L'R');deletePartition(disk,layout.partitions[0].number);
            if(!readDisk(disk).partitions.empty())return 58;
            std::wcout<<L"persist-2 found drive letter R:, label and file after reboot, then removed them."<<std::endl;return 0;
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
