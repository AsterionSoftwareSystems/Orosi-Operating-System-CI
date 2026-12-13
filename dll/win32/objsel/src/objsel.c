/*
 * PROJECT:     Orosi object picker (objsel.dll)
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     IDsObjectPicker for the local computer (Select Users or Groups)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Clean-room from the public objsel.h contract: Initialize keeps the target computer, the
 * target-computer scope (filters, flags), the options and the attributes to fetch;
 * InvokeDialog runs the dialog and returns the selection through an IDataObject in the
 * CFSTR_DSOP_DS_SELECTION_LIST format (S_OK), or S_FALSE when the user cancels.
 * No directory scopes: a scope list without a target-computer scope is accepted and
 * reduced to the local computer, as a workgroup machine does.
 */
#include "picker.h"
#include <strsafe.h>

typedef struct _OBJECT_PICKER
{
    IDsObjectPicker IDsObjectPicker_iface;
    LONG Ref;
    BOOL Initialized;
    PICK_OPTIONS Options;
    PWSTR *AttributeStorage;
} OBJECT_PICKER;

static LONG ModuleLocks;

static OBJECT_PICKER *PickerFrom(IDsObjectPicker *iface)
{
    return CONTAINING_RECORD(iface, OBJECT_PICKER, IDsObjectPicker_iface);
}

static void ResetOptions(OBJECT_PICKER *p)
{
    ULONG i;
    HeapFree(GetProcessHeap(), 0, p->Options.Target);
    if (p->AttributeStorage)
    {
        for (i = 0; i < p->Options.AttributeCount; i++)
            HeapFree(GetProcessHeap(), 0, p->AttributeStorage[i]);
        HeapFree(GetProcessHeap(), 0, p->AttributeStorage);
    }
    ZeroMemory(&p->Options, sizeof(p->Options));
    p->AttributeStorage = NULL;
    p->Initialized = FALSE;
}

static HRESULT WINAPI Picker_QueryInterface(IDsObjectPicker *iface, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDsObjectPicker))
    {
        *out = iface;
        iface->lpVtbl->AddRef(iface);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Picker_AddRef(IDsObjectPicker *iface)
{
    return InterlockedIncrement(&PickerFrom(iface)->Ref);
}

static ULONG WINAPI Picker_Release(IDsObjectPicker *iface)
{
    OBJECT_PICKER *p = PickerFrom(iface);
    ULONG ref = InterlockedDecrement(&p->Ref);
    if (!ref)
    {
        ResetOptions(p);
        HeapFree(GetProcessHeap(), 0, p);
        InterlockedDecrement(&ModuleLocks);
    }
    return ref;
}

static HRESULT WINAPI Picker_Initialize(IDsObjectPicker *iface, PDSOP_INIT_INFO info)
{
    OBJECT_PICKER *p = PickerFrom(iface);
    ULONG i;
    const DSOP_SCOPE_INIT_INFO *scope = NULL;
    WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD n = ARRAYSIZE(computer);

    if (!info || info->cbSize < sizeof(DSOP_INIT_INFO)) return E_INVALIDARG;
    if (info->cDsScopeInfos && !info->aDsScopeInfos) return E_INVALIDARG;
    if (info->cAttributesToFetch && !info->apwzAttributeNames) return E_INVALIDARG;
    ResetOptions(p);

    /* The target-computer scope drives the local picker; the first scope stands in when
     * the caller asked only for directory scopes (reported in its hr, as documented). */
    for (i = 0; i < info->cDsScopeInfos; i++)
    {
        DSOP_SCOPE_INIT_INFO *s = &info->aDsScopeInfos[i];
        if (s->cbSize < sizeof(DSOP_SCOPE_INIT_INFO)) return E_INVALIDARG;
        s->hr = (s->flType & DSOP_SCOPE_TYPE_TARGET_COMPUTER) ? S_OK : S_FALSE;
        if (!scope && (s->flType & DSOP_SCOPE_TYPE_TARGET_COMPUTER)) scope = s;
    }
    if (!scope && info->cDsScopeInfos) scope = &info->aDsScopeInfos[0];

    if (info->pwzTargetComputer && *info->pwzTargetComputer)
    {
        PCWSTR t = info->pwzTargetComputer;
        while (*t == L'\\') t++;
        p->Options.Target = PickDup(t);
    }
    else
    {
        if (!GetComputerNameW(computer, &n)) return HRESULT_FROM_WIN32(GetLastError());
        p->Options.Target = PickDup(computer);
    }
    if (!p->Options.Target) return E_OUTOFMEMORY;
    p->Options.Downlevel = scope ? scope->FilterFlags.flDownlevel : 0;
    p->Options.ScopeFlags = scope ? scope->flScope : 0;
    p->Options.MultiSelect = (info->flOptions & DSOP_FLAG_MULTISELECT) != 0;
    if (info->cAttributesToFetch)
    {
        p->AttributeStorage = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, info->cAttributesToFetch * sizeof(PWSTR));
        if (!p->AttributeStorage) { ResetOptions(p); return E_OUTOFMEMORY; }
        for (i = 0; i < info->cAttributesToFetch; i++)
        {
            p->AttributeStorage[i] = PickDup(info->apwzAttributeNames[i] ? info->apwzAttributeNames[i] : L"");
            if (!p->AttributeStorage[i]) { p->Options.AttributeCount = i; ResetOptions(p); return E_OUTOFMEMORY; }
        }
        p->Options.AttributeCount = info->cAttributesToFetch;
        p->Options.Attributes = (PCWSTR *)p->AttributeStorage;
    }
    p->Initialized = TRUE;
    return S_OK;
}

