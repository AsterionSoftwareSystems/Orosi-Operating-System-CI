/*
 * PROJECT:     Orosi shell32
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Mount verb of .iso and .img disc image files
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Language: C++ (COM verb handler; same CLSID {9ab3b1c9-3225-4bb4-93b6-bfb3c0d93743} as the Windows
 * mount handler, used as ExplorerCommandHandler and DelegateExecute of Windows.IsoFile\shell\mount).
 */

#pragma once

class CIsoMount :
    public CComCoClass<CIsoMount, &CLSID_IsoMountCommand>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IExecuteCommand,
    public IObjectWithSelection,
    public IObjectWithSite,
    public IExplorerCommand
{
private:
    CComPtr<IShellItemArray> m_pSelection;
    CComPtr<IUnknown> m_pSite;
    BOOL m_bNoUI;

    HRESULT MountAll(IShellItemArray *psia, BOOL bShowUI);

public:
    CIsoMount() : m_bNoUI(FALSE) {}

    // IExecuteCommand
    STDMETHOD(SetKeyState)(DWORD grfKeyState) override { return S_OK; }
    STDMETHOD(SetParameters)(LPCWSTR pszParameters) override { return S_OK; }
    STDMETHOD(SetPosition)(POINT pt) override { return S_OK; }
    STDMETHOD(SetShowWindow)(int nShow) override { return S_OK; }
    STDMETHOD(SetNoShowUI)(BOOL fNoShowUI) override { m_bNoUI = fNoShowUI; return S_OK; }
    STDMETHOD(SetDirectory)(LPCWSTR pszDirectory) override { return S_OK; }
    STDMETHOD(Execute)() override;

    // IObjectWithSelection
    STDMETHOD(SetSelection)(IShellItemArray *psia) override;
    STDMETHOD(GetSelection)(REFIID riid, void **ppv) override;

    // IObjectWithSite
    STDMETHOD(SetSite)(IUnknown *pUnkSite) override;
    STDMETHOD(GetSite)(REFIID riid, void **ppvSite) override;

    // IExplorerCommand
    STDMETHOD(GetTitle)(IShellItemArray *psiItemArray, LPWSTR *ppszName) override;
    STDMETHOD(GetIcon)(IShellItemArray *psiItemArray, LPWSTR *ppszIcon) override { return E_NOTIMPL; }
    STDMETHOD(GetToolTip)(IShellItemArray *psiItemArray, LPWSTR *ppszInfotip) override { return E_NOTIMPL; }
    STDMETHOD(GetCanonicalName)(GUID *pguidCommandName) override;
    STDMETHOD(GetState)(IShellItemArray *psiItemArray, BOOL fOkToBeSlow, EXPCMDSTATE *pCmdState) override;
    STDMETHOD(Invoke)(IShellItemArray *psiItemArray, IBindCtx *pbc) override;
    STDMETHOD(GetFlags)(EXPCMDFLAGS *pFlags) override;
    STDMETHOD(EnumSubCommands)(IEnumExplorerCommand **ppEnum) override { return E_NOTIMPL; }

    DECLARE_REGISTRY_RESOURCEID(IDR_ISOMOUNT)
    DECLARE_NOT_AGGREGATABLE(CIsoMount)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CIsoMount)
        COM_INTERFACE_ENTRY_IID(IID_IExecuteCommand, IExecuteCommand)
        COM_INTERFACE_ENTRY_IID(IID_IObjectWithSelection, IObjectWithSelection)
        COM_INTERFACE_ENTRY_IID(IID_IObjectWithSite, IObjectWithSite)
        COM_INTERFACE_ENTRY_IID(IID_IExplorerCommand, IExplorerCommand)
    END_COM_MAP()
};
