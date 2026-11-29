/*
 * PROJECT:     Orosi Disk Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     View model: turns an orostor snapshot into what the views draw
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "app.h"

#include <stdarg.h>

using namespace orostor;

static const ULONGLONG MiB = 1024ull * 1024ull;

std::wstring Res(UINT id)
{
    const WCHAR *p = NULL;
    int n = LoadStringW(g_hinst, id, (LPWSTR)&p, 0);
    return n > 0 ? std::wstring(p, n) : std::wstring();
}

std::wstring Fmt(UINT id, ...)
{
    WCHAR buf[512];
    std::wstring f = Res(id);
    va_list args;

    va_start(args, id);
    StringCchVPrintfW(buf, ARRAYSIZE(buf), f.c_str(), args);
    va_end(args);
    return buf;
}

std::wstring SizeText(ULONGLONG bytes)
{
    static const WCHAR *units[] = { L"B", L"KB", L"MB", L"GB", L"TB", L"PB" };
    double v = (double)bytes;
    int u = 0;
    WCHAR buf[32];

    while (v >= 1024.0 && u < 5)
    {
        v /= 1024.0;
        u++;
    }
    if (u == 0)
        StringCchPrintfW(buf, ARRAYSIZE(buf), L"%I64u B", bytes);
    else
        StringCchPrintfW(buf, ARRAYSIZE(buf), v >= 100.0 ? L"%.0f %s" : L"%.1f %s", v, units[u]);
    return buf;
}

std::wstring BytesText(ULONGLONG bytes)
{
    WCHAR raw[32], out[48];
    NUMBERFMTW nf = { 0, 0, 3, (LPWSTR)L".", (LPWSTR)L",", 0 };
    WCHAR dec[4], thou[4];

    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, dec, ARRAYSIZE(dec)))
        nf.lpDecimalSep = dec;
    if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, thou, ARRAYSIZE(thou)))
        nf.lpThousandSep = thou;
    StringCchPrintfW(raw, ARRAYSIZE(raw), L"%I64u", bytes);
    if (!GetNumberFormatW(LOCALE_USER_DEFAULT, 0, raw, &nf, out, ARRAYSIZE(out)))
        return Fmt(IDS_V_BYTES, raw);
    return Fmt(IDS_V_BYTES, out);
}

std::wstring GuidText(const GUID &g)
{
    WCHAR buf[64];
    StringCchPrintfW(buf, ARRAYSIZE(buf), L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                     g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

std::wstring Unavailable(Avail state, const wchar_t *contract)
{
    const wchar_t *c = (contract && contract[0]) ? contract : L"?";

    switch (state)
    {
        case Avail::AccessDenied: return Fmt(IDS_NA_ADMIN, c);
        case Avail::NoMedia:      return Res(IDS_NA_NOMEDIA);
        case Avail::Ok:           return std::wstring();
        default:                  return Fmt(IDS_NA, c);
    }
}

static std::wstring BusName(STORAGE_BUS_TYPE bus)
{
    int i = (int)bus;
    if (i < 0 || i >= IDS_BUS_COUNT)
        i = 0;
    return Res(IDS_BUS_BASE + i);
}

static std::wstring ClassName(DeviceClass c)
{
    static const UINT ids[] = { IDS_GRP_INTERNAL, IDS_GRP_EXTERNAL, IDS_GRP_OPTICAL, IDS_GRP_VIRTUAL };
    return Res(ids[(int)c]);
}

static std::wstring SchemeName(PARTITION_STYLE s)
{
    return Res(s == PARTITION_STYLE_GPT ? IDS_SCHEME_GPT : s == PARTITION_STYLE_MBR ? IDS_SCHEME_MBR : IDS_SCHEME_RAW);
}

static std::wstring KindName(const Partition &p)
{
    switch (p.Kind)
    {
        case PartKind::Data:        return Res(IDS_KIND_DATA);
        case PartKind::Esp:         return Res(IDS_KIND_ESP);
        case PartKind::Msr:         return Res(IDS_KIND_MSR);
        case PartKind::Recovery:    return Res(IDS_KIND_RECOVERY);
        case PartKind::LdmMetadata: return Res(IDS_KIND_LDMMETA);
        case PartKind::LdmData:     return Res(IDS_KIND_LDMDATA);
        case PartKind::Extended:    return Res(IDS_KIND_EXTENDED);
        case PartKind::Free:        return Res(p.InExtended ? IDS_KIND_FREEEXT : IDS_KIND_FREE);
        default:                    return Res(IDS_KIND_OTHER);
    }
}

static std::wstring DiskName(const Disk &d)
{
    std::wstring name;

    if (!d.Vendor.empty() && !d.Product.empty() && d.Product.compare(0, d.Vendor.size(), d.Vendor) != 0)
        name = d.Vendor + L" " + d.Product;
    else if (!d.Product.empty())
        name = d.Product;
    else if (!d.FriendlyName.empty())
        name = d.FriendlyName;
    else
        name = Fmt(IDS_DISK_N, d.Id.Number);
    return name;
}

static int DiskIcon(const Disk &d)
{
    switch (d.Class)
    {
        case DeviceClass::Optical:  return IconOptical;
        case DeviceClass::Virtual:  return IconVirtual;
        case DeviceClass::External: return d.Bus == BusTypeUsb ? IconUsb : IconDiskPlain;
        default:                    return d.Bus == BusTypeNvme ? IconDisk : IconDiskPlain;
    }
}

static std::wstring Letters(const Volume &v)
{
    for (const std::wstring &m : v.MountPoints)
        if (m.size() == 3 && m[1] == L':')
            return m.substr(0, 2);
    return std::wstring();
}

/* a data volume with no access path: unmounted (system partitions without letters are not) */
static bool Unmounted(const Partition &p, const Volume &v)
{
    /* the real state: Unmount recorded its paths, or the volume is offline (no file system answers
       and no path); a mounted volume kept without a letter is not unmounted (Pam step 2) */
    return v.MountPoints.empty() && p.Kind != PartKind::Esp && p.Kind != PartKind::Msr &&
           (v.Unmounted || (!v.Mounted.Ok() && v.Mounted.State != Avail::AccessDenied));
}

