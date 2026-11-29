/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor pure helpers: partition kinds, device class, free regions, health parsing
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <orostor.h>
#include <initguid.h>
#include <diskguid.h>

using namespace orostor;

static const ULONGLONG MiB = 1024ull * 1024ull;
static const GUID Recovery = { 0xDE94BBA4, 0x06D1, 0x4D40, { 0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC } };

static Partition Part(PartKind kind, ULONGLONG offset, ULONGLONG length)
{
    Partition p;
    p.Kind = kind;
    p.Offset = offset;
    p.Length = length;
    return p;
}

static void TestKinds(void)
{
    static const GUID unknown = { 0x0FC63DAF, 0x8483, 0x4772, { 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 } };

    ok(GptKind(PARTITION_BASIC_DATA_GUID) == PartKind::Data, "basic data\n");
    ok(GptKind(PARTITION_SYSTEM_GUID) == PartKind::Esp, "ESP\n");
    ok(GptKind(PARTITION_MSFT_RESERVED_GUID) == PartKind::Msr, "MSR\n");
    ok(GptKind(Recovery) == PartKind::Recovery, "recovery\n");
    ok(GptKind(PARTITION_LDM_DATA_GUID) == PartKind::LdmData, "LDM data\n");
    ok(GptKind(unknown) == PartKind::Other, "Linux data is Other\n");

    ok(MbrKind(PARTITION_IFS) == PartKind::Data, "0x07\n");
    ok(MbrKind(PARTITION_FAT32_XINT13) == PartKind::Data, "0x0C\n");
    ok(MbrKind(PARTITION_EXTENDED) == PartKind::Extended, "0x05\n");
    ok(MbrKind(PARTITION_XINT13_EXTENDED) == PartKind::Extended, "0x0F\n");
    ok(MbrKind(0xEF) == PartKind::Esp, "0xEF\n");
    ok(MbrKind(0x27) == PartKind::Recovery, "0x27\n");
    ok(MbrKind(0x83) == PartKind::Other, "0x83\n");
}

static void TestClassify(void)
{
    ok(Classify(BusTypeNvme, false, false, false) == DeviceClass::Internal, "NVMe\n");
    ok(Classify(BusTypeSata, false, false, false) == DeviceClass::Internal, "SATA\n");
    ok(Classify(BusTypeSata, false, true, false) == DeviceClass::External, "hotplug SATA (eSATA)\n");
    ok(Classify(BusTypeUsb, false, false, false) == DeviceClass::External, "USB fixed\n");
    ok(Classify(BusTypeScsi, true, false, false) == DeviceClass::External, "removable media\n");
    ok(Classify(BusTypeFileBackedVirtual, false, false, false) == DeviceClass::Virtual, "VHD\n");
    ok(Classify(BusTypeAtapi, true, false, true) == DeviceClass::Optical, "optical wins\n");
}

