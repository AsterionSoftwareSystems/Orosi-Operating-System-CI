/*
 * PROJECT:     ReactOS
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shell namespace tree control
 * COPYRIGHT:   Copyright 2026 Ahmed Arif <arif.ing@outlook.com>
 */

#include "precomp.h"

#include <commoncontrols.h>
#include <uxtheme.h>
#include <vssym32.h>

#include <reactos/nstcdraw.h>

#define NAMESPACE_TREE_CLASS L"ReactOS Namespace Tree Control"

class CNamespaceShellItemArray :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellItemArray
{
private:
    CAtlArray<CComPtr<IShellItem> > m_Items;

public:
    HRESULT Initialize(const CAtlArray<CComPtr<IShellItem> >& Items)
    {
        for (size_t i = 0; i < Items.GetCount(); ++i)
            m_Items.Add(Items[i]);
        return S_OK;
    }

    STDMETHODIMP BindToHandler(IBindCtx *pbc, REFGUID rbhid, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = NULL;
        return E_NOTIMPL;
    }

    STDMETHODIMP GetPropertyStore(GETPROPERTYSTOREFLAGS flags, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = NULL;
        return E_NOTIMPL;
    }

    STDMETHODIMP GetPropertyDescriptionList(REFPROPERTYKEY keyType, REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        *ppv = NULL;
        return E_NOTIMPL;
    }

    STDMETHODIMP GetAttributes(SIATTRIBFLAGS flags, SFGAOF mask, SFGAOF *attributes) override
    {
        SIATTRIBFLAGS operation;
        SFGAOF result;

        if (!attributes)
            return E_POINTER;

        operation = (SIATTRIBFLAGS)(flags & SIATTRIBFLAGS_MASK);
        if (operation != SIATTRIBFLAGS_AND && operation != SIATTRIBFLAGS_OR &&
            operation != SIATTRIBFLAGS_APPCOMPAT)
        {
            *attributes = 0;
            return E_INVALIDARG;
        }

        result = (operation == SIATTRIBFLAGS_OR) ? 0 : mask;
        for (size_t i = 0; i < m_Items.GetCount(); ++i)
        {
            SFGAOF itemAttributes = mask;
            HRESULT hr = m_Items[i]->GetAttributes(mask, &itemAttributes);
            if (FAILED(hr))
            {
                *attributes = 0;
                return hr;
            }

            if (operation == SIATTRIBFLAGS_OR)
                result |= itemAttributes;
            else
                result &= itemAttributes;
        }

        *attributes = result & mask;
        if (operation == SIATTRIBFLAGS_OR)
            return *attributes ? S_OK : S_FALSE;
        return *attributes == mask ? S_OK : S_FALSE;
    }

    STDMETHODIMP GetCount(DWORD *count) override
    {
        if (!count)
            return E_POINTER;
        *count = (DWORD)m_Items.GetCount();
        return S_OK;
    }

    STDMETHODIMP GetItemAt(DWORD index, IShellItem **item) override
    {
        if (!item)
            return E_POINTER;
        *item = NULL;
        if (index >= m_Items.GetCount())
            return E_BOUNDS;

        *item = m_Items[index];
        (*item)->AddRef();
        return S_OK;
    }

    STDMETHODIMP EnumItems(IEnumShellItems **enumerator) override
    {
        if (!enumerator)
            return E_POINTER;
        *enumerator = NULL;
        return E_NOTIMPL;
    }

    DECLARE_NO_REGISTRY()
    DECLARE_NOT_AGGREGATABLE(CNamespaceShellItemArray)

    BEGIN_COM_MAP(CNamespaceShellItemArray)
        COM_INTERFACE_ENTRY_IID(IID_IShellItemArray, IShellItemArray)
    END_COM_MAP()
};

static HRESULT CreateNamespaceShellItemArray(
    const CAtlArray<CComPtr<IShellItem> >& Items,
    IShellItemArray **Array)
{
    _CComObject<CNamespaceShellItemArray> *Object;
    HRESULT hr;

    if (!Array)
        return E_POINTER;
    *Array = NULL;

    hr = _CComObject<CNamespaceShellItemArray>::CreateInstance(&Object);
    if (FAILED(hr))
        return hr;

    Object->AddRef();
    hr = Object->Initialize(Items);
    if (SUCCEEDED(hr))
        hr = Object->QueryInterface(IID_PPV_ARG(IShellItemArray, Array));
    Object->Release();
    return hr;
}

