// SPDX-License-Identifier: GPL-3.0-or-later
// Certificates (Orosi): certmgr.msc / certlm.msc with the Windows 11 look on the console frame: the logical store tree
// (Personal, Trusted Root Certification Authorities, ...), the certificate list columns, the per-node Action menu
// (Open, All Tasks, Copy, Delete, Properties; Find Certificates, Import, Export), certificate Properties (General),
// View Options. The Certificate dialog and the import / export wizards are cryptui's. Language: C++.
#include "certmgr.hpp"
#include "compmgmt.hpp"
#include <commctrl.h>
#include <prsht.h>
#include <cryptuiapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cstring>
#include <cwctype>
#ifndef CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE
#define CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE 0x00010000
#define CRYPTUI_WIZ_IMPORT_TO_CURRENTUSER 0x00020000
#endif
namespace orosi::certmgr {
namespace {
struct Store{HCERTSTORE h;~Store(){if(h)CertCloseStore(h,0);}};
struct Cert{PCCERT_CONTEXT p;~Cert(){if(p)CertFreeCertificateContext(p);}};
HCERTSTORE open(const Target& t,const Text& system,bool write){
    if(!t.machine.empty()&&!t.machineCertificates)throw Failure{L"Remote current-user certificate store",ERROR_NOT_SUPPORTED,false};
    if(!t.machine.empty()&&write)throw Failure{L"Certificate changes run on the local computer",ERROR_NOT_SUPPORTED,false};
    Text path=t.machine.empty()?system:L"\\\\"+t.machine+L"\\"+system;
    DWORD flags=(t.machineCertificates?CERT_SYSTEM_STORE_LOCAL_MACHINE:CERT_SYSTEM_STORE_CURRENT_USER)|(write?0:CERT_STORE_OPEN_EXISTING_FLAG|CERT_STORE_READONLY_FLAG)|(t.certArchived?CERT_STORE_ENUM_ARCHIVED_FLAG:0); // writing creates a store that does not exist yet
    HCERTSTORE h=CertOpenStore(CERT_STORE_PROV_SYSTEM_W,0,0,flags,path.c_str());if(!h)throw Failure{L"Open certificate store "+system,GetLastError(),false};return h;}
PCCERT_CONTEXT byHash(HCERTSTORE s,const std::vector<BYTE>& sha1){CRYPT_HASH_BLOB hash{DWORD(sha1.size()),const_cast<BYTE*>(sha1.data())};
    auto p=CertFindCertificateInStore(s,X509_ASN_ENCODING|PKCS_7_ASN_ENCODING,0,CERT_FIND_HASH,&hash,nullptr);
    if(!p)throw Failure{L"Locate selected certificate",DWORD(CRYPT_E_NOT_FOUND),false};return p;}
Text systemOf(const Text& category){auto c=category.find(L':');return c==Text::npos?category:category.substr(c+1);} // X, store:X, crl:X
Text oidName(const char* oid,DWORD group){auto info=CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY,const_cast<char*>(oid),group);
    if(info&&info->pwszName&&*info->pwszName)return info->pwszName;
    int n=MultiByteToWideChar(CP_ACP,0,oid,-1,nullptr,0);Text w(size_t(n>0?n-1:0),L'\0');if(n>1)MultiByteToWideChar(CP_ACP,0,oid,-1,w.data(),n);return w;}
std::vector<std::string> usages(PCCERT_CONTEXT cert,DWORD flags,bool& found){found=false;DWORD size=0;
    if(!CertGetEnhancedKeyUsage(cert,flags,nullptr,&size)||!size)return {};std::vector<BYTE> buf(size);auto usage=reinterpret_cast<PCERT_ENHKEY_USAGE>(buf.data());
    if(!CertGetEnhancedKeyUsage(cert,flags,usage,&size))return {};
    if(usage->cUsageIdentifier==0&&GetLastError()==DWORD(CRYPT_E_NOT_FOUND))return {}; // neither extension nor property: every purpose
    found=true;std::vector<std::string> out;for(DWORD i=0;i<usage->cUsageIdentifier;++i)out.emplace_back(usage->rgpszUsageIdentifier[i]);return out;}
Text property(PCCERT_CONTEXT cert,DWORD id){DWORD size=0;if(!CertGetCertificateContextProperty(cert,id,nullptr,&size)||size<sizeof(wchar_t))return {};
    Text s(size/sizeof(wchar_t),L'\0');if(!CertGetCertificateContextProperty(cert,id,s.data(),&size))return {};while(!s.empty()&&s.back()==L'\0')s.pop_back();return s;}
void setProperty(PCCERT_CONTEXT cert,DWORD id,const Text& value){
    if(value.empty()){CertSetCertificateContextProperty(cert,id,0,nullptr);return;}
    CRYPT_DATA_BLOB blob{DWORD((value.size()+1)*sizeof(wchar_t)),reinterpret_cast<BYTE*>(const_cast<wchar_t*>(value.c_str()))};
    wincheck(CertSetCertificateContextProperty(cert,id,0,&blob)!=FALSE,L"Set certificate property");}
Text date(const FILETIME& ft){SYSTEMTIME st{},lt{};if(!FileTimeToSystemTime(&ft,&st))return {};if(!SystemTimeToTzSpecificLocalTime(nullptr,&st,&lt))lt=st;
    wchar_t buf[64]{};GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&lt,nullptr,buf,64,nullptr);return buf;}
Text displayName(PCCERT_CONTEXT cert,bool issuer){DWORD n=CertGetNameStringW(cert,CERT_NAME_SIMPLE_DISPLAY_TYPE,issuer?CERT_NAME_ISSUER_FLAG:0,nullptr,nullptr,0);
    Text s(n,L'\0');CertGetNameStringW(cert,CERT_NAME_SIMPLE_DISPLAY_TYPE,issuer?CERT_NAME_ISSUER_FLAG:0,nullptr,s.data(),n);while(!s.empty()&&s.back()==L'\0')s.pop_back();return s;}
Text nameOf(const CERT_NAME_BLOB& blob){DWORD n=CertNameToStrW(X509_ASN_ENCODING,const_cast<CERT_NAME_BLOB*>(&blob),CERT_SIMPLE_NAME_STR,nullptr,0);Text s(n,L'\0');
    CertNameToStrW(X509_ASN_ENCODING,const_cast<CERT_NAME_BLOB*>(&blob),CERT_SIMPLE_NAME_STR,s.data(),n);while(!s.empty()&&s.back()==L'\0')s.pop_back();return s;}
Text hex(const BYTE* p,DWORD n,bool reverse){Text s;for(DWORD i=0;i<n;++i){wchar_t b[4];swprintf_s(b,L"%02x",p[reverse?n-1-i:i]);s+=b;}return s;}
Text purposes(PCCERT_CONTEXT cert){bool found=false;auto ids=usages(cert,0,found);if(!found)return L"<All>";if(ids.empty())return L"<None>";
    Text s;for(auto& id:ids){if(!s.empty())s+=L", ";s+=oidName(id.c_str(),CRYPT_ENHKEY_USAGE_OID_GROUP_ID);}return s;}
