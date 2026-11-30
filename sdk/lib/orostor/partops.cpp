/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Destructive changes: delete partition, new simple volume, format, erase, restore an image
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"

#include <winreg.h>
#include <sddl.h>
#include <objbase.h>
#include <utility>
#include <wchar.h>
#include <strsafe.h>
#include <subauth.h>     /* UNICODE_STRING for the fmifs prototypes */
#include <fmifs/fmifs.h>

namespace orostor
{

static const ULONGLONG MiB = 1024ull * 1024ull;
static const GUID BasicData = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };

int PartSlot(const Disk &d, size_t index)
{
    int data = 0;
    switch (d.Parts[index].Kind)
    {
        case PartKind::Free:     return -1;
        case PartKind::Esp:      return 0;
        case PartKind::Msr:      return 1;
        case PartKind::Recovery: return 2;
        case PartKind::Other:
        case PartKind::Extended: return 7;
        default:
            for (size_t i = 0; i < index; i++)
                if (d.Parts[i].Kind == PartKind::Data || d.Parts[i].Kind == PartKind::LdmData)
                    data++;
            return 3 + data % 4;
    }
}

static std::wstring Size(ULONGLONG b)
{
    WCHAR buf[32];
    double v = (double)b;
    const wchar_t *u[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    int i = 0;
    while (v >= 1024.0 && i < 4) { v /= 1024.0; i++; }
    StringCchPrintfW(buf, ARRAYSIZE(buf), L"%.1f %s", v, u[i]);
    return buf;
}

static std::wstring ConfirmName(const Disk &d)
{
    if (!d.Product.empty())
        return d.Product;
    WCHAR buf[16];
    StringCchPrintfW(buf, ARRAYSIZE(buf), L"Disk %lu", d.Id.Number);
    return buf;
}

bool FormatterAvailable(const wchar_t *fs)
{
    /* NTFS and FAT32 have a formatter in Orosi (CONTRACTS 7); exFAT only where uexfat.dll exists */
    if (_wcsicmp(fs, L"NTFS") == 0 || _wcsicmp(fs, L"FAT32") == 0)
        return true;
    if (_wcsicmp(fs, L"exFAT") != 0)
        return false;
    WCHAR path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH - 12);
    if (!n || n >= MAX_PATH - 12)
        return false;
    StringCchCatW(path, ARRAYSIZE(path), L"\\uexfat.dll");
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static bool FsAllowed(const std::wstring &fs)
{
    return FormatterAvailable(fs.c_str());
}

/* Re-identify and check everything a change needs; vol is set for partition/volume kinds */
static HRESULT Check(const ChangeRequest &r, Snapshot &snap, size_t &part)
{
    HRESULT hr = EnumerateTarget(r.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (d.IsOptical || !d.LayoutRead.Ok() || d.Id.Style == PARTITION_STYLE_RAW)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != r.Revision)
        return ORO_E_CHANGED;
    if (d.Writable.Ok() && !d.Writable.Value)
        return HRESULT_FROM_WIN32(ERROR_WRITE_PROTECT);

    /* a superfloppy has no table to change; format, erase and initialize still apply */
    if (d.SuperFloppy && (r.Kind == ChangeKind::DeletePartition || r.Kind == ChangeKind::CreateVolume ||
                          r.Kind == ChangeKind::RestoreImage))
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);     /* a superfloppy image is restored whole-disk */
    for (part = 0; part < d.Parts.size(); part++)
        if (d.Parts[part].Offset == r.Offset && (r.Kind == ChangeKind::CreateVolume) == (d.Parts[part].Kind == PartKind::Free) &&
            (r.Kind != ChangeKind::RestoreImage || d.Parts[part].Length == r.Length))
            break;
    if (part == d.Parts.size())
        return ORO_E_CHANGED;
    const Partition &p = d.Parts[part];

    switch (r.Kind)
    {
        case ChangeKind::EraseDisk:
        case ChangeKind::InitializeDisk:
        case ChangeKind::UnmountVolume:
        case ChangeKind::MountVolume:
        case ChangeKind::UnmountAll:
        case ChangeKind::MountAll:
        case ChangeKind::AddPath:
        case ChangeKind::RemovePath:
        case ChangeKind::ChangePath:
        case ChangeKind::EjectDisk:
            return E_INVALIDARG;    /* disk-level kinds go through CheckDisk, mount kinds through mountops */
        case ChangeKind::DeletePartition:
            if (p.Kind == PartKind::Extended || p.Kind == PartKind::LdmData || p.Kind == PartKind::LdmMetadata)
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            if (PartIsProtected(snap, p))
                return ORO_E_PROTECTED;
            break;
        case ChangeKind::FormatVolume:
            if (p.Volume < 0 || PartIsProtected(snap, p))
                return p.Volume < 0 ? HRESULT_FROM_WIN32(ERROR_UNRECOGNIZED_VOLUME) : ORO_E_PROTECTED;
            if (!FsAllowed(r.FileSystem) || r.Label.size() > 32)
                return E_INVALIDARG;
            break;
        case ChangeKind::RestoreImage:
            if (p.Kind == PartKind::Extended || p.Kind == PartKind::LdmData || p.Kind == PartKind::LdmMetadata)
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            if (PartIsProtected(snap, p))
                return ORO_E_PROTECTED;
            {
                ImageInfo info;
                HRESULT ihr = CheckImageFits(r.Image, p.Length, d.LogicalSector ? d.LogicalSector : 512, info);
                if (FAILED(ihr))
                    return ihr;
            }
            break;
        case ChangeKind::CreateVolume:
            if (p.InExtended)
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);     /* logical drives: later */
            if (!FsAllowed(r.FileSystem) || r.Label.size() > 32 || r.Length < MiB ||
                r.Length > p.Length || r.Offset % MiB)
                return E_INVALIDARG;
            if (r.Letter && (towupper(r.Letter) < L'D' || towupper(r.Letter) > L'Z'))
                return HRESULT_FROM_WIN32(ERROR_INVALID_DRIVE);
            if (r.Letter)
            {
                /* a requested letter already in use is refused before the window */
                wchar_t c = (wchar_t)towupper(r.Letter);
                WCHAR dos[3] = { c, L':', 0 }, target[MAX_PATH];
                if ((GetLogicalDrives() & (1u << (c - L'A'))) || QueryDosDeviceW(dos, target, ARRAYSIZE(target)))
                    return HRESULT_FROM_WIN32(ERROR_ALREADY_ASSIGNED);
            }
            if (d.Id.Style == PARTITION_STYLE_MBR)
            {
                int primaries = 0;
                for (const Partition &q : d.Parts)
                    if (q.Kind != PartKind::Free && q.Number && q.Number <= 4)
                        primaries++;
                if (primaries >= 4)
                    return HRESULT_FROM_WIN32(ERROR_PARTITION_FAILURE);
            }
            break;
    }
    return S_OK;
}

