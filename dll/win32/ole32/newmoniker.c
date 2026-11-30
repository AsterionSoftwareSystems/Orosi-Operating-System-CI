/*
 * PROJECT:     LiberNT
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The "new:" moniker: binding creates an instance of the named class
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "wine/debug.h"
#include "ole2.h"
#include "moniker.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

typedef struct
{
    IMoniker IMoniker_iface;
    LONG ref;
    CLSID clsid;
} NewMoniker;

static const IMonikerVtbl NewMonikerVtbl;

static inline NewMoniker *impl_from_IMoniker(IMoniker *iface)
{
    return CONTAINING_RECORD(iface, NewMoniker, IMoniker_iface);
}

static NewMoniker *unsafe_impl_from_IMoniker(IMoniker *iface)
{
    if (!iface || iface->lpVtbl != &NewMonikerVtbl)
        return NULL;
    return impl_from_IMoniker(iface);
}

static HRESULT create_new_moniker(const CLSID *clsid, IMoniker **moniker)
{
    NewMoniker *object;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;
    object->IMoniker_iface.lpVtbl = &NewMonikerVtbl;
    object->ref = 1;
    object->clsid = *clsid;
    *moniker = &object->IMoniker_iface;
    return S_OK;
}

static HRESULT WINAPI NewMoniker_QueryInterface(IMoniker *iface, REFIID riid, void **obj)
{
    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), obj);

    if (!obj)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IPersist) ||
        IsEqualIID(riid, &IID_IPersistStream) || IsEqualIID(riid, &IID_IMoniker))
    {
        *obj = iface;
        IMoniker_AddRef(iface);
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI NewMoniker_AddRef(IMoniker *iface)
{
    return InterlockedIncrement(&impl_from_IMoniker(iface)->ref);
}

static ULONG WINAPI NewMoniker_Release(IMoniker *iface)
{
    NewMoniker *moniker = impl_from_IMoniker(iface);
    ULONG ref = InterlockedDecrement(&moniker->ref);

    if (!ref)
        free(moniker);
    return ref;
}

static HRESULT WINAPI NewMoniker_GetClassID(IMoniker *iface, CLSID *clsid)
{
    if (!clsid)
        return E_POINTER;
    *clsid = CLSID_NewMoniker;
    return S_OK;
}

static HRESULT WINAPI NewMoniker_IsDirty(IMoniker *iface)
{
    return S_FALSE;
}

static HRESULT WINAPI NewMoniker_Load(IMoniker *iface, IStream *stream)
{
    NewMoniker *moniker = impl_from_IMoniker(iface);
    CLSID clsid;
    ULONG read;
    HRESULT hr;

    hr = IStream_Read(stream, &clsid, sizeof(clsid), &read);
    if (FAILED(hr))
        return hr;
    if (read != sizeof(clsid))
        return STG_E_READFAULT;
    moniker->clsid = clsid;
    return S_OK;
}

static HRESULT WINAPI NewMoniker_Save(IMoniker *iface, IStream *stream, BOOL clear_dirty)
{
    NewMoniker *moniker = impl_from_IMoniker(iface);

    return IStream_Write(stream, &moniker->clsid, sizeof(moniker->clsid), NULL);
}

static HRESULT WINAPI NewMoniker_GetSizeMax(IMoniker *iface, ULARGE_INTEGER *size)
{
    if (!size)
        return E_POINTER;
    size->QuadPart = sizeof(CLSID);
    return S_OK;
}

/* An instance, not the class object: from the class object of the moniker to the left when
 * there is one, otherwise from the class context of the bind options */