Text friendlyName(PCCERT_CONTEXT cert){Text s=property(cert,CERT_FRIENDLY_NAME_PROP_ID);return s.empty()?L"<None>":s;}
// Intended Purposes and Friendly Name read the same data Windows reads: the enhanced key usage (extension or property) and the friendly name
// property. Windows roots show names and purposes because its root program ships them as properties (authroot); our rootstore adds the
// built-in roots bare, so <All> / <None> on them is the store's content, not a reading gap (a name set in Properties shows at once).
Text templateName(PCCERT_CONTEXT cert){ // the version 1 template name (a Unicode string); version 2 templates carry an OID the headers here do not decode
    if(auto ext=CertFindExtension(szOID_ENROLL_CERTTYPE_EXTENSION,cert->pCertInfo->cExtension,cert->pCertInfo->rgExtension)){PCERT_NAME_VALUE v=nullptr;DWORD size=0;
        if(CryptDecodeObjectEx(X509_ASN_ENCODING,X509_UNICODE_ANY_STRING,ext->Value.pbData,ext->Value.cbData,CRYPT_DECODE_ALLOC_FLAG,nullptr,&v,&size)&&v){
            Text s(reinterpret_cast<const wchar_t*>(v->Value.pbData),v->Value.cbData/sizeof(wchar_t));LocalFree(v);return s;}}
    return {};}
}
const std::vector<StoreInfo>& stores(bool machine){
    static const std::vector<StoreInfo> user={{L"MY",L"Personal"},{L"ROOT",L"Trusted Root Certification Authorities"},{L"Trust",L"Enterprise Trust"},{L"CA",L"Intermediate Certification Authorities"},
        {L"UserDS",L"Active Directory User Object"},{L"TrustedPublisher",L"Trusted Publishers"},{L"Disallowed",L"Untrusted Certificates"},{L"AuthRoot",L"Third-Party Root Certification Authorities"},
        {L"TrustedPeople",L"Trusted People"},{L"ClientAuthIssuer",L"Client Authentication Issuers"},{L"SmartCardRoot",L"Smart Card Trusted Roots"}};
    static const std::vector<StoreInfo> local={{L"MY",L"Personal"},{L"ROOT",L"Trusted Root Certification Authorities"},{L"Trust",L"Enterprise Trust"},{L"CA",L"Intermediate Certification Authorities"},
        {L"TrustedPublisher",L"Trusted Publishers"},{L"Disallowed",L"Untrusted Certificates"},{L"AuthRoot",L"Third-Party Root Certification Authorities"},{L"TrustedPeople",L"Trusted People"},
        {L"ClientAuthIssuer",L"Client Authentication Issuers"},{L"REQUEST",L"Certificate Enrollment Requests"},{L"SmartCardRoot",L"Smart Card Trusted Roots"},{L"TrustedDevices",L"Trusted Devices"}};
    return machine?local:user;}
Text storeTitle(const Text& system,bool machine){for(auto& s:stores(machine))if(!_wcsicmp(s.system,system.c_str()))return s.title;return system;}
unsigned contents(const Target& t,const wchar_t* system){unsigned k=0;HCERTSTORE h=nullptr;try{h=open(t,system,false);}catch(const Failure&){return 0;}Store s{h};
    if(PCCERT_CONTEXT c=CertEnumCertificatesInStore(s.h,nullptr)){k|=1;CertFreeCertificateContext(c);}
    if(PCCRL_CONTEXT c=CertEnumCRLsInStore(s.h,nullptr)){k|=2;CertFreeCRLContext(c);}return k;}
HMENU menu(){return LoadMenuW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(160));}
std::vector<const wchar_t*> columns(const Text& category){
    if(category==L"root")return {L"Logical Store Name"};if(category.rfind(L"store:",0)==0)return {L"Object Type"};
    if(category.rfind(L"crl:",0)==0)return {L"Issued By",L"Effective Date",L"Next Update"};
    return {L"Issued To",L"Issued By",L"Expiration Date",L"Intended Purposes",L"Friendly Name",L"Status",L"Certificate Template"};}
Text status(const Text& category,size_t count,bool machine){
    if(category.empty()||category==L"root"||category.find(L':')!=Text::npos)return {};
    return storeTitle(category,machine)+L" store contains "+std::to_wstring(count)+(count==1?L" certificate.":L" certificates.");}
Text windowTitle(const std::vector<NavNode>& nav,size_t navIndex,bool machine){Text path;
    for(int i=navIndex<nav.size()?int(navIndex):-1;i>=0;i=nav[size_t(i)].parent)path=nav[size_t(i)].title+(path.empty()?Text{}:L"\\"+path);
    return Text(machine?L"certlm":L"certmgr")+L" - ["+path+L"]";}
const wchar_t* hint(int id){switch(id){
    case Open:return L"Opens the selected certificate.";case FindCertificates:return L"Searches for certificates in the stores.";case Import:return L"Imports certificates from a file into the store.";
    case Export:return L"Exports the selected certificate to a file.";case Copy:return L"Copies the selection to the Clipboard.";case Delete:return L"Deletes the selected certificate.";
    case Cut:return L"Cuts the selection to the Clipboard.";case Paste:return L"Pastes the certificate on the Clipboard into this store.";
    case Properties:return L"Opens the properties dialog box for the current selection.";case ViewOptions:return L"Changes the view options.";
    case HelpTopics:return L"Displays Help for the current selection";case About:return L"Displays program information, version number, and copyright.";default:return L"";}}
HICON icon(int index,int){static HMODULE ui=LoadLibraryExW(L"cryptui.dll",nullptr,LOAD_LIBRARY_AS_DATAFILE);if(!ui)return nullptr; // its 16 px strip: certificate, revocation list, trust list
    HIMAGELIST il=ImageList_LoadImageW(ui,MAKEINTRESOURCEW(200),16,0,RGB(255,0,255),IMAGE_BITMAP,LR_CREATEDIBSECTION);if(!il)return nullptr;
    HICON ic=ImageList_GetIcon(il,index,ILD_TRANSPARENT);ImageList_Destroy(il);return ic;}
HICON findIcon(){ // Find Certificates: the certificate with a magnifier in front, as Windows shows it; 32 px, drawn once
    const int px=32;HICON cert=icon(0,16),out=nullptr;if(!cert)return nullptr;
    BITMAPINFO bi{};bi.bmiHeader={sizeof(BITMAPINFOHEADER),px,-px,1,32,BI_RGB};void* bits=nullptr;HDC dc=CreateCompatibleDC(nullptr);HBITMAP color=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    std::vector<BYTE> clear(size_t((px+15)/16*2)*px,0);HBITMAP mask=CreateBitmap(px,px,1,1,clear.data()); // the alpha channel decides
    if(dc&&color&&mask&&bits){auto p=static_cast<DWORD*>(bits);const DWORD key=0x00FF00FF;for(int i=0;i<px*px;++i)p[i]=key;HGDIOBJ old=SelectObject(dc,color);
        DrawIconEx(dc,1,1,cert,24,24,0,nullptr,DI_NORMAL); // the 16 px certificate scaled to 24
        HPEN rim=CreatePen(PS_SOLID,2,RGB(70,70,70)),handle=CreatePen(PS_SOLID,4,RGB(70,70,70));HBRUSH lens=CreateSolidBrush(RGB(214,232,248));
        HGDIOBJ op=SelectObject(dc,handle);MoveToEx(dc,24,24,nullptr);LineTo(dc,31,31);SelectObject(dc,rim);HGDIOBJ ob=SelectObject(dc,lens);Ellipse(dc,12,12,27,27);
        SelectObject(dc,ob);SelectObject(dc,op);DeleteObject(rim);DeleteObject(handle);DeleteObject(lens);GdiFlush();SelectObject(dc,old);
        for(int i=0;i<px*px;++i)p[i]=(p[i]&0x00FFFFFF)==key?0:(p[i]|0xFF000000); // what the key still covers is transparent
        ICONINFO ii{TRUE,0,0,mask,color};out=CreateIconIndirect(&ii);}
    if(mask)DeleteObject(mask);if(color)DeleteObject(color);if(dc)DeleteDC(dc);if(!out){out=cert;cert=nullptr;}if(cert)DestroyIcon(cert);return out;}
