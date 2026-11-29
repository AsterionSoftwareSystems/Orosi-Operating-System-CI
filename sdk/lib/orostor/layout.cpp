/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Pure helpers: partition kinds, device class, free regions, health log parsing
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "orostor.h"

#include <algorithm>
#include <wchar.h>
#include <ctype.h>

namespace orostor
{

/* Local copies of the diskguid.h values (no initguid unit needed by consumers); recovery is not in diskguid.h */
static const GUID BasicDataGuid = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };
static const GUID EspGuid       = { 0xC12A7328, 0xF81F, 0x11D2, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };
static const GUID MsrGuid       = { 0xE3C9E316, 0x0B5C, 0x4DB8, { 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE } };
static const GUID LdmMetaGuid   = { 0x5808C8AA, 0x7E8F, 0x42E0, { 0x85, 0xD2, 0xE1, 0xE9, 0x04, 0x34, 0xCF, 0xB3 } };
static const GUID LdmDataGuid   = { 0xAF9B60A0, 0x1431, 0x4F62, { 0xBC, 0x68, 0x33, 0x11, 0x71, 0x4A, 0x69, 0xAD } };
static const GUID RecoveryGuid  = { 0xDE94BBA4, 0x06D1, 0x4D40, { 0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC } };

Avail AvailFromError(DWORD err)
{
    switch (err)
    {
        case ERROR_SUCCESS:
            return Avail::Ok;
        case ERROR_NOT_SUPPORTED:
        case ERROR_INVALID_FUNCTION:
        case ERROR_CALL_NOT_IMPLEMENTED:
            return Avail::NotSupported;
        case ERROR_ACCESS_DENIED:
            return Avail::AccessDenied;
        case ERROR_NOT_READY:
        case ERROR_NO_MEDIA_IN_DRIVE:
            return Avail::NoMedia;
        default:
            return Avail::Failed;
    }
}

bool SameDevice(const DiskIdentity &a, const DiskIdentity &b)
{
    if (a.InstanceId != b.InstanceId || a.Number != b.Number || a.Size != b.Size ||
        a.Style != b.Style || a.Serial != b.Serial)
        return false;
    if (a.Style == PARTITION_STYLE_GPT)
        return IsEqualGUID(a.GptId, b.GptId) != FALSE;
    if (a.Style == PARTITION_STYLE_MBR)
        return a.MbrSignature == b.MbrSignature;
    return true;
}

PartKind GptKind(const GUID &type)
{
    if (IsEqualGUID(type, BasicDataGuid))
        return PartKind::Data;
    if (IsEqualGUID(type, EspGuid))
        return PartKind::Esp;
    if (IsEqualGUID(type, MsrGuid))
        return PartKind::Msr;
    if (IsEqualGUID(type, RecoveryGuid))
        return PartKind::Recovery;
    if (IsEqualGUID(type, LdmMetaGuid))
        return PartKind::LdmMetadata;
    if (IsEqualGUID(type, LdmDataGuid))
        return PartKind::LdmData;
    return PartKind::Other;
}

PartKind MbrKind(UCHAR type)
{
    switch (type)
    {
        case PARTITION_FAT_12:
        case PARTITION_FAT_16:
        case PARTITION_HUGE:
        case PARTITION_IFS:
        case PARTITION_FAT32:
        case PARTITION_FAT32_XINT13:
        case PARTITION_XINT13:
            return PartKind::Data;
        case PARTITION_EXTENDED:
        case PARTITION_XINT13_EXTENDED:
            return PartKind::Extended;
        case 0x42: /* PARTITION_LDM */
            return PartKind::LdmData;
        case 0xEF:
            return PartKind::Esp;
        case 0x27:
            return PartKind::Recovery;
    }
    return PartKind::Other;
}

DeviceClass Classify(STORAGE_BUS_TYPE bus, bool removableMedia, bool hotplug, bool optical)
{
    if (optical)
        return DeviceClass::Optical;
    if (bus == BusTypeVirtual || bus == BusTypeFileBackedVirtual)
        return DeviceClass::Virtual;
    if (removableMedia || hotplug || bus == BusTypeUsb || bus == BusType1394 ||
        bus == BusTypeSd || bus == BusTypeMmc)
        return DeviceClass::External;
    return DeviceClass::Internal;
}

static void AddAligned(std::vector<Partition> &out, ULONGLONG from, ULONGLONG to, ULONGLONG align, bool inExtended)
{
    ULONGLONG start = align ? (from + align - 1) / align * align : from;
    ULONGLONG len;

    if (to <= start)
        return;
    len = align ? (to - start) / align * align : to - start;
    /* inside a container a logical drive also needs its EBR, so one aligned unit is not usable */
    if (!len || len < align || (inExtended && len <= align))
        return;
    Partition f;
    f.Kind = PartKind::Free;
    f.Offset = start;
    f.Length = len;
    f.InExtended = inExtended;
    out.push_back(f);
}

