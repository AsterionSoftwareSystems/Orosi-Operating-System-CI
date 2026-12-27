/*
 * PROJECT:     LiberNT MSI SIP
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Opens the package a trust check is about through the handle it was given
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <stdarg.h>
#include <stdlib.h>
#include "windef.h"
#include "winbase.h"
#include "wincrypt.h"
#include "mssip.h"
#define COBJMACROS
#include "objbase.h"
#include "wine/debug.h"
#include "msisip_private.h"

WINE_DEFAULT_DEBUG_CHANNEL(msisip);

/* A read-only ILockBytes over a file handle: the storage reads the very file the caller
 * holds, so a name that is pointed elsewhere after the open does not change what is hashed */
struct handle_lockbytes
{
    ILockBytes ILockBytes_iface;
    LONG ref;
    HANDLE file;
};

static inline struct handle_lockbytes *impl_from_ILockBytes(ILockBytes *iface)
{
    return CONTAINING_RECORD(iface, struct handle_lockbytes, ILockBytes_iface);
}

static HRESULT WINAPI handle_lockbytes_QueryInterface(ILockBytes *iface, REFIID riid, void **obj)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ILockBytes))
    {
        *obj = iface;
        ILockBytes_AddRef(iface);
        return S_OK;
    }
    *obj = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI handle_lockbytes_AddRef(ILockBytes *iface)
{
    return InterlockedIncrement(&impl_from_ILockBytes(iface)->ref);
}

static ULONG WINAPI handle_lockbytes_Release(ILockBytes *iface)
{
    struct handle_lockbytes *lockbytes = impl_from_ILockBytes(iface);
    ULONG ref = InterlockedDecrement(&lockbytes->ref);

    if (!ref)
    {
        CloseHandle(lockbytes->file);
        free(lockbytes);
    }
    return ref;
}

static HRESULT WINAPI handle_lockbytes_ReadAt(ILockBytes *iface, ULARGE_INTEGER offset, void *buffer, ULONG size,
                                              ULONG *read)
{
    struct handle_lockbytes *lockbytes = impl_from_ILockBytes(iface);
    OVERLAPPED ov = { 0 };
    DWORD done = 0;

    ov.Offset = offset.LowPart;
    ov.OffsetHigh = offset.HighPart;
    if (!ReadFile(lockbytes->file, buffer, size, &done, &ov) && GetLastError() != ERROR_HANDLE_EOF)
    {
        if (read) *read = 0;
        return STG_E_READFAULT;
    }
    if (read) *read = done;
    return S_OK;
}

static HRESULT WINAPI handle_lockbytes_WriteAt(ILockBytes *iface, ULARGE_INTEGER offset, const void *buffer,
                                               ULONG size, ULONG *written)
{
    if (written) *written = 0;
    return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI handle_lockbytes_Flush(ILockBytes *iface)
{
    return S_OK;
}

static HRESULT WINAPI handle_lockbytes_SetSize(ILockBytes *iface, ULARGE_INTEGER size)
{
    return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI handle_lockbytes_LockRegion(ILockBytes *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size,
                                                  DWORD type)
{
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI handle_lockbytes_UnlockRegion(ILockBytes *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size,
                                                    DWORD type)
{
    return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI handle_lockbytes_Stat(ILockBytes *iface, STATSTG *stat, DWORD flag)
{
    struct handle_lockbytes *lockbytes = impl_from_ILockBytes(iface);
    LARGE_INTEGER size;

    if (!GetFileSizeEx(lockbytes->file, &size))
        return HRESULT_FROM_WIN32(GetLastError());
    memset(stat, 0, sizeof(*stat));
    stat->type = STGTY_LOCKBYTES;
    stat->cbSize.QuadPart = size.QuadPart;
    stat->grfMode = STGM_READ;
    /* no region locks: the holder of the handle already keeps writers out */
    stat->grfLocksSupported = 0;
    return S_OK;
}

static ILockBytesVtbl handle_lockbytes_vtbl =
{
    handle_lockbytes_QueryInterface,
    handle_lockbytes_AddRef,
    handle_lockbytes_Release,
    handle_lockbytes_ReadAt,
    handle_lockbytes_WriteAt,
    handle_lockbytes_Flush,
    handle_lockbytes_SetSize,
    handle_lockbytes_LockRegion,
    handle_lockbytes_UnlockRegion,
    handle_lockbytes_Stat,
};

/* The trust provider opens the file once and passes the handle in the subject info (and a
 * caller may pass its own); read through it when there is one, by name only when there is not */
HRESULT msisip_open_subject(const SIP_SUBJECTINFO *info, IStorage **stg)
{
    struct handle_lockbytes *lockbytes;
    HRESULT hr;

    *stg = NULL;
    if (!info->hFile || info->hFile == INVALID_HANDLE_VALUE)
    {
        return StgOpenStorage(info->pwsFileName, NULL, STGM_DIRECT | STGM_READ | STGM_SHARE_DENY_WRITE,
                              NULL, 0, stg);
    }

    if (!(lockbytes = malloc(sizeof(*lockbytes))))
        return E_OUTOFMEMORY;
    if (!DuplicateHandle(GetCurrentProcess(), info->hFile, GetCurrentProcess(), &lockbytes->file, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        free(lockbytes);
        return hr;
    }
    lockbytes->ILockBytes_iface.lpVtbl = &handle_lockbytes_vtbl;
    lockbytes->ref = 1;
    hr = StgOpenStorageOnILockBytes(&lockbytes->ILockBytes_iface, NULL, STGM_DIRECT | STGM_READ | STGM_SHARE_DENY_WRITE,
                                    NULL, 0, stg);
    if (FAILED(hr))
        TRACE("couldn't open the storage of handle %p: %#lx\n", info->hFile, hr);
    ILockBytes_Release(&lockbytes->ILockBytes_iface);
    return hr;
}
