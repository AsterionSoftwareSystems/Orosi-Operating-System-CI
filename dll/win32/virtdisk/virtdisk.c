/*
 * PROJECT:     Orosi virtual disk API
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     OpenVirtualDisk, AttachVirtualDisk, DetachVirtualDisk for ISO images
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <windows.h>
#include <winerror.h>
#include <virtdisk.h>

#define ISO_SECTOR      2048
#define ISO_VD_FIRST    16
#define ISO_VD_LAST     31
#define ATTACH_KNOWN    (ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY | ATTACH_VIRTUAL_DISK_FLAG_NO_DRIVE_LETTER | \
                         ATTACH_VIRTUAL_DISK_FLAG_PERMANENT_LIFETIME | ATTACH_VIRTUAL_DISK_FLAG_NO_LOCAL_HOST)

typedef struct _VDISK
{
    struct _VDISK *Next;
    HANDLE File;
    ULONG DeviceId;
    ULONG Access;
    LONG Unit;                  /* CD-ROM number once attached, -1 before */
} VDISK;

static SRWLOCK g_Lock = SRWLOCK_INIT;
static VDISK *g_List;

/* The kernel side arrives with the virtual DVD-ROM driver; until then nothing can be attached. */
static DWORD BackendAttach(VDISK *Disk, ULONG Flags)
{
    UNREFERENCED_PARAMETER(Disk);
    UNREFERENCED_PARAMETER(Flags);
    return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;
}

static DWORD BackendDetach(VDISK *Disk)
{
    Disk->Unit = -1;
    return ERROR_NOT_READY;     /* nothing is attached until the kernel side exists */
}

/* Handles are plain file handles and CloseHandle is not seen here: an entry outlives its handle,
   and a reused value is taken for the old disk until the next open. A device handle removes both. */
static VDISK *Lookup(HANDLE Handle, BOOL Remove)
{
    VDISK **link, *disk;

    for (link = &g_List; (disk = *link) != NULL; link = &disk->Next)
    {
        if (disk->File == Handle)
        {
            if (Remove)
                *link = disk->Next;
            return disk;
        }
    }
    return NULL;
}

static BOOL HasExtension(PCWSTR Path, PCWSTR Ext)
{
    SIZE_T len = lstrlenW(Path), elen = lstrlenW(Ext);

    return len > elen && !lstrcmpiW(Path + len - elen, Ext);
}

static BOOL ReadAt(HANDLE File, ULONGLONG Offset, PVOID Buffer, DWORD Size)
{
    LARGE_INTEGER pos;
    DWORD got;

    pos.QuadPart = Offset;
    return SetFilePointerEx(File, pos, NULL, FILE_BEGIN) && ReadFile(File, Buffer, Size, &got, NULL) && got == Size;
}

/* An ISO 9660 or UDF image carries a recognition descriptor in its first sixteen sectors after the system area. */
static BOOL LooksLikeIso(HANDLE File)
{
    BYTE id[5];
    ULONG sector;

    for (sector = ISO_VD_FIRST; sector <= ISO_VD_LAST; sector++)
    {
        if (!ReadAt(File, (ULONGLONG)sector * ISO_SECTOR + 1, id, sizeof(id)))
            return FALSE;
        if (!memcmp(id, "CD001", 5) || !memcmp(id, "BEA01", 5))
            return TRUE;
    }
    return FALSE;
}

static BOOL LooksLikeVhd(HANDLE File)
{
    BYTE id[8];

    return ReadAt(File, 0, id, sizeof(id)) && (!memcmp(id, "conectix", 8) || !memcmp(id, "vhdxfile", 8));
}

