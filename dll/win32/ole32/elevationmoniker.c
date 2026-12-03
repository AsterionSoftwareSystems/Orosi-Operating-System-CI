/*
 * PROJECT:     LiberNT
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The "Elevation:" moniker, parsing and the binding policy before AppInfo activation exists
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "wine/debug.h"
#include "ole2.h"
#include "moniker.h"

WINE_DEFAULT_DEBUG_CHANNEL(ole);

typedef struct
{
    IMoniker IMoniker_iface;
    LONG ref;
    BOOL highest;
    BOOL has_clsid;
    CLSID clsid;            /* from the "!new:{CLSID}" part */
} ElevationMoniker;

static const IMonikerVtbl ElevationMonikerVtbl;

static inline ElevationMoniker *impl_from_IMoniker(IMoniker *iface)
{
    return CONTAINING_RECORD(iface, ElevationMoniker, IMoniker_iface);
}

static ElevationMoniker *unsafe_impl_from_IMoniker(IMoniker *iface)
{
    if (!iface || iface->lpVtbl != &ElevationMonikerVtbl)
        return NULL;
    return impl_from_IMoniker(iface);
}

/* UAC is on unless EnableLUA was explicitly 0 when this boot started, as on Windows */
static BOOL uac_enabled(void)
{
    DWORD value = 1, size = sizeof(value);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\Session Manager",
                     L"EnableLUABoot", RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
        return value != 0;
    size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
                     L"EnableLUA", RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS)
        return TRUE;
    return value != 0;
}

static HRESULT WINAPI ElevationMoniker_QueryInterface(IMoniker *iface, REFIID riid, void **obj)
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

static ULONG WINAPI ElevationMoniker_AddRef(IMoniker *iface)
{
    return InterlockedIncrement(&impl_from_IMoniker(iface)->ref);
}

static ULONG WINAPI ElevationMoniker_Release(IMoniker *iface)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface);
    ULONG ref = InterlockedDecrement(&moniker->ref);

    if (!ref)
        free(moniker);
    return ref;
}

/* An elevation request is not persisted or passed between processes */
static HRESULT WINAPI ElevationMoniker_GetClassID(IMoniker *iface, CLSID *clsid)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI ElevationMoniker_IsDirty(IMoniker *iface)
{
    return S_FALSE;
}

static HRESULT WINAPI ElevationMoniker_Load(IMoniker *iface, IStream *stream)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI ElevationMoniker_Save(IMoniker *iface, IStream *stream, BOOL clear_dirty)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI ElevationMoniker_GetSizeMax(IMoniker *iface, ULARGE_INTEGER *size)
{
    return E_NOTIMPL;
}

/* The token type of this process (TokenElevationType*) and whether it is elevated */
static DWORD caller_elevation(BOOL *elevated)
{
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    TOKEN_ELEVATION elevation = { 0 };
    HANDLE token;
    DWORD size;

    *elevated = FALSE;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return TokenElevationTypeDefault;
    GetTokenInformation(token, TokenElevationType, &type, sizeof(type), &size);
    if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
        *elevated = elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return type;
}

/* UAC off, an elevated caller, or Highest for a user with no split token: plain activation of a
 * local server with the caller's token, as on Windows (an in-proc class is REGDB_E_CLASSNOTREG).
 * A limited caller, and Administrator for a standard user (AppInfo's credential prompt), go to
 * AppInfo; neither is ever activated unelevated. */
static HRESULT WINAPI ElevationMoniker_BindToObject(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                   REFIID riid, void **obj)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface);
    BIND_OPTS3 bindopts;
    DWORD type, clsctx;
    BOOL elevated;
    HRESULT hr;

    TRACE("%p, %p, %p, %s, %p.\n", iface, pbc, left, debugstr_guid(riid), obj);

    if (!obj)
        return E_POINTER;
    *obj = NULL;
    if (!pbc)
        return E_INVALIDARG;
    if (left || !moniker->has_clsid)
        return MK_E_NOOBJECT;

    memset(&bindopts, 0, sizeof(bindopts));
    bindopts.cbStruct = sizeof(bindopts);
    if (FAILED(hr = IBindCtx_GetBindOptions(pbc, (BIND_OPTS *)&bindopts)))
        return hr;
    clsctx = CLSCTX_LOCAL_SERVER |
             (bindopts.dwClassContext & (CLSCTX_ACTIVATE_32_BIT_SERVER | CLSCTX_ACTIVATE_64_BIT_SERVER));

    type = caller_elevation(&elevated);
    if (!uac_enabled() || elevated || (type == TokenElevationTypeDefault && moniker->highest))
        return CoCreateInstance(&moniker->clsid, NULL, clsctx, riid, obj);
    /* hwnd is in BIND_OPTS3 only; a smaller structure leaves it NULL */
    return ElevationMoniker_ActivateElevated(&moniker->clsid, moniker->highest, clsctx,
                                             bindopts.cbStruct >= sizeof(BIND_OPTS3) ? bindopts.hwnd : NULL,
                                             riid, obj);
}