/* Splits a gap at extended-container boundaries so each piece is either inside or outside */
static void AddGap(std::vector<Partition> &out, const std::vector<Partition> &containers,
                   ULONGLONG from, ULONGLONG to, ULONGLONG align)
{
    std::vector<ULONGLONG> cuts;

    cuts.push_back(from);
    for (const Partition &c : containers)
    {
        if (c.Offset > from && c.Offset < to)
            cuts.push_back(c.Offset);
        if (c.Offset + c.Length > from && c.Offset + c.Length < to)
            cuts.push_back(c.Offset + c.Length);
    }
    cuts.push_back(to);
    std::sort(cuts.begin(), cuts.end());
    for (size_t i = 0; i + 1 < cuts.size(); i++)
    {
        bool inside = false;
        for (const Partition &c : containers)
            if (cuts[i] >= c.Offset && cuts[i + 1] <= c.Offset + c.Length)
                inside = true;
        AddAligned(out, cuts[i], cuts[i + 1], align, inside);
    }
}

void AddFreeRegions(std::vector<Partition> &parts, ULONGLONG usableStart, ULONGLONG usableEnd, ULONGLONG align)
{
    std::vector<Partition> used, containers, out;
    ULONGLONG cursor = usableStart;

    /* extended containers overlap their logical drives: gaps are computed over the real
       partitions, and a gap inside a container is marked as such */
    for (const Partition &p : parts)
    {
        if (p.Kind == PartKind::Extended)
            containers.push_back(p);
        else if (p.Kind != PartKind::Free)
            used.push_back(p);
    }
    std::sort(used.begin(), used.end(),
              [](const Partition &a, const Partition &b) { return a.Offset < b.Offset; });

    for (size_t i = 0; i <= used.size(); i++)
    {
        ULONGLONG end = (i < used.size()) ? used[i].Offset : usableEnd;

        if (end > cursor)
            AddGap(out, containers, cursor, end, align);
        if (i < used.size())
        {
            if (used[i].Offset + used[i].Length > cursor)
                cursor = used[i].Offset + used[i].Length;
            out.push_back(used[i]);
        }
    }
    for (const Partition &c : containers)
        out.push_back(c);
    std::stable_sort(out.begin(), out.end(),
                     [](const Partition &a, const Partition &b) { return a.Offset < b.Offset; });
    parts.swap(out);
}

static ULONGLONG Le64(const BYTE *p)
{
    ULONGLONG v = 0;
    for (int i = 7; i >= 0; i--)
        v = (v << 8) | p[i];
    return v;
}

static ULONGLONG Le128Clamped(const BYTE *p)
{
    /* the counters are 128-bit; anything past 64 bits is clamped, not wrapped */
    for (int i = 8; i < 16; i++)
        if (p[i])
            return ~0ull;
    return Le64(p);
}

bool ParseNvmeHealthLog(const BYTE *log, SIZE_T size, NvmeHealth &out)
{
    if (!log || size < 192)
        return false;
    out.CriticalWarning = log[0];
    out.AvailableSpare = log[3];
    out.SpareThreshold = log[4];
    out.PercentageUsed = log[5];
    out.PowerOnHours = Le128Clamped(log + 128);
    out.UnsafeShutdowns = Le128Clamped(log + 144);
    out.MediaErrors = Le128Clamped(log + 160);
    return true;
}

bool ParseSmartAttributes(const BYTE *data, SIZE_T size, AtaSmart &out)
{
    if (!data || size < 2 + 30 * 12)
        return false;
    out.PowerOnHours = out.Reallocated = out.Pending = ~0ull;
    for (int i = 0; i < 30; i++)
    {
        const BYTE *a = data + 2 + i * 12;
        ULONGLONG raw = 0;

        if (a[0] == 0)
            continue;
        for (int b = 5; b >= 0; b--)
            raw = (raw << 8) | a[5 + b];
        switch (a[0])
        {
            case 9:   out.PowerOnHours = raw & 0xFFFFFFFF; break;
            case 5:   out.Reallocated = raw; break;
            case 197: out.Pending = raw; break;
        }
    }
    return true;
}