static HANDLE OpenDiskRw(const Disk &d);

static bool DiskKind(const ChangeRequest &r)
{
    return r.Kind == ChangeKind::EraseDisk || r.Kind == ChangeKind::InitializeDisk ||
           (r.Kind == ChangeKind::RestoreImage && r.Length == 0);
}

/* Erase / initialize: the whole disk is the target */
/* "name · size · format" for the confirmation window. The name comes from the handle the broker holds
   (its DOS path, else its volume GUID path), never from client text, so the high-IL window shows the file that
   will really be read. */
static std::wstring ImageLine(HANDLE image, const ImageInfo &info)
{
    WCHAR path[MAX_PATH + 64];
    DWORD len = GetFinalPathNameByHandleW(image, path, ARRAYSIZE(path), VOLUME_NAME_DOS);
    if (!len || len >= ARRAYSIZE(path))
        len = GetFinalPathNameByHandleW(image, path, ARRAYSIZE(path), VOLUME_NAME_GUID);
    std::wstring n = len && len < ARRAYSIZE(path) ? std::wstring(path) : std::wstring();
    size_t slash = n.find_last_of(L"\\/");
    if (slash != std::wstring::npos)
        n = n.substr(slash + 1);
    if (n.empty())
        n = L"image";
    const wchar_t *fmt = info.Format == ImageFormat::Raw ? L"raw" : info.Format == ImageFormat::VhdxFixed ? L"VHDX fixed" : L"VHDX dynamic";
    return n + L" \x00B7 " + Size(info.VirtualSize) + L" \x00B7 " + fmt;
}

static HRESULT CheckDisk(const ChangeRequest &r, Snapshot &snap)
{
    HRESULT hr = EnumerateTarget(r.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (d.IsOptical || !d.Id.Size || !d.LayoutRead.Ok())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != r.Revision)
        return ORO_E_CHANGED;
    if (d.Writable.Ok() && !d.Writable.Value)
        return HRESULT_FROM_WIN32(ERROR_WRITE_PROTECT);
    if (r.Style != PARTITION_STYLE_GPT && r.Style != PARTITION_STYLE_MBR)
        return E_INVALIDARG;
    if (r.Kind == ChangeKind::InitializeDisk && d.Id.Style != PARTITION_STYLE_RAW)
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    /* protected partitions or roles, including unknown ones, anywhere on the disk */
    if (DiskHasProtected(snap, 0))
        return ORO_E_PROTECTED;
    /* dynamic disks (LDM) are not handled here */
    for (const Partition &q : d.Parts)
        if (q.Kind == PartKind::LdmData || q.Kind == PartKind::LdmMetadata)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (r.Kind == ChangeKind::RestoreImage)
    {
        ImageInfo info;
        return CheckImageFits(r.Image, d.Id.Size, d.LogicalSector ? d.LogicalSector : 512, info);
    }
    if (r.Kind == ChangeKind::EraseDisk && !r.FileSystem.empty() && (!FsAllowed(r.FileSystem) || r.Label.size() > 32))
        return E_INVALIDARG;
    return S_OK;
}

static HRESULT ProposeDisk(const ChangeRequest &r, Proposal &out)
{
    Snapshot snap;
    HRESULT hr = CheckDisk(r, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    out = Proposal();
    FillDevice(d, out);
    for (size_t i = 0; i < d.Parts.size(); i++)
        if (d.Parts[i].Kind != PartKind::Extended)
            out.Regions.push_back({ d.Parts[i].Length, PartSlot(d, i), d.Parts[i].Kind != PartKind::Free });
    if (out.Regions.empty())
        out.Regions.push_back({ d.Id.Size, -1, true });
    out.AffectedBytes = d.Id.Size;
    for (const Volume &v : snap.Volumes)
    {
        std::wstring lost = v.Label.empty() ? std::wstring(L"(no label)") : v.Label;
        for (const std::wstring &m : v.MountPoints)
            lost += L" " + m;
        out.Lost.push_back(lost);
    }
    if (r.Kind == ChangeKind::RestoreImage)
    {
        ImageInfo info;
        HRESULT phr = ProbeImage(r.Image, info);
        if (FAILED(phr))
            return phr;      /* no window for an image that cannot be read */
        out.ImageBytes = info.VirtualSize;
        out.Paths.push_back(ImageLine(r.Image, info));
    }
    return S_OK;
}

/* A new random MBR signature no other disk uses (the legacy app derived it from the tick count) */
static ULONG NewSignature(ULONG self)
{
    Snapshot all;
    Enumerate(all);
    for (int attempt = 0; attempt < 16; attempt++)
    {
        GUID g;
        CoCreateGuid(&g);
        ULONG sig = g.Data1 ^ (g.Data2 << 16) ^ g.Data3;
        bool taken = sig == 0;
        for (const Disk &o : all.Disks)
            if (o.Id.Number != self && o.Id.Style == PARTITION_STYLE_MBR && o.Id.MbrSignature == sig)
                taken = true;
        if (!taken)
            return sig;
    }
    return 0;
}

/* Erase clears the first and last MiB like diskpart clean: CREATE_DISK keeps sector 0's boot
   code, so a superfloppy's FAT boot sector (or a stale backup GPT) would be found again */
static HRESULT ZeroDiskEnds(HANDLE disk, const Disk &d, bool &touched)
{
    ULONG sector = d.LogicalSector ? d.LogicalSector : 512;
    ULONGLONG span = d.Id.Size < 2 * MiB ? d.Id.Size : MiB;
    span -= span % sector;
    if (!span)
        return S_OK;
    BYTE *zero = (BYTE *)VirtualAlloc(NULL, (SIZE_T)span, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!zero)
        return E_OUTOFMEMORY;
    ULONGLONG tail = (d.Id.Size - span) - (d.Id.Size - span) % sector;
    ULONGLONG at[2] = { 0, tail };
    HRESULT hr = S_OK;
    for (int i = 0; i < 2 && SUCCEEDED(hr); i++)
    {
        LARGE_INTEGER pos;
        pos.QuadPart = (LONGLONG)at[i];
        DWORD written = 0;
        if (!SetFilePointerEx(disk, pos, NULL, FILE_BEGIN))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            break;
        }
        touched = true;     /* a failed write may still have landed in part */
        if (!WriteFile(disk, zero, (DWORD)span, &written, NULL))
            hr = HRESULT_FROM_WIN32(GetLastError());
        else if (written != span)
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    }
    VirtualFree(zero, 0, MEM_RELEASE);
    return hr;
}

