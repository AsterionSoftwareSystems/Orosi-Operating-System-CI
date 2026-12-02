/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Enumeration of disks, optical drives and volumes through device interfaces
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <winuser.h>
#include <winreg.h>
#include <setupapi.h>
#include <ntddcdrm.h>
#include <algorithm>

namespace orostor
{

static const ULONGLONG MiB = 1024ull * 1024ull;

DWORD Ioctl(HANDLE h, DWORD code, const void *in, DWORD inLen, std::vector<BYTE> &out, DWORD initial)
{
    DWORD size = initial;

    for (int attempt = 0; attempt < 8; attempt++)
    {
        DWORD returned = 0;

        out.assign(size, 0);
        if (DeviceIoControl(h, code, (LPVOID)in, inLen, out.data(), size, &returned, NULL))
        {
            out.resize(returned);
            return ERROR_SUCCESS;
        }
        DWORD err = GetLastError();
        if (err != ERROR_INSUFFICIENT_BUFFER && err != ERROR_MORE_DATA)
        {
            out.clear();
            return err;
        }
        size *= 4;
    }
    out.clear();
    return ERROR_INSUFFICIENT_BUFFER;
}

DWORD QueryProperty(HANDLE h, STORAGE_PROPERTY_ID id, std::vector<BYTE> &out)
{
    STORAGE_PROPERTY_QUERY query = {};
    STORAGE_DESCRIPTOR_HEADER header = {};
    DWORD returned = 0;

    query.PropertyId = id;
    query.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                         &header, sizeof(header), &returned, NULL))
        return GetLastError();
    if (returned < sizeof(header) || header.Size < sizeof(header))
        return ERROR_NOT_SUPPORTED;
    return Ioctl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), out, header.Size);
}

static std::wstring Trimmed(const std::string &s)
{
    size_t b = s.find_first_not_of(' '), e = s.find_last_not_of(' ');
    std::wstring w;

    if (b == std::string::npos)
        return w;
    for (size_t i = b; i <= e; i++)
        w.push_back((wchar_t)(unsigned char)s[i]);
    return w;
}

static std::wstring DescriptorString(const std::vector<BYTE> &buf, ULONG offset)
{
    if (!offset || offset >= buf.size())
        return std::wstring();
    const char *p = (const char *)buf.data() + offset;
    size_t n = strnlen(p, buf.size() - offset);
    return Trimmed(std::string(p, n));
}

static void ReadDescriptor(HANDLE h, Disk &d)
{
    std::vector<BYTE> buf;

    if (QueryProperty(h, StorageDeviceProperty, buf) != ERROR_SUCCESS ||
        buf.size() < sizeof(STORAGE_DEVICE_DESCRIPTOR))
        return;
    const STORAGE_DEVICE_DESCRIPTOR *desc = (const STORAGE_DEVICE_DESCRIPTOR *)buf.data();
    d.Bus = desc->BusType;
    d.RemovableMedia = desc->RemovableMedia != FALSE;
    d.Vendor = DescriptorString(buf, desc->VendorIdOffset);
    d.Product = DescriptorString(buf, desc->ProductIdOffset);
    d.Revision = DescriptorString(buf, desc->ProductRevisionOffset);
    d.Id.Serial = DescriptorString(buf, desc->SerialNumberOffset);
}