// Status column: R marks a certificate this process cannot change, as Windows 11 does: it sits in a physical store of the logical one
// (the computers registry store, the auto-update roots) that cannot be opened for writing here. The logical store is a collection, so
// the physical stores are opened one by one: those that refuse a write open contribute their certificates. A remote computer marks none.
Hashes readOnlyCertificates(const Target& t,const wchar_t* system){Hashes out;if(!t.machine.empty())return out;
    struct Physical{DWORD location;const wchar_t* name;};std::vector<Physical> physical;
    if(!t.machineCertificates)physical.push_back({CERT_SYSTEM_STORE_CURRENT_USER,system});physical.push_back({CERT_SYSTEM_STORE_LOCAL_MACHINE,system});
    if(!_wcsicmp(system,L"Root")){if(!t.machineCertificates)physical.push_back({CERT_SYSTEM_STORE_CURRENT_USER,L"AuthRoot"});physical.push_back({CERT_SYSTEM_STORE_LOCAL_MACHINE,L"AuthRoot"});}
    for(auto& p:physical){HCERTSTORE w=CertOpenStore(CERT_STORE_PROV_SYSTEM_REGISTRY_W,0,0,p.location|CERT_STORE_OPEN_EXISTING_FLAG,p.name);if(w){CertCloseStore(w,0);continue;} // writable: nothing to mark
        if(GetLastError()==ERROR_FILE_NOT_FOUND)continue;HCERTSTORE r=CertOpenStore(CERT_STORE_PROV_SYSTEM_REGISTRY_W,0,0,p.location|CERT_STORE_OPEN_EXISTING_FLAG|CERT_STORE_READONLY_FLAG,p.name);if(!r)continue;
        PCCERT_CONTEXT c=nullptr;while((c=CertEnumCertificatesInStore(r,c))!=nullptr){BYTE h[20];DWORD n=20;if(CertGetCertificateContextProperty(c,CERT_SHA1_HASH_PROP_ID,h,&n))out.emplace_back(h,h+n);}CertCloseStore(r,0);}
    return out;}
Row certificateRow(PCCERT_CONTEXT cert,const wchar_t* system,const Hashes* readOnly){DWORD size=20;std::vector<BYTE> hash(size);
    wincheck(CertGetCertificateContextProperty(cert,CERT_SHA1_HASH_PROP_ID,hash.data(),&size)!=FALSE,L"Certificate identity");hash.resize(size);
    bool ro=readOnly&&std::find(readOnly->begin(),readOnly->end(),hash)!=readOnly->end();
    Text to=displayName(cert,false),by=displayName(cert,true);Row r{to,system,by,std::move(hash)};
    r.cells={to,by,date(cert->pCertInfo->NotAfter),purposes(cert),friendlyName(cert),Text(ro?L"R":L""),templateName(cert)};return r;}
Row crlRow(PCCRL_CONTEXT crl,const wchar_t* system){Text by=nameOf(crl->pCrlInfo->Issuer);DWORD size=20;std::vector<BYTE> hash(size);
    if(CertGetCRLContextProperty(crl,CERT_SHA1_HASH_PROP_ID,hash.data(),&size))hash.resize(size);else hash.clear();Row r{by,Text(L"crl:")+system,Text{},std::move(hash)};
    r.cells={by,date(crl->pCrlInfo->ThisUpdate),date(crl->pCrlInfo->NextUpdate)};return r;}
void openCertificate(HWND owner,const Target& t,const Row& row){
    if(row.type.rfind(L"crl:",0)==0){ // a revocation list row: its own viewer when cryptui has one, nothing otherwise
        Store s{open(t,systemOf(row.type),false)};PCCRL_CONTEXT c=nullptr;
        while((c=CertEnumCRLsInStore(s.h,c))!=nullptr){BYTE h[20]{};DWORD n=20;
            if(CertGetCRLContextProperty(c,CERT_SHA1_HASH_PROP_ID,h,&n)&&n==row.identity.size()&&!memcmp(h,row.identity.data(),n)){CryptUIDlgViewContext(CERT_STORE_CRL_CONTEXT,const_cast<void*>(static_cast<const void*>(c)),owner,L"Certificate Revocation List",0,nullptr);CertFreeCRLContext(c);return;}}
        return;}
    Store s{open(t,row.type,false)};Cert c{byHash(s.h,row.identity)};
    CRYPTUI_VIEWCERTIFICATE_STRUCTW view{sizeof(view)};view.hwndParent=owner;view.pCertContext=c.p;view.szTitle=L"Certificate";BOOL changed=FALSE;
    wincheck(CryptUIDlgViewCertificateW(&view,&changed)!=FALSE,L"View selected certificate");}
bool importWizard(HWND owner,const Target& t,const Text& category){HCERTSTORE dest=nullptr;Text system=systemOf(category);
    if(category!=L"root"&&!system.empty()&&category.rfind(L"crl:",0)!=0)dest=open(t,system,true);Store keep{dest};
    DWORD flags=t.machineCertificates?CRYPTUI_WIZ_IMPORT_TO_LOCALMACHINE:CRYPTUI_WIZ_IMPORT_TO_CURRENTUSER;
    if(!CryptUIWizImport(flags,owner,L"Certificate Import Wizard",nullptr,dest)){DWORD e=GetLastError();if(e&&e!=ERROR_CANCELLED)throw Failure{L"Certificate Import Wizard",e,false};return false;}
    return true;}
void exportWizard(HWND owner,const Target& t,const Row& row){Store s{open(t,row.type,false)};Cert c{byHash(s.h,row.identity)};
    CRYPTUI_WIZ_EXPORT_INFO info{sizeof(info)};info.dwSubjectChoice=CRYPTUI_WIZ_EXPORT_CERT_CONTEXT;info.pCertContext=c.p;
    if(!CryptUIWizExport(0,owner,L"Certificate Export Wizard",&info,nullptr)){DWORD e=GetLastError();if(e&&e!=ERROR_CANCELLED)throw Failure{L"Certificate Export Wizard",e,false};}}