class CNamespaceTreeControl :
    public CWindowImpl<CNamespaceTreeControl>,
    public CComCoClass<CNamespaceTreeControl, &CLSID_NamespaceTreeControl>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public INameSpaceTreeControl2,
    public IOleWindow,
    public IObjectWithSite
{
private:
    CComPtr<IUnknown> m_Site; // the host; also the site of the item context menus
    struct RootEntry
    {
        CComPtr<IShellItem> Item;
        CComPtr<IShellItemFilter> Filter;
        CComHeapPtr<ITEMIDLIST> Pidl;
        SHCONTF EnumFlags;
        NSTCROOTSTYLE Style;
        HTREEITEM TreeItem;
        BOOL Enumerated;

        RootEntry() : EnumFlags((SHCONTF)0), Style(NSTCRS_VISIBLE), TreeItem(NULL), Enumerated(FALSE)
        {
        }
    };

    struct TreeItemData
    {
        CComPtr<IShellItem> Item;
        CComHeapPtr<ITEMIDLIST> Pidl;
        RootEntry *Root;
        NSTCITEMSTATE State;
        INT CustomState;
        BOOL Enumerated;
        BOOL IsRoot;

        TreeItemData() : Root(NULL), State(NSTCIS_NONE), CustomState(0), Enumerated(FALSE), IsRoot(FALSE)
        {
        }
    };

    struct EventEntry
    {
        DWORD Cookie;
        CComPtr<INameSpaceTreeControlEvents> Events;
        CComPtr<INameSpaceTreeControlCustomDraw> CustomDraw;

        EventEntry() : Cookie(0)
        {
        }
    };

    HWND m_Tree;
    HFONT m_TreeFont;
    BOOL m_TreeFlatFill; // decided once per paint by TreeUsesFlatFill
    CComPtr<IImageList> m_ImageList;
    CComPtr<IContextMenu> m_ContextMenu;
    CAtlList<RootEntry *> m_Roots;
    CAtlList<EventEntry> m_Events;
    DWORD m_NextCookie;
    NSTCSTYLE m_Style;
    NSTCSTYLE2 m_Style2;
    LONG m_SuppressSelection;
    BOOL m_Destroying;
    BOOL m_RenamePending; // a label edit was asked for by the Rename command
    BOOL m_PointerInside; // the pointer is over the tree: the expand chevrons show
    HWND m_Tip;           // tooltip with the full name of a label the pane cuts
    HTREEITEM m_TipItem;  // the row the tip belongs to, shown after the hover delay
    BOOL m_PinReserve;    // set by the site while painting a row that carries a glyph at its right edge

    DWORD GetTreeStyle() const
    {
        // TVS_EDITLABELS: Rename edits the label in place (TVN_BEGINLABELEDITW only
        // lets it start from that command)
        DWORD Style = WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN |
                      TVS_DISABLEDRAGDROP | TVS_EDITLABELS;

        if (m_Style & NSTCS_HASEXPANDOS)
            Style |= TVS_HASBUTTONS;
        if (m_Style & NSTCS_HASLINES)
            Style |= TVS_HASLINES;
        // No TVS_TRACKSELECT: it underlines the hot label, Windows 11 shows only the hot fill
        if (m_Style & NSTCS_SINGLECLICKEXPAND)
            Style |= TVS_SINGLEEXPAND;
        if (m_Style & NSTCS_FULLROWSELECT)
            Style |= TVS_FULLROWSELECT;
        if (m_Style & NSTCS_ROOTHASEXPANDO)
            Style |= TVS_LINESATROOT;
        if (m_Style & NSTCS_SHOWSELECTIONALWAYS)
            Style |= TVS_SHOWSELALWAYS;
        // No TVS_INFOTIP: comctl32 measures the label on its own indent, so the tip is ours (UpdateTip)
        if (!(m_Style & NSTCS_HORIZONTALSCROLL))
            Style |= TVS_NOHSCROLL;
        if (m_Style & NSTCS_CHECKBOXES)
            Style |= TVS_CHECKBOXES;
        if (m_Style & NSTCS_TABSTOP)
            Style |= WS_TABSTOP;
        if (m_Style & NSTCS_BORDER)
            Style |= WS_BORDER;

        return Style;
    }

    void ApplyTreeStyle()
    {
        if (!m_Tree)
            return;

        ::SetWindowLongPtrW(m_Tree, GWL_STYLE, GetTreeStyle());
        ::SetWindowPos(m_Tree, NULL, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                       SWP_FRAMECHANGED);
    }

    TreeItemData *GetTreeItemData(HTREEITEM TreeItem) const
    {
        TVITEMW Item = {0};

        if (!m_Tree || !TreeItem)
            return NULL;

        Item.mask = TVIF_PARAM;
        Item.hItem = TreeItem;
        if (!TreeView_GetItem(m_Tree, &Item))
            return NULL;
        return reinterpret_cast<TreeItemData *>(Item.lParam);
    }

    HTREEITEM GetNextDepthFirst(HTREEITEM TreeItem) const
    {
        HTREEITEM Next;

        if ((Next = TreeView_GetChild(m_Tree, TreeItem)) != NULL)
            return Next;

        while (TreeItem)
        {
            if ((Next = TreeView_GetNextSibling(m_Tree, TreeItem)) != NULL)
                return Next;
            TreeItem = TreeView_GetParent(m_Tree, TreeItem);
        }
        return NULL;
    }

    HTREEITEM FindTreeItem(PCIDLIST_ABSOLUTE Pidl) const
    {
        HTREEITEM TreeItem;

        for (TreeItem = TreeView_GetRoot(m_Tree); TreeItem;
             TreeItem = GetNextDepthFirst(TreeItem))
        {
            TreeItemData *Data = GetTreeItemData(TreeItem);
            if (Data && ILIsEqual(Data->Pidl, Pidl))
                return TreeItem;
        }
        return NULL;
    }

    HRESULT GetItemPidl(IShellItem *Item, CComHeapPtr<ITEMIDLIST>& Pidl) const
    {
        PIDLIST_ABSOLUTE RawPidl = NULL;
        HRESULT hr;

        if (!Item)
            return E_INVALIDARG;

        hr = SHGetIDListFromObject(Item, &RawPidl);
        if (SUCCEEDED(hr))
            Pidl.Attach(RawPidl);
        return hr;
    }

    RootEntry *FindRoot(IShellItem *Item, POSITION *FoundPosition = NULL) const
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        POSITION Position;

        if (FAILED(GetItemPidl(Item, Pidl)))
            return NULL;

        Position = m_Roots.GetHeadPosition();
        while (Position)
        {
            POSITION Current = Position;
            RootEntry *Root = m_Roots.GetNext(Position);
            if (ILIsEqual(Root->Pidl, Pidl))
            {
                if (FoundPosition)
                    *FoundPosition = Current;
                return Root;
            }
        }
        return NULL;
    }

    void SnapshotEvents(CAtlList<CComPtr<INameSpaceTreeControlEvents> >& Snapshot) const
    {
        POSITION Position = m_Events.GetHeadPosition();
        while (Position)
            Snapshot.AddTail(m_Events.GetNext(Position).Events);
    }

    void NotifyItemAdded(IShellItem *Item, BOOL IsRoot)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnItemAdded(Item, IsRoot);
    }

    void NotifyItemDeleted(IShellItem *Item, BOOL IsRoot)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnItemDeleted(Item, IsRoot);
    }

    void NotifyBeforeExpand(IShellItem *Item)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnBeforeExpand(Item);
    }

    void NotifyAfterExpand(IShellItem *Item)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnAfterExpand(Item);
    }

    void NotifyStateChanging(IShellItem *Item, NSTCITEMSTATE Mask, NSTCITEMSTATE State)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnItemStateChanging(Item, Mask, State);
    }

    void NotifyStateChanged(IShellItem *Item, NSTCITEMSTATE Mask, NSTCITEMSTATE State)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnItemStateChanged(Item, Mask, State);
    }

    void NotifySelectionChanged(IShellItem *Item)
    {
        CAtlArray<CComPtr<IShellItem> > Items;
        CComPtr<IShellItemArray> Array;
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;

        Items.Add(Item);
        if (FAILED(CreateNamespaceShellItemArray(Items, &Array)))
            return;

        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnSelectionChanged(Array);
    }

    void NotifyItemClick(IShellItem *Item, NSTCEHITTEST HitTest, NSTCECLICKTYPE ClickType)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnItemClick(Item, HitTest, ClickType);
    }

    void NotifyKeyboardInput(UINT Message, WPARAM wParam, LPARAM lParam)
    {
        CAtlList<CComPtr<INameSpaceTreeControlEvents> > Snapshot;
        SnapshotEvents(Snapshot);
        POSITION Position = Snapshot.GetHeadPosition();
        while (Position)
            Snapshot.GetNext(Position)->OnKeyboardInput(Message, wParam, lParam);
    }

    HRESULT ShowTreeContextMenu(HTREEITEM TreeItem, POINT Point)
    {
        TreeItemData *Data = GetTreeItemData(TreeItem);
        CComPtr<IShellFolder> Folder;
        CComPtr<IContextMenu> Menu;
        PCUITEMID_CHILD Child = NULL;
        HRESULT hr;

        if (!Data || !Data->Pidl)
            return E_FAIL;

        TreeView_SelectItem(m_Tree, TreeItem);

        hr = SHBindToParent(Data->Pidl, IID_PPV_ARG(IShellFolder, &Folder), &Child);
        if (FAILED(hr) || !Child)
            return FAILED(hr) ? hr : E_FAIL;

        hr = Folder->GetUIObjectOf(m_hWnd, 1, &Child, IID_IContextMenu, NULL, (void **)&Menu);
        if (FAILED(hr))
            return hr;

        // Through the host the menu finds its window, which shows verbs such as
        // "Open in new tab" (OnlyInBrowserWindow) and carries them out
        IUnknown_SetSite(Menu, m_Site);

        // keep the item: the tree may change while the menu is up
        CComPtr<IShellItem> Item = Data->Item;
        BOOL IsRoot = Data->IsRoot;

        HMENU Popup = CreatePopupMenu();
        if (!Popup)
            return HRESULT_FROM_WIN32(GetLastError());

        // CMF_CANRENAME: the pane renames in place (below), so the menu offers Rename
        hr = Menu->QueryContextMenu(Popup, 0, 1, 0x7FFF, IsRoot ? CMF_NORMAL : CMF_NORMAL | CMF_CANRENAME);
        if (SUCCEEDED(hr))
        {
            UINT Command;

            m_ContextMenu = Menu;
            Command = TrackPopupMenuEx(Popup, TPM_RETURNCMD, Point.x, Point.y, m_hWnd, NULL);
            m_ContextMenu.Release();

            if (Command != 0)
            {
                WCHAR Verb[32];
                SFGAOF Attributes = SFGAO_FOLDER;

                if (FAILED(Menu->GetCommandString(Command - 1, GCS_VERBW, NULL,
                                                  reinterpret_cast<LPSTR>(Verb), _countof(Verb))))
                {
                    Verb[0] = UNICODE_NULL;
                }

                if (!_wcsicmp(Verb, L"rename") && !IsRoot)
                {
                    // The menu has no shell view to rename in: edit the tree label.
                    // TreeItem may have gone while the menu was up; EditLabel then
                    // fails and the flag is cleared, so a later slow click is vetoed.
                    m_RenamePending = TRUE;
                    if (!TreeView_EditLabel(m_Tree, TreeItem))
                        m_RenamePending = FALSE;
                }
                else if ((!_wcsicmp(Verb, L"open") || !_wcsicmp(Verb, L"explore")) && Item &&
                         SUCCEEDED(Item->GetAttributes(SFGAO_FOLDER, &Attributes)) &&
                         (Attributes & SFGAO_FOLDER))
                {
                    // Opening a folder from the pane shows it in this window, as a click does
                    NotifyItemClick(Item, NSTCEHT_ONITEMLABEL, NSTCECT_LBUTTON);
                }
                else
                {
                    CMINVOKECOMMANDINFOEX Info;

                    ZeroMemory(&Info, sizeof(Info));
                    Info.cbSize = sizeof(Info);
                    Info.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
                    Info.hwnd = m_hWnd;
                    // A command offset goes in lpVerb: IContextMenu implementations read
                    // lpVerbW only for a string verb (CDefaultContextMenu::InvokeCommand)
                    Info.lpVerb = MAKEINTRESOURCEA(Command - 1);
                    Info.lpVerbW = MAKEINTRESOURCEW(Command - 1);
                    Info.ptInvoke = Point;
                    Info.nShow = SW_SHOWNORMAL;
                    Menu->InvokeCommand((CMINVOKECOMMANDINFO *)&Info);
                }
            }
        }

        DestroyMenu(Popup);
        IUnknown_SetSite(Menu, NULL);
        return hr;
    }

    LRESULT OnContextMenu(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        POINT Point = { (SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam) };
        HTREEITEM Target = NULL;

        if (Point.x != -1 || Point.y != -1)
        {
            TVHITTESTINFO Hit = { };
            Hit.pt = Point;
            ::ScreenToClient(m_Tree, &Hit.pt);
            TreeView_HitTest(m_Tree, &Hit);
            Target = Hit.hItem;
        }
        if (!Target)
            Target = (HTREEITEM)TreeView_GetSelection(m_Tree);
        if (Target)
            ShowTreeContextMenu(Target, Point);
        return 0;
    }

    LRESULT OnMenuMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL&)
    {
        LRESULT Result = 0;

        if (!m_ContextMenu)
            return FALSE;
        if (FAILED(SHForwardContextMenuMsg(m_ContextMenu, uMsg, wParam, lParam, &Result, TRUE)))
            return FALSE;
        return Result;
    }

    HRESULT InsertTreeItem(
        RootEntry *Root,
        HTREEITEM Parent,
        HTREEITEM InsertAfter,
        IShellItem *Item,
        PCIDLIST_ABSOLUTE Pidl,
        BOOL IsRoot,
        HTREEITEM *Inserted)
    {
        CComHeapPtr<WCHAR> DisplayName;
        TreeItemData *Data;
        TVINSERTSTRUCTW Insert = {0};
        SHFILEINFOW FileInfo = {0};
        SFGAOF Attributes = SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_STREAM;
        HRESULT hr;

        if (Inserted)
            *Inserted = NULL;

        if (!IsRoot && Root->Filter)
        {
            hr = Root->Filter->IncludeItem(Item);
            if (hr != S_OK)
                return hr == S_FALSE ? S_FALSE : hr;
        }

        hr = Item->GetDisplayName(SIGDN_NORMALDISPLAY, &DisplayName);
        if (FAILED(hr))
            return hr;

        Data = new TreeItemData;
        if (!Data)
            return E_OUTOFMEMORY;

        Data->Pidl.Attach(ILClone(Pidl));
        if (!Data->Pidl)
        {
            delete Data;
            return E_OUTOFMEMORY;
        }

        Data->Item = Item;
        Data->Root = Root;
        Data->IsRoot = IsRoot;
        Item->GetAttributes(Attributes, &Attributes);

        SHGetFileInfoW(reinterpret_cast<LPCWSTR>(Pidl), 0, &FileInfo, sizeof(FileInfo),
                       SHGFI_PIDL | SHGFI_SYSICONINDEX | SHGFI_SMALLICON);

        Insert.hParent = Parent;
        Insert.hInsertAfter = InsertAfter;
        Insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE |
                           TVIF_CHILDREN;
        Insert.item.pszText = DisplayName;
        Insert.item.iImage = FileInfo.iIcon;
        Insert.item.iSelectedImage = FileInfo.iIcon;
        Insert.item.lParam = reinterpret_cast<LPARAM>(Data);
        Insert.item.cChildren = ((Attributes & SFGAO_HASSUBFOLDER) &&
                                 !(Attributes & SFGAO_STREAM)) ? 1 : 0;
        if (IsRoot && !(Root->EnumFlags & (SHCONTF_FOLDERS | SHCONTF_NONFOLDERS)))
            Insert.item.cChildren = 0;

        HTREEITEM TreeItem = TreeView_InsertItem(m_Tree, &Insert);
        if (!TreeItem)
        {
            delete Data;
            return HRESULT_FROM_WIN32(GetLastError());
        }

        if (Inserted)
            *Inserted = TreeItem;
        NotifyItemAdded(Item, IsRoot);
        return S_OK;
    }

    HRESULT BindToFolder(PCIDLIST_ABSOLUTE Pidl, IShellFolder **Folder) const
    {
        if (!Folder)
            return E_POINTER;
        *Folder = NULL;

        if (ILIsEmpty(Pidl))
            return SHGetDesktopFolder(Folder);
        return SHBindToObject(NULL, Pidl, NULL, IID_PPV_ARG(IShellFolder, Folder));
    }

    HRESULT EnumerateChildren(RootEntry *Root, HTREEITEM Parent, PCIDLIST_ABSOLUTE ParentPidl)
    {
        CComPtr<IShellFolder> Folder;
        CComPtr<IEnumIDList> Enumerator;
        CComHeapPtr<ITEMIDLIST> RelativePidl;
        SHCONTF EnumFlags = Root->EnumFlags;
        ULONG Fetched;
        HRESULT hr;
        UINT Count = 0;

        hr = BindToFolder(ParentPidl, &Folder);
        if (FAILED(hr))
            return hr;

        if (Root->Filter)
        {
            CComPtr<IShellItem> ParentItem;
            if (SUCCEEDED(SHCreateItemFromIDList(ParentPidl, IID_PPV_ARG(IShellItem, &ParentItem))))
                Root->Filter->GetEnumFlagsForItem(ParentItem, &EnumFlags);
        }

        hr = Folder->EnumObjects(m_hWnd, EnumFlags, &Enumerator);
        if (hr == S_FALSE)
            return S_OK;
        if (FAILED(hr))
            return hr;

        SendMessageW(m_Tree, WM_SETREDRAW, FALSE, 0);
        while ((hr = Enumerator->Next(1, &RelativePidl, &Fetched)) == S_OK)
        {
            CComHeapPtr<ITEMIDLIST> AbsolutePidl(ILCombine(ParentPidl, RelativePidl));
            CComPtr<IShellItem> Item;

            if (!AbsolutePidl)
            {
                hr = E_OUTOFMEMORY;
                break;
            }

            hr = SHCreateItemFromIDList(AbsolutePidl, IID_PPV_ARG(IShellItem, &Item));
            if (SUCCEEDED(hr))
            {
                hr = InsertTreeItem(Root, Parent, TVI_LAST, Item, AbsolutePidl, FALSE, NULL);
                if (hr == S_OK)
                    ++Count;
            }

            RelativePidl.Free();
            if (hr == E_OUTOFMEMORY)
                break;
            hr = S_OK;
        }
        SendMessageW(m_Tree, WM_SETREDRAW, TRUE, 0);

        if (Parent && Parent != TVI_ROOT)
        {
            TVITEMW Item = {0};
            Item.mask = TVIF_CHILDREN;
            Item.hItem = Parent;
            Item.cChildren = Count != 0;
            TreeView_SetItem(m_Tree, &Item);
            if (Count)
                TreeView_SortChildren(m_Tree, Parent, FALSE);
        }
        return FAILED(hr) ? hr : S_OK;
    }

    // Rename the item of a tree label edit. On success the label is set from the
    // renamed item's display name (which may differ from what was typed, such as a
    // hidden extension), so the edit control's text is never kept: always FALSE.
    BOOL RenameTreeItem(HTREEITEM TreeItem, PCWSTR NewName)
    {
        TreeItemData *Data = GetTreeItemData(TreeItem);
        CComPtr<IShellFolder> Folder;
        PCUITEMID_CHILD Child = NULL;
        PITEMID_CHILD NewChild = NULL;

        if (!Data || !Data->Pidl || !NewName || !*NewName)
            return FALSE;
        if (FAILED(SHBindToParent(Data->Pidl, IID_PPV_ARG(IShellFolder, &Folder), &Child)) || !Child)
            return FALSE;
        // SetNameOf reports its own errors to the user
        if (FAILED(Folder->SetNameOf(m_hWnd, Child, NewName, SHGDN_INFOLDER, &NewChild)))
            return FALSE;

        if (NewChild)
        {
            PIDLIST_ABSOLUTE Parent = ILClone(Data->Pidl);
            if (Parent && ILRemoveLastID(Parent))
            {
                PIDLIST_ABSOLUTE NewPidl = ILCombine(Parent, NewChild);
                if (NewPidl)
                {
                    CComPtr<IShellItem> NewItem;
                    if (SUCCEEDED(SHCreateItemFromIDList(NewPidl, IID_PPV_ARG(IShellItem, &NewItem))))
                        Data->Item = NewItem;
                    Data->Pidl.Free();
                    Data->Pidl.Attach(NewPidl);
                }
            }
            ILFree(Parent);
            ILFree(NewChild);
        }

        // Show the name the folder now reports, as the label was made on insert
        CComHeapPtr<WCHAR> DisplayName;
        if (Data->Item && SUCCEEDED(Data->Item->GetDisplayName(SIGDN_NORMALDISPLAY, &DisplayName)))
        {
            TVITEMW TreeItemInfo = {};
            TreeItemInfo.mask = TVIF_TEXT;
            TreeItemInfo.hItem = TreeItem;
            TreeItemInfo.pszText = DisplayName;
            TreeView_SetItem(m_Tree, &TreeItemInfo);
        }

        // The children were built from the old path: enumerate them again on expand
        TreeView_Expand(m_Tree, TreeItem, TVE_COLLAPSE | TVE_COLLAPSERESET);
        Data->Enumerated = FALSE;
        return FALSE;
    }

    HRESULT PopulateTreeItem(HTREEITEM TreeItem)
    {
        TreeItemData *Data = GetTreeItemData(TreeItem);
        HRESULT hr = S_OK;

        if (!Data)
            return E_INVALIDARG;

        if (!Data->Enumerated)
        {
            NotifyBeforeExpand(Data->Item);
            hr = EnumerateChildren(Data->Root, TreeItem, Data->Pidl);
            Data->Enumerated = TRUE;
            NotifyAfterExpand(Data->Item);
        }

        return hr;
    }

    HRESULT EnsureTreeItemExpanded(HTREEITEM TreeItem)
    {
        HRESULT hr = PopulateTreeItem(TreeItem);

        if (SUCCEEDED(hr))
            TreeView_Expand(m_Tree, TreeItem, TVE_EXPAND);
        return hr;
    }

    HTREEITEM FindVisibleRootInsertAfter(RootEntry *Target) const
    {
        HTREEITEM Previous = TVI_FIRST;
        POSITION Position = m_Roots.GetHeadPosition();

        while (Position)
        {
            RootEntry *Root = m_Roots.GetNext(Position);
            if (Root == Target)
                break;
            if (Root->TreeItem)
                Previous = Root->TreeItem;
        }
        return Previous;
    }

    BOOL IsPidlAncestor(PCIDLIST_ABSOLUTE Parent, PCIDLIST_ABSOLUTE Child) const
    {
        if (ILIsEqual(Parent, Child))
            return TRUE;
        return ILFindChild(const_cast<PIDLIST_ABSOLUTE>(Parent), Child) != NULL;
    }

    HTREEITEM FindChildOnPath(HTREEITEM Parent, RootEntry *Root, PCIDLIST_ABSOLUTE Target) const
    {
        HTREEITEM Item = Parent ? TreeView_GetChild(m_Tree, Parent) : TreeView_GetRoot(m_Tree);

        while (Item)
        {
            TreeItemData *Data = GetTreeItemData(Item);
            if (Data && Data->Root == Root && IsPidlAncestor(Data->Pidl, Target))
                return Item;
            Item = TreeView_GetNextSibling(m_Tree, Item);
        }
        return NULL;
    }

    HTREEITEM FindAndExpandToPidl(PCIDLIST_ABSOLUTE Target)
    {
        POSITION Position = m_Roots.GetHeadPosition();

        while (Position)
        {
            RootEntry *Root = m_Roots.GetNext(Position);
            HTREEITEM Current;

            if (!IsPidlAncestor(Root->Pidl, Target))
                continue;

            if (Root->TreeItem)
            {
                Current = Root->TreeItem;
                if (ILIsEqual(Root->Pidl, Target))
                    return Current;
            }
            else
            {
                if (!Root->Enumerated)
                {
                    if (FAILED(EnumerateChildren(Root, TVI_ROOT, Root->Pidl)))
                        continue;
                    Root->Enumerated = TRUE;
                }
                Current = FindChildOnPath(NULL, Root, Target);
                if (!Current)
                    continue;
            }

            while (Current)
            {
                TreeItemData *Data = GetTreeItemData(Current);
                if (!Data)
                    break;
                if (ILIsEqual(Data->Pidl, Target))
                    return Current;
                if (FAILED(EnsureTreeItemExpanded(Current)))
                    break;
                Current = FindChildOnPath(Current, Root, Target);
            }
        }
        return NULL;
    }

    void DeleteRootTreeItems(RootEntry *Root)
    {
        if (Root->TreeItem)
        {
            TreeView_DeleteItem(m_Tree, Root->TreeItem);
            Root->TreeItem = NULL;
            return;
        }

        HTREEITEM Item = TreeView_GetRoot(m_Tree);
        while (Item)
        {
            HTREEITEM Next = TreeView_GetNextSibling(m_Tree, Item);
            TreeItemData *Data = GetTreeItemData(Item);
            if (Data && Data->Root == Root)
                TreeView_DeleteItem(m_Tree, Item);
            Item = Next;
        }
    }

    void DeleteAllRoots()
    {
        if (m_Tree)
            TreeView_DeleteAllItems(m_Tree);

        while (!m_Roots.IsEmpty())
            delete m_Roots.RemoveHead();
    }

    LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&)
    {
        INITCOMMONCONTROLSEX Controls = {sizeof(Controls), ICC_TREEVIEW_CLASSES};
        InitCommonControlsEx(&Controls);

        m_Tree = CreateWindowExW(0, WC_TREEVIEWW, NULL, GetTreeStyle(), 0, 0, 0, 0,
                                 m_hWnd, NULL, shell32_hInstance, NULL);
        if (!m_Tree)
            return -1;

        if (SUCCEEDED(SHGetImageList(SHIL_SMALL, IID_PPV_ARG(IImageList, &m_ImageList))))
            TreeView_SetImageList(m_Tree, reinterpret_cast<HIMAGELIST>(m_ImageList.p), TVSIL_NORMAL);
        UpdateTreeFont();
        SetWindowSubclass(m_Tree, TreeSubclassProc, 1, (DWORD_PTR)this);

        return 0;
    }

    /* comctl32 never goes below a 19 px indent, so the rows are drawn on a step of our own and the clicks on the
     * chevron are mapped to it by the subclass. Windows 11 at 100% (measured on a 26100 guest): 8 px per level,
     * chevron glyph at x=12, icon at x=34, label 5 px after a 16 px icon, rows 32 px high */
    static INT TreeScale(INT Value)
    {
        return MulDiv(Value, TreeDpi(), 96);
    }

    static INT TreeStep()
    {
        return TreeScale(8);
    }

    static INT TreeChevronLeft(INT Level)
    {
        return TreeScale(12) + TreeStep() * Level;
    }

    static INT TreeIconLeft(INT Level)
    {
        return TreeScale(34) + TreeStep() * Level;
    }

    INT TreeItemLevel(HTREEITEM Item) const
    {
        INT Level = 0;

        while ((Item = TreeView_GetParent(m_Tree, Item)) != NULL)
            ++Level;
        return Level;
    }

    static INT TreeDpi()
    {
        HDC Screen = ::GetDC(NULL);
        INT Dpi = Screen ? GetDeviceCaps(Screen, LOGPIXELSX) : 96;

        if (Screen)
            ::ReleaseDC(NULL, Screen);
        return Dpi > 0 ? Dpi : 96;
    }

    /* The right edge DrawTreeRow gives a label, and whether the label of Item is cut there */
    INT TreeLabelRight() const
    {
        RECT Client;

        return ::GetClientRect(m_Tree, &Client) ? Client.right - TreeScale(4) : 0;
    }

    /* Whether a custom draw client paints a glyph at the right edge of the row of Item */
    BOOL ItemReservesGlyph(HTREEITEM Item)
    {
        NMTVCUSTOMDRAW Draw = {};
        NSTCCUSTOMDRAW Entry = {};
        WCHAR Name[MAX_PATH];
        HDC Dc = ::GetDC(m_Tree);
        BOOL Reserve = FALSE;

        Draw.nmcd.dwItemSpec = (DWORD_PTR)Item;
        Draw.iLevel = TreeItemLevel(Item);
        if (Dc && FillCustomDrawItem(&Draw, &Entry, Name, _countof(Name)))
        {
            for (POSITION Position = m_Events.GetHeadPosition(); Position;)
            {
                EventEntry &Sink = m_Events.GetNext(Position);
                LRESULT Result = CDRF_DODEFAULT;
                COLORREF Text = 0, Back = 0;
                RECT Rc = {0};

                if (Sink.CustomDraw && SUCCEEDED(Sink.CustomDraw->ItemPrePaint(Dc, &Rc, &Entry, &Text, &Back, &Result)) &&
                    (Result & NSTC_CDRF_RESERVE_GLYPH))
                    Reserve = TRUE;
            }
        }
        if (Dc)
            ::ReleaseDC(m_Tree, Dc);
        return Reserve;
    }

    BOOL IsLabelCut(HTREEITEM Item, PWSTR Text, INT Max)
    {
        TVITEMW TipItem = {0};
        SIZE Extent = {0};
        HDC TipDc;
        HFONT TipFont, TipOld = NULL;
        HIMAGELIST Images = TreeView_GetImageList(m_Tree, TVSIL_NORMAL);
        INT IconW = 16, IconH = 16, Left;

        Text[0] = UNICODE_NULL;
        TipItem.mask = TVIF_TEXT;
        TipItem.hItem = Item;
        TipItem.pszText = Text;
        TipItem.cchTextMax = Max;
        if (!TreeView_GetItem(m_Tree, &TipItem) || !Text[0] || !(TipDc = ::GetDC(m_Tree)))
            return FALSE;
        if (Images)
            ImageList_GetIconSize(Images, &IconW, &IconH);
        TipFont = (HFONT)::SendMessageW(m_Tree, WM_GETFONT, 0, 0);
        if (TipFont)
            TipOld = (HFONT)SelectObject(TipDc, TipFont);
        GetTextExtentPoint32W(TipDc, Text, (int)wcslen(Text), &Extent);
        if (TipOld)
            SelectObject(TipDc, TipOld);
        ::ReleaseDC(m_Tree, TipDc);
        Left = TreeIconLeft(TreeItemLevel(Item)) + IconW + TreeScale(5);
        return Left + Extent.cx > TreeLabelRight() - (ItemReservesGlyph(Item) ? TreeScale(28) : 0);
    }

    static const UINT_PTR TipTimerId = 0x7469;

    void HideTip()
    {
        ::KillTimer(m_Tree, TipTimerId);
        if (m_Tip && m_TipItem)
        {
            TTTOOLINFOW Tool = {sizeof(Tool), TTF_TRACK | TTF_ABSOLUTE, m_Tree, 1};

            ::SendMessageW(m_Tip, TTM_TRACKACTIVATE, FALSE, (LPARAM)&Tool);
        }
        m_TipItem = NULL;
    }

    /* The full name of a label the pane cuts, under the row, as Windows 11 does */
    void UpdateTip(INT X, INT Y)
    {
        TVHITTESTINFO Hit = {{X, Y}};
        HTREEITEM Item = TreeView_HitTest(m_Tree, &Hit);
        WCHAR Text[MAX_PATH];

        if (Item == m_TipItem)
            return;
        HideTip();
        if (!Item || (m_Style & NSTCS_NOINFOTIP) || !IsLabelCut(Item, Text, _countof(Text)))
            return;
        // Like an infotip: after the initial delay, so sweeping the pointer down the tree shows nothing
        m_TipItem = Item;
        ::SetTimer(m_Tree, TipTimerId, GetDoubleClickTime(), NULL);
    }

    void ShowTip()
    {
        WCHAR Text[MAX_PATH];
        RECT Row;
        POINT Pos;
        HTREEITEM Item = m_TipItem;

        ::KillTimer(m_Tree, TipTimerId);
        if (!Item || !IsLabelCut(Item, Text, _countof(Text)) || !TreeView_GetItemRect(m_Tree, Item, &Row, FALSE))
            return;
        if (!m_Tip)
        {
            TTTOOLINFOW Tool = {sizeof(Tool), TTF_TRACK | TTF_ABSOLUTE, m_Tree, 1};

            m_Tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_Tree, NULL,
                                    shell32_hInstance, NULL);
            if (!m_Tip)
                return;
            if (TreeIsDark())
                SetWindowTheme(m_Tip, L"DarkMode_Explorer", NULL);
            Tool.lpszText = (LPWSTR)L"";
            ::SendMessageW(m_Tip, TTM_ADDTOOLW, 0, (LPARAM)&Tool);
        }
        {
            TTTOOLINFOW Tool = {sizeof(Tool), TTF_TRACK | TTF_ABSOLUTE, m_Tree, 1};

            Tool.lpszText = Text;
            ::SendMessageW(m_Tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&Tool);
            Pos.x = TreeIconLeft(TreeItemLevel(Item)) + 16;
            Pos.y = Row.bottom;
            ::ClientToScreen(m_Tree, &Pos);
            ::SendMessageW(m_Tip, TTM_TRACKPOSITION, 0, MAKELPARAM(Pos.x, Pos.y + 2));
            ::SendMessageW(m_Tip, TTM_TRACKACTIVATE, TRUE, (LPARAM)&Tool);
        }
    }

    /* The pointer over the tree and the focus decide whether the chevrons show, as in Windows 11 */
    static LRESULT CALLBACK TreeSubclassProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam, UINT_PTR Id,
                                             DWORD_PTR Data)
    {
        CNamespaceTreeControl *Control = (CNamespaceTreeControl *)Data;

        switch (Message)
        {
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
            {
                TVHITTESTINFO Hit = {{(SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam)}};
                HTREEITEM Item = TreeView_HitTest(hWnd, &Hit);

                if (Item)
                {
                    TVITEMW Info = {0};
                    INT X0 = TreeChevronLeft(Control->TreeItemLevel(Item)) - TreeScale(2);
                    RECT Label;

                    Info.mask = TVIF_CHILDREN;
                    Info.hItem = Item;
                    TreeView_GetItem(hWnd, &Info);
                    if (Info.cChildren && Hit.pt.x >= X0 && Hit.pt.x < X0 + TreeScale(14))
                    {
                        // The chevron: expand or collapse without moving the selection
                        if (Message == WM_LBUTTONDOWN)
                            TreeView_Expand(hWnd, Item, TVE_TOGGLE);
                        return 0;
                    }
                    Control->HideTip();
                    // Keep comctl32 from reading the point as its own, wider, expand box
                    if (TreeView_GetItemRect(hWnd, Item, &Label, TRUE))
                        lParam = MAKELPARAM(Label.left + 1, (SHORT)HIWORD(lParam));
                }
                break;
            }
            case WM_MOUSEMOVE:
                if (!Control->m_PointerInside)
                {
                    TRACKMOUSEEVENT Track = {sizeof(Track), TME_LEAVE, hWnd, 0};

                    Control->m_PointerInside = TRUE;
                    TrackMouseEvent(&Track);
                    ::InvalidateRect(hWnd, NULL, FALSE);
                }
                Control->UpdateTip((SHORT)LOWORD(lParam), (SHORT)HIWORD(lParam));
                break;
            case WM_MOUSELEAVE:
                Control->m_PointerInside = FALSE;
                Control->HideTip();
                ::InvalidateRect(hWnd, NULL, FALSE);
                break;
            case WM_TIMER:
                if (wParam == TipTimerId)
                {
                    Control->ShowTip();
                    return 0;
                }
                break;
            case WM_MOUSEWHEEL:
            case WM_VSCROLL:
            case WM_KEYDOWN:
                Control->HideTip();
                break;
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
                if (Message == WM_KILLFOCUS)
                    Control->HideTip();
                ::InvalidateRect(hWnd, NULL, FALSE);
                break;
            case WM_NCDESTROY:
                RemoveWindowSubclass(hWnd, TreeSubclassProc, Id);
                break;
        }
        return DefSubclassProc(hWnd, Message, wParam, lParam);
    }

    /* The navigation pane of Windows uses the icon title font (Segoe UI 9), not the dialog font */
    void UpdateTreeFont()
    {
        LOGFONTW Font;
        HFONT NewFont, OldFont = m_TreeFont;
        HDC Screen;
        INT SystemDpi = 96;

        if (!m_Tree || !SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(Font), &Font, 0))
            return;
        if ((Screen = ::GetDC(NULL)) != NULL)
        {
            SystemDpi = GetDeviceCaps(Screen, LOGPIXELSY);
            ::ReleaseDC(NULL, Screen);
        }
        Font.lfHeight = MulDiv(Font.lfHeight, GetDpiForWindow(m_Tree), SystemDpi);
        NewFont = CreateFontIndirectW(&Font);
        if (!NewFont)
            return;
        m_TreeFont = NewFont;
        ::SendMessageW(m_Tree, WM_SETFONT, (WPARAM)m_TreeFont, TRUE);
        if (OldFont)
            DeleteObject(OldFont);
    }

    /* The rename edit (the tree forwards its WM_CTLCOLOREDIT) takes the tree's own fill and text,
     * so it is dark when a host made the tree dark; a light tree keeps the classic colors. */
    LRESULT OnCtlColorEdit(UINT Msg, WPARAM wParam, LPARAM lParam, BOOL &Handled)
    {
        HDC hdc = (HDC)wParam;
        COLORREF Back;
        if (!m_Tree || (HWND)lParam != TreeView_GetEditControl(m_Tree) || !TreeIsDark())
        {
            Handled = FALSE;
            return 0;
        }
        Back = TreeBackColor();
        SetTextColor(hdc, TreeTextColor());
        SetBkColor(hdc, Back);
        SetDCBrushColor(hdc, Back);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }

    LRESULT OnFontSettingsChanged(UINT Msg, WPARAM wParam, LPARAM lParam, BOOL &Handled)
    {
        if (Msg != WM_SETTINGCHANGE || wParam == SPI_SETICONTITLELOGFONT ||
            wParam == SPI_SETNONCLIENTMETRICS || wParam == 0)
            UpdateTreeFont();
        if (m_Tree)
            ::SendMessageW(m_Tree, Msg, wParam, lParam);
        Handled = FALSE;
        return 0;
    }

    LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL&)
    {
        m_Destroying = TRUE;
        DeleteAllRoots();
        if (m_Tip)
        {
            ::DestroyWindow(m_Tip);
            m_Tip = NULL;
        }
        if (m_Tree)
        {
            ::DestroyWindow(m_Tree);
            m_Tree = NULL;
            if (m_TreeFont)
            {
                DeleteObject(m_TreeFont);
                m_TreeFont = NULL;
            }
        }
        m_ImageList.Release();
        m_Destroying = FALSE;
        return 0;
    }

    LRESULT OnSize(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        if (m_Tree)
            ::MoveWindow(m_Tree, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
        return 0;
    }

    static COLORREF BlendTreeColor(COLORREF Base, COLORREF Ink, UINT Amount)
    {
        return RGB(GetRValue(Base) + ((INT)GetRValue(Ink) - (INT)GetRValue(Base)) * (INT)Amount / 255,
                   GetGValue(Base) + ((INT)GetGValue(Ink) - (INT)GetGValue(Base)) * (INT)Amount / 255,
                   GetBValue(Base) + ((INT)GetBValue(Ink) - (INT)GetBValue(Base)) * (INT)Amount / 255);
    }

    COLORREF TreeBackColor() const
    {
        COLORREF Color = TreeView_GetBkColor(m_Tree);
        return Color == (COLORREF)-1 ? GetSysColor(COLOR_WINDOW) : Color;
    }

    BOOL TreeIsDark() const
    {
        COLORREF Back = TreeBackColor();
        return GetRValue(Back) * 299 + GetGValue(Back) * 587 + GetBValue(Back) * 114 < 128000;
    }

    COLORREF TreeTextColor() const
    {
        COLORREF Color = TreeView_GetTextColor(m_Tree);

        if (Color != (COLORREF)-1)
            return Color;
        /* Unset: readable on the fill, which a host may have made dark while the classic colors stay light */
        if (TreeIsDark())
            return RGB(240, 240, 240);
        return GetSysColor(COLOR_WINDOWTEXT);
    }

    /* Rows get our flat fill only with a theme that has no tree item states. With TVP_TREEITEM
     * comctl32 draws them from the theme; unthemed (classic) and high contrast keep its solid
     * COLOR_HIGHLIGHT selection, as Windows does. */
    BOOL TreeUsesFlatFill() const
    {
        HIGHCONTRASTW Contrast = { sizeof(Contrast) };
        HTHEME Theme = GetWindowTheme(m_Tree);

        if (!Theme || IsThemePartDefined(Theme, TVP_TREEITEM, 0))
            return FALSE;
        if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0) &&
            (Contrast.dwFlags & HCF_HIGHCONTRASTON))
            return FALSE;
        return TRUE;
    }

    /* The Windows 10 navigation pane fills: hot E5F3FF and selected CCE8FF (the highlight colour
     * at 0x1A and 0x33 over the window colour), a selection without focus in neutral grey D9D9D9 */
    COLORREF TreeStateFill(UINT State) const
    {
        COLORREF Back = TreeBackColor(), Accent = GetSysColor(COLOR_HIGHLIGHT);

        if (State & CDIS_SELECTED)
            return ::GetFocus() == m_Tree ? BlendTreeColor(Back, Accent, 0x33) :
                                            BlendTreeColor(Back, TreeTextColor(), 0x26);
        if (State & CDIS_HOT)
            return BlendTreeColor(Back, Accent, 0x1A);
        return CLR_INVALID;
    }

    /* A focused selection also gets a 1 px border, 99D1FF over a white window */
    BOOL TreeStateBorder(UINT State, COLORREF *Border) const
    {
        if (!(State & CDIS_SELECTED) || ::GetFocus() != m_Tree)
            return FALSE;
        *Border = BlendTreeColor(TreeBackColor(), GetSysColor(COLOR_HIGHLIGHT), 0x66);
        return TRUE;
    }

    /* A navigation row as Windows 11 draws it: a rounded hot or selected fill, a chevron while the pointer
     * or the focus is in the tree, the icon, and a label cut with an ellipsis at the pane edge */
    void DrawTreeRow(NMTVCUSTOMDRAW *Draw, NSTCCUSTOMDRAW *Item)
    {
        HDC Dc = Draw->nmcd.hdc;
        const RECT &Row = Draw->nmcd.rc;
        COLORREF Back = TreeBackColor(), Text = TreeTextColor(), Fill = TreeStateFill(Draw->nmcd.uItemState);
        TVITEMW Info = {0};
        INT Dpi = TreeDpi(), IconW = 16, IconH = 16, X, Mid;
        BOOL Focused = ::GetFocus() == m_Tree;
        RECT Label;
        HFONT Font, OldFont = NULL;

        SetDCBrushColor(Dc, Back);
        FillRect(Dc, &Row, (HBRUSH)GetStockObject(DC_BRUSH));
        if (Fill != CLR_INVALID)
        {
            HRGN Region = CreateRoundRectRgn(Row.left + MulDiv(2, Dpi, 96), Row.top + MulDiv(1, Dpi, 96),
                                             Row.right - MulDiv(2, Dpi, 96) + 1, Row.bottom - MulDiv(1, Dpi, 96) + 1,
                                             MulDiv(8, Dpi, 96), MulDiv(8, Dpi, 96));
            HBRUSH Brush = CreateSolidBrush(Fill);

            if (Region && Brush)
                FillRgn(Dc, Region, Brush);
            if (Brush)
                DeleteObject(Brush);
            if (Region)
                DeleteObject(Region);
        }

        Info.mask = TVIF_CHILDREN | TVIF_STATE;
        Info.hItem = (HTREEITEM)Draw->nmcd.dwItemSpec;
        Info.stateMask = TVIS_EXPANDED;
        TreeView_GetItem(m_Tree, &Info);
        X = Row.left + TreeIconLeft(Draw->iLevel);
        Mid = (Row.top + Row.bottom) / 2;
        if (Info.cChildren && (m_PointerInside || Focused))
        {
            INT Half = MulDiv(4, Dpi, 96), Cx = Row.left + TreeChevronLeft(Draw->iLevel) + Half;
            HPEN Pen = CreatePen(PS_SOLID, MulDiv(1, Dpi, 96) > 1 ? MulDiv(1, Dpi, 96) : 1,
                                 BlendTreeColor(Back, Text, 0xB0));
            HGDIOBJ OldPen = SelectObject(Dc, Pen);
            POINT Points[3];

            if (Info.state & TVIS_EXPANDED)
            {
                Points[0].x = Cx - Half; Points[0].y = Mid - Half / 2;
                Points[1].x = Cx;        Points[1].y = Mid + Half / 2;
                Points[2].x = Cx + Half; Points[2].y = Mid - Half / 2;
            }
            else
            {
                Points[0].x = Cx - Half / 2; Points[0].y = Mid - Half;
                Points[1].x = Cx + Half / 2; Points[1].y = Mid;
                Points[2].x = Cx - Half / 2; Points[2].y = Mid + Half;
            }
            Polyline(Dc, Points, 3);
            SelectObject(Dc, OldPen);
            DeleteObject(Pen);
        }
        if (Item->himl)
        {
            ImageList_GetIconSize(Item->himl, &IconW, &IconH);
            ImageList_Draw(Item->himl, Item->iImage, Dc, X, Mid - IconH / 2, ILD_TRANSPARENT);
        }
        Label.left = X + IconW + MulDiv(5, Dpi, 96);
        Label.right = TreeLabelRight() - (m_PinReserve ? TreeScale(28) : 0);
        Label.top = Row.top;
        Label.bottom = Row.bottom;
        Font = (HFONT)::SendMessageW(m_Tree, WM_GETFONT, 0, 0);
        if (Font)
            OldFont = (HFONT)SelectObject(Dc, Font);
        SetBkMode(Dc, TRANSPARENT);
        SetTextColor(Dc, Text);
        DrawTextW(Dc, Item->pszText, -1, &Label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (OldFont)
            SelectObject(Dc, OldFont);
    }

    BOOL FillCustomDrawItem(NMTVCUSTOMDRAW *Draw, NSTCCUSTOMDRAW *Item, PWSTR Text, UINT TextLength)
    {
        TVITEMW TreeItem = {0};
        TreeItemData *Data = GetTreeItemData((HTREEITEM)Draw->nmcd.dwItemSpec);

        if (!Data)
            return FALSE;
        TreeItem.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_STATE;
        TreeItem.hItem = (HTREEITEM)Draw->nmcd.dwItemSpec;
        TreeItem.stateMask = TVIS_SELECTED | TVIS_EXPANDED;
        TreeItem.pszText = Text;
        TreeItem.cchTextMax = (int)TextLength;
        Text[0] = UNICODE_NULL;
        TreeView_GetItem(m_Tree, &TreeItem);
        Item->psi = Data->Item;
        Item->uItemState = Draw->nmcd.uItemState;
        Item->nstcis = NSTCIS_NONE;
        if (TreeItem.state & TVIS_SELECTED)
            Item->nstcis |= NSTCIS_SELECTED;
        if (TreeItem.state & TVIS_EXPANDED)
            Item->nstcis |= NSTCIS_EXPANDED;
        Item->pszText = Text;
        Item->iImage = TreeItem.iImage;
        Item->himl = TreeView_GetImageList(m_Tree, TVSIL_NORMAL);
        Item->iLevel = Draw->iLevel;
        Item->iIndent = (int)TreeView_GetIndent(m_Tree);
        return TRUE;
    }

    LRESULT OnTreeCustomDraw(NMTVCUSTOMDRAW *Draw)
    {
        COLORREF Fill, Border;
        LRESULT Result;
        NSTCCUSTOMDRAW Item;
        WCHAR Text[MAX_PATH];
        RECT Bounds;
        POSITION Position;

        switch (Draw->nmcd.dwDrawStage)
        {
            case CDDS_PREPAINT:
                m_TreeFlatFill = TreeUsesFlatFill();
                ::GetClientRect(m_Tree, &Bounds);
                for (Position = m_Events.GetHeadPosition(); Position;)
                {
                    EventEntry &Entry = m_Events.GetNext(Position);
                    LRESULT Unused = CDRF_DODEFAULT;
                    if (Entry.CustomDraw)
                        Entry.CustomDraw->PrePaint(Draw->nmcd.hdc, &Bounds, &Unused);
                }
                return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;

            case CDDS_POSTPAINT:
                ::GetClientRect(m_Tree, &Bounds);
                for (Position = m_Events.GetHeadPosition(); Position;)
                {
                    EventEntry &Entry = m_Events.GetNext(Position);
                    if (Entry.CustomDraw)
                        Entry.CustomDraw->PostPaint(Draw->nmcd.hdc, &Bounds);
                }
                return CDRF_DODEFAULT;

            case CDDS_ITEMPREPAINT:
                Result = CDRF_NOTIFYPOSTPAINT;
                Fill = m_TreeFlatFill ? TreeStateFill(Draw->nmcd.uItemState) : CLR_INVALID;
                if (Fill != CLR_INVALID)
                {
                    /* comctl32 would draw selected text in HIGHLIGHTTEXT, unreadable on a light fill */
                    SelectObject(Draw->nmcd.hdc, (HFONT)::SendMessageW(m_Tree, WM_GETFONT, 0, 0));
                    Draw->clrText = TreeTextColor();
                    Draw->clrTextBk = Fill;
                    Result |= CDRF_NEWFONT;
                }
                m_PinReserve = FALSE;
                for (Position = m_Events.GetHeadPosition(); Position;)
                {
                    EventEntry &Entry = m_Events.GetNext(Position);
                    LRESULT ItemResult = CDRF_DODEFAULT;
                    if (!Entry.CustomDraw || !FillCustomDrawItem(Draw, &Item, Text, _countof(Text)))
                        continue;
                    if (SUCCEEDED(Entry.CustomDraw->ItemPrePaint(Draw->nmcd.hdc, &Draw->nmcd.rc, &Item, &Draw->clrText,
                                                                 &Draw->clrTextBk, &ItemResult)))
                    {
                        if (ItemResult & CDRF_SKIPDEFAULT)
                            return CDRF_SKIPDEFAULT;
                        if (ItemResult & NSTC_CDRF_RESERVE_GLYPH)
                            m_PinReserve = TRUE;
                    }
                }
                if (FillCustomDrawItem(Draw, &Item, Text, _countof(Text)))
                {
                    HIGHCONTRASTW Contrast = {sizeof(Contrast)};

                    // High contrast keeps the stock draw
                    if (!(SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0) &&
                          (Contrast.dwFlags & HCF_HIGHCONTRASTON)))
                    {
                        DrawTreeRow(Draw, &Item);
                        m_PinReserve = FALSE;
                        for (Position = m_Events.GetHeadPosition(); Position;)
                        {
                            EventEntry &Entry = m_Events.GetNext(Position);
                            if (Entry.CustomDraw)
                                Entry.CustomDraw->ItemPostPaint(Draw->nmcd.hdc, &Draw->nmcd.rc, &Item);
                        }
                        return CDRF_SKIPDEFAULT;
                    }
                }
                return Result;

            case CDDS_ITEMPOSTPAINT:
                if (m_TreeFlatFill && TreeStateBorder(Draw->nmcd.uItemState, &Border))
                {
                    HBRUSH Brush = CreateSolidBrush(Border);

                    if (Brush)
                    {
                        FrameRect(Draw->nmcd.hdc, &Draw->nmcd.rc, Brush);
                        DeleteObject(Brush);
                    }
                }
                for (Position = m_Events.GetHeadPosition(); Position;)
                {
                    EventEntry &Entry = m_Events.GetNext(Position);
                    if (Entry.CustomDraw && FillCustomDrawItem(Draw, &Item, Text, _countof(Text)))
                        Entry.CustomDraw->ItemPostPaint(Draw->nmcd.hdc, &Draw->nmcd.rc, &Item);
                }
                return CDRF_DODEFAULT;
        }
        return CDRF_DODEFAULT;
    }

    LRESULT OnNotify(UINT, WPARAM, LPARAM lParam, BOOL&)
    {
        NMHDR *Header = reinterpret_cast<NMHDR *>(lParam);

        if (!Header || Header->hwndFrom != m_Tree)
            return 0;

        switch (Header->code)
        {
            case NM_SETCURSOR:
                ::SetCursor(::LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
                return TRUE;

            case NM_CUSTOMDRAW:
                return OnTreeCustomDraw(reinterpret_cast<NMTVCUSTOMDRAW *>(lParam));

            case TVN_ITEMEXPANDINGW:
            {
                NMTREEVIEWW *Notify = reinterpret_cast<NMTREEVIEWW *>(lParam);
                if (Notify->action == TVE_EXPAND)
                    PopulateTreeItem(Notify->itemNew.hItem);
                break;
            }

            case TVN_SELCHANGEDW:
            {
                NMTREEVIEWW *Notify = reinterpret_cast<NMTREEVIEWW *>(lParam);
                TreeItemData *Data = GetTreeItemData(Notify->itemNew.hItem);
                if (Data && !m_SuppressSelection)
                    NotifySelectionChanged(Data->Item);
                break;
            }

            case TVN_BEGINLABELEDITW:
            {
                // Only the Rename command edits a label, and only of an item that can be renamed
                NMTVDISPINFOW *Info = reinterpret_cast<NMTVDISPINFOW *>(lParam);
                TreeItemData *Data = GetTreeItemData(Info->item.hItem);
                SFGAOF Attributes = SFGAO_CANRENAME;
                BOOL Allow = m_RenamePending && Data && Data->Item && !Data->IsRoot &&
                             SUCCEEDED(Data->Item->GetAttributes(SFGAO_CANRENAME, &Attributes)) &&
                             (Attributes & SFGAO_CANRENAME);
                m_RenamePending = FALSE;
                if (Allow && TreeIsDark())
                    SetWindowTheme(TreeView_GetEditControl(m_Tree), L"DarkMode_Explorer", NULL);
                return !Allow;
            }

            case TVN_ENDLABELEDITW:
            {
                NMTVDISPINFOW *Info = reinterpret_cast<NMTVDISPINFOW *>(lParam);
                if (!Info->item.pszText)
                    return FALSE; // cancelled
                return RenameTreeItem(Info->item.hItem, Info->item.pszText);
            }

            case TVN_DELETEITEMW:
            {
                NMTREEVIEWW *Notify = reinterpret_cast<NMTREEVIEWW *>(lParam);
                TreeItemData *Data = reinterpret_cast<TreeItemData *>(Notify->itemOld.lParam);
                if (Notify->itemOld.hItem == m_TipItem)
                    HideTip();
                if (Data)
                {
                    if (Data->IsRoot && Data->Root)
                        Data->Root->TreeItem = NULL;
                    if (!m_Destroying)
                        NotifyItemDeleted(Data->Item, Data->IsRoot);
                    delete Data;
                }
                break;
            }

            case TVN_KEYDOWN:
            {
                NMTVKEYDOWN *Notify = reinterpret_cast<NMTVKEYDOWN *>(lParam);
                NotifyKeyboardInput(WM_KEYDOWN, Notify->wVKey, 0);

                if (Notify->wVKey == VK_F2)
                {
                    // F2 renames the selected item as the Rename command does;
                    // TVN_BEGINLABELEDITW vetoes roots and items that cannot be renamed
                    HTREEITEM Selected = (HTREEITEM)TreeView_GetSelection(m_Tree);
                    if (Selected)
                    {
                        m_RenamePending = TRUE;
                        if (!TreeView_EditLabel(m_Tree, Selected))
                            m_RenamePending = FALSE;
                    }
                    return TRUE;
                }

                if (Notify->wVKey == VK_F10 && (GetKeyState(VK_SHIFT) & 0x8000))
                {
                    HTREEITEM Selected = (HTREEITEM)TreeView_GetSelection(m_Tree);
                    RECT ItemRect;
                    if (Selected && TreeView_GetItemRect(m_Tree, Selected, &ItemRect, TRUE))
                    {
                        POINT Point = { (ItemRect.left + ItemRect.right) / 2, ItemRect.bottom + 2 };
                        ::ClientToScreen(m_Tree, &Point);
                        ShowTreeContextMenu(Selected, Point);
                    }
                }
                break;
            }

            case NM_CLICK:
            case NM_DBLCLK:
            case NM_RCLICK:
            {
                TVHITTESTINFO Hit = {};
                NSTCEHITTEST NamespaceHit = NSTCEHT_NOWHERE;
                NSTCECLICKTYPE ClickType;

                GetCursorPos(&Hit.pt);
                ::ScreenToClient(m_Tree, &Hit.pt);
                TreeView_HitTest(m_Tree, &Hit);
                TreeItemData *Data = GetTreeItemData(Hit.hItem);
                if (!Data)
                    break;

                NamespaceHit = (NSTCEHITTEST)0;
                if (Hit.flags & TVHT_ONITEMICON)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMICON);
                if (Hit.flags & TVHT_ONITEMLABEL)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMLABEL);
                if (Hit.flags & TVHT_ONITEMINDENT)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMIDENT);
                if (Hit.flags & TVHT_ONITEMBUTTON)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMBUTTON);
                if (Hit.flags & TVHT_ONITEMRIGHT)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMRIGHT);
                if (Hit.flags & TVHT_ONITEMSTATEICON)
                    NamespaceHit = (NSTCEHITTEST)(NamespaceHit | NSTCEHT_ONITEMSTATEICON);
                if (!NamespaceHit)
                    NamespaceHit = NSTCEHT_NOWHERE;

                ClickType = Header->code == NM_RCLICK ? NSTCECT_RBUTTON : NSTCECT_LBUTTON;
                if (Header->code == NM_DBLCLK)
                    ClickType = (NSTCECLICKTYPE)(ClickType | NSTCECT_DBLCLICK);
                NotifyItemClick(Data->Item, NamespaceHit, ClickType);

                if (Header->code == NM_RCLICK)
                {
                    POINT ScreenPoint;

                    GetCursorPos(&ScreenPoint);
                    ShowTreeContextMenu(Hit.hItem, ScreenPoint);
                    return TRUE;
                }
                break;
            }
        }
        return 0;
    }