static void TestFreeRegions(void)
{
    std::vector<Partition> parts;

    /* GPT usable [34 sectors, 99 MiB): ESP [1,17) and data [20,50) MiB */
    parts.push_back(Part(PartKind::Data, 20 * MiB, 30 * MiB));
    parts.push_back(Part(PartKind::Esp, 1 * MiB, 16 * MiB));
    AddFreeRegions(parts, 17408 /* 34 sectors */, 99 * MiB, MiB);
    ok_size_t(parts.size(), 4);
    if (parts.size() == 4)
    {
        ok(parts[0].Kind == PartKind::Esp, "first is ESP\n");
        ok(parts[1].Kind == PartKind::Free && parts[1].Offset == 17 * MiB && parts[1].Length == 3 * MiB,
           "gap 17-20 MiB, got %I64u+%I64u\n", parts[1].Offset, parts[1].Length);
        ok(parts[2].Kind == PartKind::Data, "then data\n");
        ok(parts[3].Kind == PartKind::Free && parts[3].Offset == 50 * MiB && parts[3].Length == 49 * MiB,
           "tail 50-99 MiB, got %I64u+%I64u\n", parts[3].Offset, parts[3].Length);
    }

    /* idempotent: running again keeps the same regions */
    AddFreeRegions(parts, 17408, 99 * MiB, MiB);
    ok_size_t(parts.size(), 4);

    /* a gap smaller than the alignment is not a region */
    parts.clear();
    parts.push_back(Part(PartKind::Data, 1 * MiB, 10 * MiB));
    parts.push_back(Part(PartKind::Data, 11 * MiB + 4096, 10 * MiB));
    AddFreeRegions(parts, 512, 21 * MiB + 4096, MiB);
    ok_size_t(parts.size(), 2);

    /* MBR: extended [10,60) holding one logical [11,30); the gap inside is marked */
    parts.clear();
    parts.push_back(Part(PartKind::Data, 1 * MiB, 9 * MiB));
    parts.push_back(Part(PartKind::Extended, 10 * MiB, 50 * MiB));
    parts.push_back(Part(PartKind::Data, 11 * MiB, 19 * MiB));
    AddFreeRegions(parts, 512, 100 * MiB, MiB);
    int inside = 0, outside = 0;
    for (const Partition &p : parts)
    {
        if (p.Kind != PartKind::Free)
            continue;
        if (p.InExtended)
        {
            inside++;
            ok(p.Offset == 30 * MiB && p.Length == 30 * MiB, "inside gap 30-60, got %I64u+%I64u\n", p.Offset, p.Length);
        }
        else
        {
            outside++;
            ok(p.Offset == 60 * MiB && p.Length == 40 * MiB, "outside gap 60-100, got %I64u+%I64u\n", p.Offset, p.Length);
        }
    }
    ok_int(inside, 1);
    ok_int(outside, 1);
}

static void TestNvmeLog(void)
{
    BYTE log[512] = {};
    NvmeHealth h = {};

    log[0] = 0x04;      /* reliability degraded */
    log[3] = 97;
    log[4] = 10;
    log[5] = 4;
    log[128] = 0x54; log[129] = 0x0D;   /* 3412 hours */
    log[144] = 17;
    log[160] = 2;
    ok(ParseNvmeHealthLog(log, sizeof(log), h), "parse\n");
    ok_int(h.CriticalWarning, 4);
    ok_int(h.AvailableSpare, 97);
    ok_int(h.SpareThreshold, 10);
    ok_int(h.PercentageUsed, 4);
    ok(h.PowerOnHours == 3412, "hours %I64u\n", h.PowerOnHours);
    ok(h.UnsafeShutdowns == 17, "shutdowns %I64u\n", h.UnsafeShutdowns);
    ok(h.MediaErrors == 2, "media errors %I64u\n", h.MediaErrors);

    log[128 + 9] = 1;   /* beyond 64 bits: clamped, not wrapped */
    ok(ParseNvmeHealthLog(log, sizeof(log), h) && h.PowerOnHours == ~0ull, "clamp\n");
    ok(!ParseNvmeHealthLog(log, 100, h), "short buffer refused\n");
}

static void TestSmart(void)
{
    BYTE data[512] = {};
    AtaSmart s = {};

    /* entry 0: id 9 power-on hours = 0x00012345 */
    data[2] = 9; data[2 + 5] = 0x45; data[2 + 6] = 0x23; data[2 + 7] = 0x01;
    /* entry 1: id 5 reallocated = 3 */
    data[14] = 5; data[14 + 5] = 3;
    ok(ParseSmartAttributes(data, sizeof(data), s), "parse\n");
    ok(s.PowerOnHours == 0x12345, "hours %I64x\n", s.PowerOnHours);
    ok(s.Reallocated == 3, "reallocated %I64u\n", s.Reallocated);
    ok(s.Pending == ~0ull, "pending absent stays unknown\n");
}