bool deleteCertificate(HWND owner,const Target& t,const Row& row){bool root=!_wcsicmp(row.type.c_str(),L"ROOT")||!_wcsicmp(row.type.c_str(),L"AuthRoot");
    const wchar_t* msg=root?L"Deleting a trusted root certificate might stop Windows components and programs that rely on it from working.\n\nDo you want to delete this certificate?":L"Do you want to delete this certificate?";
    if(MessageBoxW(owner,msg,L"Certificates",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return false;
    Store s{open(t,row.type,true)};PCCERT_CONTEXT c=byHash(s.h,row.identity);wincheck(CertDeleteCertificateFromStore(c)!=FALSE,L"Delete certificate");return true;} // the call frees c
namespace {
UINT clipFormat(){static UINT f=RegisterClipboardFormatW(L"Orosi.Certificate");return f;}
struct Clip{DWORD cut;DWORD hashSize;wchar_t store[64];BYTE hash[20];DWORD machine;wchar_t computer[64];}; // what Paste needs: the source store and its location (user or machine store, which computer), the SHA1 identity, cut or copied
void putClipboard(const Row& row,const Clip* clip){Text text;for(auto& c:row.cells){if(!text.empty())text+=L'\t';text+=c;}if(text.empty())text=row.name;
    if(!OpenClipboard(nullptr))return;EmptyClipboard();size_t bytes=(text.size()+1)*sizeof(wchar_t);
    if(HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,bytes)){if(void* p=GlobalLock(g)){memcpy(p,text.c_str(),bytes);GlobalUnlock(g);SetClipboardData(CF_UNICODETEXT,g);}else GlobalFree(g);}
    if(clip)if(HGLOBAL g=GlobalAlloc(GMEM_MOVEABLE,sizeof *clip)){if(void* p=GlobalLock(g)){memcpy(p,clip,sizeof *clip);GlobalUnlock(g);SetClipboardData(clipFormat(),g);}else GlobalFree(g);}
    CloseClipboard();}
}
void copyRow(const Row& row){putClipboard(row,nullptr);}
void cutOrCopy(const Target& t,const Row& row,bool cut){if(row.type.rfind(L"crl:",0)==0||row.identity.empty()||row.identity.size()>20){putClipboard(row,nullptr);return;}
    Clip c{cut?1u:0u,DWORD(row.identity.size()),{},{},t.machineCertificates?1u:0u,{}};wcsncpy(c.store,row.type.c_str(),63);wcsncpy(c.computer,t.machine.c_str(),63);memcpy(c.hash,row.identity.data(),row.identity.size());putClipboard(row,&c);}
bool pasteAvailable(){return IsClipboardFormatAvailable(clipFormat())!=FALSE;}
bool paste(HWND owner,const Target& t,const Text& category){Text dest=systemOf(category);if(category==L"root"||dest.empty()||category.rfind(L"crl:",0)==0||!pasteAvailable())return false;
    Clip c{};if(!OpenClipboard(nullptr))return false;{HGLOBAL g=GetClipboardData(clipFormat());if(void* p=g?GlobalLock(g):nullptr){SIZE_T n=GlobalSize(g);memcpy(&c,p,n<sizeof c?n:sizeof c);GlobalUnlock(g);}}CloseClipboard();
    if(!c.hashSize||c.hashSize>20)return false;c.store[63]=L'\0';c.computer[63]=L'\0';std::vector<BYTE> hash(c.hash,c.hash+c.hashSize);
    Target from=t;from.machineCertificates=c.machine!=0;from.machine=c.computer; // the source is where the certificate was cut, whatever this window shows; open() refuses a location this process cannot reach
    bool sameStore=!_wcsicmp(c.store,dest.c_str())&&from.machineCertificates==t.machineCertificates&&!_wcsicmp(from.machine.c_str(),t.machine.c_str());
    Store src{open(from,c.store,c.cut!=0)};Cert cert{byHash(src.h,hash)};Store dst{open(t,dest,true)};
    if(!CertAddCertificateContextToStore(dst.h,cert.p,CERT_STORE_ADD_NEW,nullptr)){DWORD e=GetLastError();
        if(e==DWORD(CRYPT_E_EXISTS)){MessageBoxW(owner,L"The certificate is already in this store.",L"Certificates",MB_ICONINFORMATION);return false;}throw Failure{L"Paste certificate",e,false};}
    if(c.cut&&!sameStore){wincheck(CertDeleteCertificateFromStore(CertDuplicateCertificateContext(cert.p))!=FALSE,L"Move certificate"); // the call frees its duplicate
        if(OpenClipboard(nullptr)){EmptyClipboard();CloseClipboard();}} // a cut certificate moves once
    return true;}
const wchar_t* tooltip(int id){switch(id){case Cut:return L"Cut";case Copy:return L"Copy";case Delete:return L"Delete";case Properties:return L"Properties";default:return L"";}}
// Properties, General page (162): friendly name, description, the certificate purposes (the enhanced key usage property)
namespace {
struct Props{const Target* t;const Row* row;bool changed=false;std::vector<std::string> oids;bool readOnly=false;}; // readOnly: Status R, the pages show and do not write
struct Entry{const wchar_t* caption;const wchar_t* prompt;Text* value;bool oid;};
INT_PTR CALLBACK entryProc(HWND h,UINT m,WPARAM w,LPARAM l){auto e=reinterpret_cast<Entry*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);e=reinterpret_cast<Entry*>(l);SetWindowTextW(h,e->caption);SetDlgItemTextW(h,60,e->prompt);SetDlgItemTextW(h,61,e->value->c_str());return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){wchar_t buf[1024]{};GetDlgItemTextW(h,61,buf,1024);Text v=buf;while(!v.empty()&&iswspace(v.back()))v.pop_back();size_t b=0;while(b<v.size()&&iswspace(v[b]))++b;v=v.substr(b);
        bool ok=!v.empty();if(e->oid){for(wchar_t ch:v)if(!(iswdigit(ch)||ch==L'.'))ok=false;if(ok)ok=v.front()!=L'.'&&v.back()!=L'.'&&v.find(L"..")==Text::npos;}
        else ok=v.find(L"://")!=Text::npos;
        if(!ok){MessageBoxW(h,e->oid?L"Type an object identifier: digits separated by periods, such as 1.3.6.1.5.5.7.3.1.":L"Type a URL, such as http://example.com/ca.crt.",e->caption,MB_ICONWARNING);return TRUE;}
        *e->value=v;EndDialog(h,IDOK);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;}
bool entryDialog(HWND owner,const wchar_t* caption,const wchar_t* prompt,Text& value,bool oid){Entry e{caption,prompt,&value,oid};
    return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(168),owner,entryProc,reinterpret_cast<LPARAM>(&e))==IDOK;}
// Cross-Certificates (165), OCSP (166), Extended Validation (167): lists on the certificate's CERT_CROSS_CERT_DIST_POINTS (download URLs),
// CERT_CA_OCSP_AUTHORITY_INFO_ACCESS (OCSP responder URLs, with CERT_CA_DISABLE_CRL for the Disable CRL box: both are what certmgr.msc writes) and
// CERT_ROOT_PROGRAM_CERT_POLICIES (EV policy OIDs) properties. crypt32 encodes the last
// two; the cross certificate distribution points (a SEQUENCE of GeneralNames of URLs) are coded here.
std::vector<BYTE> derLen(size_t n){std::vector<BYTE> v;if(n<128){v.push_back(BYTE(n));return v;}std::vector<BYTE> d;while(n){d.insert(d.begin(),BYTE(n&0xff));n>>=8;}v.push_back(BYTE(0x80|d.size()));v.insert(v.end(),d.begin(),d.end());return v;}
void derPut(std::vector<BYTE>& out,BYTE tag,const std::vector<BYTE>& body){out.push_back(tag);auto l=derLen(body.size());out.insert(out.end(),l.begin(),l.end());out.insert(out.end(),body.begin(),body.end());}
bool derGet(const BYTE* p,size_t n,size_t& at,BYTE& tag,size_t& len,size_t& body){if(at+2>n)return false;tag=p[at];size_t i=at+1;len=p[i++];
    if(len&0x80){size_t k=len&0x7f;if(k==0||k>4||i+k>n)return false;len=0;while(k--)len=(len<<8)|p[i++];}if(i+len>n)return false;body=i;at=i+len;return true;}