DWORD WINAPI OpenVirtualDisk(PVIRTUAL_STORAGE_TYPE Type, PCWSTR Path, VIRTUAL_DISK_ACCESS_MASK Access,
                             OPEN_VIRTUAL_DISK_FLAG Flags, POPEN_VIRTUAL_DISK_PARAMETERS Params, PHANDLE Handle)
{
    ULONG dev;
    HANDLE file;
    VDISK *disk, *stale;
    DWORD err;

    if (!Type || !Path || !Handle)
        return ERROR_INVALID_PARAMETER;
    UNREFERENCED_PARAMETER(Flags);
    *Handle = NULL;
    if (Params && Params->Version > OPEN_VIRTUAL_DISK_VERSION_2)
        return ERROR_INVALID_PARAMETER;

    dev = Type->DeviceId;
    if (dev == VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN)
    {
        /* The type comes from the extension; a raw .img needs the caller to name it. */
        if (HasExtension(Path, L".iso"))
            dev = VIRTUAL_STORAGE_TYPE_DEVICE_ISO;
        else if (HasExtension(Path, L".vhd"))
            dev = VIRTUAL_STORAGE_TYPE_DEVICE_VHD;
        else if (HasExtension(Path, L".vhdx"))
            dev = VIRTUAL_STORAGE_TYPE_DEVICE_VHDX;
        else
            return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;
    }
    if (dev > VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
        return ERROR_VIRTDISK_PROVIDER_NOT_FOUND;

    file = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError();

    if (dev != VIRTUAL_STORAGE_TYPE_DEVICE_ISO)
    {
        /* Only ISO is mountable here: a real VHD is unsupported, anything else is corrupt as for Windows. */
        err = LooksLikeVhd(file) ? ERROR_NOT_SUPPORTED : ERROR_FILE_CORRUPT;
        CloseHandle(file);
        return err;
    }
    if (!LooksLikeIso(file))
    {
        CloseHandle(file);
        return ERROR_FILE_CORRUPT;
    }

    disk = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*disk));
    if (!disk)
    {
        err = ERROR_NOT_ENOUGH_MEMORY;
        CloseHandle(file);
        return err;
    }
    disk->File = file;
    disk->DeviceId = dev;
    disk->Access = Access;
    disk->Unit = -1;

    AcquireSRWLockExclusive(&g_Lock);
    stale = Lookup(file, TRUE);
    if (stale)
        HeapFree(GetProcessHeap(), 0, stale);
    disk->Next = g_List;
    g_List = disk;
    ReleaseSRWLockExclusive(&g_Lock);

    *Handle = file;
    return ERROR_SUCCESS;
}

DWORD WINAPI AttachVirtualDisk(HANDLE Handle, PSECURITY_DESCRIPTOR Sd, ATTACH_VIRTUAL_DISK_FLAG Flags,
                               ULONG ProviderFlags, PATTACH_VIRTUAL_DISK_PARAMETERS Params, LPOVERLAPPED Overlapped)
{
    VDISK *disk;
    DWORD err;

    UNREFERENCED_PARAMETER(Sd);
    UNREFERENCED_PARAMETER(ProviderFlags);
    UNREFERENCED_PARAMETER(Params);
    UNREFERENCED_PARAMETER(Overlapped);

    if (Flags & ~ATTACH_KNOWN)
        return ERROR_INVALID_PARAMETER;

    AcquireSRWLockExclusive(&g_Lock);
    disk = Lookup(Handle, FALSE);
    if (!disk)
        err = ERROR_INVALID_HANDLE;
    else if (!(disk->Access & VIRTUAL_DISK_ACCESS_ATTACH_RO) || !(Flags & ATTACH_VIRTUAL_DISK_FLAG_READ_ONLY))
        err = ERROR_ACCESS_DENIED;      /* an ISO is read-only: Windows refuses a read-write attach */
    else
        err = BackendAttach(disk, Flags);
    ReleaseSRWLockExclusive(&g_Lock);
    return err;
}

DWORD WINAPI DetachVirtualDisk(HANDLE Handle, DETACH_VIRTUAL_DISK_FLAG Flags, ULONG ProviderFlags)
{
    VDISK *disk;
    DWORD err;

    UNREFERENCED_PARAMETER(ProviderFlags);
    if (Flags != DETACH_VIRTUAL_DISK_FLAG_NONE)
        return ERROR_INVALID_PARAMETER;

    AcquireSRWLockExclusive(&g_Lock);
    disk = Lookup(Handle, FALSE);
    if (!disk)
        err = ERROR_INVALID_HANDLE;
    else if (!(disk->Access & VIRTUAL_DISK_ACCESS_DETACH))
        err = ERROR_ACCESS_DENIED;
    else
        err = BackendDetach(disk);
    ReleaseSRWLockExclusive(&g_Lock);
    return err;
}

DWORD WINAPI GetVirtualDiskPhysicalPath(HANDLE Handle, PULONG Size, PWSTR Path)
{
    VDISK *disk;
    WCHAR text[32];
    ULONG need;
    DWORD err = ERROR_SUCCESS;

    if (!Size || (*Size && !Path))
        return ERROR_INVALID_PARAMETER;

    AcquireSRWLockShared(&g_Lock);
    disk = Lookup(Handle, FALSE);
    if (!disk)
        err = ERROR_INVALID_HANDLE;
    else if (disk->Unit < 0)
        err = ERROR_DEV_NOT_EXIST;
    else
    {
        PWSTR end;
        WCHAR digits[12];
        int n = 0;
        ULONG unit = disk->Unit;

        lstrcpyW(text, L"\\\\.\\CDROM");
        do
            digits[n++] = L'0' + unit % 10;
        while (unit /= 10);
        for (end = text + lstrlenW(text); n; )
            *end++ = digits[--n];
        *end = UNICODE_NULL;
        need = (lstrlenW(text) + 1) * sizeof(WCHAR);
        if (*Size < need)
            err = ERROR_INSUFFICIENT_BUFFER;
        else
            lstrcpyW(Path, text);
        *Size = need;
    }
    ReleaseSRWLockShared(&g_Lock);
    return err;
}