static void TestIdentity(void)
{
    DiskIdentity a, b;

    a.InstanceId = b.InstanceId = L"SCSI\\DISK&VEN_X\\1";
    a.Number = b.Number = 1;
    a.Size = b.Size = 64 * MiB;
    a.Style = b.Style = PARTITION_STYLE_MBR;
    a.MbrSignature = 0x1234;
    b.MbrSignature = 0x1234;
    ok(SameDevice(a, b), "same\n");
    b.MbrSignature = 0x1235;
    ok(!SameDevice(a, b), "other signature\n");
    b.MbrSignature = 0x1234;
    b.Number = 2;
    ok(!SameDevice(a, b), "renumbered\n");
}

static void TestPageFileNames(void)
{
    PathKind kind;
    std::wstring key;

    ok(ParsePageFileName(L"\\?\?\\C:\\pagefile.sys", kind, key) && kind == PathKind::DriveRoot && key == L"C:",
       "drive root -> %S\n", key.c_str());
    ok(ParsePageFileName(L"\\DosDevices\\d:\\swap\\pagefile.sys", kind, key) && kind == PathKind::DriveRoot && key == L"D:",
       "lower-case letter -> %S\n", key.c_str());
    ok(ParsePageFileName(L"\\?\?\\Volume{6c1e0000-1111-2222-3333-444455556666}\\pagefile.sys", kind, key) &&
       kind == PathKind::VolumeGuid && key == L"Volume{6c1e0000-1111-2222-3333-444455556666}", "GUID path -> %S\n", key.c_str());
    ok(ParsePageFileName(L"\\Device\\HarddiskVolume3\\pagefile.sys", kind, key) && kind == PathKind::NtDevice &&
       key == L"\\Device\\HarddiskVolume3", "NT device -> %S\n", key.c_str());
    ok(!ParsePageFileName(L"pagefile.sys", kind, key), "relative name refused\n");
    ok(!ParsePageFileName(L"\\Device\\", kind, key), "bare device prefix refused\n");
    ok(!ParsePageFileName(L"\\?\?\\UNC\\server\\share\\pagefile.sys", kind, key), "UNC refused\n");
}

static void TestProtection(void)
{
    Snapshot snap;
    Volume plain, unknown, page;
    unknown.Roles = RoleUnknown;
    page.Roles = RolePageFile;
    plain.ExtentsKnown = unknown.ExtentsKnown = page.ExtentsKnown = true;
    snap.Volumes.push_back(plain);
    snap.Volumes.push_back(unknown);
    snap.Volumes.push_back(page);

    Disk withEsp, withUnknown, plainDisk, spanned;
    withEsp.Id.Number = 0;
    withEsp.Parts.push_back(Part(PartKind::Esp, 1 * MiB, 100 * MiB));      /* protected by kind, no volume */
    withEsp.Parts.push_back(Part(PartKind::Data, 101 * MiB, 100 * MiB));
    withEsp.Parts[1].Volume = 0;
    withUnknown.Id.Number = 1;
    withUnknown.Parts.push_back(Part(PartKind::Data, 1 * MiB, 100 * MiB));
    withUnknown.Parts[0].Volume = 1;
    plainDisk.Id.Number = 2;
    plainDisk.Parts.push_back(Part(PartKind::Data, 1 * MiB, 100 * MiB));
    plainDisk.Parts.push_back(Part(PartKind::Free, 101 * MiB, 10 * MiB));
    spanned.Id.Number = 3;
    spanned.Parts.push_back(Part(PartKind::Data, 1 * MiB, 100 * MiB));
    snap.Volumes[2].Extents.push_back({ 3, 1 * MiB, 100 * MiB });         /* page-file volume reaches disk 3 */
    withEsp.LayoutRead.Set(true);
    withUnknown.LayoutRead.Set(true);
    plainDisk.LayoutRead.Set(true);
    spanned.LayoutRead.Set(true);
    snap.Disks.push_back(withEsp);
    snap.Disks.push_back(withUnknown);
    snap.Disks.push_back(plainDisk);
    snap.Disks.push_back(spanned);

    ok(DiskHasProtected(snap, 0), "ESP disk is protected\n");
    ok(PartIsProtected(snap, snap.Disks[0].Parts[0]), "ESP partition is protected by kind\n");
    ok(!PartIsProtected(snap, snap.Disks[0].Parts[1]), "plain data partition is not\n");
    ok(DiskHasProtected(snap, 1), "a RoleUnknown volume protects its disk\n");
    ok(PartIsProtected(snap, snap.Disks[1].Parts[0]), "RoleUnknown volume's partition is protected\n");
    ok(!DiskHasProtected(snap, 2), "plain disk is not protected\n");
    ok(DiskHasProtected(snap, 3), "a protected volume extending onto the disk protects it\n");
    ok(DiskHasProtected(snap, 9), "out of range: treated as protected\n");
    ok((ProtectedRoles & RoleUnknown) != 0, "Unknown is a protected role\n");

    /* a disk whose layout could not be read is protected */
    snap.Disks[2].LayoutRead.Fail(ERROR_ACCESS_DENIED, L"IOCTL_DISK_GET_DRIVE_LAYOUT_EX");
    ok(DiskHasProtected(snap, 2), "unknown layout protects the disk\n");
    snap.Disks[2].LayoutRead.Set(true);
    ok(!DiskHasProtected(snap, 2), "readable layout again: not protected\n");

    /* a volume whose extents are unknown could sit on any disk: every disk is protected */
    Volume lost;
    snap.Volumes.push_back(lost);
    ok(DiskHasProtected(snap, 2), "a volume with unknown extents protects every disk\n");
    snap.Volumes.back().OpticalDisk = 0;
    ok(!DiskHasProtected(snap, 2), "an optical volume does not\n");
}