std::vector<Text> crossPoints(const std::vector<BYTE>& blob){std::vector<Text> urls;const BYTE* p=blob.data();size_t at=0,len=0,body=0;BYTE tag=0;
    if(!derGet(p,blob.size(),at,tag,len,body)||tag!=0x30)return urls;size_t end=at;at=body;
    size_t names=at;if(derGet(p,end,at,tag,len,body)&&tag==0x02)names=at; // the optional syncDeltaTime INTEGER comes first
    at=names;if(!derGet(p,end,at,tag,len,body)||tag!=0x30)return urls;size_t namesEnd=at;at=body; // SEQUENCE OF GeneralNames
    while(at<namesEnd&&derGet(p,namesEnd,at,tag,len,body)){if(tag!=0x30)continue;size_t gEnd=at,g=body;
        while(g<gEnd&&derGet(p,gEnd,g,tag,len,body))if(tag==0x86)urls.emplace_back(reinterpret_cast<const char*>(p+body),reinterpret_cast<const char*>(p+body+len));}
    return urls;}
std::vector<BYTE> crossPointsBlob(const std::vector<Text>& urls){std::vector<BYTE> names;
    for(auto& u:urls){std::vector<BYTE> gn;std::string a(u.begin(),u.end());derPut(gn,0x86,std::vector<BYTE>(a.begin(),a.end()));derPut(names,0x30,gn);}
    std::vector<BYTE> seq,out;derPut(seq,0x30,names);derPut(out,0x30,seq);return out;}
std::vector<BYTE> propertyBlob(PCCERT_CONTEXT c,DWORD id){DWORD n=0;if(!CertGetCertificateContextProperty(c,id,nullptr,&n)||!n)return {};std::vector<BYTE> v(n);if(!CertGetCertificateContextProperty(c,id,v.data(),&n))return {};v.resize(n);return v;}
std::vector<Text> ocspUrls(const std::vector<BYTE>& blob){std::vector<Text> urls;if(blob.empty())return urls;PCERT_AUTHORITY_INFO_ACCESS info=nullptr;DWORD n=0;
    if(!CryptDecodeObjectEx(X509_ASN_ENCODING,X509_AUTHORITY_INFO_ACCESS,blob.data(),DWORD(blob.size()),CRYPT_DECODE_ALLOC_FLAG,nullptr,&info,&n)||!info)return urls;
    for(DWORD i=0;i<info->cAccDescr;++i){auto& d=info->rgAccDescr[i];if(d.pszAccessMethod&&!strcmp(d.pszAccessMethod,szOID_PKIX_OCSP)&&d.AccessLocation.dwAltNameChoice==CERT_ALT_NAME_URL&&d.AccessLocation.pwszURL)urls.push_back(d.AccessLocation.pwszURL);}
    LocalFree(info);return urls;}
std::vector<BYTE> ocspBlob(const std::vector<Text>& urls){std::vector<CERT_ACCESS_DESCRIPTION> d(urls.size());
    for(size_t i=0;i<urls.size();++i){d[i].pszAccessMethod=const_cast<LPSTR>(szOID_PKIX_OCSP);d[i].AccessLocation.dwAltNameChoice=CERT_ALT_NAME_URL;d[i].AccessLocation.pwszURL=const_cast<LPWSTR>(urls[i].c_str());}
    CERT_AUTHORITY_INFO_ACCESS info{DWORD(d.size()),d.data()};DWORD n=0;BYTE* out=nullptr;
    wincheck(CryptEncodeObjectEx(X509_ASN_ENCODING,X509_AUTHORITY_INFO_ACCESS,&info,CRYPT_ENCODE_ALLOC_FLAG,nullptr,&out,&n)!=FALSE,L"Encode OCSP locations");std::vector<BYTE> v(out,out+n);LocalFree(out);return v;}
std::vector<Text> evPolicies(const std::vector<BYTE>& blob){std::vector<Text> oids;if(blob.empty())return oids;PCERT_POLICIES_INFO info=nullptr;DWORD n=0;
    if(!CryptDecodeObjectEx(X509_ASN_ENCODING,X509_CERT_POLICIES,blob.data(),DWORD(blob.size()),CRYPT_DECODE_ALLOC_FLAG,nullptr,&info,&n)||!info)return oids;
    for(DWORD i=0;i<info->cPolicyInfo;++i)if(auto id=info->rgPolicyInfo[i].pszPolicyIdentifier)oids.emplace_back(id,id+strlen(id));LocalFree(info);return oids;}
std::vector<BYTE> evBlob(const std::vector<Text>& oids){std::vector<std::string> ids;for(auto& o:oids)ids.emplace_back(o.begin(),o.end());std::vector<CERT_POLICY_INFO> pi(ids.size());
    for(size_t i=0;i<ids.size();++i)pi[i].pszPolicyIdentifier=const_cast<LPSTR>(ids[i].c_str());CERT_POLICIES_INFO info{DWORD(pi.size()),pi.data()};DWORD n=0;BYTE* out=nullptr;
    wincheck(CryptEncodeObjectEx(X509_ASN_ENCODING,X509_CERT_POLICIES,&info,CRYPT_ENCODE_ALLOC_FLAG,nullptr,&out,&n)!=FALSE,L"Encode certificate policies");std::vector<BYTE> v(out,out+n);LocalFree(out);return v;}
struct ListPage{Props* p;int page;std::vector<Text> items;bool crlOff=false;}; // page: 165 cross-certificates, 166 OCSP, 167 extended validation
DWORD pageProperty(int page){return page==165?CERT_CROSS_CERT_DIST_POINTS_PROP_ID:page==166?CERT_CA_OCSP_AUTHORITY_INFO_ACCESS_PROP_ID:CERT_ROOT_PROGRAM_CERT_POLICIES_PROP_ID;}
void fillListPage(HWND h,ListPage& lp){HWND box=GetDlgItem(h,61);SendMessageW(box,LB_RESETCONTENT,0,0);for(auto& t:lp.items)SendMessageW(box,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(t.c_str()));
    EnableWindow(GetDlgItem(h,64),SendMessageW(box,LB_GETCURSEL,0,0)!=LB_ERR);}
bool validEntry(HWND h,Text& v,bool oid,const wchar_t* caption){while(!v.empty()&&iswspace(v.back()))v.pop_back();size_t b=0;while(b<v.size()&&iswspace(v[b]))++b;v=v.substr(b);
    bool ok=!v.empty();if(oid){for(wchar_t ch:v)if(!(iswdigit(ch)||ch==L'.'))ok=false;if(ok)ok=v.front()!=L'.'&&v.back()!=L'.'&&v.find(L"..")==Text::npos;}else ok=v.find(L"://")!=Text::npos;
    if(!ok)MessageBoxW(h,oid?L"Type an object identifier: digits separated by periods, such as 2.16.840.1.114412.2.1.":L"Type a URL, such as http://example.com/ca.crt.",caption,MB_ICONWARNING);return ok;}
