/*
 * gpedit.h - Local Group Policy Object COM contract (IGroupPolicyObject).
 *
 * ABI-compatible declaration so stock Group Policy consumers bind to
 * CLSID_GroupPolicyObject and call IGroupPolicyObject. Authored for Orosi; the
 * interoperability values (GUIDs, flag numbers, enum ordinals, method order)
 * are transcribed facts whose sources are recorded in
 * dll/win32/gpedit/NODERIV-gpedit.md. No third-party header text was copied.
 */
#ifndef _OROSI_GPEDIT_H
#define _OROSI_GPEDIT_H

#include <windows.h>
#include <prsht.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CLSID_GroupPolicyObject - the local GPO coclass, implemented by gpedit.dll. */
DEFINE_GUID(CLSID_GroupPolicyObject,
            0xea502722, 0xa23d, 0x11d1, 0xa7, 0xd3, 0x00, 0x00, 0xf8, 0x75, 0x71, 0xe3);

/* IID_IGroupPolicyObject - the interface this header declares. */
DEFINE_GUID(IID_IGroupPolicyObject,
            0xea502723, 0xa23d, 0x11d1, 0xa7, 0xd3, 0x00, 0x00, 0xf8, 0x75, 0x71, 0xe3);

/* The registry client-side-extension GUID; passed to Save for a .pol update. */
DEFINE_GUID(REGISTRY_EXTENSION_GUID,
            0x35378eac, 0x683f, 0x11d2, 0xa8, 0x9a, 0x00, 0xc0, 0x4f, 0xbb, 0xcf, 0xa2);

/* dwSection selector for the registry/filesystem/path accessors. */
#define GPO_SECTION_ROOT     0
#define GPO_SECTION_USER     1
#define GPO_SECTION_MACHINE  2

/* dwFlags for the Open and New calls. */
#define GPO_OPEN_LOAD_REGISTRY  0x00000001
#define GPO_OPEN_READ_ONLY      0x00000002

/* Option bits for GetOptions/SetOptions. */
#define GPO_OPTION_DISABLE_USER     0x00000001
#define GPO_OPTION_DISABLE_MACHINE  0x00000002

/* The kind of GPO a GetType call reports. */
typedef enum _GROUP_POLICY_OBJECT_TYPE
{
    GPOTypeLocal = 0,
    GPOTypeRemote,
    GPOTypeDS,
    GPOTypeLocalUser,
    GPOTypeLocalGroup
} GROUP_POLICY_OBJECT_TYPE, *PGROUP_POLICY_OBJECT_TYPE;

#undef INTERFACE
#define INTERFACE IGroupPolicyObject
DECLARE_INTERFACE_(IGroupPolicyObject, IUnknown)
{
    /* IUnknown */
    STDMETHOD(QueryInterface)(THIS_ REFIID riid, void **ppv) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    /* IGroupPolicyObject, in vtable order. */
    STDMETHOD(New)(THIS_ LPOLESTR pszDomainName, LPOLESTR pszDisplayName, DWORD dwFlags) PURE;
    STDMETHOD(OpenDSGPO)(THIS_ LPOLESTR pszPath, DWORD dwFlags) PURE;
    STDMETHOD(OpenLocalMachineGPO)(THIS_ DWORD dwFlags) PURE;
    STDMETHOD(OpenRemoteMachineGPO)(THIS_ LPOLESTR pszComputerName, DWORD dwFlags) PURE;
    STDMETHOD(Save)(THIS_ BOOL bMachine, BOOL bAdd, GUID *pGuidExtension, GUID *pGuid) PURE;
    STDMETHOD(Delete)(THIS) PURE;
    STDMETHOD(GetName)(THIS_ LPOLESTR pszName, int cchMaxLength) PURE;
    STDMETHOD(GetDisplayName)(THIS_ LPOLESTR pszName, int cchMaxLength) PURE;
    STDMETHOD(SetDisplayName)(THIS_ LPOLESTR pszName) PURE;
    STDMETHOD(GetPath)(THIS_ LPOLESTR pszPath, int cchMaxPath) PURE;
    STDMETHOD(GetDSPath)(THIS_ DWORD dwSection, LPOLESTR pszPath, int cchMaxPath) PURE;
    STDMETHOD(GetFileSysPath)(THIS_ DWORD dwSection, LPOLESTR pszPath, int cchMaxPath) PURE;
    STDMETHOD(GetRegistryKey)(THIS_ DWORD dwSection, HKEY *hKey) PURE;
    STDMETHOD(GetOptions)(THIS_ DWORD *dwOptions) PURE;
    STDMETHOD(SetOptions)(THIS_ DWORD dwOptions, DWORD dwMask) PURE;
    STDMETHOD(GetType)(THIS_ GROUP_POLICY_OBJECT_TYPE *gpoType) PURE;
    STDMETHOD(GetMachineName)(THIS_ LPOLESTR pszName, int cchMaxLength) PURE;
    STDMETHOD(GetPropertySheetPages)(THIS_ HPROPSHEETPAGE **hPages, UINT *uPageCount) PURE;
};
#undef INTERFACE

typedef IGroupPolicyObject *LPGROUPPOLICYOBJECT;

/* gpedit.dll also exports the local-policy apply engine (gpsvc imports it):
 * apply the Registry.pol image `pol` (`len` bytes) under `root` (HKEY_LOCAL_MACHINE
 * for the Machine file, HKEY_CURRENT_USER for the User file). */
HRESULT WINAPI ApplyLocalPolicy(const BYTE *pol, SIZE_T len, HKEY root);

#ifdef __cplusplus
}
#endif

#endif /* _OROSI_GPEDIT_H */