bool ParsePageFileName(const std::wstring &nt, PathKind &kind, std::wstring &key)
{
    static const wchar_t *dosPrefixes[] = { L"\\?\?\\", L"\\DosDevices\\", L"\\GLOBAL?\?\\" };
    std::wstring rest;

    for (const wchar_t *prefix : dosPrefixes)
    {
        size_t n = wcslen(prefix);
        if (nt.size() > n && _wcsnicmp(nt.c_str(), prefix, n) == 0)
        {
            rest = nt.substr(n);
            break;
        }
    }
    if (!rest.empty())
    {
        if (rest.size() >= 2 && rest[1] == L':' && iswalpha(rest[0]))
        {
            kind = PathKind::DriveRoot;
            key.assign(1, (wchar_t)towupper(rest[0]));
            key += L':';
            return true;
        }
        if (_wcsnicmp(rest.c_str(), L"Volume{", 7) == 0)
        {
            size_t end = rest.find(L'}');
            if (end == std::wstring::npos)
                return false;
            kind = PathKind::VolumeGuid;
            key = rest.substr(0, end + 1);
            return true;
        }
        return false;
    }
    if (_wcsnicmp(nt.c_str(), L"\\Device\\", 8) == 0)
    {
        size_t end = nt.find(L'\\', 8);
        if (end == std::wstring::npos || end == 8)
            return false;
        kind = PathKind::NtDevice;
        key = nt.substr(0, end);
        return true;
    }
    return false;
}

static bool KindProtected(PartKind k)
{
    return k == PartKind::Esp || k == PartKind::Msr || k == PartKind::Recovery;
}

bool PartIsProtected(const Snapshot &snap, const Partition &part)
{
    if (KindProtected(part.Kind))
        return true;
    return part.Volume >= 0 && part.Volume < (int)snap.Volumes.size() &&
           (snap.Volumes[part.Volume].Roles & ProtectedRoles) != 0;
}

bool DiskHasProtected(const Snapshot &snap, size_t disk)
{
    if (disk >= snap.Disks.size())
        return true;
    const Disk &d = snap.Disks[disk];
    for (const Partition &p : d.Parts)
        if (PartIsProtected(snap, p))
            return true;
    if (d.IsOptical)
        return false;
    /* what we could not read may hold a protected volume */
    if (!d.LayoutRead.Ok())
        return true;
    for (const Volume &v : snap.Volumes)
        if (v.OpticalDisk < 0 && !v.ExtentsKnown)
            return true;
    for (const Volume &v : snap.Volumes)
    {
        if (!(v.Roles & ProtectedRoles))
            continue;
        for (const Extent &x : v.Extents)
            if (x.Disk == d.Id.Number)
                return true;
    }
    return false;
}

/* FNV-1a over the identity and the real partition entries: changes whenever the table does */
ULONGLONG LayoutRevision(const Disk &d)
{
    ULONGLONG h = 1469598103934665603ull;
    auto mix = [&h](const void *p, size_t n)
    {
        const BYTE *b = (const BYTE *)p;
        for (size_t i = 0; i < n; i++)
        {
            h ^= b[i];
            h *= 1099511628211ull;
        }
    };
    ULONG style = (ULONG)d.Id.Style;
    mix(&style, sizeof(style));
    mix(&d.Id.GptId, sizeof(d.Id.GptId));
    mix(&d.Id.MbrSignature, sizeof(d.Id.MbrSignature));
    for (const Partition &p : d.Parts)
    {
        if (p.Kind == PartKind::Free)
            continue;
        mix(&p.Offset, sizeof(p.Offset));
        mix(&p.Length, sizeof(p.Length));
        mix(&p.Type, sizeof(p.Type));
        mix(&p.Id, sizeof(p.Id));
        mix(&p.MbrType, sizeof(p.MbrType));
    }
    return h;
}

int Snapshot::FindDisk(ULONG number, bool optical) const
{
    for (size_t i = 0; i < Disks.size(); i++)
        if (Disks[i].Id.Number == number && Disks[i].IsOptical == optical)
            return (int)i;
    return -1;
}

bool DisplaySerial(const std::wstring &raw, std::wstring &out)
{
    std::wstring s = raw;
    /* only the exact IDENTIFY width: a real ASCII serial such as "1234ABCD" stays as it is */
    bool hex = s.size() == 40;
    for (size_t i = 0; hex && i < s.size(); i++)
        if (!s[i] || !wcschr(L"0123456789abcdefABCDEF", s[i]))
            hex = false;
    if (hex)
    {
        std::wstring dec;
        for (size_t i = 0; i + 1 < s.size(); i += 2)
            dec += (wchar_t)wcstoul(s.substr(i, 2).c_str(), NULL, 16);
        for (size_t i = 0; i + 1 < dec.size(); i += 2)
        {
            wchar_t c = dec[i];
            dec[i] = dec[i + 1];
            dec[i + 1] = c;
        }
        bool printable = true;
        for (size_t i = 0; i < dec.size(); i++)
            if (dec[i] < 0x20 || dec[i] > 0x7E)
                printable = false;
        if (printable)
            s = dec;
    }
    while (!s.empty() && (s[0] == L' ' || s[0] == 0))
        s.erase(0, 1);
    while (!s.empty() && (s[s.size() - 1] == L' ' || s[s.size() - 1] == 0))
        s.erase(s.size() - 1);
    for (size_t i = 0; i < s.size(); i++)
        if (s[i] < 0x20 || s[i] == 0x7F)
            return false;
    out = s;
    return !s.empty();
}

} /* namespace orostor */