INT_PTR CALLBACK listPageProc(HWND h,UINT m,WPARAM w,LPARAM l){auto lp=reinterpret_cast<ListPage*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){lp=reinterpret_cast<ListPage*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<LONG_PTR>(lp));
        try{Store s{open(*lp->p->t,lp->p->row->type,false)};Cert c{byHash(s.h,lp->p->row->identity)};auto blob=propertyBlob(c.p,pageProperty(lp->page));
            lp->items=lp->page==165?crossPoints(blob):lp->page==166?ocspUrls(blob):evPolicies(blob);
            if(lp->page==166){auto off=propertyBlob(c.p,CERT_CA_DISABLE_CRL_PROP_ID);lp->crlOff=!off.empty()&&(off.size()<4||*reinterpret_cast<const DWORD*>(off.data())!=0);CheckDlgButton(h,66,lp->crlOff?BST_CHECKED:BST_UNCHECKED);}}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);}fillListPage(h,*lp);
        if(lp->p->readOnly)for(int id:{61,62,64,65,66})EnableWindow(GetDlgItem(h,id),FALSE);return TRUE;} // R: the page shows and does not write
    if(m==WM_COMMAND){int id=LOWORD(w);HWND box=GetDlgItem(h,61);int sel=int(SendMessageW(box,LB_GETCURSEL,0,0));bool oid=lp->page==167;
        if(id==61&&HIWORD(w)==LBN_SELCHANGE){EnableWindow(GetDlgItem(h,64),sel>=0);return TRUE;}
        if(id==66){lp->crlOff=IsDlgButtonChecked(h,66)==BST_CHECKED;PropSheet_Changed(GetParent(h),h);return TRUE;}
        if(id==62){wchar_t buf[1024]{};GetDlgItemTextW(h,65,buf,1024);Text v=buf;if(!validEntry(h,v,oid,oid?L"Add OID":L"Add URL"))return TRUE;
            if(std::find(lp->items.begin(),lp->items.end(),v)==lp->items.end()){lp->items.push_back(v);fillListPage(h,*lp);PropSheet_Changed(GetParent(h),h);}SetDlgItemTextW(h,65,L"");return TRUE;}
        if(id==64&&sel>=0&&size_t(sel)<lp->items.size()){lp->items.erase(lp->items.begin()+sel);fillListPage(h,*lp);PropSheet_Changed(GetParent(h),h);return TRUE;}}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY&&lp->p->readOnly){SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;}
    if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(l)->code==PSN_APPLY){try{Store s{open(*lp->p->t,lp->p->row->type,true)};Cert c{byHash(s.h,lp->p->row->identity)};DWORD id=pageProperty(lp->page);
            if(lp->items.empty())CertSetCertificateContextProperty(c.p,id,0,nullptr);
            else{auto blob=lp->page==165?crossPointsBlob(lp->items):lp->page==166?ocspBlob(lp->items):evBlob(lp->items);CRYPT_DATA_BLOB d{DWORD(blob.size()),blob.data()};wincheck(CertSetCertificateContextProperty(c.p,id,0,&d)!=FALSE,L"Set certificate property");}
            if(lp->page==166){DWORD on=1;CRYPT_DATA_BLOB d{sizeof on,reinterpret_cast<BYTE*>(&on)};wincheck(CertSetCertificateContextProperty(c.p,CERT_CA_DISABLE_CRL_PROP_ID,0,lp->crlOff?&d:nullptr)!=FALSE,L"Set certificate property");} // unchecked = no property, as Windows leaves it
            wincheck(CertControlStore(s.h,CERT_STORE_CTRL_COMMIT_FORCE_FLAG,CERT_STORE_CTRL_COMMIT,nullptr)!=FALSE,L"Write the certificate store");lp->p->changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID);}return TRUE;}
    return FALSE;}
void fillPurposes(HWND list,Props& p,PCCERT_CONTEXT cert,const std::vector<std::string>& enabled,bool only){
    ListView_DeleteAllItems(list);p.oids.clear();bool found=false;auto ext=usages(cert,CERT_FIND_EXT_ONLY_ENHKEY_USAGE_FLAG,found);
    static const char* common[]={"1.3.6.1.5.5.7.3.1","1.3.6.1.5.5.7.3.2","1.3.6.1.5.5.7.3.3","1.3.6.1.5.5.7.3.4","1.3.6.1.5.5.7.3.8","1.3.6.1.4.1.311.10.3.1","1.3.6.1.4.1.311.10.3.2",
        "1.3.6.1.4.1.311.10.3.4","1.3.6.1.4.1.311.10.3.4.1","1.3.6.1.5.5.7.3.5","1.3.6.1.5.5.7.3.6","1.3.6.1.5.5.7.3.7","1.3.6.1.4.1.311.20.2.2","1.3.6.1.4.1.311.10.3.12","1.3.6.1.4.1.311.10.3.11",
        "1.3.6.1.4.1.311.10.3.13","1.3.6.1.4.1.311.10.3.10","1.3.6.1.4.1.311.10.3.9","1.3.6.1.4.1.311.10.3.5","1.3.6.1.4.1.311.10.3.7","1.3.6.1.4.1.311.10.3.6","1.3.6.1.5.5.7.3.9"};
    if(found&&!ext.empty())p.oids=ext;else for(auto o:common)p.oids.emplace_back(o); // no usage extension: every purpose, as Windows lists them
    for(size_t i=0;i<p.oids.size();++i){Text name=oidName(p.oids[i].c_str(),CRYPT_ENHKEY_USAGE_OID_GROUP_ID);LVITEMW it{LVIF_TEXT};it.iItem=int(i);it.pszText=name.data();ListView_InsertItem(list,&it);
        bool on=!only||std::find(enabled.begin(),enabled.end(),p.oids[i])!=enabled.end();ListView_SetCheckState(list,int(i),on);}}
