/*
 * PROJECT:     LiberNT Task Scheduler client
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     IDispatch for every taskschd object, backed by the module's own type library
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define COBJMACROS
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <oleauto.h>
#include <taskschd.h>
#include "taskschd_private.h"

static ITypeLib *tasksched_typelib;

static HRESULT get_typelib(ITypeLib **out)
{
    ITypeLib *lib, *old;
    HMODULE module;
    WCHAR path[MAX_PATH];
    HRESULT hr;

    if (tasksched_typelib)
    {
        *out = tasksched_typelib;
        ITypeLib_AddRef(*out);
        return S_OK;
    }
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)get_typelib, &module) ||
        !GetModuleFileNameW(module, path, ARRAY_SIZE(path)))
        return HRESULT_FROM_WIN32(GetLastError());
    hr = LoadTypeLibEx(path, REGKIND_NONE, &lib);
    if (FAILED(hr)) return hr;
    old = InterlockedCompareExchangePointer((void **)&tasksched_typelib, lib, NULL);
    if (old) { ITypeLib_Release(lib); lib = old; }
    *out = lib;
    ITypeLib_AddRef(lib);
    return S_OK;
}

HRESULT taskschd_get_typeinfo(REFIID iid, ITypeInfo **info)
{
    ITypeLib *lib;
    HRESULT hr = get_typelib(&lib);
    if (FAILED(hr)) return hr;
    hr = ITypeLib_GetTypeInfoOfGuid(lib, iid, info);
    ITypeLib_Release(lib);
    return hr;
}

HRESULT taskschd_disp_count(UINT *count)
{
    if (!count) return E_POINTER;
    *count = 1;
    return S_OK;
}

HRESULT taskschd_disp_typeinfo(REFIID iid, UINT index, LCID lcid, ITypeInfo **info)
{
    if (!info) return E_POINTER;
    *info = NULL;
    if (index) return DISP_E_BADINDEX;
    return taskschd_get_typeinfo(iid, info);
}

HRESULT taskschd_disp_names(REFIID iid, REFIID riid, LPOLESTR *names, UINT count, LCID lcid, DISPID *dispid)
{
    ITypeInfo *info;
    HRESULT hr;

    if (!IsEqualGUID(riid, &GUID_NULL)) return DISP_E_UNKNOWNINTERFACE;
    hr = taskschd_get_typeinfo(iid, &info);
    if (FAILED(hr)) return hr;
    hr = DispGetIDsOfNames(info, names, count, dispid);
    ITypeInfo_Release(info);
    return hr;
}

HRESULT taskschd_disp_invoke(IDispatch *obj, REFIID iid, DISPID dispid, REFIID riid, LCID lcid, WORD flags,
                             DISPPARAMS *params, VARIANT *result, EXCEPINFO *excepinfo, UINT *argerr)
{
    ITypeInfo *info;
    HRESULT hr;

    if (!IsEqualGUID(riid, &GUID_NULL)) return DISP_E_UNKNOWNINTERFACE;
    hr = taskschd_get_typeinfo(iid, &info);
    if (FAILED(hr)) return hr;
    hr = ITypeInfo_Invoke(info, obj, dispid, flags, params, result, excepinfo, argerr);
    ITypeInfo_Release(info);
    return hr;
}
