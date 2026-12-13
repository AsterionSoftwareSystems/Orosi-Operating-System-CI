// Group Policy Editor: Filter Options (Action > Filter Options...) and the row predicate it drives.
#include "gp_dialogs.hpp"
#include "admx.hpp"
#include <commctrl.h>
#include <windowsx.h>
#include <algorithm>
namespace orosi {
namespace {
Text text(HWND c){int n=GetWindowTextLengthW(c);Text t(size_t(n)+1,L'\0');t.resize(size_t(GetWindowTextW(c,t.data(),n+1)));return t;}
bool contains(const Text& hay,const Text& needle){return !needle.empty()&&!hay.empty()&&FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,hay.c_str(),int(hay.size()),needle.c_str(),int(needle.size()),nullptr,nullptr,nullptr,0)>=0;}
std::vector<Text> words(const Text& s){std::vector<Text> out;size_t i=0;while(i<s.size()){while(i<s.size()&&iswspace(s[i]))++i;size_t j=i;while(j<s.size()&&!iswspace(s[j]))++j;if(j>i)out.push_back(s.substr(i,j-i));i=j;}return out;}
struct Model{PolicyFilter* f;std::vector<Text> platforms;};
void enableGroup(HWND h,bool kw,bool req){for(int id:{1072,1073,1074,1075,1076,1077,1078})EnableWindow(GetDlgItem(h,id),kw);for(int id:{1081,1082,1083,1084,1085})EnableWindow(GetDlgItem(h,id),req);}
INT_PTR CALLBACK filterProc(HWND h,UINT msg,WPARAM w,LPARAM l){
    auto m=reinterpret_cast<Model*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    switch(msg){
    case WM_INITDIALOG:{m=reinterpret_cast<Model*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,l);auto& f=*m->f;
        HICON icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));if(icon)SendDlgItemMessageW(h,1060,STM_SETICON,reinterpret_cast<WPARAM>(icon),0);
        for(int id:{1065,1067,1069}){HWND c=GetDlgItem(h,id);for(auto s:{L"Any",L"Yes",L"No"})ComboBox_AddString(c,s);}
        ComboBox_SetCurSel(GetDlgItem(h,1065),f.managed);ComboBox_SetCurSel(GetDlgItem(h,1067),f.configured);ComboBox_SetCurSel(GetDlgItem(h,1069),f.commented);
        CheckDlgButton(h,1070,f.keyword?BST_CHECKED:BST_UNCHECKED);SetDlgItemTextW(h,1073,f.words.c_str());
        {HWND c=GetDlgItem(h,1074);for(auto s:{L"Any",L"All",L"Exact"})ComboBox_AddString(c,s);ComboBox_SetCurSel(c,f.wordMode);}
        CheckDlgButton(h,1076,f.inTitle?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,1077,f.inHelp?BST_CHECKED:BST_UNCHECKED);CheckDlgButton(h,1078,f.inComment?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(h,1079,f.requirements?BST_CHECKED:BST_UNCHECKED);
        {HWND c=GetDlgItem(h,1082);ComboBox_AddString(c,L"Include settings that match any of the selected platforms.");ComboBox_AddString(c,L"Include settings that match all of the selected platforms.");ComboBox_SetCurSel(c,f.anyPlatform?0:1);}
        HWND lv=GetDlgItem(h,1083);ListView_SetExtendedListViewStyle(lv,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT);LVCOLUMNW col{LVCF_WIDTH};col.cx=MulDiv(300,GetDpiForWindow(h),96);ListView_InsertColumn(lv,0,&col);
        int i=0;for(auto& p:m->platforms){LVITEMW it{LVIF_TEXT};it.iItem=i;it.pszText=const_cast<LPWSTR>(p.c_str());ListView_InsertItem(lv,&it);ListView_SetCheckState(lv,i,std::find(f.platforms.begin(),f.platforms.end(),p)!=f.platforms.end());++i;}
        enableGroup(h,f.keyword,f.requirements);return TRUE;}
    case WM_COMMAND:{if(!m)return FALSE;int id=LOWORD(w);auto& f=*m->f;
        if(id==1070||id==1079){enableGroup(h,IsDlgButtonChecked(h,1070)==BST_CHECKED,IsDlgButtonChecked(h,1079)==BST_CHECKED);return TRUE;}
        if(id==1084||id==1085){HWND lv=GetDlgItem(h,1083);for(int i=0;i<ListView_GetItemCount(lv);++i)ListView_SetCheckState(lv,i,id==1084);return TRUE;}
        if(id==IDOK){f.managed=ComboBox_GetCurSel(GetDlgItem(h,1065));f.configured=ComboBox_GetCurSel(GetDlgItem(h,1067));f.commented=ComboBox_GetCurSel(GetDlgItem(h,1069));
            f.keyword=IsDlgButtonChecked(h,1070)==BST_CHECKED;f.words=text(GetDlgItem(h,1073));f.wordMode=ComboBox_GetCurSel(GetDlgItem(h,1074));
            f.inTitle=IsDlgButtonChecked(h,1076)==BST_CHECKED;f.inHelp=IsDlgButtonChecked(h,1077)==BST_CHECKED;f.inComment=IsDlgButtonChecked(h,1078)==BST_CHECKED;
            f.requirements=IsDlgButtonChecked(h,1079)==BST_CHECKED;f.anyPlatform=ComboBox_GetCurSel(GetDlgItem(h,1082))!=1;
            f.platforms.clear();HWND lv=GetDlgItem(h,1083);for(int i=0;i<ListView_GetItemCount(lv);++i)if(ListView_GetCheckState(lv,i))f.platforms.push_back(m->platforms[size_t(i)]);
            f.on=true;EndDialog(h,IDOK);return TRUE;}
        if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}return FALSE;}
    }
    return FALSE;
}
}
bool showFilterOptions(HWND owner,PolicyFilter& f){
    Model m{&f,{}};try{auto defs=policyDefinitions();for(auto& [id,txt]:defs->supportedOn)if(!txt.empty()&&std::find(m.platforms.begin(),m.platforms.end(),txt)==m.platforms.end())m.platforms.push_back(txt);}catch(const Failure&){}
    std::sort(m.platforms.begin(),m.platforms.end());
    return DialogBoxParamW(nullptr,MAKEINTRESOURCEW(64),owner,filterProc,reinterpret_cast<LPARAM>(&m))==IDOK;
}
bool policyFilterMatch(const PolicyFilter& f,const Row& r){
    if(!f.on||r.cells.size()<3)return true;
    if(f.managed==2)return false; // every Administrative Templates setting is managed (policy keys)
    bool configured=r.cells[1]!=L"Not configured";if((f.configured==1&&!configured)||(f.configured==2&&configured))return false;
    bool commented=r.cells[2]==L"Yes";if((f.commented==1&&!commented)||(f.commented==2&&commented))return false;
    size_t nl=r.value.find(L'\n');Text supported=nl==Text::npos?r.value:r.value.substr(0,nl),help=nl==Text::npos?Text{}:r.value.substr(nl+1);
    if(f.keyword){Text scope;if(f.inTitle)scope+=r.cells[0]+L"\n";if(f.inHelp)scope+=help+L"\n";if(f.inComment)scope+=r.type.empty()?Text{}:Text{}; // comment text is not on the row; the Yes/No cell is
        auto ws=f.wordMode==2?std::vector<Text>{f.words}:words(f.words);if(!ws.empty()){bool any=false,all=true;for(auto& wd:ws){bool hit=contains(scope,wd);any=any||hit;all=all&&hit;}if(f.wordMode==1?!all:!any)return false;}}
    if(f.requirements&&!f.platforms.empty()){bool hit=std::find(f.platforms.begin(),f.platforms.end(),supported)!=f.platforms.end();if(!hit)return false;}
    return true;
}
}