/* why a volume is protected, in the words the user needs */
static UINT ProtectedReason(const Snapshot &snap, const Partition &p)
{
    if (p.Volume >= 0 && p.Volume < (int)snap.Volumes.size())
    {
        ULONG roles = snap.Volumes[p.Volume].Roles;
        if ((roles & RoleUnknown) && !(roles & (RoleBoot | RoleSystem | RolePageFile | RoleRecovery)))
            return IDS_WHY_UNKNOWNROLE;
    }
    return IDS_WHY_PROTECTED;
}

static bool RemovableDisk(const Disk &d)
{
    return d.RemovableMedia || (d.Hotplug.Ok() && d.Hotplug.Value) || d.Class == DeviceClass::External;
}

/* Some ATA stacks report the IDENTIFY serial as hex text of byte-swapped ASCII ("4d51..." for
   "QM..."): decode, swap, trim; anything still unprintable is "not available" (Pam std1) */
static bool DisplaySerial(const std::wstring &raw, std::wstring &out)
{
    std::wstring s = raw;
    bool hex = s.size() >= 8 && s.size() % 4 == 0;
    for (wchar_t c : s)
        if (!c || !wcschr(L"0123456789abcdefABCDEF", c))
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
        for (wchar_t c : dec)
            if (c < 0x20 || c > 0x7E)
                printable = false;
        if (printable)
            s = dec;
    }
    while (!s.empty() && (s[0] == L' ' || s[0] == 0))
        s.erase(0, 1);
    while (!s.empty() && (s[s.size() - 1] == L' ' || s[s.size() - 1] == 0))
        s.erase(s.size() - 1);
    for (wchar_t c : s)
        if (c < 0x20 || c == 0x7F)
            return false;
    out = s;
    return !s.empty();
}