static void ReadProperties(HANDLE h, Disk &d)
{
    std::vector<BYTE> buf;
    DWORD err;

    err = QueryProperty(h, StorageAccessAlignmentProperty, buf);
    if (err == ERROR_SUCCESS && buf.size() >= sizeof(STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR))
    {
        const STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR *a = (const STORAGE_ACCESS_ALIGNMENT_DESCRIPTOR *)buf.data();
        d.PhysicalSector.Set(a->BytesPerPhysicalSector);
        d.AlignmentOffset.Set(a->BytesOffsetForSectorAlignment);
    }
    else
    {
        d.PhysicalSector.Fail(PropertyError(err), L"StorageAccessAlignmentProperty");
        d.AlignmentOffset.Fail(PropertyError(err), L"StorageAccessAlignmentProperty");
    }

    err = QueryProperty(h, StorageDeviceSeekPenaltyProperty, buf);
    if (err == ERROR_SUCCESS && buf.size() >= sizeof(DEVICE_SEEK_PENALTY_DESCRIPTOR))
        d.SeekPenalty.Set(((const DEVICE_SEEK_PENALTY_DESCRIPTOR *)buf.data())->IncursSeekPenalty != FALSE);
    else
        d.SeekPenalty.Fail(PropertyError(err), L"StorageDeviceSeekPenaltyProperty");

    err = QueryProperty(h, StorageDeviceTrimProperty, buf);
    if (err == ERROR_SUCCESS && buf.size() >= sizeof(DEVICE_TRIM_DESCRIPTOR))
        d.Trim.Set(((const DEVICE_TRIM_DESCRIPTOR *)buf.data())->TrimEnabled != FALSE);
    else
        d.Trim.Fail(PropertyError(err), L"StorageDeviceTrimProperty");

    STORAGE_HOTPLUG_INFO hot = {};
    DWORD returned;
    if (DeviceIoControl(h, IOCTL_STORAGE_GET_HOTPLUG_INFO, NULL, 0, &hot, sizeof(hot), &returned, NULL))
        d.Hotplug.Set(hot.DeviceHotplug != FALSE);
    else
        d.Hotplug.Fail(GetLastError(), L"IOCTL_STORAGE_GET_HOTPLUG_INFO");

    if (d.RemovableMedia || d.IsOptical)
    {
        if (DeviceIoControl(h, IOCTL_STORAGE_CHECK_VERIFY2, NULL, 0, NULL, 0, &returned, NULL))
            d.MediaPresent.Set(true);
        else if (GetLastError() == ERROR_NOT_READY || GetLastError() == ERROR_NO_MEDIA_IN_DRIVE)
            d.MediaPresent.Set(false);
        else
            d.MediaPresent.Fail(GetLastError(), L"IOCTL_STORAGE_CHECK_VERIFY2");
    }
    else
    {
        d.MediaPresent.Set(true);
    }

    if (!d.IsOptical)
    {
        if (DeviceIoControl(h, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &returned, NULL))
            d.Writable.Set(true);
        else if (GetLastError() == ERROR_WRITE_PROTECT)
            d.Writable.Set(false);
        else
            d.Writable.Fail(GetLastError(), L"IOCTL_DISK_IS_WRITABLE");

        GET_DISK_ATTRIBUTES attr = {};
        if (DeviceIoControl(h, IOCTL_DISK_GET_DISK_ATTRIBUTES, NULL, 0, &attr, sizeof(attr), &returned, NULL))
            d.Attributes.Set(attr.Attributes);
        else
            d.Attributes.Fail(GetLastError(), L"IOCTL_DISK_GET_DISK_ATTRIBUTES");
    }
    else
    {
        /* the fixed-disk writability and attribute IOCTLs do not apply to optical media */
        d.Writable.Fail(ERROR_NOT_SUPPORTED, L"IOCTL_DISK_IS_WRITABLE");
        d.Attributes.Fail(ERROR_NOT_SUPPORTED, L"IOCTL_DISK_GET_DISK_ATTRIBUTES");
    }
}

static void ReadGeometry(HANDLE h, HANDLE readHandle, Disk &d)
{
    std::vector<BYTE> buf;
    DWORD err;

    if (d.IsOptical)
    {
        /* FILE_READ_ACCESS on the CD-ROM class: needs the read handle */
        err = Ioctl(readHandle, IOCTL_CDROM_GET_DRIVE_GEOMETRY_EX, NULL, 0, buf, sizeof(DISK_GEOMETRY_EX) + 64);
    }
    else
    {
        err = Ioctl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, buf, sizeof(DISK_GEOMETRY_EX) + 64);
    }
    if (err == ERROR_SUCCESS && buf.size() >= FIELD_OFFSET(DISK_GEOMETRY_EX, Data))
    {
        const DISK_GEOMETRY_EX *g = (const DISK_GEOMETRY_EX *)buf.data();
        d.Id.Size = (ULONGLONG)g->DiskSize.QuadPart;
        d.LogicalSector = g->Geometry.BytesPerSector;
    }
}