INT_PTR CALLBACK generalProc(HWND h,UINT m,WPARAM w,LPARAM l){auto p=reinterpret_cast<Props*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){p=reinterpret_cast<Props*>(reinterpret_cast<PROPSHEETPAGEW*>(l)->lParam);SetWindowLongPtrW(h,DWLP_USER,reinterpret_cast<LONG_PTR>(p));
        HWND list=GetDlgItem(h,75);ListView_SetExtendedListViewStyle(list,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);LVCOLUMNW col{LVCF_WIDTH};col.cx=400;ListView_InsertColumn(list,0,&col);
        try{Store s{open(*p->t,p->row->type,false)};Cert c{byHash(s.h,p->row->identity)};
            SetDlgItemTextW(h,70,property(c.p,CERT_FRIENDLY_NAME_PROP_ID).c_str());SetDlgItemTextW(h,71,property(c.p,CERT_DESCRIPTION_PROP_ID).c_str());
            bool found=false;auto prop=usages(c.p,CERT_FIND_PROP_ONLY_ENHKEY_USAGE_FLAG,found);int radio=!found?72:prop.empty()?73:74;CheckRadioButton(h,72,74,radio);
            fillPurposes(list,*p,c.p,prop,radio==74);EnableWindow(list,radio==74);EnableWindow(GetDlgItem(h,76),radio==74);
            if(p->readOnly)for(int id:{72,73,74,75,76})EnableWindow(GetDlgItem(h,id),FALSE);}
        catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)>=72&&LOWORD(w)<=74){EnableWindow(GetDlgItem(h,75),LOWORD(w)==74);EnableWindow(GetDlgItem(h,76),LOWORD(w)==74);PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==76){Text oid;if(!entryDialog(h,L"Add Purpose",L"Add the object identifier (OID) for the certificate purpose you want to add:",oid,true))return TRUE;
        std::string id(oid.begin(),oid.end());if(std::find(p->oids.begin(),p->oids.end(),id)!=p->oids.end())return TRUE;p->oids.push_back(id);HWND list=GetDlgItem(h,75);
        Text name=oidName(id.c_str(),CRYPT_ENHKEY_USAGE_OID_GROUP_ID);LVITEMW it{LVIF_TEXT};it.iItem=int(p->oids.size()-1);it.pszText=name.data();ListView_InsertItem(list,&it);ListView_SetCheckState(list,it.iItem,TRUE);PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_COMMAND&&(LOWORD(w)==70||LOWORD(w)==71)&&HIWORD(w)==EN_CHANGE){PropSheet_Changed(GetParent(h),h);return TRUE;}
    if(m==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);
        if(n->idFrom==75&&n->code==LVN_ITEMCHANGED){auto c=reinterpret_cast<NMLISTVIEW*>(l);if((c->uChanged&LVIF_STATE)&&((c->uNewState^c->uOldState)&LVIS_STATEIMAGEMASK))PropSheet_Changed(GetParent(h),h);return TRUE;}
        if(n->code==PSN_APPLY&&p->readOnly){SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);return TRUE;} // nothing is written for an R certificate, as on Windows
        if(n->code==PSN_APPLY){try{Store s{open(*p->t,p->row->type,true)};Cert c{byHash(s.h,p->row->identity)};wchar_t a[256]{},b[1024]{};GetDlgItemTextW(h,70,a,256);GetDlgItemTextW(h,71,b,1024);
                setProperty(c.p,CERT_FRIENDLY_NAME_PROP_ID,a);setProperty(c.p,CERT_DESCRIPTION_PROP_ID,b);
                if(IsDlgButtonChecked(h,72)==BST_CHECKED)CertSetCertificateContextProperty(c.p,CERT_ENHKEY_USAGE_PROP_ID,0,nullptr); // every purpose: no property
                else{std::vector<LPSTR> ids;HWND list=GetDlgItem(h,75);
                    if(IsDlgButtonChecked(h,74)==BST_CHECKED)for(size_t i=0;i<p->oids.size();++i)if(ListView_GetCheckState(list,int(i)))ids.push_back(const_cast<LPSTR>(p->oids[i].c_str()));
                    CERT_ENHKEY_USAGE usage{DWORD(ids.size()),ids.empty()?nullptr:ids.data()};wincheck(CertSetEnhancedKeyUsage(c.p,&usage)!=FALSE,L"Set certificate purposes");}
                wincheck(CertControlStore(s.h,CERT_STORE_CTRL_COMMIT_FORCE_FLAG,CERT_STORE_CTRL_COMMIT,nullptr)!=FALSE,L"Write the certificate store");p->changed=true;SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_NOERROR);} // the registry store writes only when told
            catch(const Failure& f){MessageBoxW(h,describe(f).c_str(),L"Certificates",MB_ICONERROR);SetWindowLongPtrW(h,DWLP_MSGRESULT,PSNRET_INVALID);}return TRUE;}}
    return FALSE;}
}
bool propertiesDialog(HWND owner,const Target& t,const Row& row){if(row.type.rfind(L"crl:",0)==0)return false;Props p{&t,&row};p.readOnly=row.cells.size()>5&&row.cells[5]==L"R";ListPage lists[3]={{&p,165,{}},{&p,166,{}},{&p,167,{}}};
    PROPSHEETPAGEW pages[4]{};for(int i=0;i<4;++i){auto& page=pages[i];page.dwSize=sizeof(page);page.dwFlags=PSP_DEFAULT;page.hInstance=GetModuleHandleW(nullptr);page.pszTemplate=MAKEINTRESOURCEW(i==0?162:164+i);
        page.pfnDlgProc=i==0?generalProc:listPageProc;page.lParam=reinterpret_cast<LPARAM>(i==0?static_cast<void*>(&p):static_cast<void*>(&lists[i-1]));}
    PROPSHEETHEADERW sheet{sizeof(sheet)};sheet.dwFlags=PSH_PROPSHEETPAGE;sheet.hwndParent=owner;sheet.hInstance=pages[0].hInstance;
    Text title=(row.cells.empty()?row.name:row.cells[0])+L" Properties";sheet.pszCaption=title.c_str();sheet.nPages=4;sheet.ppsp=pages;PropertySheetW(&sheet);return p.changed;}
// Find Certificates (161, menu 164): Find in (a store or all), Contains, Look in Field (Issued To, Issued By, MD5 hash, SHA1 hash, Serial Number).
// As on Windows the dialog opens with the search controls only; the results list and the status bar appear below them at the first Find Now,
// the dialog grows to hold them and can be resized from then on. File / Edit / View act on the selected result.
namespace {
struct Find{const Target* t;std::vector<Row> results;bool expanded=false;int top=0;};
void placeResults(HWND h,Find& f){if(!f.expanded)return;RECT rc;GetClientRect(h,&rc);HWND list=GetDlgItem(h,86),bar=GetDlgItem(h,87);SendMessageW(bar,WM_SIZE,0,0);RECT br;GetWindowRect(bar,&br);
    RECT m{7,7,0,0};MapDialogRect(h,&m);LONG w=rc.right-2*m.left,hh=rc.bottom-(br.bottom-br.top)-m.top-f.top;SetWindowPos(list,nullptr,m.left,f.top,w>0?w:0,hh>0?hh:0,SWP_NOZORDER);}
void expandResults(HWND h,Find& f){if(f.expanded)return;f.expanded=true;RECT d{7,128,278,268};MapDialogRect(h,&d);f.top=d.top; // the list's place in the template, below the search controls
    HWND bar=GetDlgItem(h,87);SendMessageW(bar,WM_SIZE,0,0);RECT br;GetWindowRect(bar,&br);RECT rc;GetClientRect(h,&rc);
    RECT w{0,0,rc.right,d.bottom+(br.bottom-br.top)+4};AdjustWindowRectEx(&w,DWORD(GetWindowLongPtrW(h,GWL_STYLE)),TRUE,DWORD(GetWindowLongPtrW(h,GWL_EXSTYLE)));
    SetWindowPos(h,nullptr,0,0,w.right-w.left,w.bottom-w.top,SWP_NOMOVE|SWP_NOZORDER);ShowWindow(GetDlgItem(h,86),SW_SHOW);ShowWindow(bar,SW_SHOW);placeResults(h,f);}
void findNow(HWND h,Find& f){expandResults(h,f);HWND list=GetDlgItem(h,86);ListView_DeleteAllItems(list);f.results.clear();wchar_t text[256]{};GetDlgItemTextW(h,81,text,256);Text q=text;
    int field=ComboBox_GetCurSel(GetDlgItem(h,82)),sel=ComboBox_GetCurSel(GetDlgItem(h,80));
    auto& all=stores(f.t->machineCertificates);std::vector<const StoreInfo*> which;if(sel<=0)for(auto& s:all)which.push_back(&s);else if(size_t(sel-1)<all.size())which.push_back(&all[size_t(sel-1)]);
    auto contains=[&](const Text& s){return q.empty()||(!s.empty()&&FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,s.c_str(),int(s.size()),q.c_str(),int(q.size()),nullptr,nullptr,nullptr,0)>=0);};
    Text qhex;bool hexQuery=!q.empty();for(wchar_t ch:q){if(ch==L' '||ch==L':')continue;if(!iswxdigit(ch)){hexQuery=false;break;}qhex+=wchar_t(towlower(ch));} // hash and serial queries: hex digits, spaces and colons only
    for(auto s:which){HCERTSTORE hs=nullptr;try{hs=open(*f.t,s->system,false);}catch(const Failure&){continue;}Store store{hs};PCCERT_CONTEXT c=nullptr;Hashes ro=readOnlyCertificates(*f.t,s->system);
        while((c=CertEnumCertificatesInStore(store.h,c))!=nullptr){Row r;try{r=certificateRow(c,s->system,&ro);}catch(const Failure&){continue;}bool hit=false; // a certificate without a hash is skipped; the enumeration frees c
            if(field==0)hit=contains(r.cells[0]);else if(field==1)hit=contains(r.cells[1]);
            else if(field==2||field==3){BYTE buf[20]{};DWORD n=20;if(CertGetCertificateContextProperty(c,field==2?CERT_MD5_HASH_PROP_ID:CERT_SHA1_HASH_PROP_ID,buf,&n))hit=hexQuery&&!qhex.empty()&&hex(buf,n,false).find(qhex)!=Text::npos;}
            else{auto& sn=c->pCertInfo->SerialNumber;hit=hexQuery&&!qhex.empty()&&hex(sn.pbData,sn.cbData,true).find(qhex)!=Text::npos;}
            if(!hit)continue;f.results.push_back(r);LVITEMW it{LVIF_TEXT|LVIF_IMAGE};it.iItem=int(f.results.size()-1);it.pszText=r.cells[0].data();it.iImage=0;ListView_InsertItem(list,&it);
            for(size_t k=1;k<r.cells.size();++k)ListView_SetItemText(list,it.iItem,int(k),r.cells[k].data());
            Text store_=storeTitle(s->system,f.t->machineCertificates);ListView_SetItemText(list,it.iItem,int(r.cells.size()),store_.data());}}
    Text found=std::to_wstring(f.results.size())+L" Certificates Found";SendMessageW(GetDlgItem(h,87),SB_SETTEXTW,0,reinterpret_cast<LPARAM>(found.c_str()));}