static HRESULT WINAPI NewMoniker_BindToObject(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                             REFIID riid, void **obj)
{
    NewMoniker *moniker = impl_from_IMoniker(iface);
    BIND_OPTS2 bindopts;
    IClassFactory *factory;
    HRESULT hr;

    TRACE("%p, %p, %p, %s, %p.\n", iface, pbc, left, debugstr_guid(riid), obj);

    if (!obj)
        return E_POINTER;
    *obj = NULL;
    if (!pbc)
        return E_INVALIDARG;

    if (left)
    {
        hr = IMoniker_BindToObject(left, pbc, NULL, &IID_IClassFactory, (void **)&factory);
        if (FAILED(hr))
            return hr;
        hr = IClassFactory_CreateInstance(factory, NULL, riid, obj);
        IClassFactory_Release(factory);
        return hr;
    }

    memset(&bindopts, 0, sizeof(bindopts));
    bindopts.cbStruct = sizeof(bindopts);
    hr = IBindCtx_GetBindOptions(pbc, (BIND_OPTS *)&bindopts);
    if (FAILED(hr))
        return hr;
    return CoCreateInstance(&moniker->clsid, NULL, bindopts.dwClassContext ? bindopts.dwClassContext : CLSCTX_SERVER,
                            riid, obj);
}

static HRESULT WINAPI NewMoniker_BindToStorage(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                              REFIID riid, void **obj)
{
    if (!obj)
        return E_POINTER;
    *obj = NULL;
    return MK_E_NOSTORAGE;
}

static HRESULT WINAPI NewMoniker_Reduce(IMoniker *iface, IBindCtx *pbc, DWORD how_far,
                                       IMoniker **left, IMoniker **reduced)
{
    if (!reduced)
        return E_POINTER;
    IMoniker_AddRef(iface);
    *reduced = iface;
    return MK_S_REDUCED_TO_SELF;
}

static HRESULT WINAPI NewMoniker_ComposeWith(IMoniker *iface, IMoniker *right, BOOL only_if_not_generic,
                                            IMoniker **result)
{
    if (!result || !right)
        return E_POINTER;
    *result = NULL;
    if (only_if_not_generic)
        return MK_E_NEEDGENERIC;
    return CreateGenericComposite(iface, right, result);
}

static HRESULT WINAPI NewMoniker_Enum(IMoniker *iface, BOOL forward, IEnumMoniker **enum_moniker)
{
    if (!enum_moniker)
        return E_POINTER;
    *enum_moniker = NULL;
    return S_OK;
}

static HRESULT WINAPI NewMoniker_IsEqual(IMoniker *iface, IMoniker *other)
{
    NewMoniker *moniker = impl_from_IMoniker(iface), *other_moniker = unsafe_impl_from_IMoniker(other);

    if (!other)
        return E_INVALIDARG;
    return other_moniker && IsEqualCLSID(&moniker->clsid, &other_moniker->clsid) ? S_OK : S_FALSE;
}

static HRESULT WINAPI NewMoniker_Hash(IMoniker *iface, DWORD *hash)
{
    if (!hash)
        return E_POINTER;
    *hash = impl_from_IMoniker(iface)->clsid.Data1;
    return S_OK;
}

static HRESULT WINAPI NewMoniker_IsRunning(IMoniker *iface, IBindCtx *pbc, IMoniker *left, IMoniker *newly_running)
{
    return S_FALSE;
}

static HRESULT WINAPI NewMoniker_GetTimeOfLastChange(IMoniker *iface, IBindCtx *pbc, IMoniker *left, FILETIME *time)
{
    return MK_E_UNAVAILABLE;
}

static HRESULT WINAPI NewMoniker_Inverse(IMoniker *iface, IMoniker **inverse)
{
    if (!inverse)
        return E_POINTER;
    return CreateAntiMoniker(inverse);
}

static HRESULT WINAPI NewMoniker_CommonPrefixWith(IMoniker *iface, IMoniker *other, IMoniker **prefix)
{
    if (!prefix || !other)
        return E_POINTER;
    *prefix = NULL;
    if (IMoniker_IsEqual(iface, other) != S_OK)
        return MK_E_NOPREFIX;
    IMoniker_AddRef(iface);
    *prefix = iface;
    return MK_S_US;
}

