#include "msc_state.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace orosi;
int wmain(int argc,wchar_t** argv){
    if(argc!=2&&argc!=3)return 1;HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(init))return 1;
    int result=0;
    try{
        auto dir=std::filesystem::path(argv[1]);bool machine=false;
        for(auto key:{L"compmgmt",L"services",L"devmgmt",L"diskmgmt",L"eventvwr",L"certmgr",L"certlm",L"lusrmgr"}){
            auto s=recoveredFile((dir/(Text(key)+L".msc")).wstring(),machine);
            if(s!=lookup(key)||machine!=(Text(key)==L"certlm"))return 2;
        }
        GUID g{};checked(CoCreateGuid(&g),L"Test file ID");wchar_t id[40]{};StringFromGUID2(g,id,40);
        auto path=std::filesystem::temp_directory_path()/(Text(id)+L".msc");
        struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code ec;std::filesystem::remove(p,ec);}} cleanup{path};
        if(argc==3&&Text(argv[2])==L"corpus"){
            auto root=std::filesystem::path(systemPath(L"services.msc")).parent_path();size_t count=0;
            for(const auto& entry:std::filesystem::directory_iterator(root)){
                if(_wcsicmp(entry.path().extension().c_str(),L".msc"))continue;
                std::wcout<<entry.path().filename().wstring()<<std::endl;
                MscDocument original(entry.path().wstring());original.save(path.wstring(),original.selected);
                MscDocument copy(path.wstring());if(copy.nodes.size()!=original.nodes.size()||copy.selected!=original.selected||copy.viewIds!=original.viewIds)return 40;
                for(size_t i=0;i<copy.nodes.size();++i){if(copy.nodes[i].id!=original.nodes[i].id||copy.nodes[i].clsid!=original.nodes[i].clsid)return 41;
                    auto a=original.state(i),b=copy.state(i);if(a.data!=b.data||a.view!=b.view)return 42;}
                ++count;
            }
            std::cout<<"Retail console document round trips: "<<count<<std::endl;return count?0:43;
        }
        auto fixture=std::filesystem::temp_directory_path()/(Text(id)+L".ini");Cleanup fixtureCleanup{fixture};
        {std::ofstream sample(fixture);sample<<"[boot loader]\r\ntimeout=17\r\ndefault=TestOS\r\n[operating systems]\r\nTestOS=Fixture OS\r\n";}
        auto boot=bootFileRows(fixture.wstring());if(boot.size()!=3||boot[1].value!=L"17"||boot[2].value!=L"TestOS")return 8;
        if(parsePolicyNumber(L"4294967295")!=MAXDWORD)return 9;
        try{parsePolicyNumber(L"4294967296");return 10;}catch(const Failure&){}
        auto entries=documentInfo(systemPath(L"services.msc"));bool services=false;
        for(auto& row:entries)if(!_wcsicmp(row.name.c_str(),L"{58221C66-EA27-11CF-ADCF-00AA00A80033}"))services=true;
        if(!services)return 5;
        if(argc==2){
            {std::ofstream bad(path);bad<<"<!DOCTYPE x [<!ENTITY z 'test'>]><MMC_ConsoleFile/>";}
            try{documentInfo(path.wstring());return 6;}catch(const Failure&){}
            try{MscDocument bad(path.wstring());return 44;}catch(const Failure&){}
            std::cout<<"Eight original console files, Windows MMC document and DTD rejection verified.\n";return 0;
        }
        auto count=countDocumentSnapins(systemPath(L"services.msc"));if(count<1)return 3;
        saveRegisteredConsole(L"{58221C66-EA27-11CF-ADCF-00AA00A80033}",path.wstring());
        if(!std::filesystem::is_regular_file(path)||countDocumentSnapins(path.wstring())<1)return 4;
        MscDocument reference(systemPath(L"services.msc"));
        const auto original=reference.state(reference.selected);
        if(!original.data||original.data->empty())return 30;
        reference.save(path.wstring(),reference.selected);
        MscDocument reopened(path.wstring());
        if(reopened.state(reopened.selected).data!=original.data||reopened.nodes.size()!=reference.nodes.size())return 31;
        {std::ofstream sample(path,std::ios::trunc);sample<<R"(<MMC_ConsoleFile><Views><View ID="1"><BookMark Name="SelectedNode" NodeID="2"/></View><View ID="9"><BookMark Name="SelectedNode" NodeID="1"/></View></Views><ScopeTree><Nodes><Node ID="1" CLSID="A"/><Node ID="2" CLSID="B"/></Nodes></ScopeTree><Vendor flag="opaque"/><BinaryStorage><Binary>QUJD</Binary></BinaryStorage></MMC_ConsoleFile>)";}
        MscDocument pair(path.wstring());if(pair.selected!=1)return 32;
        std::vector<std::optional<ComponentState>> changes(2);
        changes[0]=ComponentState{Blob{0,1,2,255},Blob{}};changes[1]=ComponentState{Blob{8,9},Blob{7}};
        pair.save(path.wstring(),0,changes);MscDocument restored(path.wstring());
        if(restored.selected!=0||restored.nodes.size()!=2||restored.state(0).data!=changes[0]->data||restored.state(0).view!=changes[0]->view||restored.state(1).data!=changes[1]->data||restored.state(1).view!=changes[1]->view)return 33;
        std::ifstream in(path,std::ios::binary);std::string xml((std::istreambuf_iterator<char>(in)),{});if(xml.find("opaque")==std::string::npos||xml.find("QUJD")==std::string::npos)return 34;
        in.close();
        restored.switchView(1,0,{});if(restored.selected!=0||restored.state(0).view||restored.state(0).data!=changes[0]->data)return 36;
        changes.assign(2,std::nullopt);changes[1]=ComponentState{std::nullopt,Blob{44}};
        restored.save(path.wstring(),1,changes);MscDocument other(path.wstring());
        if(other.activeView!=1||other.selected!=1||other.state(1).view!=changes[1]->view)return 37;
        other.switchView(0,1,{});if(other.selected!=0||other.state(1).view!=std::optional<Blob>(Blob{7}))return 38;
        Target target;target.machineCertificates=true;target.channel=L"Application";WorkspaceView saved{L"á & <xml> \"x\"",2,true};saved.width=870;saved.height=580;saved.columns[0]=200;saved.selectedName=L"Application";saveWorkspace(path.wstring(),*lookup(L"eventvwr"),target,saved);
        WorkspaceView loaded;Target restoredTarget;const Snapin* active=nullptr;
        if(!loadWorkspace(path.wstring(),active,restoredTarget,loaded)||active!=lookup(L"eventvwr")||loaded.filter!=saved.filter||loaded.appearance!=2||loaded.width!=870||loaded.height!=580||loaded.columns[0]!=200||loaded.selectedName!=saved.selectedName||!loaded.live||!restoredTarget.machineCertificates||restoredTarget.channel!=target.channel)return 35;
        std::cout<<"Multi-node state, bookmarks, unknown XML and binary data round trips verified.\n";
        std::cout<<"Independent parser loaded the Services document and reopened an Orosi-authored console.\n";
    }catch(const Failure& f){std::wcerr<<describe(f)<<"\n";result=1;}
    CoUninitialize();return result;
}