static void ReadLayout(HANDLE h, HANDLE readHandle, Disk &d)
{
    std::vector<BYTE> buf;
    DWORD err;
    const DWORD initial = sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 31 * sizeof(PARTITION_INFORMATION_EX);

    err = Ioctl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf, initial);
    if (err == ERROR_ACCESS_DENIED && readHandle != INVALID_HANDLE_VALUE)
        err = Ioctl(readHandle, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf, initial);
    if (err != ERROR_SUCCESS || buf.size() < FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry))
    {
        d.LayoutRead.Fail(err ? err : ERROR_INVALID_DATA, L"IOCTL_DISK_GET_DRIVE_LAYOUT_EX");
        return;
    }
    d.LayoutRead.Set(true);

    const DRIVE_LAYOUT_INFORMATION_EX *l = (const DRIVE_LAYOUT_INFORMATION_EX *)buf.data();
    ULONG count = l->PartitionCount;
    ULONG fit = (ULONG)((buf.size() - FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry)) /
                        sizeof(PARTITION_INFORMATION_EX));

    d.Id.Style = (PARTITION_STYLE)l->PartitionStyle;
    d.UsableStart = 0;
    d.UsableEnd = d.Id.Size;
    if (d.Id.Style == PARTITION_STYLE_GPT)
    {
        d.Id.GptId = l->Gpt.DiskId;
        d.UsableStart = (ULONGLONG)l->Gpt.StartingUsableOffset.QuadPart;
        d.UsableEnd = d.UsableStart + (ULONGLONG)l->Gpt.UsableLength.QuadPart;
    }
    else if (d.Id.Style == PARTITION_STYLE_MBR)
    {
        d.Id.MbrSignature = l->Mbr.Signature;
        d.UsableStart = d.LogicalSector ? d.LogicalSector : 512;
    }
    else
    {
        return; /* RAW: not initialised, no regions */
    }

    for (ULONG i = 0; i < count && i < fit; i++)
    {
        const PARTITION_INFORMATION_EX &e = l->PartitionEntry[i];
        Partition p;

        if (e.PartitionLength.QuadPart == 0)
            continue;
        p.Number = e.PartitionNumber;
        p.Offset = (ULONGLONG)e.StartingOffset.QuadPart;
        p.Length = (ULONGLONG)e.PartitionLength.QuadPart;
        if (e.PartitionStyle == PARTITION_STYLE_GPT)
        {
            p.Type = e.Gpt.PartitionType;
            p.Id = e.Gpt.PartitionId;
            p.GptAttributes = e.Gpt.Attributes;
            p.Name.assign(e.Gpt.Name, wcsnlen(e.Gpt.Name, ARRAYSIZE(e.Gpt.Name)));
            p.Kind = GptKind(p.Type);
        }
        else
        {
            if (e.Mbr.PartitionType == PARTITION_ENTRY_UNUSED)
                continue;
            p.MbrType = e.Mbr.PartitionType;
            p.BootIndicator = e.Mbr.BootIndicator != FALSE;
            p.Kind = MbrKind(p.MbrType);
        }
        d.Parts.push_back(p);
        /* sector 0 holds the table: an entry starting there is the stack's superfloppy view */
        if (p.Offset == 0)
            d.SuperFloppy = true;
    }
    AddFreeRegions(d.Parts, d.UsableStart, d.UsableEnd, MiB);
}