static HRESULT ExecuteDisk(const ChangeRequest &r, DiskIdentity *rekeyed)
{
    Snapshot snap;
    HRESULT hr = CheckDisk(r, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];

    /* every volume on the disk locked and dismounted first; any in use stops everything */
    std::vector<Handle *> locks;
    auto unlock = [&locks]() { for (Handle *h : locks) delete h; locks.clear(); };
    for (const Volume &v : snap.Volumes)
    {
        Handle *h = new Handle;
        hr = LockVolume(v, *h);
        if (FAILED(hr))
        {
            delete h;
            unlock();
            return hr;
        }
        locks.push_back(h);
    }
    /* only the mount points actually removed are re-added if we stop before writing */
    std::vector<std::pair<std::wstring, std::wstring>> removed;
    for (const Volume &v : snap.Volumes)
        for (const std::wstring &m : v.MountPoints)
            if (DeleteVolumeMountPointW(m.c_str()))
                removed.push_back(std::make_pair(m, v.GuidPath));
    auto restore = [&removed]()
    {
        for (const auto &m : removed)
            SetVolumeMountPointW(m.first.c_str(), m.second.c_str());
    };

    Handle disk(OpenDiskRw(d));
    if (!disk.Valid())
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        unlock();
        restore();
        return hr;
    }
    DWORD returned;
    CREATE_DISK create = {};
    create.PartitionStyle = r.Style;
    if (r.Style == PARTITION_STYLE_GPT)
    {
        CoCreateGuid(&create.Gpt.DiskId);
        create.Gpt.MaxPartitionCount = 128;
    }
    else if (!(create.Mbr.Signature = NewSignature(d.Id.Number)))
    {
        unlock();
        restore();
        return HRESULT_FROM_WIN32(ERROR_DISK_OPERATION_FAILED);
    }
    bool deleted = false;
    if (d.Id.Style != PARTITION_STYLE_RAW)
    {
        /* nothing written yet if this fails, so everything goes back */
        if (!DeviceIoControl(disk.Get(), IOCTL_DISK_DELETE_DRIVE_LAYOUT, NULL, 0, NULL, 0, &returned, NULL))
        {
            hr = HRESULT_FROM_WIN32(GetLastError());
            disk.Close();
            unlock();
            restore();
            return hr;
        }
        deleted = true;
    }
    /* on a RAW disk the zeroing is the first write, so it counts like the delete */
    bool touched = false;
    if (r.Kind == ChangeKind::EraseDisk)
    {
        hr = ZeroDiskEnds(disk.Get(), d, touched);
        if (FAILED(hr))
        {
            DeviceIoControl(disk.Get(), IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
            disk.Close();
            unlock();
            if (!deleted && !touched)
                restore();
            return deleted || touched ? ORO_E_ERASE_UNINITIALIZED : hr;
        }
    }
    if (!DeviceIoControl(disk.Get(), IOCTL_DISK_CREATE_DISK, &create, sizeof(create), NULL, 0, &returned, NULL))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        DeviceIoControl(disk.Get(), IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
        disk.Close();
        unlock();
        if (!deleted && !touched)
            restore();
        /* the old table is gone and no new one exists: say exactly that */
        return deleted || touched ? ORO_E_ERASE_UNINITIALIZED : hr;
    }
    DeviceIoControl(disk.Get(), IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
    disk.Close();
    unlock();

    /* re-key: same device, new table identity; read back through it once the old volumes are
       gone (bounded wait) */
    DiskIdentity id = d.Id;
    id.Style = r.Style;
    id.GptId = r.Style == PARTITION_STYLE_GPT ? create.Gpt.DiskId : GUID();
    id.MbrSignature = r.Style == PARTITION_STYLE_MBR ? create.Mbr.Signature : 0;
    Snapshot after;
    bool settled = false;
    for (int attempt = 0; attempt < 20 && !settled; attempt++)
    {
        if (SUCCEEDED(EnumerateTarget(id, after)))
        {
            settled = true;
            for (const Volume &v : after.Volumes)
                for (const Extent &x : v.Extents)
                    if (x.Disk == id.Number)
                        settled = false;
        }
        if (!settled)
            Sleep(500);
    }
    if (!settled)
        return ORO_E_NOT_CONFIRMED;
    if (rekeyed)
        *rekeyed = id;
    if (r.Kind == ChangeKind::InitializeDisk || r.FileSystem.empty())
        return S_OK;

    /* Erase with a file system: one volume over the usable space, on the new identity */
    const Disk &nd = after.Disks[0];
    for (const Partition &q : nd.Parts)
    {
        if (q.Kind != PartKind::Free || q.InExtended)
            continue;
        ChangeRequest c;
        c.Kind = ChangeKind::CreateVolume;
        c.Disk = id;
        c.Revision = LayoutRevision(nd);
        c.Offset = q.Offset;
        c.Length = q.Length;
        c.FileSystem = r.FileSystem;
        c.Label = r.Label;
        c.Quick = true;
        hr = ExecuteChange(c, nullptr);
        return SUCCEEDED(hr) ? S_OK : ORO_E_PARTIAL_ERASE;
    }
    return ORO_E_PARTIAL_ERASE;
}

HRESULT ProposeChange(const ChangeRequest &r, Proposal &out)
{
    if (DiskKind(r))
        return ProposeDisk(r, out);
    if (MountKind(r.Kind))
        return ProposeMount(r, out);
    Snapshot snap;
    size_t part = 0;
    HRESULT hr = Check(r, snap, part);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];

    out = Proposal();
    FillDevice(d, out);
    for (size_t i = 0; i < d.Parts.size(); i++)
    {
        const Partition &q = d.Parts[i];
        if (q.Kind == PartKind::Extended)
            continue;
        out.Regions.push_back({ q.Length, PartSlot(d, i), i == part });
    }
    const Partition &p = d.Parts[part];
    out.AffectedBytes = r.Kind == ChangeKind::CreateVolume ? r.Length : p.Length;
    if (p.Volume >= 0)
    {
        const Volume &v = snap.Volumes[p.Volume];
        std::wstring lost = v.Label.empty() ? std::wstring(L"(no label)") : v.Label;
        for (const std::wstring &m : v.MountPoints)
            lost += L" " + m;
        out.Lost.push_back(lost);
    }
    if (r.Kind == ChangeKind::RestoreImage)
    {
        ImageInfo info;
        HRESULT phr = ProbeImage(r.Image, info);
        if (FAILED(phr))
            return phr;      /* no window for an image that cannot be read */
        out.ImageBytes = info.VirtualSize;
        out.Paths.push_back(ImageLine(r.Image, info));
    }
    return S_OK;
}