static HRESULT WINAPI Picker_InvokeDialog(IDsObjectPicker *iface, HWND parent, IDataObject **out)
{
    OBJECT_PICKER *p = PickerFrom(iface);
    PICK_LIST selected = { 0 };
    HGLOBAL block;
    HRESULT hr;

    if (!out) return E_POINTER;
    *out = NULL;
    if (!p->Initialized) return E_UNEXPECTED;
    hr = PickRunDialog(parent, &p->Options, &selected);
    if (hr != S_OK) { PickListFree(&selected); return hr; }
    block = PickBuildSelectionList(&p->Options, &selected);
    PickListFree(&selected);
    if (!block) return E_OUTOFMEMORY;
    hr = PickCreateDataObject(block, out);
    if (FAILED(hr)) GlobalFree(block);
    return hr;
}

static const IDsObjectPickerVtbl PickerVtbl =
{
    Picker_QueryInterface, Picker_AddRef, Picker_Release, Picker_Initialize, Picker_InvokeDialog
};

static HRESULT CreatePicker(REFIID riid, void **out)
{
    OBJECT_PICKER *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*p));
    HRESULT hr;
    if (!p) return E_OUTOFMEMORY;
    p->IDsObjectPicker_iface.lpVtbl = &PickerVtbl;
    p->Ref = 1;
    InterlockedIncrement(&ModuleLocks);
    hr = p->IDsObjectPicker_iface.lpVtbl->QueryInterface(&p->IDsObjectPicker_iface, riid, out);
    p->IDsObjectPicker_iface.lpVtbl->Release(&p->IDsObjectPicker_iface);
    return hr;
}

/* --- class factory --- */
typedef struct _PICKER_FACTORY { IClassFactory IClassFactory_iface; } PICKER_FACTORY;

static HRESULT WINAPI Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
    {
        *out = iface;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Factory_AddRef(IClassFactory *iface) { return 2; }
static ULONG WINAPI Factory_Release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI Factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    return CreatePicker(riid, out);
}

static HRESULT WINAPI Factory_LockServer(IClassFactory *iface, BOOL lock)
{
    if (lock) InterlockedIncrement(&ModuleLocks); else InterlockedDecrement(&ModuleLocks);
    return S_OK;
}

static const IClassFactoryVtbl FactoryVtbl =
{
    Factory_QueryInterface, Factory_AddRef, Factory_Release, Factory_CreateInstance, Factory_LockServer
};

static PICKER_FACTORY Factory = { { &FactoryVtbl } };

HINSTANCE PickModule;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        PickModule = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return ModuleLocks ? S_FALSE : S_OK;
}

HRESULT WINAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualCLSID(rclsid, &CLSID_DsObjectPicker)) return CLASS_E_CLASSNOTAVAILABLE;
    return Factory.IClassFactory_iface.lpVtbl->QueryInterface(&Factory.IClassFactory_iface, riid, out);
}