static HRESULT WINAPI NewMoniker_RelativePathTo(IMoniker *iface, IMoniker *other, IMoniker **path)
{
    if (!path)
        return E_POINTER;
    *path = NULL;
    return MK_E_NOTBINDABLE;
}

static HRESULT WINAPI NewMoniker_GetDisplayName(IMoniker *iface, IBindCtx *pbc, IMoniker *left, LPOLESTR *name)
{
    NewMoniker *moniker = impl_from_IMoniker(iface);
    const GUID *guid = &moniker->clsid;
    static const int name_len = 4 + 38 + 1;

    if (!name)
        return E_POINTER;
    if (!(*name = CoTaskMemAlloc(name_len * sizeof(WCHAR))))
        return E_OUTOFMEMORY;
    swprintf(*name, name_len, L"new:{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             guid->Data1, guid->Data2, guid->Data3, guid->Data4[0], guid->Data4[1], guid->Data4[2],
             guid->Data4[3], guid->Data4[4], guid->Data4[5], guid->Data4[6], guid->Data4[7]);
    return S_OK;
}

/* Nothing composes to the right of an instance */
static HRESULT WINAPI NewMoniker_ParseDisplayName(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                 LPOLESTR display_name, ULONG *eaten, IMoniker **result)
{
    if (!eaten || !result)
        return E_POINTER;
    *eaten = 0;
    *result = NULL;
    return MK_E_SYNTAX;
}

static HRESULT WINAPI NewMoniker_IsSystemMoniker(IMoniker *iface, DWORD *mksys)
{
    if (!mksys)
        return E_POINTER;
    *mksys = MKSYS_NONE;
    return S_FALSE;
}

static const IMonikerVtbl NewMonikerVtbl =
{
    NewMoniker_QueryInterface,
    NewMoniker_AddRef,
    NewMoniker_Release,
    NewMoniker_GetClassID,
    NewMoniker_IsDirty,
    NewMoniker_Load,
    NewMoniker_Save,
    NewMoniker_GetSizeMax,
    NewMoniker_BindToObject,
    NewMoniker_BindToStorage,
    NewMoniker_Reduce,
    NewMoniker_ComposeWith,
    NewMoniker_Enum,
    NewMoniker_IsEqual,
    NewMoniker_Hash,
    NewMoniker_IsRunning,
    NewMoniker_GetTimeOfLastChange,
    NewMoniker_Inverse,
    NewMoniker_CommonPrefixWith,
    NewMoniker_RelativePathTo,
    NewMoniker_GetDisplayName,
    NewMoniker_ParseDisplayName,
    NewMoniker_IsSystemMoniker
};

/* "new:" followed by a CLSID with or without braces; *eaten stops after the CLSID.
 * An empty name or a brace never closed is MK_E_SYNTAX, any other bad CLSID CO_E_CLASSSTRING, as on Windows */
HRESULT NewMoniker_ParseClsid(const WCHAR *display_name, CLSID *clsid, ULONG *eaten)
{
    const WCHAR *s = display_name;
    WCHAR uuid[37];
    BOOL braces;
    int i;

    *eaten = 0;
    if (wcsnicmp(s, L"new:", 4))
        return MK_E_SYNTAX;
    s += 4;
    if (!*s)
        return MK_E_SYNTAX;
    if ((braces = (*s == '{')))
        s++;
    for (i = 0; i < 36 && s[i]; i++)
        ;
    if (braces && !wcschr(s, '}'))
        return MK_E_SYNTAX;
    if (i < 36 || (braces && s[36] != '}'))
        return CO_E_CLASSSTRING;
    memcpy(uuid, s, 36 * sizeof(WCHAR));
    uuid[36] = 0;
    if (UuidFromStringW(uuid, clsid) != RPC_S_OK)
        return CO_E_CLASSSTRING;
    s += braces ? 37 : 36;
    *eaten = s - display_name;
    return S_OK;
}