static void ReadInterfaces(const GUID &iface, bool optical, Snapshot &snap, const std::wstring *onlyInstance = nullptr)
{
    HDEVINFO set = SetupDiGetClassDevsW(&iface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);

    if (set == INVALID_HANDLE_VALUE)
    {
        snap.Issues.push_back({ optical ? L"CD-ROM interfaces" : L"disk interfaces",
                                L"SetupDiGetClassDevsW", GetLastError() });
        return;
    }
    for (DWORD index = 0;; index++)
    {
        SP_DEVICE_INTERFACE_DATA ifd = {};
        SP_DEVINFO_DATA dev = {};
        ifd.cbSize = sizeof(ifd);
        dev.cbSize = sizeof(dev);
        DWORD need = 0;

        if (!SetupDiEnumDeviceInterfaces(set, NULL, &iface, index, &ifd))
            break;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, NULL, 0, &need, NULL);
        if (!need)
            continue;
        std::vector<BYTE> detailBuf(need);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)detailBuf.data();
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, detail, need, NULL, &dev))
            continue;

        Disk d;
        WCHAR text[512];

        d.IsOptical = optical;
        d.Id.InterfacePath = detail->DevicePath;
        if (SetupDiGetDeviceInstanceIdW(set, &dev, text, ARRAYSIZE(text), NULL))
            d.Id.InstanceId = text;
        if (onlyInstance && _wcsicmp(d.Id.InstanceId.c_str(), onlyInstance->c_str()) != 0)
            continue;
        if (SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_FRIENDLYNAME, NULL, (PBYTE)text, sizeof(text) - sizeof(WCHAR), NULL) ||
            SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_DEVICEDESC, NULL, (PBYTE)text, sizeof(text) - sizeof(WCHAR), NULL))
        {
            text[ARRAYSIZE(text) - 1] = 0;
            d.FriendlyName = text;
        }

        Handle h(OpenDevice(d.Id.InterfacePath, 0));
        if (!h.Valid())
        {
            snap.Issues.push_back({ d.Id.InterfacePath, L"CreateFileW", GetLastError() });
            continue;
        }

        STORAGE_DEVICE_NUMBER number = {};
        DWORD returned;
        if (!DeviceIoControl(h.Get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &number, sizeof(number), &returned, NULL))
        {
            snap.Issues.push_back({ d.Id.InterfacePath, L"IOCTL_STORAGE_GET_DEVICE_NUMBER", GetLastError() });
            continue;
        }
        d.Id.Number = number.DeviceNumber;

        /* only some IOCTLs need FILE_READ_ACCESS; unelevated this open fails and they report AccessDenied */
        Handle readHandle(OpenDevice(d.Id.InterfacePath, GENERIC_READ));

        ReadDescriptor(h.Get(), d);
        ReadProperties(h.Get(), d);
        if (d.MediaPresent.Ok() && d.MediaPresent.Value)
            ReadGeometry(h.Get(), readHandle.Get(), d);
        if (!optical && d.Id.Size)
            ReadLayout(h.Get(), readHandle.Get(), d);
        else if (!optical)
            d.LayoutRead.Fail(ERROR_NOT_READY, L"IOCTL_DISK_GET_DRIVE_GEOMETRY_EX");

        d.Class = Classify(d.Bus, d.RemovableMedia, d.Hotplug.Ok() && d.Hotplug.Value, optical);
        snap.Disks.push_back(d);
    }
    SetupDiDestroyDeviceInfoList(set);
}

static std::wstring VolumeOfPath(const wchar_t *path)
{
    WCHAR mount[MAX_PATH], volume[64];

    if (!GetVolumePathNameW(path, mount, ARRAYSIZE(mount)) ||
        !GetVolumeNameForVolumeMountPointW(mount, volume, ARRAYSIZE(volume)))
        return std::wstring();
    return volume;
}