void FillDevice(const Disk &d, Proposal &out)
{
    std::wstring name = !d.Vendor.empty() && d.Product.compare(0, d.Vendor.size(), d.Vendor) != 0
                        ? d.Vendor + L" " + d.Product : (d.Product.empty() ? d.FriendlyName : d.Product);
    WCHAR line[256];
    std::wstring serial = d.Id.Serial.size() > 4 ? d.Id.Serial.substr(d.Id.Serial.size() - 4) : d.Id.Serial;
    StringCchPrintfW(line, ARRAYSIZE(line), L"%s \x00B7 %s \x00B7 serial \x2026%s \x00B7 disk %lu", name.c_str(),
                     Size(d.Id.Size).c_str(), serial.c_str(), d.Id.Number);
    out.Device = line;
    out.ConfirmText = ConfirmName(d);
    /* two disks with the same product name: the typed name also carries the number */
    Snapshot all;
    if (!d.Product.empty() && SUCCEEDED(Enumerate(all)))
        for (const Disk &o : all.Disks)
            if (!o.IsOptical && o.Id.Number != d.Id.Number && o.Product == d.Product)
            {
                WCHAR suffix[24];
                StringCchPrintfW(suffix, ARRAYSIZE(suffix), L" disk %lu", d.Id.Number);
                out.ConfirmText += suffix;
                break;
            }
}

/* ---- execution helpers (handles opened from our own enumeration) ---- */

static HANDLE OpenDiskRw(const Disk &d)
{
    return CreateFileW(d.Id.InterfacePath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

static HRESULT ReadLayoutRaw(HANDLE h, std::vector<BYTE> &buf)
{
    DWORD err = Ioctl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf,
                      sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 255 * sizeof(PARTITION_INFORMATION_EX));
    return err ? HRESULT_FROM_WIN32(err) : S_OK;
}

static HRESULT WriteLayoutRaw(HANDLE h, std::vector<BYTE> &buf)
{
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)buf.data();
    DWORD returned, size = FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry) +
                           (l->PartitionCount ? l->PartitionCount : 1) * sizeof(PARTITION_INFORMATION_EX);
    for (ULONG i = 0; i < l->PartitionCount; i++)
        l->PartitionEntry[i].RewritePartition = TRUE;
    if (!DeviceIoControl(h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, l, size, NULL, 0, &returned, NULL))
        return HRESULT_FROM_WIN32(GetLastError());
    DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
    return S_OK;
}

/* Lock + dismount; a volume that cannot be locked is in use (no forced dismount here) */
HRESULT LockVolume(const Volume &v, Handle &out)
{
    std::wstring dev = v.GuidPath;
    if (!dev.empty() && dev[dev.size() - 1] == L'\\')
        dev.erase(dev.size() - 1);
    out.Reset(CreateFileW(dev.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                          OPEN_EXISTING, 0, NULL));
    if (!out.Valid())
        return HRESULT_FROM_WIN32(GetLastError());
    DWORD returned;
    if (!DeviceIoControl(out.Get(), FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL))
    {
        out.Close();
        return ORO_E_IN_USE;
    }
    DeviceIoControl(out.Get(), FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &returned, NULL);
    return S_OK;
}

static wchar_t FreeLetter()
{
    DWORD used = GetLogicalDrives();
    for (wchar_t c = L'Z'; c >= L'D'; c--)
    {
        WCHAR dos[3] = { c, L':', 0 }, target[MAX_PATH];
        if (!(used & (1u << (c - L'A'))) && !QueryDosDeviceW(dos, target, ARRAYSIZE(target)))
            return c;
    }
    return 0;
}

/* The volume that appears at offset on the disk after a layout change */
static std::wstring WaitVolumeAt(const DiskIdentity &id, ULONGLONG offset)
{
    for (int attempt = 0; attempt < 60; attempt++)
    {
        Snapshot snap;
        if (SUCCEEDED(EnumerateTarget(id, snap)))
        {
            for (const Volume &v : snap.Volumes)
                for (const Extent &x : v.Extents)
                    if (x.Offset == offset && !snap.Disks.empty() && x.Disk == snap.Disks[0].Id.Number)
                        return v.GuidPath;
        }
        Sleep(500);
    }
    return std::wstring();
}

struct FormatState
{
    BOOLEAN Done;
    BOOLEAN Ok;
    DWORD Error;
};
static FormatState *s_format;     /* fmifs callbacks carry no context; one format at a time */
static CRITICAL_SECTION s_formatLock;
static LONG s_formatInit;

static BOOLEAN NTAPI FormatCallback(CALLBACKCOMMAND command, ULONG sub, PVOID info)
{
    UNREFERENCED_PARAMETER(sub);
    FormatState *st = s_format;
    if (!st)
        return TRUE;
    switch (command)
    {
        case DONE:          st->Done = TRUE; st->Ok = *(PBOOLEAN)info; break;
        case INSUFFICIENTRIGHTS: st->Error = ERROR_ACCESS_DENIED; break;
        case FSNOTSUPPORTED: st->Error = ERROR_NOT_SUPPORTED; break;
        case VOLUMEINUSE:   st->Error = ERROR_SHARING_VIOLATION; return FALSE;
        case CLUSTERSIZETOOSMALL: st->Error = ERROR_INVALID_PARAMETER; break;
        default: break;
    }
    return TRUE;
}

/* fmifs FormatEx on a drive root (FormatEx2 is a stub in Orosi, CONTRACTS 7); a temporary
   letter is used and removed when the volume has none */
void FmifsLock(bool enter)
{
    if (InterlockedCompareExchange(&s_formatInit, 1, 0) == 0)
    {
        InitializeCriticalSection(&s_formatLock);
        InterlockedExchange(&s_formatInit, 2);
    }
    while (s_formatInit != 2)
        Sleep(0);
    if (enter)
        EnterCriticalSection(&s_formatLock);
    else
        LeaveCriticalSection(&s_formatLock);
}