static HRESULT WINAPI ElevationMoniker_BindToStorage(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                    REFIID riid, void **obj)
{
    if (!obj)
        return E_POINTER;
    *obj = NULL;
    return MK_E_NOSTORAGE;
}

static HRESULT WINAPI ElevationMoniker_Reduce(IMoniker *iface, IBindCtx *pbc, DWORD how_far,
                                             IMoniker **left, IMoniker **reduced)
{
    if (!reduced)
        return E_POINTER;
    IMoniker_AddRef(iface);
    *reduced = iface;
    return MK_S_REDUCED_TO_SELF;
}

static HRESULT WINAPI ElevationMoniker_ComposeWith(IMoniker *iface, IMoniker *right, BOOL only_if_not_generic,
                                                  IMoniker **result)
{
    if (!result || !right)
        return E_POINTER;
    *result = NULL;
    if (only_if_not_generic)
        return MK_E_NEEDGENERIC;
    return CreateGenericComposite(iface, right, result);
}

static HRESULT WINAPI ElevationMoniker_Enum(IMoniker *iface, BOOL forward, IEnumMoniker **enum_moniker)
{
    if (!enum_moniker)
        return E_POINTER;
    *enum_moniker = NULL;
    return S_OK;
}

static HRESULT WINAPI ElevationMoniker_IsEqual(IMoniker *iface, IMoniker *other)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface), *other_moniker = unsafe_impl_from_IMoniker(other);

    if (!other)
        return E_INVALIDARG;
    if (!other_moniker || other_moniker->highest != moniker->highest ||
        other_moniker->has_clsid != moniker->has_clsid ||
        (moniker->has_clsid && !IsEqualCLSID(&moniker->clsid, &other_moniker->clsid)))
        return S_FALSE;
    return S_OK;
}

static HRESULT WINAPI ElevationMoniker_Hash(IMoniker *iface, DWORD *hash)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface);

    if (!hash)
        return E_POINTER;
    *hash = moniker->clsid.Data1 ^ (moniker->highest ? 2 : 1);
    return S_OK;
}

static HRESULT WINAPI ElevationMoniker_IsRunning(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                IMoniker *newly_running)
{
    return S_FALSE;
}

static HRESULT WINAPI ElevationMoniker_GetTimeOfLastChange(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                          FILETIME *time)
{
    return MK_E_UNAVAILABLE;
}

static HRESULT WINAPI ElevationMoniker_Inverse(IMoniker *iface, IMoniker **inverse)
{
    if (!inverse)
        return E_POINTER;
    return CreateAntiMoniker(inverse);
}

static HRESULT WINAPI ElevationMoniker_CommonPrefixWith(IMoniker *iface, IMoniker *other, IMoniker **prefix)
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

static HRESULT WINAPI ElevationMoniker_RelativePathTo(IMoniker *iface, IMoniker *other, IMoniker **path)
{
    if (!path)
        return E_POINTER;
    *path = NULL;
    return MK_E_NOTBINDABLE;
}

static HRESULT WINAPI ElevationMoniker_GetDisplayName(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                     LPOLESTR *name)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface);
    const WCHAR *level = moniker->highest ? L"Highest" : L"Administrator";
    const GUID *guid = &moniker->clsid;
    int len = 10 + 13 + 5 + 38 + 1;

    if (!name)
        return E_POINTER;
    if (!moniker->has_clsid)
        return MK_E_SYNTAX;
    if (!(*name = CoTaskMemAlloc(len * sizeof(WCHAR))))
        return E_OUTOFMEMORY;
    swprintf(*name, len, L"Elevation:%s!new:{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", level,
             guid->Data1, guid->Data2, guid->Data3, guid->Data4[0], guid->Data4[1], guid->Data4[2],
             guid->Data4[3], guid->Data4[4], guid->Data4[5], guid->Data4[6], guid->Data4[7]);
    return S_OK;
}