/* onlyDisk >= 0: keep only volumes on that disk, plus any whose extents cannot be read */
static void ReadVolume(const wchar_t *name, Snapshot &snap, LONG onlyDisk = -1)
{
    Volume v;
    std::wstring device(name);
    std::vector<BYTE> buf;

    v.GuidPath = name;
    if (!device.empty() && device[device.size() - 1] == L'\\')
        device.erase(device.size() - 1);

    Handle h(OpenDevice(device, 0));
    if (h.Valid())
    {
        DWORD err = Ioctl(h.Get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, NULL, 0, buf, sizeof(VOLUME_DISK_EXTENTS) + 3 * sizeof(DISK_EXTENT));
        if (err == ERROR_SUCCESS && buf.size() >= sizeof(VOLUME_DISK_EXTENTS))
        {
            const VOLUME_DISK_EXTENTS *x = (const VOLUME_DISK_EXTENTS *)buf.data();
            for (DWORD i = 0; i < x->NumberOfDiskExtents &&
                 FIELD_OFFSET(VOLUME_DISK_EXTENTS, Extents) + (i + 1) * sizeof(DISK_EXTENT) <= buf.size(); i++)
                v.Extents.push_back({ x->Extents[i].DiskNumber, (ULONGLONG)x->Extents[i].StartingOffset.QuadPart,
                                      (ULONGLONG)x->Extents[i].ExtentLength.QuadPart });
            v.ExtentsKnown = true;
            if (onlyDisk >= 0)
            {
                bool on = false;
                for (const Extent &x : v.Extents)
                    if (x.Disk == (ULONG)onlyDisk)
                        on = true;
                if (!on)
                    return;
            }
        }
        else
        {
            STORAGE_DEVICE_NUMBER number = {};
            DWORD returned;
            if (DeviceIoControl(h.Get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &number, sizeof(number), &returned, NULL) &&
                number.DeviceType == FILE_DEVICE_CD_ROM)
            {
                if (onlyDisk >= 0)
                    return;     /* an optical volume is never on the target disk */
                v.OpticalDisk = snap.FindDisk(number.DeviceNumber, true);
                v.ExtentsKnown = v.OpticalDisk >= 0;
            }
            else
                snap.Issues.push_back({ v.GuidPath, L"IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS", err });
        }
    }
    else
    {
        snap.Issues.push_back({ v.GuidPath, L"CreateFileW", GetLastError() });
    }

    DWORD need = 0;
    GetVolumePathNamesForVolumeNameW(name, NULL, 0, &need);
    if (need)
    {
        std::vector<WCHAR> paths(need + 1, 0);
        if (GetVolumePathNamesForVolumeNameW(name, paths.data(), need, &need))
            for (const WCHAR *p = paths.data(); *p; p += wcslen(p) + 1)
                v.MountPoints.push_back(p);
    }

    WCHAR label[MAX_PATH + 1], fs[MAX_PATH + 1];
    DWORD maxComponent;
    if (GetVolumeInformationW(name, label, ARRAYSIZE(label), &v.Serial, &maxComponent, &v.FsFlags, fs, ARRAYSIZE(fs)))
    {
        v.Mounted.Set(true);
        v.Label = label;
        v.FileSystem = fs;

        ULARGE_INTEGER avail, total, freeBytes;
        if (GetDiskFreeSpaceExW(name, &avail, &total, &freeBytes))
        {
            v.Capacity.Set(total.QuadPart);
            v.Free.Set(freeBytes.QuadPart);
        }
        else
        {
            v.Capacity.Fail(GetLastError(), L"GetDiskFreeSpaceExW");
            v.Free.Fail(GetLastError(), L"GetDiskFreeSpaceExW");
        }
    }
    else if (GetLastError() == ERROR_UNRECOGNIZED_VOLUME)
    {
        v.Mounted.Set(false);  /* no file system: RAW */
    }
    else
    {
        v.Mounted.Fail(GetLastError(), L"GetVolumeInformationW");
    }
    snap.Volumes.push_back(v);
}

static std::wstring DeviceNameOfVolume(const std::wstring &guidPath)
{
    /* "\\?\Volume{...}\" -> "Volume{...}" -> \Device\HarddiskVolumeN */
    WCHAR target[MAX_PATH];
    if (guidPath.size() < 6)
        return std::wstring();
    std::wstring dos = guidPath.substr(4, guidPath.size() - 5);
    if (!QueryDosDeviceW(dos.c_str(), target, ARRAYSIZE(target)))
        return std::wstring();
    return target;
}