/* HKLM keys of ours get an explicit DACL: Administrators and SYSTEM only */
bool CreateAdminKey(const wchar_t *path, HKEY &key, bool usersRead)
{
    PSECURITY_DESCRIPTOR sd = NULL;
    /* usersRead: the unelevated UI may read the key (never write it) */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(usersRead ? L"D:P(A;OICI;KA;;;BA)(A;OICI;KA;;;SY)(A;OICI;KR;;;BU)"
                                                                        : L"D:P(A;OICI;KA;;;BA)(A;OICI;KA;;;SY)", SDDL_REVISION_1,
                                                              &sd, NULL))
        return false;
    SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
    DWORD disposition = 0;
    LONG err = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0,
                               KEY_SET_VALUE | READ_CONTROL | (usersRead ? WRITE_DAC : 0), &sa, &key, &disposition);
    if (err != ERROR_SUCCESS)
    {
        LocalFree(sd);
        return false;
    }
    if (!KeyWritableOnlyByAdmins(key))
    {
        LocalFree(sd);
        RegCloseKey(key);
        return false;   /* an older or tampered key: do not record into it */
    }
    /* a key an earlier build created admin-only gets the Users read ACE now; only a
       key already writable by admins alone is touched, and the write rights do not change */
    if (usersRead && disposition == REG_OPENED_EXISTING_KEY)
        RegSetKeySecurity(key, DACL_SECURITY_INFORMATION, sd);
    LocalFree(sd);
    return true;
}

/* true when no ACE grants a write-type right to anyone but Administrators or SYSTEM */
bool KeyWritableOnlyByAdmins(HKEY key)
{
    DWORD size = 0;
    RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, NULL, &size);
    if (!size)
        return false;
    std::vector<BYTE> buf(size);
    PSECURITY_DESCRIPTOR sd = (PSECURITY_DESCRIPTOR)buf.data();
    if (RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &size) != ERROR_SUCCESS)
        return false;
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) || !present || !dacl)
        return false;   /* no DACL = everyone */
    BYTE admins[SECURITY_MAX_SID_SIZE], system[SECURITY_MAX_SID_SIZE];
    DWORD as = sizeof(admins), ss = sizeof(system);
    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, admins, &as) ||
        !CreateWellKnownSid(WinLocalSystemSid, NULL, system, &ss))
        return false;
    const ACCESS_MASK write = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | WRITE_DAC | WRITE_OWNER |
                              DELETE | GENERIC_WRITE | GENERIC_ALL;
    for (DWORD i = 0; i < dacl->AceCount; i++)
    {
        ACE_HEADER *ace;
        if (!GetAce(dacl, i, (LPVOID *)&ace) || ace->AceType != ACCESS_ALLOWED_ACE_TYPE)
            continue;
        ACCESS_ALLOWED_ACE *a = (ACCESS_ALLOWED_ACE *)ace;
        PSID sid = (PSID)&a->SidStart;
        if ((a->Mask & write) && !EqualSid(sid, admins) && !EqualSid(sid, system))
            return false;
    }
    return true;
}

HRESULT AcquireRoot(const std::wstring &guidPath, wchar_t &letter, bool &temp)
{
    WCHAR names[MAX_PATH] = L"";
    DWORD need = 0;
    letter = 0;
    temp = false;
    if (GetVolumePathNamesForVolumeNameW(guidPath.c_str(), names, ARRAYSIZE(names), &need))
        for (const WCHAR *p = names; *p; p += wcslen(p) + 1)
            if (wcslen(p) == 3 && p[1] == L':')
                letter = p[0];
    if (!letter)
    {
        letter = FreeLetter();
        WCHAR root[4] = { letter, L':', L'\\', 0 };
        if (!letter)
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        /* recorded first, so a crash before ReleaseRoot leaves a trace SweepTempLetters cleans */
        WCHAR name[2] = { letter, 0 };
        HKEY key;
        if (CreateAdminKey(TempLetterKey, key))
        {
            RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)guidPath.c_str(),
                           (DWORD)((guidPath.size() + 1) * sizeof(WCHAR)));
            RegCloseKey(key);
        }
        if (!SetVolumeMountPointW(root, guidPath.c_str()))
        {
            DWORD err = GetLastError();
            RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, TempLetterKey, name);
            return HRESULT_FROM_WIN32(err);
        }
        temp = true;
    }
    WCHAR root[4] = { letter, L':', L'\\', 0 };
    for (int i = 0; i < 40 && GetDriveTypeW(root) <= DRIVE_NO_ROOT_DIR; i++)
        Sleep(250);
    return S_OK;
}

void ReleaseRoot(wchar_t letter, bool temp)
{
    WCHAR root[4] = { letter, L':', L'\\', 0 }, name[2] = { letter, 0 };
    if (!temp || !letter)
        return;
    if (DeleteVolumeMountPointW(root))
        RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, TempLetterKey, name);
}

/* Removes temporary letters a crashed run left behind, only where the letter still points at
   the volume it was given to */
void SweepTempLetters()
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, TempLetterKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE | READ_CONTROL, &key) != ERROR_SUCCESS)
        return;
    /* fail closed: a key someone else can write is not ours to trust */
    if (!KeyWritableOnlyByAdmins(key))
    {
        OutputDebugStringW(L"orostor: TemporaryLetters key is writable by others; sweep skipped\n");
        RegCloseKey(key);
        return;
    }
    /* roles of every volume: a protected or unknown one keeps its letter */
    Snapshot snap;
    Enumerate(snap);
    std::vector<std::wstring> done;
    for (DWORD i = 0;; i++)
    {
        WCHAR name[8], guid[64];
        DWORD nameLen = ARRAYSIZE(name), size = sizeof(guid) - sizeof(WCHAR), type;
        if (RegEnumValueW(key, i, name, &nameLen, NULL, &type, (BYTE *)guid, &size) != ERROR_SUCCESS)
            break;
        guid[size / sizeof(WCHAR)] = 0;
        done.push_back(name);
        if (type != REG_SZ || nameLen != 1 || name[0] < L'A' || name[0] > L'Z')
            continue;
        WCHAR root[4] = { name[0], L':', L'\\', 0 }, now[64];
        if (!GetVolumeNameForVolumeMountPointW(root, now, ARRAYSIZE(now)) || _wcsicmp(now, guid) != 0)
            continue;
        bool removable = false;
        for (const Volume &v : snap.Volumes)
            if (_wcsicmp(v.GuidPath.c_str(), guid) == 0)
                removable = !(v.Roles & ProtectedRoles);
        if (removable)
            DeleteVolumeMountPointW(root);
    }
    for (const std::wstring &n : done)
        RegDeleteValueW(key, n.c_str());
    RegCloseKey(key);
}

