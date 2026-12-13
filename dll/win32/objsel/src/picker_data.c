/*
 * PROJECT:     Orosi object picker (objsel.dll)
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     IDataObject that hands the CFSTR_DSOP_DS_SELECTION_LIST block to the caller
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#include "picker.h"

typedef struct _PICK_DATA_OBJECT
{
    IDataObject IDataObject_iface;
    LONG Ref;
    HGLOBAL Block;
    CLIPFORMAT Format;
} PICK_DATA_OBJECT;

static PICK_DATA_OBJECT *FromIface(IDataObject *iface)
{
    return CONTAINING_RECORD(iface, PICK_DATA_OBJECT, IDataObject_iface);
}

static HRESULT WINAPI Data_QueryInterface(IDataObject *iface, REFIID riid, void **out)
{
    if (!out) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDataObject))
    {
        *out = iface;
        iface->lpVtbl->AddRef(iface);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Data_AddRef(IDataObject *iface)
{
    return InterlockedIncrement(&FromIface(iface)->Ref);
}

static ULONG WINAPI Data_Release(IDataObject *iface)
{
    PICK_DATA_OBJECT *d = FromIface(iface);
    ULONG ref = InterlockedDecrement(&d->Ref);
    if (!ref)
    {
        /* The selection block owns SAFEARRAYs inside its VARIANTs. */
        PDS_SELECTION_LIST list = GlobalLock(d->Block);
        if (list)
        {
            ULONG i, j;
            for (i = 0; i < list->cItems; i++)
                for (j = 0; j < list->cFetchedAttributes; j++)
                    VariantClear(&list->aDsSelection[i].pvarFetchedAttributes[j]);
            GlobalUnlock(d->Block);
        }
        GlobalFree(d->Block);
        HeapFree(GetProcessHeap(), 0, d);
    }
    return ref;
}

static BOOL Wanted(PICK_DATA_OBJECT *d, const FORMATETC *fe)
{
    return fe && fe->cfFormat == d->Format && (fe->tymed & TYMED_HGLOBAL) && fe->dwAspect == DVASPECT_CONTENT;
}

/* A copy of the block: the caller frees its STGMEDIUM and we keep ours. The VARIANT
 * SAFEARRAYs are copied too so both blocks stay independent. */
static HRESULT CopyBlock(HGLOBAL Source, HGLOBAL *Out)
{
    SIZE_T size = GlobalSize(Source);
    BYTE *src = GlobalLock(Source), *dst;
    HGLOBAL copy;
    PDS_SELECTION_LIST list;
    ULONG i, j;
    if (!src) return E_OUTOFMEMORY;
    copy = GlobalAlloc(GMEM_MOVEABLE, size);
    dst = copy ? GlobalLock(copy) : NULL;
    if (!dst) { GlobalUnlock(Source); if (copy) GlobalFree(copy); return E_OUTOFMEMORY; }
    memcpy(dst, src, size);
    list = (PDS_SELECTION_LIST)dst;
    for (i = 0; i < list->cItems; i++)
    {
        DS_SELECTION *s = &list->aDsSelection[i];
        /* pointers inside the block are absolute: rebase them */
#define REBASE(p) if (p) p = (void *)(dst + ((BYTE *)(p) - src))
        REBASE(s->pwzName); REBASE(s->pwzADsPath); REBASE(s->pwzClass); REBASE(s->pwzUPN); REBASE(s->pvarFetchedAttributes);
#undef REBASE
        for (j = 0; j < list->cFetchedAttributes; j++)
        {
            VARIANT *v = &s->pvarFetchedAttributes[j];
            if (V_VT(v) == (VT_ARRAY | VT_UI1))
            {
                SAFEARRAY *dup = NULL;
                if (SUCCEEDED(SafeArrayCopy(V_ARRAY(v), &dup))) V_ARRAY(v) = dup; else VariantInit(v);
            }
        }
    }
    GlobalUnlock(copy);
    GlobalUnlock(Source);
    *Out = copy;
    return S_OK;
}

static HRESULT WINAPI Data_GetData(IDataObject *iface, FORMATETC *fe, STGMEDIUM *stm)
{
    PICK_DATA_OBJECT *d = FromIface(iface);
    HRESULT hr;
    if (!fe || !stm) return E_INVALIDARG;
    if (!Wanted(d, fe)) return DV_E_FORMATETC;
    ZeroMemory(stm, sizeof(*stm));
    hr = CopyBlock(d->Block, &stm->hGlobal);
    if (FAILED(hr)) return hr;
    stm->tymed = TYMED_HGLOBAL;
    stm->pUnkForRelease = NULL;
    return S_OK;
}

static HRESULT WINAPI Data_GetDataHere(IDataObject *iface, FORMATETC *fe, STGMEDIUM *stm)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Data_QueryGetData(IDataObject *iface, FORMATETC *fe)
{
    return Wanted(FromIface(iface), fe) ? S_OK : DV_E_FORMATETC;
}

static HRESULT WINAPI Data_GetCanonicalFormatEtc(IDataObject *iface, FORMATETC *in, FORMATETC *out)
{
    if (!out) return E_INVALIDARG;
    *out = *in;
    out->ptd = NULL;
    return DATA_S_SAMEFORMATETC;
}

static HRESULT WINAPI Data_SetData(IDataObject *iface, FORMATETC *fe, STGMEDIUM *stm, BOOL release)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI Data_EnumFormatEtc(IDataObject *iface, DWORD direction, IEnumFORMATETC **out)
{
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT WINAPI Data_DAdvise(IDataObject *iface, FORMATETC *fe, DWORD flags, IAdviseSink *sink, DWORD *conn)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI Data_DUnadvise(IDataObject *iface, DWORD conn)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static HRESULT WINAPI Data_EnumDAdvise(IDataObject *iface, IEnumSTATDATA **out)
{
    return OLE_E_ADVISENOTSUPPORTED;
}

static const IDataObjectVtbl DataVtbl =
{
    Data_QueryInterface, Data_AddRef, Data_Release,
    Data_GetData, Data_GetDataHere, Data_QueryGetData, Data_GetCanonicalFormatEtc,
    Data_SetData, Data_EnumFormatEtc, Data_DAdvise, Data_DUnadvise, Data_EnumDAdvise
};

HRESULT PickCreateDataObject(HGLOBAL Block, IDataObject **Out)
{
    PICK_DATA_OBJECT *d;
    if (!Out) return E_POINTER;
    *Out = NULL;
    d = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*d));
    if (!d) return E_OUTOFMEMORY;
    d->IDataObject_iface.lpVtbl = &DataVtbl;
    d->Ref = 1;
    d->Block = Block;
    d->Format = (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_DSOP_DS_SELECTION_LIST);
    *Out = &d->IDataObject_iface;
    return S_OK;
}
