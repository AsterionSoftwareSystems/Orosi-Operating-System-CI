#include "console.hpp"
#include <lm.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <commctrl.h>
#include "disk_ops.hpp"
#include <cstring>
#include <commdlg.h>
namespace orosi {
namespace {
struct Fields{Text title,firstLabel,secondLabel,first,second;};
INT_PTR CALLBACK fieldsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){auto p=reinterpret_cast<Fields*>(l);SetWindowLongPtrW(h,DWLP_USER,l);SetWindowTextW(h,p->title.c_str());
        SetDlgItemTextW(h,90,p->firstLabel.c_str());SetDlgItemTextW(h,92,p->secondLabel.c_str());SetDlgItemTextW(h,91,p->first.c_str());
        SendDlgItemMessageW(h,91,EM_SETLIMITTEXT,256,0);SendDlgItemMessageW(h,93,EM_SETLIMITTEXT,1024,0);
        if(p->secondLabel.empty()){ShowWindow(GetDlgItem(h,92),SW_HIDE);ShowWindow(GetDlgItem(h,93),SW_HIDE);}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){auto p=reinterpret_cast<Fields*>(GetWindowLongPtrW(h,DWLP_USER));wchar_t a[257]{},b[1025]{};
        GetDlgItemTextW(h,91,a,257);GetDlgItemTextW(h,93,b,1025);if(!*a)return TRUE;p->first=a;p->second=b;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
void checkNet(DWORD status,const wchar_t* action){if(status!=NERR_Success)throw Failure{action,status,false};}
bool confirm(HWND h,const Target& t,const Text& action){Text msg=action+L"\r\nComputer: "+(t.machine.empty()?L"local computer":t.machine);
    return MessageBoxW(h,msg.c_str(),L"Confirm administrative change",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES;}
}
Text folderMountPath(const Text& input){
    if(input.size()<4||input.size()>=MAX_PATH-1||!iswalpha(input[0])||input[1]!=L':'||input[2]!=L'\\'||input.find_first_of(L"/*?\"<>|")!=Text::npos||input.find(L':',2)!=Text::npos)
        throw Failure{L"Expected a local directory, not a drive root",ERROR_INVALID_NAME,false};
    Text path=input;if(path.back()!=L'\\')path+=L'\\';
    for(size_t begin=3;begin<path.size();){auto end=path.find(L'\\',begin);auto part=path.substr(begin,end-begin);
        if(part.empty()||part.back()==L'.'||part.back()==L' ')throw Failure{L"Ambiguous mount path",ERROR_INVALID_NAME,false};begin=end+1;}
    return path;
}
void manageObject(HWND h,int id,const Target& target,const Row* chosen){
    Text machine=L"\\\\"+target.machine;auto server=target.machine.empty()?nullptr:machine.data();
    if(id==CreateGroup||id==CreateShare){
        bool group=id==CreateGroup;Fields fields{group?L"Create local group":L"Create share",group?L"Group name":L"Share name",group?L"Comment":L"Existing absolute folder path on the selected computer",{},{}};
        if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
        DWORD parameter=0;
        if(group){if(!confirm(h,target,L"Create group "+fields.first+L"?"))return;LOCALGROUP_INFO_1 info{fields.first.data(),fields.second.data()};checkNet(NetLocalGroupAdd(server,1,reinterpret_cast<BYTE*>(&info),&parameter),L"Create group");}
        else{if(fields.second.empty())throw Failure{L"Folder path required",ERROR_INVALID_NAME,false};
            if(!confirm(h,target,L"Share "+fields.second+L" as "+fields.first+L" using default share permissions?"))return;
            SHARE_INFO_2 info{};info.shi2_netname=fields.first.data();info.shi2_type=STYPE_DISKTREE;info.shi2_path=fields.second.data();info.shi2_max_uses=DWORD(-1);
            checkNet(NetShareAdd(server,2,reinterpret_cast<BYTE*>(&info),&parameter),L"Create share");}return;
    }
    if(id==NewTask||id==NewTaskFolder){
        if(id==NewTaskFolder){Fields fields{L"Create task folder",L"Folder path (for example \\Orosi\\Maintenance)",{},L"\\",{}};
            if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
            if(fields.first.size()<2||fields.first[0]!=L'\\')throw Failure{L"Folder path must start with a backslash",ERROR_INVALID_NAME,false};
            if(confirm(h,target,L"Create task folder "+fields.first+L"?"))createTaskFolder(target,fields.first);return;}
        wchar_t file[MAX_PATH]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=h;of.lpstrFilter=L"Task definitions (*.xml)\0*.xml\0All files\0*.*\0";of.lpstrFile=file;of.nMaxFile=MAX_PATH;of.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
        if(!GetOpenFileNameW(&of))return;
        HANDLE hf=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(hf!=INVALID_HANDLE_VALUE,L"Open task definition file");
        std::vector<BYTE> bytes(1<<20);DWORD got=0;BOOL read=ReadFile(hf,bytes.data(),DWORD(bytes.size()),&got,nullptr);CloseHandle(hf);wincheck(read!=FALSE&&got>0,L"Read task definition file");
        Text xml;if(got>=2&&bytes[0]==0xFF&&bytes[1]==0xFE)xml.assign(reinterpret_cast<wchar_t*>(bytes.data()+2),(got-2)/2);
        else{size_t skip=got>=3&&bytes[0]==0xEF&&bytes[1]==0xBB&&bytes[2]==0xBF?3:0;int n=MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<char*>(bytes.data())+skip,int(got-skip),nullptr,0);
            wincheck(n>0,L"Decode task definition file");xml.resize(size_t(n));MultiByteToWideChar(CP_UTF8,0,reinterpret_cast<char*>(bytes.data())+skip,int(got-skip),xml.data(),n);}
        Text stem=file;stem=stem.substr(stem.rfind(L'\\')+1);if(auto dot=stem.rfind(L'.');dot!=Text::npos)stem.resize(dot);
        Fields fields{L"Create task",L"Task path in the scheduler library",L"Replace an existing task with the same path (type YES to allow)",L"\\"+stem,{}};
        if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
        if(fields.first.size()<2||fields.first[0]!=L'\\')throw Failure{L"Task path must start with a backslash",ERROR_INVALID_NAME,false};
        if(confirm(h,target,L"Create scheduled task "+fields.first+L"?"))registerTask(target,fields.first,xml,_wcsicmp(fields.second.c_str(),L"YES")==0);return;
    }
    if(!chosen)throw Failure{L"Select an object",ERROR_INVALID_PARAMETER,false};Row row=*chosen;
    if(id>=DiskInitialize&&id<=DiskLetter){
        if(!target.machine.empty())throw Failure{L"Disk operations run on the local computer",ERROR_NOT_SUPPORTED,false};
        const Text prefix=L"\\\\.\\PHYSICALDRIVE";auto diskNumber=[&](const Text& name)->DWORD{if(_wcsnicmp(name.c_str(),prefix.c_str(),prefix.size())!=0)throw Failure{L"Select a disk",ERROR_INVALID_PARAMETER,false};return DWORD(_wtoi(name.c_str()+prefix.size()));};
        const ULONGLONG mib=1ull<<20;
        if(id==DiskInitialize||id==DiskCreatePartition){
            DWORD disk=diskNumber(row.name);auto layout=readDisk(disk);
            if(id==DiskInitialize){if(layout.initialized&&(!layout.partitions.empty()||layout.complex))throw Failure{L"The disk is already initialized",ERROR_ALREADY_EXISTS,false};
                if(confirm(h,target,L"Initialize disk "+std::to_wstring(disk)+L" with an MBR partition table?\r\nExisting data on an unrecognized disk is lost."))initializeDisk(disk);return;}
            Fields fields{L"Create partition",L"Start offset in MiB",L"Size in MiB",L"1",{}};
            if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
            ULONGLONG start=_wtoi64(fields.first.c_str()),size=_wtoi64(fields.second.c_str());
            if(!start||!size)throw Failure{L"Start offset and size must be positive MiB values",ERROR_INVALID_PARAMETER,false};
            if(confirm(h,target,L"Create a "+std::to_wstring(size)+L" MiB primary partition at "+std::to_wstring(start)+L" MiB on disk "+std::to_wstring(disk)+L"?"))createPartition(disk,start*mib,size*mib,7);return;
        }
        if(id==DiskDeletePartition){
            unsigned d=0,p=0;if(swscanf(row.name.c_str(),L"Disk #%u, Partition #%u",&d,&p)!=2||row.identity.size()!=sizeof(ULONGLONG))throw Failure{L"Select a partition (its starting offset is unknown)",ERROR_INVALID_PARAMETER,false};
            ULONGLONG offset=0;std::memcpy(&offset,row.identity.data(),sizeof(offset));
            if(confirm(h,target,L"Delete partition "+row.name+L" (starts at "+std::to_wstring(offset/mib)+L" MiB)?\r\nAll data on it is lost."))deletePartition(d,offset);return;
        }
        if(row.type!=L"Volume")throw Failure{L"Select a local volume",ERROR_INVALID_PARAMETER,false};
        if(id==DiskFormat){
            Fields fields{L"Format volume",L"File system (NTFS or FAT32)",L"Volume label",L"NTFS",{}};
            if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
            if(confirm(h,target,L"Quick format "+row.name+L" as "+fields.first+L"?\r\nAll data on the volume is lost."))formatVolumeRoot(row.name,fields.first,fields.second,true);return;
        }
        Fields fields{L"Drive letter",L"New drive letter (a dash removes the letter)",{},{},{}};
        if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
        if(fields.first==L"-"){if(confirm(h,target,L"Remove the drive letters of "+row.name+L"?"))for(auto l:driveLetters(row.name))removeDriveLetter(l);return;}
        if(fields.first.size()!=1||!iswalpha(fields.first[0]))throw Failure{L"Enter one drive letter A to Z",ERROR_INVALID_PARAMETER,false};
        if(confirm(h,target,L"Assign drive letter "+fields.first+L": to "+row.name+L"?"))assignDriveLetter(row.name,towupper(fields.first[0]));return;
    }
    if(id==DeleteTask||id==DeleteTaskFolder){
        bool folder=id==DeleteTaskFolder;if(row.type!=(folder?L"Task folder":L"Scheduled task"))throw Failure{folder?L"Select a task folder":L"Select a scheduled task",ERROR_INVALID_PARAMETER,false};
        if(confirm(h,target,(folder?L"Delete task folder ":L"Delete scheduled task ")+row.name+L"?\r\nThis cannot be undone."))folder?deleteTaskFolder(target,row.name):deleteTask(target,row.name);return;
    }
    if(id==MountFolder||id==UnmountFolder){
        if(!target.machine.empty()||row.type!=L"Volume")throw Failure{L"Select a local volume",ERROR_INVALID_PARAMETER,false};
        Fields fields{id==MountFolder?L"Mount volume in folder":L"Remove folder mount point",L"Existing absolute local folder path",{},{},{}};
        if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
        auto path=folderMountPath(fields.first);if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)wincheck(false,L"Locate mount folder");
        wchar_t existing[MAX_PATH]{};BOOL mounted=GetVolumeNameForVolumeMountPointW(path.c_str(),existing,MAX_PATH);
        if(id==UnmountFolder&&(!mounted||_wcsicmp(existing,row.name.c_str())))throw Failure{L"Directory is not a mount point for the selected volume",ERROR_INVALID_PARAMETER,false};
        if(id==MountFolder&&mounted)throw Failure{L"Directory is already mounted",ERROR_ALREADY_EXISTS,false};
        if(!confirm(h,target,(id==MountFolder?L"Mount ":L"Unmount ")+row.name+L"\r\nFolder: "+path))return;
        if(id==MountFolder)wincheck(SetVolumeMountPointW(path.c_str(),row.name.c_str())!=FALSE,L"Mount selected volume");
        else{if(!GetVolumeNameForVolumeMountPointW(path.c_str(),existing,MAX_PATH)||_wcsicmp(existing,row.name.c_str()))throw Failure{L"Mount point changed",ERROR_REVISION_MISMATCH,false};
            wincheck(DeleteVolumeMountPointW(path.c_str())!=FALSE,L"Remove selected mount point");}return;
    }
    if(id==AddMember||id==RemoveMember){
        if(row.type!=L"Group")throw Failure{L"Select a local group",ERROR_INVALID_PARAMETER,false};
        Fields fields{id==AddMember?L"Add group member":L"Remove group member",L"Account (domain\\name)",{},{},{}};
        if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(8),h,fieldsProc,reinterpret_cast<LPARAM>(&fields))!=IDOK)return;
        if(!confirm(h,target,(id==AddMember?L"Add ":L"Remove ")+fields.first+(id==AddMember?L" to ":L" from ")+row.name+L"?"))return;
        LOCALGROUP_MEMBERS_INFO_3 member{fields.first.data()};checkNet(id==AddMember?NetLocalGroupAddMembers(server,row.name.c_str(),3,reinterpret_cast<BYTE*>(&member),1):
            NetLocalGroupDelMembers(server,row.name.c_str(),3,reinterpret_cast<BYTE*>(&member),1),L"Update group membership");return;
    }
    if(id==RunTask||id==EndTask){if(confirm(h,target,(id==RunTask?L"Run scheduled task ":L"Stop scheduled task ")+row.name+L"?"))controlTask(target,row.name,id==RunTask);return;}
    if(id==EnableDevice||id==DisableDevice){
        if(!target.machine.empty())throw Failure{L"Device state change requires a local target",ERROR_NOT_SUPPORTED,false};
        if(!confirm(h,target,(id==EnableDevice?L"Enable ":L"Disable ")+row.name+L"?\r\n"+row.value))return;
        if(setDeviceEnabled(row.value,id==EnableDevice))MessageBoxW(h,L"Windows requires a restart to finish the device change.",L"Device Manager",MB_OK);return;
    }
    throw Failure{L"Unknown action",ERROR_NOT_SUPPORTED,false};
}
}