static HRESULT FormatRoot(const std::wstring &guidPath, const std::wstring &fs, const std::wstring &label, bool quick)
{
    wchar_t letter;
    bool temp;
    HRESULT hr0 = AcquireRoot(guidPath, letter, temp);
    if (FAILED(hr0))
        return hr0;
    WCHAR root[4] = { letter, L':', L'\\', 0 };

    FormatState st = {};
    FmifsLock(true);
    s_format = &st;
    FormatEx(root, FMIFS_HARDDISK, (PWCHAR)fs.c_str(), (PWCHAR)label.c_str(), quick ? TRUE : FALSE, 0, FormatCallback);
    s_format = NULL;
    FmifsLock(false);

    HRESULT hr = S_OK;
    if (!st.Done || !st.Ok)
        hr = HRESULT_FROM_WIN32(st.Error ? st.Error : ERROR_GEN_FAILURE);
    else
    {
        WCHAR now[MAX_PATH + 1] = L"", fsNow[MAX_PATH + 1] = L"";
        if (!GetVolumeInformationW(root, now, ARRAYSIZE(now), NULL, NULL, NULL, fsNow, ARRAYSIZE(fsNow)) ||
            _wcsicmp(fsNow, fs.c_str()) != 0)
            hr = ORO_E_NOT_CONFIRMED;
        else if (!label.empty() && _wcsicmp(now, label.c_str()) != 0 && !SetVolumeLabelW(root, label.c_str()))
            hr = ORO_E_NOT_CONFIRMED;
    }
    if (temp)
        DeleteVolumeMountPointW(root);
    return hr;
}

HRESULT ExecuteChange(const ChangeRequest &r, DiskIdentity *rekeyed)
{
    if (r.Kind == ChangeKind::RestoreImage)
    {
        ImageResult result;
        return RestoreImage(r, nullptr, nullptr, result, rekeyed);
    }
    if (DiskKind(r))
        return ExecuteDisk(r, rekeyed);
    if (MountKind(r.Kind))
        return ExecuteMount(r);
    Snapshot snap;
    size_t part = 0;
    HRESULT hr = Check(r, snap, part);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    const Partition p = d.Parts[part];

    if (r.Kind == ChangeKind::FormatVolume)
        return FormatRoot(snap.Volumes[p.Volume].GuidPath, r.FileSystem, r.Label, r.Quick);

    Handle disk(OpenDiskRw(d));
    if (!disk.Valid())
        return HRESULT_FROM_WIN32(GetLastError());
    std::vector<BYTE> buf;
    hr = ReadLayoutRaw(disk.Get(), buf);
    if (FAILED(hr))
        return hr;
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)buf.data();
    /* room for one more GPT entry */
    buf.resize(buf.size() + sizeof(PARTITION_INFORMATION_EX));
    l = (DRIVE_LAYOUT_INFORMATION_EX *)buf.data();

    if (r.Kind == ChangeKind::DeletePartition)
    {
        Handle lock;
        std::vector<std::wstring> removed;
        std::wstring guid;
        if (p.Volume >= 0)
        {
            const Volume &v = snap.Volumes[p.Volume];
            guid = v.GuidPath;
            hr = LockVolume(v, lock);
            if (FAILED(hr))
                return hr;
            for (const std::wstring &m : v.MountPoints)
                if (DeleteVolumeMountPointW(m.c_str()))
                    removed.push_back(m);
        }
        bool found = false;
        for (ULONG i = 0; i < l->PartitionCount && !found; i++)
        {
            PARTITION_INFORMATION_EX &e = l->PartitionEntry[i];
            if ((ULONGLONG)e.StartingOffset.QuadPart != p.Offset || e.PartitionLength.QuadPart == 0)
                continue;
            if (l->PartitionStyle == PARTITION_STYLE_GPT)
            {
                MoveMemory(&e, &e + 1, (l->PartitionCount - i - 1) * sizeof(e));
                l->PartitionCount--;
            }
            else
            {
                ZeroMemory(&e.StartingOffset, sizeof(e) - FIELD_OFFSET(PARTITION_INFORMATION_EX, StartingOffset));
                e.PartitionStyle = PARTITION_STYLE_MBR;
            }
            found = true;
        }
        /* the layout write failed or the entry vanished: the partition stays, so its mount
           points go back; if they cannot, say so */
        if (!found || FAILED(hr = WriteLayoutRaw(disk.Get(), buf)))
        {
            HRESULT why = found ? hr : ORO_E_CHANGED;
            lock.Close();
            bool back = true;
            for (const std::wstring &m : removed)
                if (!SetVolumeMountPointW(m.c_str(), guid.c_str()))
                    back = false;
            return back ? why : ORO_E_PARTIAL_MOUNTS;
        }

        /* read back: no partition at that offset any more */
        Snapshot after;
        if (FAILED(EnumerateTarget(r.Disk, after)))
            return ORO_E_NOT_CONFIRMED;
        for (const Partition &q : after.Disks[0].Parts)
            if (q.Kind != PartKind::Free && q.Offset == p.Offset)
                return ORO_E_NOT_CONFIRMED;
        return S_OK;
    }

    /* CreateVolume: a basic data partition (GPT) or a primary (MBR), then format */
    PARTITION_INFORMATION_EX *entry = nullptr;
    ULONG limit = l->PartitionStyle == PARTITION_STYLE_MBR ? (l->PartitionCount < 4 ? l->PartitionCount : 4) : l->PartitionCount;
    for (ULONG i = 0; i < limit && !entry; i++)
    {
        PARTITION_INFORMATION_EX &e = l->PartitionEntry[i];
        if (l->PartitionStyle == PARTITION_STYLE_MBR ? e.Mbr.PartitionType == PARTITION_ENTRY_UNUSED
                                                     : e.PartitionLength.QuadPart == 0)
            entry = &e;
    }
    if (!entry)
    {
        if (l->PartitionStyle == PARTITION_STYLE_MBR || l->PartitionCount >= 128)
            return HRESULT_FROM_WIN32(ERROR_PARTITION_FAILURE);
        entry = &l->PartitionEntry[l->PartitionCount++];
    }
    ULONGLONG length = r.Length / MiB * MiB;
    ZeroMemory(entry, sizeof(*entry));
    entry->PartitionStyle = (PARTITION_STYLE)l->PartitionStyle;
    entry->StartingOffset.QuadPart = (LONGLONG)r.Offset;
    entry->PartitionLength.QuadPart = (LONGLONG)length;
    if (l->PartitionStyle == PARTITION_STYLE_GPT)
    {
        entry->Gpt.PartitionType = BasicData;
        CoCreateGuid(&entry->Gpt.PartitionId);
        StringCchCopyW(entry->Gpt.Name, ARRAYSIZE(entry->Gpt.Name), L"Basic data partition");
    }
    else
    {
        entry->Mbr.PartitionType = _wcsicmp(r.FileSystem.c_str(), L"FAT32") == 0 ? PARTITION_FAT32_XINT13 : PARTITION_IFS;
        entry->Mbr.RecognizedPartition = TRUE;
    }
    hr = WriteLayoutRaw(disk.Get(), buf);
    if (FAILED(hr))
        return hr;
    disk.Close();

    std::wstring vol = WaitVolumeAt(r.Disk, r.Offset);
    if (vol.empty())
        return ORO_E_VOLUME_PENDING;    /* the partition exists; its volume is not visible yet */
    hr = FormatRoot(vol, r.FileSystem, r.Label, r.Quick);
    if (FAILED(hr))
        return hr;
    if (!r.Letter)
        return S_OK;

    /* Mount Manager may have given the new volume a letter of its own on arrival: replace it
       with the requested one, then read back */
    wchar_t want = (wchar_t)towupper(r.Letter);
    WCHAR names[MAX_PATH] = L"";
    DWORD need = 0;
    bool has = false;
    std::vector<std::wstring> others;
    if (GetVolumePathNamesForVolumeNameW(vol.c_str(), names, ARRAYSIZE(names), &need))
        for (const WCHAR *n = names; *n; n += wcslen(n) + 1)
            if (wcslen(n) == 3 && n[1] == L':')
            {
                if (towupper(n[0]) == want)
                    has = true;
                else
                    others.push_back(n);
            }
    if (!has)
    {
        for (const std::wstring &o : others)
            DeleteVolumeMountPointW(o.c_str());
        WCHAR root[4] = { want, L':', L'\\', 0 };
        WCHAR now[64];
        if (!SetVolumeMountPointW(root, vol.c_str()) || !GetVolumeNameForVolumeMountPointW(root, now, ARRAYSIZE(now)) ||
            _wcsicmp(now, vol.c_str()) != 0)
            return ORO_E_PARTIAL_LETTER;    /* created and formatted; the letter is not assigned */
    }
    return S_OK;
}

