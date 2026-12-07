/* gpedit.dll module entry: the ATL class factory for CLSID_GroupPolicyObject. */
#include "precomp.h"
#include "CGroupPolicyObject.hpp"

BEGIN_OBJECT_MAP(ObjectMap)
    OBJECT_ENTRY(CLSID_GroupPolicyObject, CGroupPolicyObject)
END_OBJECT_MAP()

class CGPEditModule : public CComModule
{
};

CGPEditModule _Module;

extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
    UNREFERENCED_PARAMETER(lpReserved);
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        _Module.Init(ObjectMap, hInstance, NULL);
        DisableThreadLibraryCalls(hInstance);
    }
    else if (dwReason == DLL_PROCESS_DETACH)
    {
        _Module.Term();
    }
    return TRUE;
}

STDAPI DllCanUnloadNow(void)
{
    return (_Module.GetLockCount() == 0) ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    return _Module.GetClassObject(rclsid, riid, ppv);
}

STDAPI DllRegisterServer(void)
{
    return _Module.RegisterServer(FALSE);
}

STDAPI DllUnregisterServer(void)
{
    return _Module.UnregisterServer(FALSE);
}