static std::wstring ReadRegString(HKEY root, const wchar_t *key, const wchar_t *value, DWORD type)
{
    WCHAR data[2048] = {};
    DWORD size = sizeof(data) - 2 * sizeof(WCHAR);
    if (RegGetValueW(root, key, value, type == REG_MULTI_SZ ? RRF_RT_REG_MULTI_SZ : RRF_RT_REG_SZ,
                     NULL, data, &size) != ERROR_SUCCESS)
        return std::wstring();
    return std::wstring(data, size / sizeof(WCHAR));
}

/* NtQuerySystemInformation(SystemPageFileInformation); not in the user-mode SDK headers */
struct PageFileRecord
{
    ULONG NextEntryOffset;
    ULONG TotalSize;
    ULONG TotalInUse;
    ULONG PeakUsage;
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};

/* Paging-file names as the kernel reports them; false when the query itself failed */
static bool QueryPageFiles(std::vector<std::wstring> &names)
{
    typedef LONG (NTAPI *PQSI)(ULONG, PVOID, ULONG, PULONG);
    PQSI query = (PQSI)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    const ULONG SystemPageFileInformation = 18;
    const LONG StatusInfoLengthMismatch = (LONG)0xC0000004;
    std::vector<BYTE> buf(4096);
    ULONG need = 0;
    LONG status = -1;

    if (!query)
        return false;
    for (int attempt = 0; attempt < 6; attempt++)
    {
        status = query(SystemPageFileInformation, buf.data(), (ULONG)buf.size(), &need);
        if (status != StatusInfoLengthMismatch)
            break;
        buf.assign(need > buf.size() ? need + 256 : buf.size() * 2, 0);
    }
    if (status < 0)
        return false;
    if (need == 0)
        return true;    /* no paging file */

    for (ULONG offset = 0; offset + sizeof(PageFileRecord) <= buf.size();)
    {
        const PageFileRecord *r = (const PageFileRecord *)(buf.data() + offset);
        const BYTE *name = (const BYTE *)r->Buffer;
        if (!name || name < buf.data() || name + r->Length > buf.data() + buf.size())
            return false;
        names.push_back(std::wstring((const WCHAR *)name, r->Length / sizeof(WCHAR)));
        if (!r->NextEntryOffset)
            break;
        offset += r->NextEntryOffset;
    }
    return true;
}

/* The volume GUID path a paging-file name lives on, or empty when it cannot be resolved */
static std::wstring PageFileVolume(const std::wstring &nt)
{
    PathKind kind;
    std::wstring key;
    WCHAR volume[64];

    if (!ParsePageFileName(nt, kind, key))
        return std::wstring();
    switch (kind)
    {
        case PathKind::DriveRoot:
            if (!GetVolumeNameForVolumeMountPointW((key + L"\\").c_str(), volume, ARRAYSIZE(volume)))
                return std::wstring();
            return volume;
        case PathKind::VolumeGuid:
            return L"\\\\?\\" + key + L"\\";
        case PathKind::NtDevice:
        {
            /* every volume, not only the snapshot's: a targeted snapshot holds one disk */
            WCHAR name[MAX_PATH];
            std::wstring found;
            HANDLE find = FindFirstVolumeW(name, ARRAYSIZE(name));
            if (find == INVALID_HANDLE_VALUE)
                return std::wstring();
            do
            {
                if (_wcsicmp(DeviceNameOfVolume(name).c_str(), key.c_str()) == 0)
                    found = name;
            } while (found.empty() && FindNextVolumeW(find, name, ARRAYSIZE(name)));
            FindVolumeClose(find);
            return found;
        }
    }
    return std::wstring();
}