/* ---- Restore an image (ChangeKind::RestoreImage): the executor behind the broker window ---- */

static HANDLE OpenDiskRaw(const Disk &d)
{
    return CreateFileW(d.Id.InterfacePath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, NULL);
}

/* ---- after a whole-disk restore: the table must fit the target and clash with no attached disk ---- */

static HRESULT ReadSector(HANDLE disk, ULONGLONG lba, ULONG sector, BYTE *buf)
{
    OVERLAPPED ov = {};
    ULONGLONG at = lba * sector;
    ov.Offset = (DWORD)at;
    ov.OffsetHigh = (DWORD)(at >> 32);
    DWORD got = 0;
    if (!ReadFile(disk, buf, sector, &got, &ov))
        return HRESULT_FROM_WIN32(GetLastError());
    return got == sector ? S_OK : HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
}

static HRESULT ZeroSectors(HANDLE disk, ULONGLONG lba, ULONGLONG count, ULONG sector, BYTE *zero)
{
    for (ULONGLONG i = 0; i < count; i++)
    {
        OVERLAPPED ov = {};
        ULONGLONG at = (lba + i) * sector;
        ov.Offset = (DWORD)at;
        ov.OffsetHigh = (DWORD)(at >> 32);
        DWORD put = 0;
        if (!WriteFile(disk, zero, sector, &put, &ov) || put != sector)
            return HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_WRITE_FAULT);
    }
    return S_OK;
}

/* The image brought the source's table. Two things can be wrong with it on this disk:
   its GPT describes the source's size, so AlternateLBA points mid-disk and the target's old backup GPT
   still sits at the real end; and its disk GUID / partition GUIDs / MBR signature may belong to a disk
   that is still attached (a clone). The layout is re-read through partmgr and written back: fstub puts
   the backup GPT at the real last LBA (fstubex.c "write backup table") and recomputes the CRCs; new
   identifiers go in only on a collision. The stale backup at the image's end is zeroed afterwards and
   LBA 1 is read back. */
static HRESULT FixupRestoredDisk(HANDLE disk, const Disk &d, ULONG sector, const Snapshot &all, ImageResult &out)
{
    if (!d.Id.Size || d.Id.Size % sector || sector > 8192)
        return ORO_E_NOT_CONFIRMED;
    ULONGLONG lastLba = d.Id.Size / sector - 1;
    BYTE *buf = (BYTE *)VirtualAlloc(NULL, 3 * 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf)
        return E_OUTOFMEMORY;
    BYTE *lba0 = buf, *lba1 = buf + 8192, *zero = buf + 2 * 8192;
    HRESULT hr = ReadSector(disk, 0, sector, lba0);
    if (SUCCEEDED(hr))
        hr = ReadSector(disk, 1, sector, lba1);
    if (FAILED(hr))
    {
        VirtualFree(buf, 0, MEM_RELEASE);
        return hr;
    }
    bool gpt = memcmp(lba1, "EFI PART", 8) == 0;
    bool mbr = !gpt && lba0[510] == 0x55 && lba0[511] == 0xAA;
    ULONGLONG oldAlt = 0;
    GUID diskGuid = {};
    ULONG signature = 0;
    bool collision = false;
    if (gpt)
    {
        memcpy(&oldAlt, lba1 + 32, sizeof(oldAlt));
        memcpy(&diskGuid, lba1 + 56, sizeof(diskGuid));
        for (const Disk &o : all.Disks)
            if (!o.IsOptical && o.Id.Number != d.Id.Number && o.Id.Style == PARTITION_STYLE_GPT && IsEqualGUID(o.Id.GptId, diskGuid))
                collision = true;
    }
    else if (mbr)
    {
        memcpy(&signature, lba0 + 0x1B8, sizeof(signature));
        for (const Disk &o : all.Disks)
            if (!o.IsOptical && o.Id.Number != d.Id.Number && o.Id.Style == PARTITION_STYLE_MBR && signature && o.Id.MbrSignature == signature)
                collision = true;
    }
    DWORD returned;
    DeviceIoControl(disk, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
    bool moveBackup = gpt && oldAlt != lastLba;
    if (!collision && !moveBackup)
    {
        VirtualFree(buf, 0, MEM_RELEASE);
        return S_OK;
    }

    std::vector<BYTE> layout;
    hr = ReadLayoutRaw(disk, layout);
    if (SUCCEEDED(hr))
    {
        DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)layout.data();
        if (gpt && l->PartitionStyle != PARTITION_STYLE_GPT)
            hr = ORO_E_NOT_CONFIRMED;   /* partmgr did not read the table the image brought */
        else if (collision)
        {
            if (gpt)
            {
                CoCreateGuid(&l->Gpt.DiskId);
                for (ULONG i = 0; i < l->PartitionCount; i++)
                    if (l->PartitionEntry[i].PartitionLength.QuadPart)
                        CoCreateGuid(&l->PartitionEntry[i].Gpt.PartitionId);
            }
            else if (!(l->Mbr.Signature = NewSignature(d.Id.Number)))
                hr = HRESULT_FROM_WIN32(ERROR_DISK_OPERATION_FAILED);
        }
        if (SUCCEEDED(hr))
            hr = WriteLayoutRaw(disk, layout);
    }
    if (FAILED(hr))
    {
        out.Underlying = hr;
        VirtualFree(buf, 0, MEM_RELEASE);
        return ORO_E_NOT_CONFIRMED;     /* the data is on the disk; its table was not fixed */
    }
    out.IdsRegenerated = collision;

    if (moveBackup)
    {
        /* the stale backup header and its entries at the image's end, if they are still there */
        if (oldAlt > 33 && oldAlt < lastLba && SUCCEEDED(ReadSector(disk, oldAlt, sector, lba0)) && memcmp(lba0, "EFI PART", 8) == 0)
        {
            ULONGLONG entries = 0, lastUsable = 0;
            ULONG count = 0, entrySize = 0;
            memcpy(&entries, lba0 + 72, sizeof(entries));
            memcpy(&lastUsable, lba0 + 48, sizeof(lastUsable));
            memcpy(&count, lba0 + 80, sizeof(count));
            memcpy(&entrySize, lba0 + 84, sizeof(entrySize));
            ULONGLONG bytes = (ULONGLONG)count * entrySize;
            ULONGLONG sectors = (bytes + sector - 1) / sector;
            ZeroMemory(zero, sector);
            if (bytes && bytes <= MiB && entries > lastUsable && entries + sectors <= oldAlt)
                ZeroSectors(disk, entries, sectors, sector, zero);
            ZeroSectors(disk, oldAlt, 1, sector, zero);
        }
        out.BackupGptMoved = true;
    }

    /* read back: LBA 1 now names the real last LBA, and a new GUID when one was issued */
    hr = ReadSector(disk, 1, sector, lba1);
    if (SUCCEEDED(hr) && gpt)
    {
        ULONGLONG alt = 0;
        GUID now;
        memcpy(&alt, lba1 + 32, sizeof(alt));
        memcpy(&now, lba1 + 56, sizeof(now));
        if (memcmp(lba1, "EFI PART", 8) != 0 || alt != lastLba || (collision && IsEqualGUID(now, diskGuid)))
            hr = ORO_E_NOT_CONFIRMED;
    }
    else if (SUCCEEDED(hr) && mbr && collision)
    {
        ULONG now = 0;
        if (SUCCEEDED(ReadSector(disk, 0, sector, lba0)))
            memcpy(&now, lba0 + 0x1B8, sizeof(now));
        if (now == signature)
            hr = ORO_E_NOT_CONFIRMED;
    }
    VirtualFree(buf, 0, MEM_RELEASE);
    return hr;
}