HRESULT NewMoniker_CreateFromDisplayName(const WCHAR *display_name, ULONG *eaten, IMoniker **moniker)
{
    CLSID clsid;
    ULONG n;
    HRESULT hr;

    *eaten = 0;
    *moniker = NULL;
    if (FAILED(hr = NewMoniker_ParseClsid(display_name, &clsid, &n)))
        return hr;
    if (SUCCEEDED(hr = create_new_moniker(&clsid, moniker)))
        *eaten = n;
    return hr;
}

/* The class object: MkParseDisplayName reaches it through the "new" ProgID and asks it for
 * IParseDisplayName; CreateInstance gives an empty moniker for IPersistStream_Load */
static HRESULT WINAPI NewMonikerCF_QueryInterface(IClassFactory *iface, REFIID riid, void **obj);

static ULONG WINAPI NewMonikerCF_AddRef(IClassFactory *iface)
{
    return 2;
}

static ULONG WINAPI NewMonikerCF_Release(IClassFactory *iface)
{
    return 1;
}

static HRESULT WINAPI NewMonikerCF_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **obj)
{
    IMoniker *moniker;
    HRESULT hr;

    if (!obj)
        return E_POINTER;
    *obj = NULL;
    if (outer)
        return CLASS_E_NOAGGREGATION;
    if (FAILED(hr = create_new_moniker(&CLSID_NULL, &moniker)))
        return hr;
    hr = IMoniker_QueryInterface(moniker, riid, obj);
    IMoniker_Release(moniker);
    return hr;
}

static HRESULT WINAPI NewMonikerCF_LockServer(IClassFactory *iface, BOOL lock)
{
    return S_OK;
}

static const IClassFactoryVtbl NewMonikerCFVtbl =
{
    NewMonikerCF_QueryInterface,
    NewMonikerCF_AddRef,
    NewMonikerCF_Release,
    NewMonikerCF_CreateInstance,
    NewMonikerCF_LockServer
};

static IClassFactory NewMonikerCF = { &NewMonikerCFVtbl };

static HRESULT WINAPI NewMonikerParser_QueryInterface(IParseDisplayName *iface, REFIID riid, void **obj)
{
    return NewMonikerCF_QueryInterface(&NewMonikerCF, riid, obj);
}

static ULONG WINAPI NewMonikerParser_AddRef(IParseDisplayName *iface)
{
    return 2;
}

static ULONG WINAPI NewMonikerParser_Release(IParseDisplayName *iface)
{
    return 1;
}

static HRESULT WINAPI NewMonikerParser_ParseDisplayName(IParseDisplayName *iface, IBindCtx *pbc,
                                                        LPOLESTR display_name, ULONG *eaten, IMoniker **result)
{
    TRACE("%p, %p, %s, %p, %p.\n", iface, pbc, debugstr_w(display_name), eaten, result);

    if (!display_name || !eaten || !result)
        return E_POINTER;
    return NewMoniker_CreateFromDisplayName(display_name, eaten, result);
}

static const IParseDisplayNameVtbl NewMonikerParserVtbl =
{
    NewMonikerParser_QueryInterface,
    NewMonikerParser_AddRef,
    NewMonikerParser_Release,
    NewMonikerParser_ParseDisplayName
};

static IParseDisplayName NewMonikerParser = { &NewMonikerParserVtbl };

static HRESULT WINAPI NewMonikerCF_QueryInterface(IClassFactory *iface, REFIID riid, void **obj)
{
    if (!obj)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
        *obj = &NewMonikerCF;
    else if (IsEqualIID(riid, &IID_IParseDisplayName))
        *obj = &NewMonikerParser;
    else
    {
        *obj = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

HRESULT NewMoniker_GetClassObject(REFIID riid, void **obj)
{
    return NewMonikerCF_QueryInterface(&NewMonikerCF, riid, obj);
}