static void TestRevision(void)
{
    Disk d;
    d.Id.Style = PARTITION_STYLE_GPT;
    d.Parts.push_back(Part(PartKind::Data, 1 * MiB, 10 * MiB));
    ULONGLONG r0 = LayoutRevision(d);
    d.Parts.push_back(Part(PartKind::Free, 11 * MiB, 5 * MiB));
    ok(LayoutRevision(d) == r0, "free regions do not change the revision\n");
    d.Parts[0].Length += MiB;
    ok(LayoutRevision(d) != r0, "a resized partition changes the revision\n");
    d.Parts[0].Length -= MiB;
    d.Id.GptId.Data1 = 1;
    ok(LayoutRevision(d) != r0, "a new disk GUID changes the revision\n");
}

static void TestSerial(void)
{
    std::wstring out;
    /* the undecoded IDENTIFY form: 40 hex digits of byte-swapped ASCII ("QM00001" padded) */
    ok(DisplaySerial(L"4d51303030302031202020202020202020202020", out) && out == L"QM00001", "IDENTIFY hex -> '%S'\n", out.c_str());
    /* real ASCII serials that merely look like hex stay untouched */
    ok(DisplaySerial(L"1234ABCD", out) && out == L"1234ABCD", "8 hex chars -> '%S'\n", out.c_str());
    ok(DisplaySerial(L"DEADBEEF00112233", out) && out == L"DEADBEEF00112233", "16 hex chars -> '%S'\n", out.c_str());
    ok(DisplaySerial(L"  WD-WCC4N1234567  ", out) && out == L"WD-WCC4N1234567", "trimmed -> '%S'\n", out.c_str());
    ok(!DisplaySerial(L"", out), "empty serial accepted\n");
    ok(!DisplaySerial(std::wstring(1, (wchar_t)7), out), "control character accepted\n");
}

START_TEST(Model)
{
    TestKinds();
    TestClassify();
    TestFreeRegions();
    TestNvmeLog();
    TestSmart();
    TestIdentity();
    TestPageFileNames();
    TestProtection();
    TestRevision();
    TestSerial();
}