HRESULT RestoreImage(const ChangeRequest &r, ImageProgressFn cb, void *ctx, ImageResult &out, DiskIdentity *rekeyed)
{
    out = ImageResult();
    if (r.Kind != ChangeKind::RestoreImage)
        return E_INVALIDARG;
    bool whole = r.Length == 0;
    Snapshot snap;
    size_t part = 0;
    HRESULT hr = whole ? CheckDisk(r, snap) : Check(r, snap, part);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    ULONGLONG offset = whole ? 0 : d.Parts[part].Offset;
    ULONGLONG length = whole ? d.Id.Size : d.Parts[part].Length;
    if (ImageOnVolumes(r.Image, snap))
        return ORO_E_IMAGE_ON_TARGET;

    /* every volume on the target locked and dismounted; any in use stops everything */
    std::vector<Handle *> locks;
    auto unlock = [&locks]() { for (Handle *h : locks) delete h; locks.clear(); };
    for (const Volume &v : snap.Volumes)
    {
        bool hit = whole;
        for (size_t i = 0; !hit && i < v.Extents.size(); i++)
            hit = v.Extents[i].Disk == d.Id.Number && v.Extents[i].Offset < offset + length && offset < v.Extents[i].Offset + v.Extents[i].Length;
        if (!hit)
            continue;
        Handle *h = new Handle;
        hr = LockVolume(v, *h);
        if (FAILED(hr))
        {
            delete h;
            unlock();
            return hr;
        }
        locks.push_back(h);
    }
    /* the disk opens before anything is removed: a failed open changes nothing */
    Handle disk(OpenDiskRaw(d));
    if (!disk.Valid())
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        unlock();
        return hr;
    }
    if (whole)
        for (const Volume &v : snap.Volumes)
            for (const std::wstring &m : v.MountPoints)
                DeleteVolumeMountPointW(m.c_str());     /* the image brings its own volumes */

    /* the other disks, for the identity check after a whole-disk restore */
    Snapshot all;
    if (whole)
        Enumerate(all);
    ULONG sector = d.LogicalSector ? d.LogicalSector : 512;
    hr = WriteDevice(r.Image, disk.Get(), offset, length, sector, cb, ctx, out);
    DWORD returned;
    if (FAILED(hr))
    {
        DeviceIoControl(disk.Get(), IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
        disk.Close();
        unlock();
        /* once a write was issued the target is neither the old disk nor the image, even when that first
           write failed halfway */
        if (out.Touched)
        {
            out.Underlying = hr;
            return ORO_E_PARTIAL_IMAGE_RESTORE;
        }
        return hr;
    }
    if (whole)
    {
        hr = FixupRestoredDisk(disk.Get(), d, sector, all, out);
        if (FAILED(hr))
        {
            disk.Close();
            unlock();
            return hr;
        }
    }
    DeviceIoControl(disk.Get(), IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &returned, NULL);
    disk.Close();
    unlock();

    if (!whole)
    {
        /* same table, same identity: the volume at that offset must come back */
        return WaitVolumeAt(r.Disk, offset).empty() ? ORO_E_NOT_CONFIRMED : S_OK;
    }
    /* the image brought its own GPT GUID or MBR signature: find the device again by instance
       and number, bounded wait until its layout reads */
    for (int attempt = 0; attempt < 20; attempt++)
    {
        Snapshot all;
        if (SUCCEEDED(Enumerate(all)))
            for (const Disk &o : all.Disks)
                if (!o.IsOptical && o.Id.InstanceId == d.Id.InstanceId && o.Id.Number == d.Id.Number && o.LayoutRead.Ok())
                {
                    if (rekeyed)
                        *rekeyed = o.Id;
                    return S_OK;
                }
        Sleep(500);
    }
    return ORO_E_NOT_CONFIRMED;
}

} /* namespace orostor */