/* Palette slots: 0 ESP, 1 MSR, 2 recovery, 3+ data cycle, 7 other */
int PartColor(const Disk &d, size_t index)
{
    const Partition &p = d.Parts[index];
    int data = 0;

    switch (p.Kind)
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

static bool ListedInSidebar(const Partition &p)
{
    return p.Kind != PartKind::Free && p.Kind != PartKind::Msr && p.Kind != PartKind::Extended;
}

void AppModel::Replace(Snapshot &snap, std::vector<orostor::Health> &health)
{
    /* keep the selection the user made across refreshes; a snapshot taken while the disk is
       briefly gone (locks, arrival/removal) falls back without forgetting it (Pam step 7/8) */
    if (WantInstance.empty())
        RememberSelection();
    std::wstring instance = WantInstance;
    ULONGLONG offset = WantOffset;
    SelKind kind = WantKind;

    std::vector<std::wstring> collapsed;
    for (size_t i = 0; i < Snap.Disks.size() && i < Collapsed.size(); i++)
        if (Collapsed[i])
            collapsed.push_back(Snap.Disks[i].Id.InstanceId);

    Snap = Snapshot();
    Snap.Swap(snap);
    Health.clear();
    Health.swap(health);
    Health.resize(Snap.Disks.size());
    Collapsed.assign(Snap.Disks.size(), false);
    for (size_t i = 0; i < Snap.Disks.size(); i++)
        for (const std::wstring &c : collapsed)
            if (c == Snap.Disks[i].Id.InstanceId)
                Collapsed[i] = true;
    GetLocalTime(&Updated);

    Sel = Selection();
    for (size_t i = 0; i < Snap.Disks.size(); i++)
    {
        if (Snap.Disks[i].Id.InstanceId != instance)
            continue;
        Sel.Kind = SelKind::Disk;
        Sel.Disk = (int)i;
        if (kind == SelKind::Part)
        {
            for (size_t p = 0; p < Snap.Disks[i].Parts.size(); p++)
                if (Snap.Disks[i].Parts[p].Offset == offset)
                {
                    Sel.Kind = SelKind::Part;
                    Sel.Part = (int)p;
                }
        }
    }
    if (Sel.Kind == SelKind::None && !Snap.Disks.empty())
    {
        Sel.Kind = SelKind::Disk;
        Sel.Disk = 0;
    }
}

void AppModel::Select(const Selection &sel)
{
    Sel = sel;
    RememberSelection();
}

void AppModel::RememberSelection()
{
    const Disk *d = SelDisk();
    const Partition *p = SelPart();
    WantInstance = d ? d->Id.InstanceId : std::wstring();
    WantOffset = p ? p->Offset : 0;
    WantKind = Sel.Kind;
}

const Disk *AppModel::SelDisk() const
{
    return (Sel.Disk >= 0 && Sel.Disk < (int)Snap.Disks.size()) ? &Snap.Disks[Sel.Disk] : nullptr;
}

const Partition *AppModel::SelPart() const
{
    const Disk *d = SelDisk();
    if (!d || Sel.Kind != SelKind::Part || Sel.Part < 0 || Sel.Part >= (int)d->Parts.size())
        return nullptr;
    return &d->Parts[Sel.Part];
}

const Volume *AppModel::SelVolume() const
{
    const Partition *p = SelPart();
    if (p && p->Volume >= 0 && p->Volume < (int)Snap.Volumes.size())
        return &Snap.Volumes[p->Volume];
    const Disk *d = SelDisk();
    if (d && d->IsOptical)
        for (const Volume &v : Snap.Volumes)
            if (v.OpticalDisk == Sel.Disk)
                return &v;
    return nullptr;
}

std::wstring AppModel::PartTitle(const Disk &d, const Partition &p) const
{
    (void)d;
    /* label first; system partitions keep their kind; otherwise name it as Explorer does */
    const Volume *v = p.Volume >= 0 ? &Snap.Volumes[p.Volume] : nullptr;
    if (v && !v->Label.empty())
        return v->Label;
    if (p.Kind == PartKind::Esp || p.Kind == PartKind::Msr || p.Kind == PartKind::Recovery ||
        p.Kind == PartKind::Free || p.Kind == PartKind::Extended)
        return KindName(p);
    if (v && !Letters(*v).empty())
        return Res(IDS_LOCALDISK);
    if (!p.Name.empty() && _wcsicmp(p.Name.c_str(), L"Basic data partition") != 0)
        return p.Name;
    if (v && !v->FileSystem.empty())
        return Fmt(IDS_FSVOLUME, v->FileSystem.c_str());
    return KindName(p);
}

std::vector<SideRow> AppModel::Sidebar() const
{
    std::vector<SideRow> rows;
    int group = -1;

    for (size_t di = 0; di < Snap.Disks.size(); di++)
    {
        const Disk &d = Snap.Disks[di];

        if ((int)d.Class != group)
        {
            SideRow g;
            g.Kind = RowKind::Group;
            g.Title = ClassName(d.Class);
            rows.push_back(g);
            group = (int)d.Class;
        }

        SideRow r;
        r.Kind = RowKind::Disk;
        r.Disk = (int)di;
        r.Icon = DiskIcon(d);
        r.Title = DiskName(d);
        if (d.IsOptical && !(d.MediaPresent.Ok() && d.MediaPresent.Value))
            r.Sub = Fmt(IDS_SIDE_NOMEDIA, BusName(d.Bus).c_str());
        else
            r.Sub = Fmt(IDS_SIDE_SUB, SizeText(d.Id.Size).c_str(), BusName(d.Bus).c_str());

        size_t children = 0;
        for (const Partition &p : d.Parts)
            if (ListedInSidebar(p))
                children++;
        r.Expandable = children > 0;
        r.Expanded = r.Expandable && !(di < Collapsed.size() && Collapsed[di]);
        rows.push_back(r);

        if (!r.Expanded)
            continue;
        for (size_t pi = 0; pi < d.Parts.size(); pi++)
        {
            const Partition &p = d.Parts[pi];
            if (!ListedInSidebar(p))
                continue;
            SideRow c;
            c.Kind = RowKind::Part;
            c.Disk = (int)di;
            c.Part = (int)pi;
            c.Title = PartTitle(d, p);
            c.Color = PartColor(d, pi);
            c.Badge = p.Volume >= 0 ? Letters(Snap.Volumes[p.Volume]) : std::wstring();
            if (c.Badge.empty())
                c.Badge = Res(p.Volume >= 0 && Unmounted(p, Snap.Volumes[p.Volume]) ? IDS_BADGE_UNMOUNTED : IDS_BADGE_NONE);
            rows.push_back(c);
        }
    }
    return rows;
}

HeaderVM AppModel::Header() const
{
    HeaderVM h;
    const Disk *d = SelDisk();

    if (!d)
    {
        h.Title = Res(IDS_EMPTY);
        return h;
    }
    h.Icon = DiskIcon(*d);

    const Partition *p = SelPart();
    if (!p)
    {
        std::wstring state;
        if (d->Attributes.Ok())
            state = Res((d->Attributes.Value & 1) ? IDS_V_OFFLINE : IDS_V_ONLINE);
        else
            state = d->IsOptical ? std::wstring() : SchemeName(d->Id.Style);
        h.Title = DiskName(*d);
        h.Sub = Fmt(IDS_DISK_SUB, SizeText(d->Id.Size).c_str(), BusName(d->Bus).c_str(), ClassName(d->Class).c_str(),
                    d->IsOptical ? Res(IDS_GRP_OPTICAL).c_str() : SchemeName(d->Id.Style).c_str());
        if (d->Attributes.Ok())
            h.Sub += L" \x00B7 " + state;

        const orostor::Health &hl = Health[Sel.Disk];
        if (d->IsOptical && !(d->MediaPresent.Ok() && d->MediaPresent.Value))
        {
            h.Pill = PillKind::Unknown;
            h.PillText = Res(IDS_PILL_NOMEDIA);
        }
        else if ((hl.PredictFailure.Ok() && hl.PredictFailure.Value) ||
                 (hl.Smart.Ok() && hl.Smart.Value.ThresholdExceeded))
        {
            h.Pill = PillKind::Bad;
            h.PillText = Res(IDS_PILL_PREDICT);
        }
        else if (hl.Nvme.Ok() && hl.Nvme.Value.CriticalWarning)
        {
            h.Pill = PillKind::Warn;
            h.PillText = Res(IDS_PILL_ATTENTION);
        }
        else if (hl.Nvme.Ok())
        {
            h.Pill = PillKind::Ok;
            h.PillText = Fmt(IDS_PILL_WORN, (UINT)hl.Nvme.Value.PercentageUsed);
        }
        else if (hl.PredictFailure.Ok() || hl.Smart.Ok())
        {
            h.Pill = PillKind::Ok;
            h.PillText = Res(IDS_PILL_HEALTHY);
        }
        else
        {
            h.Pill = PillKind::Unknown;
            h.PillText = Res(IDS_PILL_UNKNOWN);
        }
        return h;
    }

    if (p->Kind == PartKind::Free)
    {
        h.Title = Res(IDS_FREE_TITLE);
        h.Sub = Fmt(IDS_FREE_SUB, SizeText(p->Length).c_str(), DiskName(*d).c_str());
        h.Pill = PillKind::Unknown;
        h.PillText = Res(IDS_PILL_UNALLOC);
        return h;
    }

    const Volume *v = SelVolume();
    std::wstring title = PartTitle(*d, *p);
    if (v && !Letters(*v).empty())
        title += L" (" + Letters(*v) + L")";
    h.Title = title;
    /* the partition type is the secondary text: "Basic data - NTFS on <disk> - partition 4" */
    std::wstring fs = v && !v->FileSystem.empty() ? v->FileSystem : Res(IDS_V_FSNONE);
    h.Sub = Fmt(IDS_VOL_SUB, KindName(*p).c_str(), fs.c_str(), DiskName(*d).c_str(), p->Number);
    if (!v)
    {
        h.Pill = PillKind::Unknown;
        h.PillText = Res(IDS_PILL_NOTMOUNTED);
    }
    else if (Unmounted(*p, *v))
    {
        h.Pill = PillKind::Unknown;
        h.PillText = Res(IDS_PILL_NOTMOUNTED);
    }
    else if (v->Mounted.Ok() && v->Mounted.Value)
    {
        h.Pill = PillKind::Ok;
        h.PillText = Res(IDS_PILL_MOUNTED);
    }
    else
    {
        h.Pill = PillKind::Unknown;
        h.PillText = Res(v->Mounted.Ok() ? IDS_PILL_NOFS : IDS_PILL_NOTMOUNTED);
    }
    return h;
}

std::wstring AppModel::MapTitle() const
{
    return Res(SelPart() ? IDS_MAP_VOLUME : IDS_MAP_DISK);
}

std::vector<SegmentVM> AppModel::Map() const
{
    std::vector<SegmentVM> segs;
    const Disk *d = SelDisk();

    if (!d || d->IsOptical)
        return segs;
    for (size_t i = 0; i < d->Parts.size(); i++)
    {
        const Partition &p = d->Parts[i];
        SegmentVM s;

        if (p.Kind == PartKind::Extended)
            continue;
        s.Part = (int)i;
        s.Length = p.Length;
        s.Color = PartColor(*d, i);
        s.Selected = Sel.Kind == SelKind::Part && Sel.Part == (int)i;
        s.Label = p.Kind == PartKind::Free ? KindName(p) : PartTitle(*d, p);
        if (p.Volume >= 0)
        {
            const Volume &v = Snap.Volumes[p.Volume];
            s.Letter = Letters(v);
            if (!s.Letter.empty())
                s.Label += L" (" + s.Letter + L")";
            if (v.Capacity.Ok() && v.Free.Ok() && v.Capacity.Value)
                s.Used = (double)(v.Capacity.Value - v.Free.Value) / (double)v.Capacity.Value;
            s.Sub = SizeText(p.Length);
            if (!v.FileSystem.empty())
                s.Sub += L" \x00B7 " + v.FileSystem;
            if (Unmounted(p, v))
                s.Sub += L" \x00B7 " + Res(IDS_V_UNMOUNTED);
            if (v.Free.Ok())
                s.Sub += L" \x00B7 " + Fmt(IDS_V_FREE, SizeText(v.Free.Value).c_str());
        }
        else
        {
            s.Sub = SizeText(p.Length);
        }
        segs.push_back(s);
    }
    return segs;
}

bool AppModel::ShowSpace(ULONGLONG &used, ULONGLONG &total) const
{
    const Volume *v = SelVolume();
    if (!SelPart() || !v || !v->Capacity.Ok() || !v->Free.Ok())
        return false;
    total = v->Capacity.Value;
    used = total - v->Free.Value;
    return true;
}

static DetailRow Row(UINT label, const std::wstring &value, bool mono = false)
{
    DetailRow r;
    r.Label = Res(label);
    r.Value = value;
    r.Mono = mono;
    return r;
}

static DetailRow NaRow(UINT label, Avail state, const wchar_t *contract)
{
    DetailRow r;
    r.Label = Res(label);
    r.Value = Unavailable(state, contract);
    r.Muted = true;
    return r;
}

template <class T, class F>
static DetailRow FieldRow(UINT label, const Field<T> &f, F format)
{
    return f.Ok() ? Row(label, format(f.Value)) : NaRow(label, f.State, f.Contract);
}

static std::wstring Count(ULONGLONG v)
{
    WCHAR buf[32];
    StringCchPrintfW(buf, ARRAYSIZE(buf), L"%I64u", v);
    return buf;
}

std::vector<Section> AppModel::Details() const
{
    std::vector<Section> out;
    const Disk *d = SelDisk();

    if (!d)
        return out;

    const Partition *p = SelPart();
    if (!p)
    {
        Section dev;
        dev.Title = Res(IDS_SEC_DEVICE);
        dev.Rows.push_back(Row(IDS_R_MODEL, DiskName(*d)));
        if (!d->Revision.empty())
            dev.Rows.push_back(Row(IDS_R_FIRMWARE, d->Revision));
        std::wstring serial;
        if (DisplaySerial(d->Id.Serial, serial))
            dev.Rows.push_back(Row(IDS_R_SERIAL, serial));
        else if (!d->Id.Serial.empty())
            dev.Rows.push_back(NaRow(IDS_R_SERIAL, Avail::NotSupported, L"StorageDeviceProperty SerialNumber"));
        dev.Rows.push_back(Row(IDS_R_BUS, BusName(d->Bus)));
        dev.Rows.push_back(Row(IDS_R_CAPACITY, BytesText(d->Id.Size)));

        std::wstring phys = d->PhysicalSector.Ok() ? Count(d->PhysicalSector.Value) + L" B"
                                                   : Res(IDS_NA_PLAIN);
        dev.Rows.push_back(Row(IDS_R_SECTORS, Fmt(IDS_V_SECTORS, d->LogicalSector, phys.c_str())));

        if (!d->IsOptical && d->LayoutRead.Ok())
        {
            UINT bad = 0;
            for (const Partition &q : d->Parts)
                if (q.Kind != PartKind::Free && q.Kind != PartKind::Extended && (q.Offset % MiB) != 0)
                    bad++;
            dev.Rows.push_back(Row(IDS_R_ALIGNMENT, bad ? Fmt(IDS_V_MISALIGNED, bad) : Res(IDS_V_ALIGNED)));
            if (d->Id.Style == PARTITION_STYLE_GPT)
                dev.Rows.push_back(Row(IDS_R_DISKID, GuidText(d->Id.GptId), true));
            else if (d->Id.Style == PARTITION_STYLE_MBR)
            {
                WCHAR sig[16];
                StringCchPrintfW(sig, ARRAYSIZE(sig), L"%08lX", d->Id.MbrSignature);
                dev.Rows.push_back(Row(IDS_R_DISKID, sig, true));
            }
        }
        else if (!d->IsOptical)
        {
            dev.Rows.push_back(NaRow(IDS_R_ALIGNMENT, d->LayoutRead.State, d->LayoutRead.Contract));
        }

        if (d->SeekPenalty.Ok())
        {
            std::wstring media = Res(d->SeekPenalty.Value ? IDS_V_HDD : IDS_V_SSD);
            if (d->Trim.Ok() && d->Trim.Value)
                media = Fmt(IDS_V_TRIM, media.c_str());
            dev.Rows.push_back(Row(IDS_R_MEDIA, media));
        }
        else
        {
            dev.Rows.push_back(NaRow(IDS_R_MEDIA, d->SeekPenalty.State, d->SeekPenalty.Contract));
        }

        if (!d->IsOptical)
        {
            if (d->Attributes.Ok())
            {
                bool offline = (d->Attributes.Value & 1) != 0, ro = (d->Attributes.Value & 2) != 0;
                dev.Rows.push_back(Row(IDS_R_STATE, Fmt(IDS_V_STATE, Res(offline ? IDS_V_OFFLINE : IDS_V_ONLINE).c_str(),
                                                        Res(ro ? IDS_V_READONLY : IDS_V_WRITABLE).c_str())));
            }
            else
            {
                dev.Rows.push_back(NaRow(IDS_R_STATE, d->Attributes.State, d->Attributes.Contract));
            }
        }
        dev.Rows.push_back(Row(IDS_R_INSTANCE, d->Id.InstanceId, true));
        out.push_back(dev);

        if (!d->IsOptical)
        {
            const orostor::Health &hl = Health[Sel.Disk];
            Section hs;
            hs.Title = Res(IDS_SEC_HEALTH);

            hs.Rows.push_back(FieldRow(IDS_R_PREDICT, hl.PredictFailure, [](bool v)
                { return Res(v ? IDS_V_PREDICT_BAD : IDS_V_PREDICT_OK); }));
            if (hl.Nvme.Ok())
            {
                const NvmeHealth &n = hl.Nvme.Value;
                hs.Rows.push_back(Row(IDS_R_STATUS, n.CriticalWarning ? Fmt(IDS_V_NVME_WARN, (UINT)n.CriticalWarning)
                                                                      : Res(IDS_V_NVME_OK)));
                hs.Rows.push_back(Row(IDS_R_PCTUSED, Fmt(IDS_V_PERCENT, (UINT)n.PercentageUsed)));
                hs.Rows.push_back(Row(IDS_R_SPARE, Fmt(IDS_V_SPARE, (UINT)n.AvailableSpare, (UINT)n.SpareThreshold)));
                hs.Rows.push_back(Row(IDS_R_HOURS, Count(n.PowerOnHours)));
                hs.Rows.push_back(Row(IDS_R_MEDIAERR, Count(n.MediaErrors)));
                hs.Rows.push_back(Row(IDS_R_UNSAFE, Count(n.UnsafeShutdowns)));
            }
            else if (hl.Smart.Ok())
            {
                const AtaSmart &s = hl.Smart.Value;
                auto known = [](ULONGLONG v) { return v != ~0ull; };
                hs.Rows.push_back(Row(IDS_R_STATUS, Res(s.ThresholdExceeded ? IDS_V_PREDICT_BAD : IDS_V_PREDICT_OK)));
                hs.Rows.push_back(known(s.PowerOnHours) ? Row(IDS_R_HOURS, Count(s.PowerOnHours)) : NaRow(IDS_R_HOURS, Avail::NotSupported, L"SMART attribute 9"));
                hs.Rows.push_back(known(s.Reallocated) ? Row(IDS_R_REALLOC, Count(s.Reallocated)) : NaRow(IDS_R_REALLOC, Avail::NotSupported, L"SMART attribute 5"));
                hs.Rows.push_back(known(s.Pending) ? Row(IDS_R_PENDING, Count(s.Pending)) : NaRow(IDS_R_PENDING, Avail::NotSupported, L"SMART attribute 197"));
            }
            else
            {
                const Field<NvmeHealth> &why = d->Bus == BusTypeNvme ? hl.Nvme : Field<NvmeHealth>();
                if (d->Bus == BusTypeNvme)
                    hs.Rows.push_back(NaRow(IDS_R_STATUS, why.State, why.Contract));
                else
                    hs.Rows.push_back(NaRow(IDS_R_STATUS, hl.Smart.State, hl.Smart.Contract));
            }
            if (hl.TemperatureC.Ok())
                hs.Rows.push_back(Row(IDS_R_TEMP, hl.TemperatureWarnC.Ok()
                    ? Fmt(IDS_V_TEMPWARN, (int)hl.TemperatureC.Value, (int)hl.TemperatureWarnC.Value)
                    : Fmt(IDS_V_TEMP, (int)hl.TemperatureC.Value)));
            else
                hs.Rows.push_back(NaRow(IDS_R_TEMP, hl.TemperatureC.State, hl.TemperatureC.Contract));
            hs.Rows.push_back(NaRow(IDS_R_SELFTEST, Avail::NotSupported, L"IOCTL_STORAGE_PROTOCOL_COMMAND"));
            out.push_back(hs);
        }
        return out;
    }

    if (p->Kind == PartKind::Free)
    {
        Section r;
        r.Title = Res(IDS_SEC_REGION);
        r.Rows.push_back(Row(IDS_R_TYPE, KindName(*p)));
        r.Rows.push_back(Row(IDS_R_OFFSET, SizeText(p->Offset) + L" (" + BytesText(p->Offset) + L")"));
        r.Rows.push_back(Row(IDS_R_SIZE, BytesText(p->Length)));
        out.push_back(r);
        return out;
    }

    const Volume *v = SelVolume();
    if (v)
    {
        Section vs;
        vs.Title = Res(IDS_SEC_VOLUME);
        if (v->Mounted.Ok())
            vs.Rows.push_back(Row(IDS_R_FS, v->Mounted.Value ? v->FileSystem : Res(IDS_V_FSNONE)));
        else
            vs.Rows.push_back(NaRow(IDS_R_FS, v->Mounted.State, v->Mounted.Contract));
        if (!v->Label.empty())
            vs.Rows.push_back(Row(IDS_R_LABEL, v->Label));
        std::wstring mounts;
        for (const std::wstring &m : v->MountPoints)
            mounts += (mounts.empty() ? L"" : L" \x00B7 ") + m;
        vs.Rows.push_back(Row(IDS_R_MOUNTS, mounts.empty() ? Res(IDS_V_NOMOUNTS) : mounts));
        vs.Rows.push_back(Row(IDS_R_VOLPATH, v->GuidPath, true));
        if (v->Mounted.Ok() && v->Mounted.Value)
        {
            WCHAR serial[16];
            StringCchPrintfW(serial, ARRAYSIZE(serial), L"%04X-%04X", HIWORD(v->Serial), LOWORD(v->Serial));
            vs.Rows.push_back(Row(IDS_R_VSERIAL, serial, true));
            vs.Rows.push_back(Row(IDS_R_STATE, Res((v->FsFlags & FILE_READ_ONLY_VOLUME) ? IDS_V_READONLY : IDS_V_WRITABLE)));
        }
        std::wstring roles;
        static const struct { ULONG Bit; UINT Id; } names[] =
            { { RoleBoot, IDS_ROLE_BOOT }, { RoleSystem, IDS_ROLE_SYSTEM }, { RolePageFile, IDS_ROLE_PAGEFILE },
              { RoleRecovery, IDS_ROLE_RECOVERY }, { RoleUnknown, IDS_ROLE_UNKNOWN } };
        for (const auto &n : names)
            if (v->Roles & n.Bit)
                roles += (roles.empty() ? L"" : L" \x00B7 ") + Res(n.Id);
        vs.Rows.push_back(Row(IDS_R_ROLE, roles.empty() ? Res(IDS_ROLE_DATA) : roles));
        out.push_back(vs);
    }

    Section ps;
    ps.Title = Res(IDS_SEC_PARTITION);
    ps.Rows.push_back(Row(IDS_R_TYPE, KindName(*p) + (d->Id.Style == PARTITION_STYLE_GPT ? L"  " + GuidText(p->Type) : L"")));
    if (d->Id.Style == PARTITION_STYLE_GPT)
        ps.Rows.push_back(Row(IDS_R_PGUID, GuidText(p->Id), true));
    else
    {
        WCHAR t[8];
        StringCchPrintfW(t, ARRAYSIZE(t), L"0x%02X", p->MbrType);
        ps.Rows.push_back(Row(IDS_R_MBRTYPE, t, true));
        ps.Rows.push_back(Row(IDS_R_ACTIVE, Res(p->BootIndicator ? IDS_V_YES : IDS_V_NO)));
    }
    ps.Rows.push_back(Row(IDS_R_NUMBER, Count(p->Number)));
    ps.Rows.push_back(Row(IDS_R_OFFSET, (p->Offset % MiB) ? SizeText(p->Offset) : Fmt(IDS_V_ALIGNED1, SizeText(p->Offset).c_str())));
    ps.Rows.push_back(Row(IDS_R_SIZE, BytesText(p->Length)));
    if (d->Id.Style == PARTITION_STYLE_GPT)
    {
        WCHAR a[24];
        StringCchPrintfW(a, ARRAYSIZE(a), L"0x%016I64X", p->GptAttributes);
        ps.Rows.push_back(Row(IDS_R_GPTATTR, p->GptAttributes ? std::wstring(a) : Res(IDS_V_NONE), p->GptAttributes != 0));
    }
    out.push_back(ps);
    return out;
}

std::vector<ActionVM> AppModel::Actions() const
{
    std::vector<ActionVM> acts;
    const Disk *d = SelDisk();
    const Partition *p = SelPart();
    const Volume *v = SelVolume();
    auto add = [&](Cmd id, UINT label, bool brk = false)
    {
        ActionVM a;
        a.Id = id;
        a.Label = Res(label);
        a.Enabled = false;
        a.Reason = Res(IDS_WHY_BUILD);
        a.GroupBreak = brk;
        acts.push_back(a);
    };

    /* Context per ARCH.md section 5. Every change waits for the elevated broker, so this read-only
       build shows them disabled with the reason; Eject is disabled with its own reason when the
       device is not removable. */
    if (!d)
        return acts;
    add(CmdInfo, IDS_ACT_INFO);
    if (d->IsOptical)
    {
        add(CmdCreateImage, IDS_ACT_IMAGE, true);
        add(CmdEject, IDS_ACT_EJECT);
    }
    else if (!p)
    {
        if (d->Id.Style == PARTITION_STYLE_RAW && d->LayoutRead.Ok())
            add(CmdInitialize, IDS_ACT_INITIALIZE);
        else
            add(CmdPartition, IDS_ACT_PARTITION);
        add(CmdErase, IDS_ACT_ERASE);
        add(CmdFirstAid, IDS_ACT_FIRSTAID);
        acts.back().Reason = Res(IDS_WHY_FADISK);
        add(CmdCreateImage, IDS_ACT_IMAGE, true);
        add(CmdRestore, IDS_ACT_RESTORE);
        add(CmdEject, IDS_ACT_EJECT);
        for (ActionVM &a : acts)
            if (a.Id == CmdPartition)
            {
                a.Enabled = LargestFree() >= 0 && !d->SuperFloppy;
                a.Reason = a.Enabled ? std::wstring() : Res(d->SuperFloppy ? IDS_WHY_SUPERFLOPPY : IDS_WHY_NOFREE);
            }
        if (DiskHasProtected(Snap, (size_t)Sel.Disk))
            for (ActionVM &a : acts)
                if (a.Id == CmdErase || a.Id == CmdRestore || a.Id == CmdInitialize)
                    a.Reason = Res(IDS_WHY_DISKPROTECTED);
        /* erase / initialize: any readable disk without protected partitions or roles */
        if (d->LayoutRead.Ok() && !DiskHasProtected(Snap, (size_t)Sel.Disk))
            for (ActionVM &a : acts)
                if (a.Id == CmdErase || a.Id == CmdInitialize)
                {
                    a.Enabled = true;
                    a.Reason.clear();
                }
    }
    else if (p->Kind == PartKind::Free)
    {
        /* new simple volume in unallocated space (confirmed in the broker's window) */
        add(CmdPartition, IDS_ACT_PARTITION);
        if (p->InExtended)
            acts.back().Reason = Res(IDS_WHY_INEXTENDED);
        else
        {
            acts.back().Enabled = true;
            acts.back().Reason.clear();
        }
    }
    else
    {
        bool mounted = v && !v->MountPoints.empty();
        bool unmounted = v && Unmounted(*p, *v);
        add(mounted ? CmdUnmount : CmdMount, mounted ? IDS_ACT_UNMOUNT : IDS_ACT_MOUNT);
        add(CmdFormat, IDS_ACT_FORMAT);
        add(CmdResize, IDS_ACT_RESIZE);
        add(CmdFirstAid, IDS_ACT_FIRSTAID);
        add(CmdCreateImage, IDS_ACT_IMAGE, true);
        add(CmdRestore, IDS_ACT_RESTORE);
        add(CmdEject, IDS_ACT_EJECT);
        /* First Aid verify: read-only, any mounted NTFS/FAT volume, protected ones too */
        if (v && v->Mounted.Ok() && v->Mounted.Value)
            for (ActionVM &a : acts)
                if (a.Id == CmdFirstAid)
                {
                    bool fs = _wcsicmp(v->FileSystem.c_str(), L"NTFS") == 0 || _wcsicmp(v->FileSystem.c_str(), L"FAT32") == 0 ||
                              _wcsicmp(v->FileSystem.c_str(), L"FAT") == 0;
                    a.Enabled = fs;
                    a.Reason = fs ? std::wstring() : Fmt(IDS_WHY_FSUNSUPPORTED, v->FileSystem.c_str());
                }
        /* format: a mounted, non-protected volume (confirmed in the broker's window) */
        if (v && v->Mounted.Ok() && !PartIsProtected(Snap, *p))
            for (ActionVM &a : acts)
                if (a.Id == CmdFormat)
                {
                    a.Enabled = true;
                    a.Reason.clear();
                }
        /* unmount: a volume with paths; mount: one that is really unmounted. A mounted volume
           without a letter gets one through Change Drive Letter and Paths, not Mount */
        if (v && !PartIsProtected(Snap, *p))
        {
            for (ActionVM &a : acts)
            {
                if ((a.Id == CmdUnmount && mounted) || (a.Id == CmdMount && unmounted))
                {
                    a.Enabled = true;
                    a.Reason.clear();
                }
                else if (a.Id == CmdMount)
                {
                    a.Reason = Res(IDS_WHY_NOLETTER);
                }
            }
        }
        for (ActionVM &a : acts)
            if (a.Id == CmdResize)
                a.Reason = Res(IDS_WHY_RESIZE);
        if (PartIsProtected(Snap, *p))
            for (ActionVM &a : acts)
                if (a.Id == CmdFormat || a.Id == CmdUnmount || a.Id == CmdMount || a.Id == CmdRestore ||
                    a.Id == CmdResize)
                    a.Reason = Res(ProtectedReason(Snap, *p));
        if (!v)
            for (ActionVM &a : acts)
                if (a.Id == CmdFirstAid || a.Id == CmdFormat || a.Id == CmdMount || a.Id == CmdUnmount)
                    a.Reason = Res(IDS_WHY_NOVOLUME);
    }

    /* More: label and drive-letter changes on a volume (non-destructive, ARCH 3.4) */
    if (p && p->Kind != PartKind::Free && !d->IsOptical)
    {
        ActionVM more;
        more.Id = CmdMore;
        more.Label = Res(IDS_ACT_MORE);
        more.GroupBreak = true;
        more.Enabled = v != nullptr;     /* label, Change Drive Letter and Paths, delete */
        more.Reason = more.Enabled ? Res(IDS_ACT_MORE) : Res(IDS_WHY_NOVOLUME);
        acts.push_back(more);
    }

    acts[0].Enabled = true;     /* Info: the detail pane, always available */
    acts[0].Reason.clear();
    bool removable = d->RemovableMedia || d->IsOptical || (d->Hotplug.Ok() && d->Hotplug.Value) ||
                     d->Class == DeviceClass::External;
    for (ActionVM &a : acts)
    {
        if (a.Id == CmdCreateImage || a.Id == CmdRestore)
            a.Reason = Res(IDS_WHY_IMAGES);
        if (a.Id != CmdEject)
            continue;
        if (!removable)
            a.Reason = Res(IDS_WHY_NOTREMOVABLE);
        else if (d->IsOptical)
            a.Reason = Res(IDS_WHY_OPTICALEJECT);
        else if (DiskHasProtected(Snap, (size_t)Sel.Disk))
            a.Reason = Res(IDS_WHY_DISKPROTECTED);
        else
        {
            a.Enabled = true;   /* safe removal: lock, dismount, eject (broker window) */
            a.Reason.clear();
        }
    }
    return acts;
}

bool AppModel::SelTarget(orostor::VolumeTarget &target, std::wstring &letter, bool &isProtected) const
{
    const Disk *d = SelDisk();
    const Partition *p = SelPart();
    const Volume *v = SelVolume();
    if (!d || !p || !v || d->IsOptical || p->Kind == PartKind::Free)
        return false;
    target.Disk = d->Id;
    target.GuidPath = v->GuidPath;
    target.Offset = p->Offset;
    letter = Letters(*v);
    isProtected = PartIsProtected(Snap, *p);
    return true;
}

bool AppModel::SelChange(orostor::ChangeKind kind, orostor::ChangeRequest &r) const
{
    const Disk *d = SelDisk();
    const Partition *p = SelPart();
    bool disk = kind == orostor::ChangeKind::EraseDisk || kind == orostor::ChangeKind::InitializeDisk ||
                kind == orostor::ChangeKind::UnmountAll || kind == orostor::ChangeKind::MountAll ||
                kind == orostor::ChangeKind::EjectDisk;
    if (!d || d->IsOptical || (!p && !disk))
        return false;
    if (disk)
    {
        r = orostor::ChangeRequest();
        r.Kind = kind;
        r.Disk = d->Id;
        r.Revision = orostor::LayoutRevision(*d);
        r.Length = d->Id.Size;
        /* removable media get MBR by default, as Win11 does for sticks and cards */
        r.Style = RemovableDisk(*d) ? PARTITION_STYLE_MBR : PARTITION_STYLE_GPT;
        return true;
    }
    r = orostor::ChangeRequest();
    r.Kind = kind;
    r.Disk = d->Id;
    r.Revision = orostor::LayoutRevision(*d);
    r.Offset = p->Offset;
    r.Length = p->Length;
    return true;
}

std::wstring AppModel::PartLabel(int disk, size_t part) const
{
    if (disk < 0 || disk >= (int)Snap.Disks.size() || part >= Snap.Disks[disk].Parts.size())
        return std::wstring();
    const Disk &d = Snap.Disks[disk];
    const Partition &p = d.Parts[part];
    std::wstring s = PartTitle(d, p);
    if (p.Volume >= 0 && !Letters(Snap.Volumes[p.Volume]).empty())
        s += L" (" + Letters(Snap.Volumes[p.Volume]) + L")";
    return s;
}

bool AppModel::CanMountAll(bool unmount) const
{
    const Disk *d = SelDisk();
    if (!d || d->IsOptical || !d->LayoutRead.Ok() || DiskHasProtected(Snap, (size_t)Sel.Disk))
        return false;
    for (const Partition &p : d->Parts)
        if (p.Volume >= 0 && (unmount ? !Snap.Volumes[p.Volume].MountPoints.empty() : Snap.Volumes[p.Volume].Unmounted))
            return true;
    return false;
}

int AppModel::LargestFree() const
{
    const Disk *d = SelDisk();
    int best = -1;
    if (!d || d->IsOptical || d->Id.Style == PARTITION_STYLE_RAW)
        return -1;
    for (size_t i = 0; i < d->Parts.size(); i++)
    {
        const Partition &p = d->Parts[i];
        if (p.Kind == PartKind::Free && !p.InExtended && p.Length >= MiB &&
            (best < 0 || p.Length > d->Parts[best].Length))
            best = (int)i;
    }
    return best;
}

std::wstring AppModel::Status() const
{
    std::wstring s = Fmt(IDS_STATUS, (UINT)Snap.Disks.size(), (UINT)Snap.Volumes.size());
    s += L"     " + Fmt(IDS_STATUS_UPDATED, (UINT)Updated.wHour, (UINT)Updated.wMinute);
    if (!Snap.Issues.empty())
        s += L"     " + Fmt(IDS_STATUS_ISSUES, (UINT)Snap.Issues.size());
    if (!Hint.empty())
        s += L"     " + Hint;
    else if (!Note.empty())
        s += L"     " + Note;
    return s;
}