public:
    CNamespaceTreeControl() :
        m_Tree(NULL),
        m_TreeFont(NULL),
        m_TreeFlatFill(FALSE),
        m_NextCookie(0),
        m_Style((NSTCSTYLE)0),
        m_Style2(NSTCS2_DEFAULT),
        m_SuppressSelection(0),
        m_Destroying(FALSE),
        m_RenamePending(FALSE),
        m_PointerInside(FALSE),
        m_Tip(NULL),
        m_TipItem(NULL),
        m_PinReserve(FALSE)
    {
    }

    ~CNamespaceTreeControl()
    {
        if (m_hWnd && ::IsWindow(m_hWnd))
            DestroyWindow();
        DeleteAllRoots();
    }

    DECLARE_WND_CLASS_EX(NAMESPACE_TREE_CLASS, CS_DBLCLKS, COLOR_WINDOW)
    DECLARE_NO_REGISTRY()
    DECLARE_NOT_AGGREGATABLE(CNamespaceTreeControl)

    BEGIN_COM_MAP(CNamespaceTreeControl)
        COM_INTERFACE_ENTRY_IID(IID_INameSpaceTreeControl2, INameSpaceTreeControl2)
        COM_INTERFACE_ENTRY2_IID(IID_INameSpaceTreeControl, INameSpaceTreeControl, INameSpaceTreeControl2)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
        COM_INTERFACE_ENTRY_IID(IID_IObjectWithSite, IObjectWithSite)
    END_COM_MAP()

    // IObjectWithSite
    STDMETHODIMP SetSite(IUnknown *pUnkSite) override
    {
        m_Site = pUnkSite;
        return S_OK;
    }

    STDMETHODIMP GetSite(REFIID riid, void **ppvSite) override
    {
        if (!ppvSite)
            return E_POINTER;
        *ppvSite = NULL;
        return m_Site ? m_Site->QueryInterface(riid, ppvSite) : E_FAIL;
    }

    BEGIN_MSG_MAP(CNamespaceTreeControl)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_NOTIFY, OnNotify)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnFontSettingsChanged)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnFontSettingsChanged)
        MESSAGE_HANDLER(WM_CTLCOLOREDIT, OnCtlColorEdit)
        MESSAGE_HANDLER(WM_DPICHANGED_AFTERPARENT, OnFontSettingsChanged)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        MESSAGE_HANDLER(WM_INITMENUPOPUP, OnMenuMessage)
        MESSAGE_HANDLER(WM_DRAWITEM, OnMenuMessage)
        MESSAGE_HANDLER(WM_MEASUREITEM, OnMenuMessage)
    END_MSG_MAP()

    STDMETHODIMP Initialize(HWND Parent, RECT *Rect, NSTCSTYLE Style) override
    {
        RECT InitialRect = {0, 0, 0, 0};
        DWORD Error;

        if (!Parent || !::IsWindow(Parent))
            return E_INVALIDARG;
        if (m_hWnd)
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);

        if (Rect)
            InitialRect = *Rect;
        m_Style = Style;

        if (!Create(Parent, InitialRect, NULL,
                    WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
                    0, 0U, NULL))
        {
            Error = GetLastError();
            return HRESULT_FROM_WIN32(Error ? Error : ERROR_NOT_ENOUGH_MEMORY);
        }
        return S_OK;
    }

    STDMETHODIMP TreeAdvise(IUnknown *Unknown, DWORD *Cookie) override
    {
        EventEntry Entry;
        HRESULT hr;

        if (!Unknown || !Cookie)
            return E_INVALIDARG;
        *Cookie = 0;

        hr = Unknown->QueryInterface(IID_PPV_ARG(INameSpaceTreeControlEvents, &Entry.Events));
        if (FAILED(hr))
            return hr;
        Unknown->QueryInterface(IID_PPV_ARG(INameSpaceTreeControlCustomDraw, &Entry.CustomDraw));

        do
            ++m_NextCookie;
        while (!m_NextCookie);
        Entry.Cookie = m_NextCookie;
        m_Events.AddTail(Entry);
        *Cookie = Entry.Cookie;
        return S_OK;
    }

    STDMETHODIMP TreeUnadvise(DWORD Cookie) override
    {
        POSITION Position = m_Events.GetHeadPosition();

        while (Position)
        {
            POSITION Current = Position;
            EventEntry& Entry = m_Events.GetNext(Position);
            if (Entry.Cookie == Cookie)
            {
                m_Events.RemoveAt(Current);
                return S_OK;
            }
        }
        return CONNECT_E_NOCONNECTION;
    }

    STDMETHODIMP AppendRoot(
        IShellItem *RootItem,
        SHCONTF EnumFlags,
        NSTCROOTSTYLE RootStyle,
        IShellItemFilter *Filter) override
    {
        return InsertRoot((INT)m_Roots.GetCount(), RootItem, EnumFlags, RootStyle, Filter);
    }

    STDMETHODIMP InsertRoot(
        INT Index,
        IShellItem *RootItem,
        SHCONTF EnumFlags,
        NSTCROOTSTYLE RootStyle,
        IShellItemFilter *Filter) override
    {
        RootEntry *Root;
        POSITION Position;
        HRESULT hr;

        if (!RootItem)
            return E_INVALIDARG;
        if (!m_Tree)
            return E_UNEXPECTED;
        if (Index < 0 || (size_t)Index > m_Roots.GetCount())
            return E_INVALIDARG;

        Root = new RootEntry;
        if (!Root)
            return E_OUTOFMEMORY;

        Root->Item = RootItem;
        Root->Filter = Filter;
        Root->EnumFlags = EnumFlags;
        Root->Style = RootStyle;
        hr = GetItemPidl(RootItem, Root->Pidl);
        if (FAILED(hr))
        {
            delete Root;
            return hr;
        }

        if ((size_t)Index == m_Roots.GetCount())
            Position = m_Roots.AddTail(Root);
        else
            Position = m_Roots.InsertBefore(m_Roots.FindIndex(Index), Root);

        if (RootStyle & NSTCRS_HIDDEN)
        {
            hr = EnumerateChildren(Root, TVI_ROOT, Root->Pidl);
            Root->Enumerated = SUCCEEDED(hr);
        }
        else
        {
            hr = InsertTreeItem(Root, TVI_ROOT, FindVisibleRootInsertAfter(Root), RootItem,
                                Root->Pidl, TRUE, &Root->TreeItem);
            if (SUCCEEDED(hr) && (RootStyle & NSTCRS_EXPANDED))
                hr = EnsureTreeItemExpanded(Root->TreeItem);
        }

        if (FAILED(hr))
        {
            DeleteRootTreeItems(Root);
            m_Roots.RemoveAt(Position);
            delete Root;
        }
        return hr;
    }

    STDMETHODIMP RemoveRoot(IShellItem *RootItem) override
    {
        POSITION Position = NULL;
        RootEntry *Root;

        if (!RootItem)
            return E_INVALIDARG;

        Root = FindRoot(RootItem, &Position);
        if (!Root)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

        DeleteRootTreeItems(Root);
        m_Roots.RemoveAt(Position);
        delete Root;
        return S_OK;
    }

    STDMETHODIMP RemoveAllRoots() override
    {
        DeleteAllRoots();
        return S_OK;
    }

    STDMETHODIMP GetRootItems(IShellItemArray **RootItems) override
    {
        CAtlArray<CComPtr<IShellItem> > Items;
        POSITION Position;

        if (!RootItems)
            return E_POINTER;
        *RootItems = NULL;

        Position = m_Roots.GetHeadPosition();
        while (Position)
            Items.Add(m_Roots.GetNext(Position)->Item);
        return CreateNamespaceShellItemArray(Items, RootItems);
    }

    STDMETHODIMP SetItemState(
        IShellItem *Item,
        NSTCITEMSTATE Mask,
        NSTCITEMSTATE State) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        TreeItemData *Data;
        TVITEMW TvItem = {0};
        NSTCITEMSTATE NewState;
        HRESULT hr;

        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;
        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Data = GetTreeItemData(TreeItem);

        NewState = (NSTCITEMSTATE)((Data->State & ~Mask) | (State & Mask));
        NotifyStateChanging(Item, Mask, NewState);

        if (Mask & NSTCIS_BOLD)
        {
            TvItem.mask = TVIF_STATE;
            TvItem.hItem = TreeItem;
            TvItem.stateMask = TVIS_BOLD;
            TvItem.state = (NewState & NSTCIS_BOLD) ? TVIS_BOLD : 0;
            TreeView_SetItem(m_Tree, &TvItem);
        }

        if (Mask & NSTCIS_EXPANDED)
        {
            if (NewState & NSTCIS_EXPANDED)
                EnsureTreeItemExpanded(TreeItem);
            else
                TreeView_Expand(m_Tree, TreeItem, TVE_COLLAPSE);
        }

        if (Mask & (NSTCIS_SELECTED | NSTCIS_SELECTEDNOEXPAND))
        {
            ++m_SuppressSelection;
            if (NewState & (NSTCIS_SELECTED | NSTCIS_SELECTEDNOEXPAND))
                TreeView_SelectItem(m_Tree, TreeItem);
            else if (TreeView_GetSelection(m_Tree) == TreeItem)
                TreeView_SelectItem(m_Tree, NULL);
            --m_SuppressSelection;
        }

        Data->State = NewState;
        NotifyStateChanged(Item, Mask, NewState);
        return S_OK;
    }

    STDMETHODIMP GetItemState(
        IShellItem *Item,
        NSTCITEMSTATE Mask,
        NSTCITEMSTATE *State) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        TreeItemData *Data;
        UINT TvState;
        HRESULT hr;

        if (!State)
            return E_POINTER;
        *State = NSTCIS_NONE;

        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;
        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Data = GetTreeItemData(TreeItem);

        TvState = TreeView_GetItemState(m_Tree, TreeItem, TVIS_SELECTED | TVIS_EXPANDED | TVIS_BOLD);
        Data->State = (NSTCITEMSTATE)(Data->State & ~(NSTCIS_SELECTED | NSTCIS_EXPANDED | NSTCIS_BOLD));
        if (TvState & TVIS_SELECTED)
            Data->State = (NSTCITEMSTATE)(Data->State | NSTCIS_SELECTED);
        if (TvState & TVIS_EXPANDED)
            Data->State = (NSTCITEMSTATE)(Data->State | NSTCIS_EXPANDED);
        if (TvState & TVIS_BOLD)
            Data->State = (NSTCITEMSTATE)(Data->State | NSTCIS_BOLD);
        *State = (NSTCITEMSTATE)(Data->State & Mask);
        return S_OK;
    }

    STDMETHODIMP GetSelectedItems(IShellItemArray **SelectedItems) override
    {
        CAtlArray<CComPtr<IShellItem> > Items;
        HTREEITEM Selection;
        TreeItemData *Data;

        if (!SelectedItems)
            return E_POINTER;
        *SelectedItems = NULL;

        Selection = TreeView_GetSelection(m_Tree);
        Data = GetTreeItemData(Selection);
        if (Data)
            Items.Add(Data->Item);
        return CreateNamespaceShellItemArray(Items, SelectedItems);
    }

    STDMETHODIMP GetItemCustomState(IShellItem *Item, INT *StateNumber) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        TreeItemData *Data;
        HRESULT hr;

        if (!StateNumber)
            return E_POINTER;
        *StateNumber = 0;
        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;
        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Data = GetTreeItemData(TreeItem);
        *StateNumber = Data->CustomState;
        return S_OK;
    }

    STDMETHODIMP SetItemCustomState(IShellItem *Item, INT StateNumber) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        TreeItemData *Data;
        HRESULT hr;

        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;
        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Data = GetTreeItemData(TreeItem);
        Data->CustomState = StateNumber;
        return S_OK;
    }

    STDMETHODIMP EnsureItemVisible(IShellItem *Item) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        HRESULT hr;

        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;

        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            TreeItem = FindAndExpandToPidl(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

        TreeView_EnsureVisible(m_Tree, TreeItem);
        ++m_SuppressSelection;
        TreeView_SelectItem(m_Tree, TreeItem);
        --m_SuppressSelection;
        return S_OK;
    }

    STDMETHODIMP SetTheme(LPCWSTR Theme) override
    {
        if (!m_Tree)
            return E_UNEXPECTED;
        if (m_Tip)
            SetWindowTheme(m_Tip, Theme && wcsstr(Theme, L"Dark") ? L"DarkMode_Explorer" : NULL, NULL);
        return SetWindowTheme(m_Tree, Theme, NULL);
    }

    STDMETHODIMP GetNextItem(
        IShellItem *Item,
        NSTCGNI Relation,
        IShellItem **NextItem) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem = NULL;
        HTREEITEM Next = NULL;
        TreeItemData *Data;
        HRESULT hr;

        if (!NextItem)
            return E_POINTER;
        *NextItem = NULL;

        if (Item)
        {
            hr = GetItemPidl(Item, Pidl);
            if (FAILED(hr))
                return hr;
            TreeItem = FindTreeItem(Pidl);
            if (!TreeItem)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        switch (Relation)
        {
            case NSTCGNI_NEXT:
                Next = TreeItem ? TreeView_GetNextSibling(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_NEXTVISIBLE:
                Next = TreeItem ? TreeView_GetNextVisible(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_PREV:
                Next = TreeItem ? TreeView_GetPrevSibling(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_PREVVISIBLE:
                Next = TreeItem ? TreeView_GetPrevVisible(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_PARENT:
                Next = TreeItem ? TreeView_GetParent(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_CHILD:
                Next = TreeItem ? TreeView_GetChild(m_Tree, TreeItem) : NULL;
                break;
            case NSTCGNI_FIRSTVISIBLE:
                Next = TreeView_GetFirstVisible(m_Tree);
                break;
            case NSTCGNI_LASTVISIBLE:
                for (Next = TreeView_GetFirstVisible(m_Tree); Next; )
                {
                    HTREEITEM Candidate = TreeView_GetNextVisible(m_Tree, Next);
                    if (!Candidate)
                        break;
                    Next = Candidate;
                }
                break;
            default:
                return E_INVALIDARG;
        }

        Data = GetTreeItemData(Next);
        if (!Data)
            return S_FALSE;
        *NextItem = Data->Item;
        (*NextItem)->AddRef();
        return S_OK;
    }

    STDMETHODIMP HitTest(POINT *Point, IShellItem **Item) override
    {
        TVHITTESTINFO Hit = {};
        TreeItemData *Data;

        if (!Point || !Item)
            return E_POINTER;
        *Item = NULL;

        Hit.pt = *Point;
        TreeView_HitTest(m_Tree, &Hit);
        Data = GetTreeItemData(Hit.hItem);
        if (!Data)
            return S_FALSE;
        *Item = Data->Item;
        (*Item)->AddRef();
        return S_OK;
    }

    STDMETHODIMP GetItemRect(IShellItem *Item, RECT *Rect) override
    {
        CComHeapPtr<ITEMIDLIST> Pidl;
        HTREEITEM TreeItem;
        HRESULT hr;

        if (!Rect)
            return E_POINTER;
        SetRectEmpty(Rect);

        hr = GetItemPidl(Item, Pidl);
        if (FAILED(hr))
            return hr;
        TreeItem = FindTreeItem(Pidl);
        if (!TreeItem)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        return TreeView_GetItemRect(m_Tree, TreeItem, Rect, FALSE) ? S_OK : E_FAIL;
    }

    STDMETHODIMP CollapseAll() override
    {
        HTREEITEM Item = TreeView_GetRoot(m_Tree);
        while (Item)
        {
            TreeView_Expand(m_Tree, Item, TVE_COLLAPSE);
            Item = TreeView_GetNextSibling(m_Tree, Item);
        }
        return S_OK;
    }

    STDMETHODIMP SetControlStyle(NSTCSTYLE Mask, NSTCSTYLE Style) override
    {
        m_Style = (NSTCSTYLE)((m_Style & ~Mask) | (Style & Mask));
        ApplyTreeStyle();
        return S_OK;
    }

    STDMETHODIMP GetControlStyle(NSTCSTYLE Mask, NSTCSTYLE *Style) override
    {
        if (!Style)
            return E_POINTER;
        *Style = (NSTCSTYLE)(m_Style & Mask);
        return S_OK;
    }

    STDMETHODIMP SetControlStyle2(NSTCSTYLE2 Mask, NSTCSTYLE2 Style) override
    {
        m_Style2 = (NSTCSTYLE2)((m_Style2 & ~Mask) | (Style & Mask));
        return S_OK;
    }

    STDMETHODIMP GetControlStyle2(NSTCSTYLE2 Mask, NSTCSTYLE2 *Style) override
    {
        if (!Style)
            return E_POINTER;
        *Style = (NSTCSTYLE2)(m_Style2 & Mask);
        return S_OK;
    }

    STDMETHODIMP GetWindow(HWND *Window) override
    {
        if (!Window)
            return E_POINTER;
        *Window = m_hWnd;
        return m_hWnd ? S_OK : E_FAIL;
    }

    STDMETHODIMP ContextSensitiveHelp(BOOL EnterMode) override
    {
        return E_NOTIMPL;
    }
};

EXTERN_C HRESULT WINAPI NamespaceTreeControl_Constructor(
    IUnknown *Outer,
    REFIID riid,
    void **Object)
{
    if (Outer)
        return CLASS_E_NOAGGREGATION;
    return ShellObjectCreator<CNamespaceTreeControl>(riid, Object);
}
