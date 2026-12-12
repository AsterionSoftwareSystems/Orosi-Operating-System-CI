// Orosi: Certificates delete and PFX (PKCS #12) import/export, as on Windows 11 (CertDeleteCertificateFromStore,
// PFXExportCertStoreEx, PFXImportCertStore). The operations have no UI so the VM tests run the same code. Language: C++.
#include "console.hpp"
#include <wincrypt.h>
namespace orosi {
namespace {
struct Store{HCERTSTORE h;~Store(){if(h)CertCloseStore(h,0);}};
struct Cert{PCCERT_CONTEXT p;~Cert(){if(p)CertFreeCertificateContext(p);}};
HCERTSTORE systemStore(const Target& t,const Text& name,bool write){
    if(!t.machine.empty())throw Failure{L"Certificate changes run on the local computer",ERROR_NOT_SUPPORTED,false};
    auto h=CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,(t.machineCertificates?CERT_SYSTEM_STORE_LOCAL_MACHINE:CERT_SYSTEM_STORE_CURRENT_USER)|CERT_STORE_OPEN_EXISTING_FLAG|(write?0:CERT_STORE_READONLY_FLAG),name.c_str());
    if(!h)throw Failure{L"Open certificate store "+name,GetLastError(),false};return h;
}
PCCERT_CONTEXT byHash(HCERTSTORE s,const std::vector<BYTE>& sha1){
    CRYPT_HASH_BLOB hash{DWORD(sha1.size()),const_cast<BYTE*>(sha1.data())};
    auto p=CertFindCertificateInStore(s,X509_ASN_ENCODING|PKCS_7_ASN_ENCODING,0,CERT_FIND_HASH,&hash,nullptr);
    if(!p)throw Failure{L"Locate selected certificate",DWORD(CRYPT_E_NOT_FOUND),false};return p;
}
}
void deleteCertificate(const Target& t,const Row& row){
    Store s{systemStore(t,row.type,true)};PCCERT_CONTEXT p=byHash(s.h,row.identity);
    wincheck(CertDeleteCertificateFromStore(p)!=FALSE,L"Delete certificate"); // frees p
}
bool certificateHasKey(const Target& t,const Row& row){
    Store s{systemStore(t,row.type,false)};Cert c{byHash(s.h,row.identity)};DWORD n=0;
    return CertGetCertificateContextProperty(c.p,CERT_KEY_PROV_INFO_PROP_ID,nullptr,&n)!=FALSE;
}
void exportPfx(const Target& t,const Row& row,const Text& file,const Text& password,bool withKey){
    Store s{systemStore(t,row.type,false)};Cert c{byHash(s.h,row.identity)};
    Store mem{CertOpenStore(CERT_STORE_PROV_MEMORY,0,0,0,nullptr)};wincheck(mem.h!=nullptr,L"Export store");
    wincheck(CertAddCertificateContextToStore(mem.h,c.p,CERT_STORE_ADD_ALWAYS,nullptr)!=FALSE,L"Export store");
    DWORD flags=withKey?EXPORT_PRIVATE_KEYS|REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY:0;CRYPT_DATA_BLOB blob{};
    wincheck(PFXExportCertStoreEx(mem.h,&blob,password.c_str(),nullptr,flags)!=FALSE,L"Export PFX");
    std::vector<BYTE> bytes(blob.cbData);blob.pbData=bytes.data();
    wincheck(PFXExportCertStoreEx(mem.h,&blob,password.c_str(),nullptr,flags)!=FALSE,withKey?L"Export PFX with the private key":L"Export PFX");
    saveBytes(file,bytes.data(),blob.cbData);
}
size_t importPfx(const Target& t,const Text& storeName,const Text& file,const Text& password,bool exportable){
    HANDLE f=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)throw Failure{L"Open PFX file",GetLastError(),false};
    LARGE_INTEGER size{};GetFileSizeEx(f,&size);std::vector<BYTE> bytes;DWORD got=0;
    bool ok=size.QuadPart>0&&size.QuadPart<=4*1024*1024;if(ok){bytes.resize(size_t(size.QuadPart));ok=ReadFile(f,bytes.data(),DWORD(bytes.size()),&got,nullptr)&&got==bytes.size();}
    CloseHandle(f);if(!ok)throw Failure{L"Read PFX file (at most 4 MB)",ERROR_INVALID_DATA,false};
    CRYPT_DATA_BLOB blob{DWORD(bytes.size()),bytes.data()};if(!PFXIsPFXBlob(&blob))throw Failure{L"Not a PFX (PKCS #12) file",ERROR_INVALID_DATA,false};
    Store in{PFXImportCertStore(&blob,password.c_str(),(exportable?CRYPT_EXPORTABLE:0)|(t.machineCertificates?CRYPT_MACHINE_KEYSET:CRYPT_USER_KEYSET))};
    if(!in.h){DWORD e=GetLastError();throw Failure{L"Open PFX (wrong password or damaged file)",e?e:ERROR_INVALID_PASSWORD,false};}
    Store s{systemStore(t,storeName,true)};size_t added=0;PCCERT_CONTEXT c=nullptr;
    while((c=CertEnumCertificatesInStore(in.h,c))!=nullptr){wincheck(CertAddCertificateContextToStore(s.h,c,CERT_STORE_ADD_REPLACE_EXISTING,nullptr)!=FALSE,L"Add certificate from PFX");++added;}
    if(!added)throw Failure{L"The PFX file holds no certificate",DWORD(CRYPT_E_NOT_FOUND),false};return added;
}
namespace {
struct Prompt{Text title,password;bool key=true,showKey=false;const wchar_t* keyLabel=L"Export the private key";};
INT_PTR CALLBACK promptProc(HWND h,UINT m,WPARAM w,LPARAM l){
    auto p=reinterpret_cast<Prompt*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);p=reinterpret_cast<Prompt*>(l);SetWindowTextW(h,p->title.c_str());
        SetDlgItemTextW(h,4603,p->keyLabel);CheckDlgButton(h,4603,p->key?BST_CHECKED:BST_UNCHECKED);ShowWindow(GetDlgItem(h,4603),p->showKey?SW_SHOW:SW_HIDE);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){wchar_t a[256]{},b[256]{};GetDlgItemTextW(h,4601,a,256);GetDlgItemTextW(h,4602,b,256);
        if(wcscmp(a,b)){MessageBoxW(h,L"The passwords do not match.",p->title.c_str(),MB_ICONWARNING);return TRUE;}
        p->password=a;p->key=IsDlgButtonChecked(h,4603)==BST_CHECKED;SecureZeroMemory(a,sizeof(a));SecureZeroMemory(b,sizeof(b));EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    return FALSE;
}
Text pfxDestination(HWND owner){wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;
    of.lpstrFilter=L"Personal Information Exchange\0*.pfx;*.p12\0";of.lpstrDefExt=L"pfx";of.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&of)?Text(path):Text{};}