int focusedResult(HWND h,const Find& f){int i=ListView_GetNextItem(GetDlgItem(h,86),-1,LVNI_SELECTED);return i>=0&&size_t(i)<f.results.size()?i:-1;}
INT_PTR CALLBACK findProc(HWND h,UINT m,WPARAM w,LPARAM l){auto f=reinterpret_cast<Find*>(GetWindowLongPtrW(h,DWLP_USER));
    if(m==WM_INITDIALOG){SetWindowLongPtrW(h,DWLP_USER,l);f=reinterpret_cast<Find*>(l);HWND in=GetDlgItem(h,80);ComboBox_AddString(in,L"All certificate stores");
        for(auto& s:stores(f->t->machineCertificates))ComboBox_AddString(in,s.title);ComboBox_SetCurSel(in,0);
        HWND field=GetDlgItem(h,82);for(auto t:{L"Issued To",L"Issued By",L"MD5 hash",L"SHA1 hash",L"Serial Number"})ComboBox_AddString(field,t);ComboBox_SetCurSel(field,0);
        HWND list=GetDlgItem(h,86);ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT);int k=0;
        static HIMAGELIST il=nullptr;if(!il&&(il=ImageList_Create(16,16,ILC_COLOR32|ILC_MASK,1,1))!=nullptr)if(HICON ic=icon(0,16)){ImageList_AddIcon(il,ic);DestroyIcon(ic);}
        if(il)ListView_SetImageList(list,il,LVSIL_SMALL);static HICON fi=findIcon();if(fi)SendDlgItemMessageW(h,88,STM_SETICON,reinterpret_cast<WPARAM>(fi),0);
        for(auto c:{L"Issued To",L"Issued By",L"Expiration Date",L"Intended Purposes",L"Friendly Name",L"Status",L"Certificate Template",L"Store"}){LVCOLUMNW col{LVCF_WIDTH|LVCF_TEXT};col.cx=k==2?80:k==5?50:140;col.pszText=const_cast<LPWSTR>(c);ListView_InsertColumn(list,k++,&col);}
        CheckMenuRadioItem(GetMenu(h),106,109,109,MF_BYCOMMAND);SetFocus(GetDlgItem(h,81));return FALSE;} // Contains has the focus, as on Windows
    if(m==WM_SIZE){placeResults(h,*f);return TRUE;}
    if(m==WM_INITMENUPOPUP){bool sel=focusedResult(h,*f)>=0;for(int id:{100,101,102,103})EnableMenuItem(GetMenu(h),UINT(id),MF_BYCOMMAND|(sel?MF_ENABLED:MF_GRAYED));return TRUE;}
    if(m==WM_COMMAND){int id=LOWORD(w);int i=focusedResult(h,*f);const Row* row=i>=0?&f->results[size_t(i)]:nullptr;
        try{if(id==83||id==IDOK){findNow(h,*f);return TRUE;}
            if(id==85){SetDlgItemTextW(h,81,L"");ComboBox_SetCurSel(GetDlgItem(h,80),0);ComboBox_SetCurSel(GetDlgItem(h,82),0);ListView_DeleteAllItems(GetDlgItem(h,86));f->results.clear();SendMessageW(GetDlgItem(h,87),SB_SETTEXTW,0,reinterpret_cast<LPARAM>(L""));return TRUE;}
            if(id==100&&row){openCertificate(h,*f->t,*row);return TRUE;}if(id==101&&row){exportWizard(h,*f->t,*row);return TRUE;}
            if(id==102&&row){if(deleteCertificate(h,*f->t,*row))findNow(h,*f);return TRUE;}if(id==103&&row){if(propertiesDialog(h,*f->t,*row))findNow(h,*f);return TRUE;}
            if(id==105){ListView_SetItemState(GetDlgItem(h,86),-1,LVIS_SELECTED,LVIS_SELECTED);return TRUE;}
            if(id==104){HWND list=GetDlgItem(h,86);for(int k=0,n=ListView_GetItemCount(list);k<n;++k)ListView_SetItemState(list,k,ListView_GetItemState(list,k,LVIS_SELECTED)?0:LVIS_SELECTED,LVIS_SELECTED);return TRUE;}
            if(id>=106&&id<=109){HWND list=GetDlgItem(h,86);SetWindowLongPtrW(list,GWL_STYLE,(GetWindowLongPtrW(list,GWL_STYLE)&~LONG_PTR(LVS_TYPEMASK))|LONG_PTR(id==106?LVS_ICON:id==107?LVS_SMALLICON:id==108?LVS_LIST:LVS_REPORT));CheckMenuRadioItem(GetMenu(h),106,109,UINT(id),MF_BYCOMMAND);return TRUE;}
            if(id==110){compmgmt::helpTopics(h,L"Certificates");return TRUE;}}
        catch(const Failure& e){MessageBoxW(h,describe(e).c_str(),L"Find Certificates",MB_ICONERROR);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}}
    if(m==WM_NOTIFY){auto n=reinterpret_cast<NMHDR*>(l);if(n->idFrom==86&&(n->code==NM_DBLCLK||n->code==NM_RETURN)){int i=focusedResult(h,*f);
        if(i>=0)try{openCertificate(h,*f->t,f->results[size_t(i)]);}catch(const Failure& e){MessageBoxW(h,describe(e).c_str(),L"Find Certificates",MB_ICONERROR);}return TRUE;}}
    if(m==WM_CLOSE){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;}
// View Options (163): Logical certificate stores (the Windows tree); Archived certificates
INT_PTR CALLBACK viewProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){CheckRadioButton(h,90,91,91);CheckDlgButton(h,93,l?BST_CHECKED:BST_UNCHECKED);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){EndDialog(h,IsDlgButtonChecked(h,93)==BST_CHECKED?2:1);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,0);return TRUE;}return FALSE;}
}
void findDialog(HWND owner,const Target& t){Find f{&t};DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(161),owner,findProc,reinterpret_cast<LPARAM>(&f));}
bool viewOptionsDialog(HWND owner,Target& t){auto r=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(163),owner,viewProc,t.certArchived?1:0);
    if(r<=0)return false;bool archived=r==2;if(archived==t.certArchived)return false;t.certArchived=archived;return true;}
}