/* Only "!new:{CLSID}" may follow. The moniker takes it in and is itself the result: a generic
 * composite with nothing to its left binds only through the running object table. */
static HRESULT WINAPI ElevationMoniker_ParseDisplayName(IMoniker *iface, IBindCtx *pbc, IMoniker *left,
                                                       LPOLESTR display_name, ULONG *eaten, IMoniker **result)
{
    ElevationMoniker *moniker = impl_from_IMoniker(iface);
    ULONG new_eaten;
    CLSID clsid;
    HRESULT hr;

    TRACE("%p, %p, %p, %s, %p, %p.\n", iface, pbc, left, debugstr_w(display_name), eaten, result);

    if (!display_name || !eaten || !result)
        return E_POINTER;
    *eaten = 0;
    *result = NULL;
    if (moniker->has_clsid || display_name[0] != '!')
        return MK_E_SYNTAX;
    if (FAILED(hr = NewMoniker_ParseClsid(display_name + 1, &clsid, &new_eaten)))
        return hr;
    moniker->clsid = clsid;
    moniker->has_clsid = TRUE;
    IMoniker_AddRef(iface);
    *result = iface;
    *eaten = 1 + new_eaten;
    return S_OK;
}

static HRESULT WINAPI ElevationMoniker_IsSystemMoniker(IMoniker *iface, DWORD *mksys)
{
    if (!mksys)
        return E_POINTER;
    *mksys = MKSYS_NONE;
    return S_FALSE;
}

static const IMonikerVtbl ElevationMonikerVtbl =
{
    ElevationMoniker_QueryInterface,
    ElevationMoniker_AddRef,
    ElevationMoniker_Release,
    ElevationMoniker_GetClassID,
    ElevationMoniker_IsDirty,
    ElevationMoniker_Load,
    ElevationMoniker_Save,
    ElevationMoniker_GetSizeMax,
    ElevationMoniker_BindToObject,
    ElevationMoniker_BindToStorage,
    ElevationMoniker_Reduce,
    ElevationMoniker_ComposeWith,
    ElevationMoniker_Enum,
    ElevationMoniker_IsEqual,
    ElevationMoniker_Hash,
    ElevationMoniker_IsRunning,
    ElevationMoniker_GetTimeOfLastChange,
    ElevationMoniker_Inverse,
    ElevationMoniker_CommonPrefixWith,
    ElevationMoniker_RelativePathTo,
    ElevationMoniker_GetDisplayName,
    ElevationMoniker_ParseDisplayName,
    ElevationMoniker_IsSystemMoniker
};

/* "Elevation:Administrator" or "Elevation:Highest"; MkParseDisplayName then hands the rest,
 * which must be "!new:{CLSID}", to ParseDisplayName */
HRESULT ElevationMoniker_CreateFromDisplayName(const WCHAR *display_name, ULONG *eaten, IMoniker **moniker)
{
    const WCHAR *level = display_name + 10;
    ElevationMoniker *object;
    BOOL highest;
    int len;

    *eaten = 0;
    *moniker = NULL;
    if (wcsnicmp(display_name, L"Elevation:", 10))
        return MK_E_SYNTAX;
    for (len = 0; level[len] && level[len] != '!'; len++)
        ;
    if (len == 13 && !wcsnicmp(level, L"Administrator", 13))
        highest = FALSE;
    else if (len == 7 && !wcsnicmp(level, L"Highest", 7))
        highest = TRUE;
    else
        return MK_E_SYNTAX;
    if (level[len] != '!')
        return MK_E_SYNTAX;

    if (!(object = calloc(1, sizeof(*object))))
        return E_OUTOFMEMORY;
    object->IMoniker_iface.lpVtbl = &ElevationMonikerVtbl;
    object->ref = 1;
    object->highest = highest;
    *moniker = &object->IMoniker_iface;
    *eaten = (level + len) - display_name;
    return S_OK;
}
