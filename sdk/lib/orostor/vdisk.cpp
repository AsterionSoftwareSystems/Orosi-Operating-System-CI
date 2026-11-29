/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The system virtual-disk backend: attach and detach through virtdisk.dll when it exists
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

namespace orostor
{

/* The VirtDisk API, bound at run time: Win11 has it, Orosi does not yet (CONTRACTS 8). The
   declarations below are the subset we use, as virtdisk.h defines them. */
namespace
{

typedef HANDLE VDHANDLE;

struct VIRTUAL_STORAGE_TYPE
{
    ULONG DeviceId;
    GUID VendorId;
};

const ULONG DeviceUnknown = 0, DeviceIso = 1, DeviceVhd = 2, DeviceVhdx = 3;
const GUID VendorMicrosoft = { 0xEC984AEC, 0xA0F9, 0x47E9, { 0x90, 0x1F, 0x71, 0x41, 0x5A, 0x66, 0x34, 0x5B } };

const ULONG AccessAttachRo = 0x00010000, AccessAttachRw = 0x00020000, AccessDetach = 0x00040000, AccessGetInfo = 0x00080000;
const ULONG OpenFlagNone = 0;
const ULONG AttachFlagReadOnly = 1, AttachFlagPermanentLifetime = 4;
const ULONG DetachFlagNone = 0;

struct OPEN_VIRTUAL_DISK_PARAMETERS
{
    ULONG Version;      /* 1 */
    struct
    {
        ULONG RWDepth;
    } Version1;
};

struct ATTACH_VIRTUAL_DISK_PARAMETERS
{
    ULONG Version;      /* 1 */
    struct
    {
        ULONG Reserved;
    } Version1;
};

typedef DWORD (WINAPI *OpenVirtualDiskFn)(VIRTUAL_STORAGE_TYPE *, PCWSTR, ULONG, ULONG, OPEN_VIRTUAL_DISK_PARAMETERS *, VDHANDLE *);
typedef DWORD (WINAPI *AttachVirtualDiskFn)(VDHANDLE, PSECURITY_DESCRIPTOR, ULONG, ULONG, ATTACH_VIRTUAL_DISK_PARAMETERS *, LPOVERLAPPED);
typedef DWORD (WINAPI *DetachVirtualDiskFn)(VDHANDLE, ULONG, ULONG);
typedef DWORD (WINAPI *GetVirtualDiskPhysicalPathFn)(VDHANDLE, PULONG, PWSTR);

struct VirtDisk
{
    HMODULE Module;
    OpenVirtualDiskFn Open;
    AttachVirtualDiskFn Attach;
    DetachVirtualDiskFn Detach;
    GetVirtualDiskPhysicalPathFn PhysicalPath;
    bool Ready;
};

const VirtDisk &Bind()
{
    static VirtDisk v;
    static LONG once;
    if (InterlockedCompareExchange(&once, 1, 0) == 0)
    {
        v.Module = LoadLibraryW(L"virtdisk.dll");
        if (v.Module)
        {
            v.Open = (OpenVirtualDiskFn)(void *)GetProcAddress(v.Module, "OpenVirtualDisk");
            v.Attach = (AttachVirtualDiskFn)(void *)GetProcAddress(v.Module, "AttachVirtualDisk");
            v.Detach = (DetachVirtualDiskFn)(void *)GetProcAddress(v.Module, "DetachVirtualDisk");
            v.PhysicalPath = (GetVirtualDiskPhysicalPathFn)(void *)GetProcAddress(v.Module, "GetVirtualDiskPhysicalPath");
            v.Ready = v.Open && v.Attach && v.Detach && v.PhysicalPath;
        }
        InterlockedExchange(&once, 2);
    }
    while (once != 2)
        Sleep(1);
    return v;
}

ULONG DeviceFromPath(const std::wstring &path)
{
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos)
        return DeviceUnknown;
    std::wstring ext = path.substr(dot);
    if (_wcsicmp(ext.c_str(), L".iso") == 0)
        return DeviceIso;
    if (_wcsicmp(ext.c_str(), L".vhd") == 0)
        return DeviceVhd;
    if (_wcsicmp(ext.c_str(), L".vhdx") == 0)
        return DeviceVhdx;
    return DeviceUnknown;
}

} /* namespace */

VdiskCapabilities QueryVdiskCapabilities()
{
    VdiskCapabilities c;
    const VirtDisk &v = Bind();
    if (v.Ready)
        c.Attach.Set(true);
    else
        c.Attach.Fail(ERROR_NOT_SUPPORTED, L"virtdisk.dll");
    return c;
}

HRESULT AttachImage(const std::wstring &path, bool readOnly, std::wstring &physicalPath)
{
    physicalPath.clear();
    const VirtDisk &v = Bind();
    if (!v.Ready)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    VIRTUAL_STORAGE_TYPE type = { DeviceFromPath(path), VendorMicrosoft };
    if (type.DeviceId == DeviceUnknown)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (type.DeviceId == DeviceIso)
        readOnly = true;    /* an ISO is never writable */
    OPEN_VIRTUAL_DISK_PARAMETERS open = {};
    open.Version = 1;
    VDHANDLE h = NULL;
    DWORD err = v.Open(&type, path.c_str(), (readOnly ? AccessAttachRo : AccessAttachRw) | AccessGetInfo | AccessDetach,
                       OpenFlagNone, &open, &h);
    if (err != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(err);
    ATTACH_VIRTUAL_DISK_PARAMETERS attach = {};
    attach.Version = 1;
    /* permanent lifetime: the disk stays after this handle closes, as Disk Management's Attach does */
    err = v.Attach(h, NULL, (readOnly ? AttachFlagReadOnly : 0) | AttachFlagPermanentLifetime, 0, &attach, NULL);
    if (err == ERROR_SUCCESS)
    {
        WCHAR buf[MAX_PATH];
        ULONG size = sizeof(buf);
        if (v.PhysicalPath(h, &size, buf) == ERROR_SUCCESS)
            physicalPath = buf;
    }
    CloseHandle(h);
    return err == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(err);
}

HRESULT DetachImage(const std::wstring &path)
{
    const VirtDisk &v = Bind();
    if (!v.Ready)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    VIRTUAL_STORAGE_TYPE type = { DeviceFromPath(path), VendorMicrosoft };
    if (type.DeviceId == DeviceUnknown)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    OPEN_VIRTUAL_DISK_PARAMETERS open = {};
    open.Version = 1;
    VDHANDLE h = NULL;
    DWORD err = v.Open(&type, path.c_str(), AccessDetach, OpenFlagNone, &open, &h);
    if (err != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(err);
    err = v.Detach(h, DetachFlagNone, 0);
    CloseHandle(h);
    return err == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(err);
}

} /* namespace orostor */
