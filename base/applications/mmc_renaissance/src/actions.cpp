#include "console.hpp"
#include <commdlg.h>
#include <commctrl.h>
#include <cfgmgr32.h>
#include <winevt.h>
#include <wincrypt.h>
#include <cryptuiapi.h>
#include <filesystem>
#include <fstream>

namespace orosi {
void saveBytes(const Text& file,const void* bytes,size_t n){
    GUID id{};checked(CoCreateGuid(&id),L"Temporary file ID");wchar_t key[40]{};StringFromGUID2(id,key,40);
    Text tmp=file+L"."+key+L".tmp";HANDLE handle=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(handle!=INVALID_HANDLE_VALUE,L"Create temporary file");
    DWORD count=0;bool written=n<=MAXDWORD&&WriteFile(handle,bytes,DWORD(n),&count,nullptr)&&count==n&&FlushFileBuffers(handle);
    DWORD error=GetLastError();CloseHandle(handle);
    if(!written||!MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        if(written)error=GetLastError();DeleteFileW(tmp.c_str());throw Failure{L"Save file",error,false};}
}
namespace {
Text destination(HWND owner,const wchar_t* filter,const wchar_t* extension){
    wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=filter;of.lpstrDefExt=extension;
    of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetSaveFileNameW(&of)){if(auto e=CommDlgExtendedError())throw Failure{L"Save dialog",e,false};return {};}return path;
}
struct Edit{Text caption,initial,value;bool modes;size_t maximum;};
INT_PTR CALLBACK editProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto model=reinterpret_cast<Edit*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){model=reinterpret_cast<Edit*>(l);SetWindowLongPtrW(h,DWLP_USER,l);SetDlgItemTextW(h,60,model->caption.c_str());
        ShowWindow(GetDlgItem(h,61),model->modes?SW_HIDE:SW_SHOW);ShowWindow(GetDlgItem(h,62),model->modes?SW_SHOW:SW_HIDE);
        if(model->modes){for(auto s:{L"Automatic",L"Manual",L"Disabled"})SendDlgItemMessageW(h,62,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
            SendDlgItemMessageW(h,62,CB_SELECTSTRING,-1,reinterpret_cast<LPARAM>(model->initial.c_str()));}
        else{SendDlgItemMessageW(h,61,EM_SETLIMITTEXT,model->maximum,0);SetDlgItemTextW(h,61,model->initial.c_str());}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){wchar_t buf[1025]{};GetDlgItemTextW(h,model->modes?62:61,buf,1025);model->value=buf;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
}
namespace {
struct Store{HCERTSTORE h;~Store(){if(h)CertCloseStore(h,0);}};
struct Cert{PCCERT_CONTEXT p;~Cert(){if(p)CertFreeCertificateContext(p);}};
HCERTSTORE openStore(const Target& t,const Row& row,bool write){
    if(!t.machine.empty()&&!t.machineCertificates)throw Failure{L"Remote current-user store",ERROR_NOT_SUPPORTED,false};
    Text name=t.machine.empty()?row.type:L"\\\\"+t.machine+L"\\"+row.type;
    auto h=CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,(t.machineCertificates?CERT_SYSTEM_STORE_LOCAL_MACHINE:CERT_SYSTEM_STORE_CURRENT_USER)|CERT_STORE_OPEN_EXISTING_FLAG|(write?0:CERT_STORE_READONLY_FLAG),name.c_str());
    wincheck(h!=nullptr,L"Open selected certificate store");return h;
}
PCCERT_CONTEXT findCert(HCERTSTORE store,const Row& row){
    CRYPT_HASH_BLOB hash{DWORD(row.identity.size()),const_cast<BYTE*>(row.identity.data())};
    auto p=CertFindCertificateInStore(store,X509_ASN_ENCODING|PKCS_7_ASN_ENCODING,0,CERT_FIND_HASH,&hash,nullptr);wincheck(p!=nullptr,L"Locate selected certificate");return p;
}
}
void certificateFile(HWND owner,const Target& t,const Row& row,bool import){
    if(!import){auto file=destination(owner,L"DER certificate\0*.cer\0",L"cer");if(file.empty())return;
        Store store{openStore(t,row,false)};Cert cert{findCert(store.h,row)};saveBytes(file,cert.p->pbCertEncoded,cert.p->cbCertEncoded);return;}
    wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=L"DER certificate\0*.cer;*.der\0";of.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&of))return;
    // Win32 reads: std::ifstream with ios::ate hung on Orosi (cert-pfx leg, 2026-12-08)
    HANDLE src=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);wincheck(src!=INVALID_HANDLE_VALUE,L"Open certificate file");
    LARGE_INTEGER size{};GetFileSizeEx(src,&size);std::vector<BYTE> bytes;DWORD got=0;bool ok=size.QuadPart>0&&size.QuadPart<=4*1024*1024;
    if(ok){bytes.resize(size_t(size.QuadPart));ok=ReadFile(src,bytes.data(),DWORD(bytes.size()),&got,nullptr)&&got==bytes.size();}
    CloseHandle(src);if(!ok)throw Failure{L"Read DER certificate (at most 4 MB)",ERROR_INVALID_DATA,false};
    Cert cert{CertCreateCertificateContext(X509_ASN_ENCODING,bytes.data(),DWORD(bytes.size()))};wincheck(cert.p!=nullptr,L"Decode DER certificate");
    wchar_t subject[512]{};CertGetNameStringW(cert.p,CERT_NAME_SIMPLE_DISPLAY_TYPE,0,nullptr,subject,512);
    Text prompt=L"Add "+Text(subject)+L" from "+path+L" to "+(t.machine.empty()?L"this computer":t.machine)+L" / "+(t.machineCertificates?L"Local Machine":L"Current User")+L" / "+row.type+L"?";
    if(row.type==L"ROOT")prompt+=L"\r\nThis changes the set of trusted root certificates.";
    if(MessageBoxW(owner,prompt.c_str(),L"Import certificate",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return;
    Store store{openStore(t,row,true)};wincheck(CertAddCertificateContextToStore(store.h,cert.p,CERT_STORE_ADD_NEW,nullptr)!=FALSE,L"Add certificate");
}
void nativeAction(HWND owner,Module m,const Target& t,const Row* selected,const Rows& rows){
    if(m==Module::Information||m==Module::Computer){
        Text file=destination(owner,L"Unicode text report\0*.txt\0",L"txt");if(file.empty())return;
        Text report(1,wchar_t(0xfeff));for(auto& r:rows)report+=r.name+L"\t"+r.type+L"\t"+r.value+L"\r\n";
        saveBytes(file,report.data(),report.size()*sizeof(wchar_t));return;
    }
    if(m==Module::Events){
        if(!t.machine.empty())throw Failure{L"Local event export only",ERROR_NOT_SUPPORTED,false};
        Text path=destination(owner,L"Event log\0*.evtx\0",L"evtx");if(path.empty())return;
        GUID id{};checked(CoCreateGuid(&id),L"Event export temporary name");wchar_t guid[40]{};StringFromGUID2(id,guid,40);
        auto tmp=path+guid+L".evtx";bool ok=EvtExportLog(nullptr,t.channel.c_str(),L"*",tmp.c_str(),EvtExportLogChannelPath)!=FALSE;
        if(!ok||!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){auto e=GetLastError();DeleteFileW(tmp.c_str());throw Failure{L"Export System log",e,false};}return;
    }
    if(m==Module::Devices){if(!t.machine.empty())throw Failure{L"Local hardware scan only",ERROR_NOT_SUPPORTED,false};
        DEVINST root=0;auto cr=CM_Locate_DevNodeW(&root,nullptr,CM_LOCATE_DEVNODE_NORMAL);
        if(cr==CR_SUCCESS)cr=CM_Reenumerate_DevNode(root,CM_REENUMERATE_SYNCHRONOUS);
        if(cr!=CR_SUCCESS)throw Failure{L"Scan for hardware changes",CM_MapCrToWin32Err(cr,ERROR_GEN_FAILURE),false};return;}
    if(!selected)throw Failure{L"Select an item first",ERROR_INVALID_PARAMETER,false};Row r=*selected;
    if(m==Module::Certificates){
        Store store{openStore(t,r,false)};Cert ctx{findCert(store.h,r)};auto cert=ctx.p;
        CRYPTUI_VIEWCERTIFICATE_STRUCTW view{sizeof(view)};view.hwndParent=owner;view.pCertContext=cert;view.dwFlags=CRYPTUI_DISABLE_ADDTOSTORE|CRYPTUI_DISABLE_EDITPROPERTIES;
        BOOL changed=FALSE;wincheck(CryptUIDlgViewCertificateW(&view,&changed)!=FALSE,L"View selected certificate");return;
    }
    auto label=settingLabel(m,r);if(label.empty())throw Failure{L"No setting for selected item",ERROR_NOT_SUPPORTED,false};
    Edit edit{r.name+L"  —  "+(t.machine.empty()?L"Local computer":t.machine)+L"\r\n"+label,readSetting(m,t,r),{},m==Module::Services||r.type==L"Service startup",1024};
    if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(4),owner,editProc,reinterpret_cast<LPARAM>(&edit))==IDOK)writeSetting(m,t,r,edit.initial,edit.value);
}
}