static void AssignRoles(Snapshot &snap)
{
    WCHAR windir[MAX_PATH];
    std::wstring boot;
    int bootDisk = -1;
    bool unknownAll = false;

    /* every lookup that fails leaves the affected volumes RoleUnknown, never "no role" */
    if (GetWindowsDirectoryW(windir, ARRAYSIZE(windir)))
        boot = VolumeOfPath(windir);
    if (boot.empty())
    {
        unknownAll = true;
        snap.Issues.push_back({ L"Windows directory", L"GetVolumeNameForVolumeMountPointW", GetLastError() });
    }

    /* The kernel reports one paging file today (CONTRACTS 11b), so the list smss writes to
       ExistingPageFiles is merged in; a name that does not resolve leaves every volume Unknown */
    std::vector<std::wstring> pageVolumes, pageNames;
    if (!QueryPageFiles(pageNames))
    {
        unknownAll = true;
        snap.Issues.push_back({ L"paging files", L"NtQuerySystemInformation(SystemPageFileInformation)", ERROR_NOT_SUPPORTED });
    }
    std::wstring existing = ReadRegString(HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", L"ExistingPageFiles", REG_MULTI_SZ);
    for (size_t pos = 0; pos < existing.size();)
    {
        size_t end = existing.find(L'\0', pos);
        std::wstring entry = existing.substr(pos, end == std::wstring::npos ? std::wstring::npos : end - pos);
        if (!entry.empty())
            pageNames.push_back(entry);
        if (end == std::wstring::npos)
            break;
        pos = end + 1;
    }
    for (const std::wstring &n : pageNames)
    {
        std::wstring v = PageFileVolume(n);
        if (v.empty())
        {
            unknownAll = true;
            snap.Issues.push_back({ n, L"paging file volume (SystemPageFileInformation / ExistingPageFiles)", ERROR_PATH_NOT_FOUND });
        }
        else
        {
            pageVolumes.push_back(v);
        }
    }

    std::wstring systemDevice = ReadRegString(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemPartition", REG_SZ);
    while (!systemDevice.empty() && systemDevice[systemDevice.size() - 1] == 0)
        systemDevice.erase(systemDevice.size() - 1);

    bool systemFromRegistry = false;
    for (Volume &v : snap.Volumes)
    {
        if (unknownAll)
            v.Roles |= RoleUnknown;
        if (!boot.empty() && _wcsicmp(v.GuidPath.c_str(), boot.c_str()) == 0)
        {
            v.Roles |= RoleBoot;
            if (!v.Extents.empty())
                bootDisk = snap.FindDisk(v.Extents[0].Disk, false);
        }
        for (const std::wstring &p : pageVolumes)
            if (_wcsicmp(v.GuidPath.c_str(), p.c_str()) == 0)
                v.Roles |= RolePageFile;
        if (!systemDevice.empty() && _wcsicmp(DeviceNameOfVolume(v.GuidPath).c_str(), systemDevice.c_str()) == 0)
        {
            v.Roles |= RoleSystem;
            systemFromRegistry = true;
        }
    }

    std::vector<bool> linked(snap.Volumes.size(), false);
    for (size_t di = 0; di < snap.Disks.size(); di++)
    {
        for (const Partition &p : snap.Disks[di].Parts)
        {
            if (p.Volume < 0)
                continue;
            linked[p.Volume] = true;
            Volume &v = snap.Volumes[p.Volume];
            if (p.Kind == PartKind::Recovery)
                v.Roles |= RoleRecovery;
            if (!systemFromRegistry && (int)di == bootDisk &&
                (p.Kind == PartKind::Esp || (snap.Disks[di].Id.Style == PARTITION_STYLE_MBR && p.BootIndicator)))
                v.Roles |= RoleSystem;
        }
    }
    for (size_t vi = 0; vi < snap.Volumes.size(); vi++)
    {
        Volume &v = snap.Volumes[vi];
        if (v.OpticalDisk >= 0)
            continue;
        /* extents not read, or no partition matches them: we cannot tell what it holds */
        if (!v.ExtentsKnown || !linked[vi])
            v.Roles |= RoleUnknown;
    }
}

static int ClassOrder(const Disk &d)
{
    return (int)d.Class;
}

static void Link(Snapshot &snap)
{
    for (size_t vi = 0; vi < snap.Volumes.size(); vi++)
    {
        for (const Extent &x : snap.Volumes[vi].Extents)
        {
            int di = snap.FindDisk(x.Disk, false);
            if (di < 0)
                continue;
            for (Partition &p : snap.Disks[di].Parts)
                if (p.Kind != PartKind::Free && p.Offset == x.Offset)
                    p.Volume = (int)vi;
        }
    }

    /* A superfloppy (a USB stick or card formatted without a partition table) has a volume at
       offset 0 and no partition entry: it stood unlinked, so RoleUnknown, so every action was
       refused (owner report 11-29). It becomes one data region over the volume. */
    for (size_t vi = 0; vi < snap.Volumes.size(); vi++)
    {
        const Volume &v = snap.Volumes[vi];
        if (v.OpticalDisk >= 0 || v.Extents.size() != 1 || v.Extents[0].Offset != 0)
            continue;
        int di = snap.FindDisk(v.Extents[0].Disk, false);
        if (di < 0)
            continue;
        Disk &d = snap.Disks[di];
        bool any = false;
        for (const Partition &p : d.Parts)
            if (p.Kind != PartKind::Free)
                any = true;
        if (any || !d.LayoutRead.Ok())
            continue;
        Partition p;
        p.Kind = PartKind::Data;
        p.Offset = 0;
        p.Length = v.Extents[0].Length;
        p.Volume = (int)vi;
        d.Parts.clear();
        d.Parts.push_back(p);
        if (d.Id.Size > p.Length)
            AddFreeRegions(d.Parts, p.Length, d.Id.Size, MiB);
        d.SuperFloppy = true;
    }
}

static void ReadVolumes(Snapshot &snap, LONG onlyDisk)
{
    WCHAR name[MAX_PATH];
    HANDLE find = FindFirstVolumeW(name, ARRAYSIZE(name));
    if (find == INVALID_HANDLE_VALUE)
    {
        snap.Issues.push_back({ L"volumes", L"FindFirstVolumeW", GetLastError() });
        return;
    }
    do
        ReadVolume(name, snap, onlyDisk);
    while (FindNextVolumeW(find, name, ARRAYSIZE(name)));
    FindVolumeClose(find);
}

static void MarkUnmounted(Snapshot &snap)
{
    for (Volume &v : snap.Volumes)
        v.Unmounted = v.OpticalDisk < 0 && v.MountPoints.empty() && HasUnmountRecord(v.GuidPath);
}

HRESULT Enumerate(Snapshot &out)
{
    Snapshot snap;

    ReadInterfaces(IfDisk, false, snap);
    ReadInterfaces(IfCdrom, true, snap);
    std::stable_sort(snap.Disks.begin(), snap.Disks.end(), [](const Disk &a, const Disk &b)
    {
        if (ClassOrder(a) != ClassOrder(b))
            return ClassOrder(a) < ClassOrder(b);
        return a.Id.Number < b.Id.Number;
    });

    ReadVolumes(snap, -1);
    Link(snap);
    AssignRoles(snap);
    MarkUnmounted(snap);

    out.Swap(snap);
    return S_OK;
}

HRESULT EnumerateTarget(const DiskIdentity &id, Snapshot &out)
{
    Snapshot snap;

    ReadInterfaces(IfDisk, false, snap, &id.InstanceId);
    if (snap.Disks.size() != 1 || !SameDevice(snap.Disks[0].Id, id))
        return HRESULT_FROM_WIN32(ERROR_DEV_NOT_EXIST);
    ReadVolumes(snap, (LONG)snap.Disks[0].Id.Number);
    Link(snap);
    AssignRoles(snap);
    MarkUnmounted(snap);
    out.Swap(snap);
    return S_OK;
}

} /* namespace orostor */