bool askPassword(HWND owner,Prompt& p){return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(46),owner,promptProc,reinterpret_cast<LPARAM>(&p))==IDOK;}
}
// UI entry points (menu Certificates > Delete / Export PFX / Import PFX)
bool certificateCommand(HWND owner,const Target& t,const Row& row,int command){
    if(command==0){Text msg=L"Delete the certificate "+row.name+L" from "+row.type+L"?";
        if(row.type==L"ROOT")msg+=L"\r\nThis removes a trusted root certificate.";
        if(MessageBoxW(owner,msg.c_str(),L"Certificates",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return false;deleteCertificate(t,row);return true;}
    if(command==1){Prompt p{L"Export certificate (PFX)",{},certificateHasKey(t,row),true};if(!askPassword(owner,p))return false;
        Text file=pfxDestination(owner);if(file.empty())return false;exportPfx(t,row,file,p.password,p.key);return false;}
    wchar_t path[32768]{};OPENFILENAMEW of{sizeof(of)};of.hwndOwner=owner;of.lpstrFile=path;of.nMaxFile=32768;of.lpstrFilter=L"Personal Information Exchange\0*.pfx;*.p12\0";of.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetOpenFileNameW(&of))return false;Prompt p{L"Import certificate (PFX)",{},false,true,L"Mark this key as exportable"};if(!askPassword(owner,p))return false;
    Text msg=L"Import the certificates in "+Text(path)+L" into "+row.type+L"?";if(row.type==L"ROOT")msg+=L"\r\nThis changes the set of trusted root certificates.";
    if(MessageBoxW(owner,msg.c_str(),L"Certificates",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)return false;importPfx(t,row.type,path,p.password,p.key);return true;
}
}
