#pragma once
#include "console.hpp"
#include <atlbase.h>
#include <msxml6.h>
#include <optional>

namespace orosi {
using Blob = std::vector<BYTE>;
struct ComponentState { std::optional<Blob> data, view; };
struct DocumentNode { Text clsid, id; CComPtr<IXMLDOMNode> element;Text title;size_t depth=0; };
class MscDocument {
    friend bool loadWorkspace(const Text&,const Snapin*&,Target&,WorkspaceView&);
    CComPtr<IXMLDOMDocument2> dom;
    CComPtr<IXMLDOMNode> storage;
    std::vector<CComPtr<IXMLDOMNode>> binaries;
    Text viewId;
    MscDocument()=default;
    void indexDocument(const Text&);
    CComPtr<IXMLDOMDocument2> snapshot(size_t,const std::vector<std::optional<ComponentState>>&)const;
public:
    std::vector<DocumentNode> nodes;
    size_t selected=0,activeView=0;
    std::vector<Text> viewIds;
    void switchView(size_t,size_t,const std::vector<std::optional<ComponentState>>&);
    explicit MscDocument(const Text& path);
    ComponentState state(size_t index)const;
    void save(const Text& path,size_t index,const std::vector<std::optional<ComponentState>>& changes={})const;
};
void hostDocumentNode(HWND,const DocumentNode&,ComponentState&);
}