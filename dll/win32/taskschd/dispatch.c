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

/* Snapshot enumerator over automation objects: IEnumVARIANT of VT_DISPATCH. */
typedef struct {
    IEnumVARIANT IEnumVARIANT_iface;
    LONG ref;
    IDispatch **items;
    LONG count, pos;
} ObjEnum;

static inline ObjEnum *impl_from_enum(IEnumVARIANT *iface)
{
    return CONTAINING_RECORD(iface, ObjEnum, IEnumVARIANT_iface);
}

static HRESULT WINAPI objenum_QueryInterface(IEnumVARIANT *iface, REFIID riid, void **obj)
{
    if (!riid || !obj) return E_INVALIDARG;
    if (IsEqualGUID(riid, &IID_IEnumVARIANT) || IsEqualGUID(riid, &IID_IUnknown))
    {
        IEnumVARIANT_AddRef(iface);
        *obj = iface;
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI objenum_AddRef(IEnumVARIANT *iface)
{
    return InterlockedIncrement(&impl_from_enum(iface)->ref);
}

static ULONG WINAPI objenum_Release(IEnumVARIANT *iface)
{
    ObjEnum *e = impl_from_enum(iface);
    LONG ref = InterlockedDecrement(&e->ref);
    if (!ref)
    {
        LONG i;
        for (i = 0; i < e->count; i++) IDispatch_Release(e->items[i]);
        free(e->items);
        free(e);
    }
    return ref;
}

static HRESULT WINAPI objenum_Next(IEnumVARIANT *iface, ULONG celt, VARIANT *rgVar, ULONG *fetched)
{
    ObjEnum *e = impl_from_enum(iface);
    ULONG n = 0;

    if (!rgVar) return E_POINTER;
    while (n < celt && e->pos < e->count)
    {
        V_VT(&rgVar[n]) = VT_DISPATCH;
        V_DISPATCH(&rgVar[n]) = e->items[e->pos++];
        IDispatch_AddRef(V_DISPATCH(&rgVar[n]));
        n++;
    }
    if (fetched) *fetched = n;
    for (ULONG i = n; i < celt; i++) VariantInit(&rgVar[i]);
    return n == celt ? S_OK : S_FALSE;
}

static HRESULT WINAPI objenum_Skip(IEnumVARIANT *iface, ULONG celt)
{
    ObjEnum *e = impl_from_enum(iface);
    ULONG left = (ULONG)(e->count - e->pos);

    e->pos += (LONG)min(celt, left);
    return celt <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI objenum_Reset(IEnumVARIANT *iface)
{
    impl_from_enum(iface)->pos = 0;
    return S_OK;
}

static HRESULT objenum_create(IDispatch **items, LONG count, LONG pos, IEnumVARIANT **out);

static HRESULT WINAPI objenum_Clone(IEnumVARIANT *iface, IEnumVARIANT **out)
{
    ObjEnum *e = impl_from_enum(iface);
    if (!out) return E_POINTER;
    return objenum_create(e->items, e->count, e->pos, out);
}

static const IEnumVARIANTVtbl ObjEnum_vtbl = {
    objenum_QueryInterface, objenum_AddRef, objenum_Release,
    objenum_Next, objenum_Skip, objenum_Reset, objenum_Clone
};

static HRESULT objenum_create(IDispatch **items, LONG count, LONG pos, IEnumVARIANT **out)
{
    ObjEnum *e = calloc(1, sizeof(*e));
    LONG i;

    if (!e) return E_OUTOFMEMORY;
    if (count && !(e->items = malloc(count * sizeof(*e->items)))) { free(e); return E_OUTOFMEMORY; }
    for (i = 0; i < count; i++) { e->items[i] = items[i]; IDispatch_AddRef(items[i]); }
    e->IEnumVARIANT_iface.lpVtbl = &ObjEnum_vtbl;
    e->ref = 1;
    e->count = count;
    e->pos = pos;
    *out = &e->IEnumVARIANT_iface;
    return S_OK;
}

HRESULT taskschd_enum_create(IUnknown **items, LONG count, IUnknown **out)
{
    IDispatch **disp;
    IEnumVARIANT *e;
    HRESULT hr = S_OK;
    LONG i;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!(disp = calloc(count ? count : 1, sizeof(*disp)))) return E_OUTOFMEMORY;
    for (i = 0; i < count && SUCCEEDED(hr); i++) hr = IUnknown_QueryInterface(items[i], &IID_IDispatch, (void **)&disp[i]);
    if (SUCCEEDED(hr)) hr = objenum_create(disp, count, 0, &e);
    for (i = 0; i < count; i++) if (disp[i]) IDispatch_Release(disp[i]);
    free(disp);
    if (FAILED(hr)) return hr;
    *out = (IUnknown *)e;
    return S_OK;
}
