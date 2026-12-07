#include "console.hpp"
#include <gpedit.h>
#include <wrl/client.h>
#include <charconv>
namespace orosi {
namespace{
struct Key{HKEY h{};~Key(){if(h)RegCloseKey(h);}};
void check(LSTATUS s,const wchar_t* where){if(s!=ERROR_SUCCESS)throw Failure{where,DWORD(s),false};}
struct Policy{
    Microsoft::WRL::ComPtr<IGroupPolicyObject> object;Key root;
    Policy(const Target& t,bool machine,bool write){
        checked(CoCreateInstance(CLSID_GroupPolicyObject,nullptr,CLSCTX_INPROC_SERVER,IID_IGroupPolicyObject,reinterpret_cast<void**>(object.GetAddressOf())),L"Create Group Policy object");
        DWORD options=GPO_OPEN_LOAD_REGISTRY|(write?0:GPO_OPEN_READ_ONLY);Text remote=L"\\\\"+t.machine;
        checked(t.machine.empty()?object->OpenLocalMachineGPO(options):object->OpenRemoteMachineGPO(remote.data(),options),L"Load policy registry");
        checked(object->GetRegistryKey(machine?GPO_SECTION_MACHINE:GPO_SECTION_USER,&root.h),L"Read policy root");
    }
};
struct Value{bool exists=false;DWORD type=0;std::vector<BYTE> bytes;};
Value read(HKEY root,const Text& key,const Text& name){
    Value v;DWORD n=0;auto e=RegGetValueW(root,key.c_str(),name.c_str(),RRF_RT_ANY|RRF_NOEXPAND,&v.type,nullptr,&n);
    if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND)return v;check(e,L"Read policy type");
    if(n>65536)throw Failure{L"Policy value exceeds size limit",ERROR_MORE_DATA,false};
    v.bytes.resize(n+sizeof(wchar_t));n=DWORD(v.bytes.size());check(RegGetValueW(root,key.c_str(),name.c_str(),RRF_RT_ANY|RRF_NOEXPAND,&v.type,v.bytes.data(),&n),L"Read policy value");v.bytes.resize(n);v.exists=true;return v;
}
struct Model{Target target;bool machine;};
Text control(HWND h,int id){auto c=GetDlgItem(h,id);int n=GetWindowTextLengthW(c);Text text(n+1,L'\0');text.resize(GetWindowTextW(c,text.data(),int(text.size())));return text;}
void commit(HWND h,Model& model){
    Text key=control(h,100),name=control(h,101),input=control(h,103);
    if(key.size()<17||_wcsnicmp(key.c_str(),L"Software\\Policies\\",18)||key.back()==L'\\'||key.find(L"\\\\")!=Text::npos||name.empty()||name.starts_with(L"**"))
        throw Failure{L"Enter a subkey under Software\\Policies and a named value",ERROR_INVALID_PARAMETER,false};
    auto kind=SendDlgItemMessageW(h,102,CB_GETCURSEL,0,0);if(kind<0||kind>2)throw Failure{L"Select a policy type",ERROR_INVALID_DATA,false};
    Value next;next.exists=kind!=2;
    if(kind==0){next.type=REG_SZ;auto p=reinterpret_cast<const BYTE*>(input.c_str());next.bytes.assign(p,p+(input.size()+1)*sizeof(wchar_t));}
    if(kind==1){auto n=parsePolicyNumber(input);next.type=REG_DWORD;next.bytes.resize(sizeof(n));memcpy(next.bytes.data(),&n,sizeof(n));}
    Policy policy(model.target,model.machine,true);auto original=read(policy.root.h,key,name);
    if(next.exists==original.exists&&next.type==original.type&&next.bytes==original.bytes){EndDialog(h,IDOK);return;}
    if(original.exists&&original.type!=REG_DWORD&&original.type!=REG_SZ)throw Failure{L"Only string and DWORD policies can be edited here",ERROR_NOT_SUPPORTED,false};
    Text before=L"(not configured)";if(original.exists){
        if(original.type==REG_SZ)before=Text(reinterpret_cast<const wchar_t*>(original.bytes.data()),original.bytes.size()/sizeof(wchar_t));else if(original.bytes.size()==4){DWORD n;memcpy(&n,original.bytes.data(),4);before=std::to_wstring(n);}
        while(!before.empty()&&!before.back())before.pop_back();}
    Text question=(model.machine?Text(L"Machine"):Text(L"User"))+L" policy on "+(model.target.machine.empty()?L"local computer":model.target.machine)+L"\r\n"+key+L"\\"+name+L"\r\nCurrent: "+before+L"\r\nProposed: "+(next.exists?input:L"(remove policy)");
    if(MessageBoxW(h,question.c_str(),L"Commit policy change?",MB_ICONQUESTION|MB_YESNO|MB_DEFBUTTON2)!=IDYES)return;
    auto current=read(policy.root.h,key,name);if(original.type!=current.type||original.exists!=current.exists||original.bytes!=current.bytes)throw Failure{L"Policy changed before commit",ERROR_REVISION_MISMATCH,false};
    Key sub;check(RegCreateKeyExW(policy.root.h,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&sub.h,nullptr),L"Open policy subkey");
    auto apply=[&](const Value& v){return v.exists?RegSetValueExW(sub.h,name.c_str(),0,v.type,v.bytes.data(),DWORD(v.bytes.size())):RegDeleteValueW(sub.h,name.c_str());};
    check(apply(next),L"Set policy value");
    GUID extension=REGISTRY_EXTENSION_GUID,tool={0x85b5033d,0x3987,0x4bcd,{0x88,0xa3,0x7e,0x4b,0x35,0x23,0xc9,0xe0}};
    auto hr=policy.object->Save(model.machine,TRUE,&extension,&tool);
    if(FAILED(hr)){auto restore=apply(original);if(restore!=ERROR_SUCCESS)throw Failure{L"Policy save and rollback failed",DWORD(restore),false};checked(hr,L"Commit policy to persistent store");}
    EndDialog(h,IDOK);
}
INT_PTR CALLBACK editor(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_INITDIALOG){auto p=reinterpret_cast<Model*>(l);SetWindowLongPtrW(h,DWLP_USER,l);SetWindowTextW(h,p->machine?L"Machine registry policy":L"User registry policy");SetDlgItemTextW(h,100,L"Software\\Policies\\");
        for(auto label:{L"String",L"DWORD (decimal)",L"Remove policy value"})SendDlgItemMessageW(h,102,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(h,102,CB_SETCURSEL,0,0);for(int i:{100,101,103})SendDlgItemMessageW(h,i,EM_SETLIMITTEXT,i==101?256:1024,0);return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDOK){try{commit(h,*reinterpret_cast<Model*>(GetWindowLongPtrW(h,DWLP_USER)));}catch(const Failure& e){MessageBoxW(h,describe(e).c_str(),L"Registry policy",MB_ICONERROR);}catch(...){MessageBoxW(h,L"Insufficient resources.",L"Registry policy",MB_ICONERROR);}return TRUE;}
    if(m==WM_COMMAND&&LOWORD(w)==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;
}
}
DWORD parsePolicyNumber(const Text& s){if(s.empty()||s.size()>10||s.find_first_not_of(L"0123456789")!=Text::npos)throw Failure{L"Expected unsigned decimal DWORD",ERROR_INVALID_DATA,false};
    unsigned long long value=std::stoull(s);if(value>MAXDWORD)throw Failure{L"DWORD value out of range",ERROR_ARITHMETIC_OVERFLOW,false};return DWORD(value);}
void editRegistryPolicy(HWND h,const Target& t,bool machine){Model model{t,machine};if(DialogBoxParamW(nullptr,MAKEINTRESOURCEW(9),h,editor,reinterpret_cast<LPARAM>(&model))==-1)wincheck(false,L"Open policy editor");}
}