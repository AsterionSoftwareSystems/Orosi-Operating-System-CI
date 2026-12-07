/*
 * CGroupPolicyObject - the local Group Policy Object (CLSID_GroupPolicyObject).
 * Local GPO only; domain methods return E_NOTIMPL. Clean-room, see
 * NODERIV-gpedit.md.
 */
#pragma once

#include "precomp.h"

class CGroupPolicyObject :
    public CComObjectRootEx<CComSingleThreadModel>,
    public CComCoClass<CGroupPolicyObject, &CLSID_GroupPolicyObject>,
    public IGroupPolicyObject
{
public:
    CGroupPolicyObject();
    ~CGroupPolicyObject();

    DECLARE_REGISTRY_RESOURCEID(IDR_GPEDIT)
    DECLARE_NOT_AGGREGATABLE(CGroupPolicyObject)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CGroupPolicyObject)
        COM_INTERFACE_ENTRY_IID(IID_IGroupPolicyObject, IGroupPolicyObject)
    END_COM_MAP()

    /* IGroupPolicyObject */
    STDMETHODIMP New(LPOLESTR pszDomainName, LPOLESTR pszDisplayName, DWORD dwFlags) override;
    STDMETHODIMP OpenDSGPO(LPOLESTR pszPath, DWORD dwFlags) override;
    STDMETHODIMP OpenLocalMachineGPO(DWORD dwFlags) override;
    STDMETHODIMP OpenRemoteMachineGPO(LPOLESTR pszComputerName, DWORD dwFlags) override;
    STDMETHODIMP Save(BOOL bMachine, BOOL bAdd, GUID *pGuidExtension, GUID *pGuid) override;
    STDMETHODIMP Delete() override;
    STDMETHODIMP GetName(LPOLESTR pszName, int cchMaxLength) override;
    STDMETHODIMP GetDisplayName(LPOLESTR pszName, int cchMaxLength) override;
    STDMETHODIMP SetDisplayName(LPOLESTR pszName) override;
    STDMETHODIMP GetPath(LPOLESTR pszPath, int cchMaxLength) override;
    STDMETHODIMP GetDSPath(DWORD dwSection, LPOLESTR pszPath, int cchMaxPath) override;
    STDMETHODIMP GetFileSysPath(DWORD dwSection, LPOLESTR pszPath, int cchMaxPath) override;
    STDMETHODIMP GetRegistryKey(DWORD dwSection, HKEY *hKey) override;
    STDMETHODIMP GetOptions(DWORD *dwOptions) override;
    STDMETHODIMP SetOptions(DWORD dwOptions, DWORD dwMask) override;
    STDMETHODIMP GetType(GROUP_POLICY_OBJECT_TYPE *gpoType) override;
    STDMETHODIMP GetMachineName(LPOLESTR pszName, int cchMaxLength) override;
    STDMETHODIMP GetPropertySheetPages(HPROPSHEETPAGE **hPages, UINT *uPageCount) override;

private:
    BOOL  m_Open;        /* OpenLocalMachineGPO/New succeeded */
    BOOL  m_ReadOnly;    /* opened GPO_OPEN_READ_ONLY: Save is refused */
    DWORD m_Options;     /* GPO_OPTION_* */
    WCHAR m_GpoPath[MAX_PATH];     /* %SystemRoot%\System32\GroupPolicy */
    WCHAR m_ScratchBase[MAX_PATH]; /* HKLM subkey holding the two scratch trees */

    HRESULT LoadSection(DWORD dwSection);              /* .pol -> scratch key */
    HRESULT SaveSection(DWORD dwSection);              /* scratch key -> .pol */
    HRESULT OpenScratch(DWORD dwSection, BOOL create, HKEY *phKey);
    HRESULT SectionDir(DWORD dwSection, LPWSTR buf, int cch);  /* Machine|User */
};
