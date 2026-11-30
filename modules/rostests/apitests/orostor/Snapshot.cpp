/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor live snapshot: consistency against the system's own view
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <stdio.h>
#include <orostor.h>

using namespace orostor;

static bool IsElevated(void)
{
    HANDLE token;
    TOKEN_ELEVATION elevation = {};
    DWORD size;
    bool result = false;

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
    {
        if (GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size))
            result = elevation.TokenIsElevated != 0;
        CloseHandle(token);
    }
    return result;
}

static void CheckField(const wchar_t *name, Avail state, const wchar_t *contract)
{
    /* every missing value names the contract that would supply it */
    if (state != Avail::Ok)
        ok(contract && contract[0], "%S: no contract named for state %d\n", name, (int)state);
}

START_TEST(Snapshot)
{
    Snapshot snap;
    HRESULT hr = Enumerate(snap);
    int bootVolumes = 0;

    ok_hex(hr, S_OK);
    trace("%u disks, %u volumes, %u issues\n", (unsigned)snap.Disks.size(), (unsigned)snap.Volumes.size(), (unsigned)snap.Issues.size());
    for (const Issue &i : snap.Issues)
        trace("issue %S: %S -> %lu\n", i.Path.c_str(), i.Contract, i.Error);

    ok(!snap.Disks.empty(), "no disk found\n");

    /* the system's own numbering must match: every PhysicalDriveN we can open is in the snapshot */
    if (IsElevated())
    {
        for (ULONG n = 0; n < 64; n++)
        {
            WCHAR path[64];
            _snwprintf(path, ARRAYSIZE(path), L"\\\\.\\PhysicalDrive%lu", n);
            HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            CloseHandle(h);
            ok(snap.FindDisk(n, false) >= 0, "PhysicalDrive%lu missing from the snapshot\n", n);
        }
    }
    else
    {
        skip("not elevated: PhysicalDriveN cross-check skipped\n");
    }

    for (size_t di = 0; di < snap.Disks.size(); di++)
    {
        const Disk &d = snap.Disks[di];

        trace("disk %lu%s class %d bus %d size %I64u style %d parts %u '%S %S' rev '%S'\n", d.Id.Number,
              d.IsOptical ? " (optical)" : "", (int)d.Class, (int)d.Bus, d.Id.Size, (int)d.Id.Style,
              (unsigned)d.Parts.size(), d.Vendor.c_str(), d.Product.c_str(), d.Revision.c_str());
        ok(!d.Id.InterfacePath.empty(), "disk %lu: no interface path\n", d.Id.Number);
        ok(!d.Id.InstanceId.empty(), "disk %lu: no instance id\n", d.Id.Number);
        for (size_t dj = di + 1; dj < snap.Disks.size(); dj++)
            ok(snap.Disks[dj].Id.Number != d.Id.Number || snap.Disks[dj].IsOptical != d.IsOptical,
               "disk number %lu listed twice\n", d.Id.Number);
        if (di)
            ok((int)snap.Disks[di - 1].Class <= (int)d.Class, "sorted by class\n");

        CheckField(L"PhysicalSector", d.PhysicalSector.State, d.PhysicalSector.Contract);
        CheckField(L"SeekPenalty", d.SeekPenalty.State, d.SeekPenalty.Contract);
        CheckField(L"Attributes", d.Attributes.State, d.Attributes.Contract);
        CheckField(L"Writable", d.Writable.State, d.Writable.Contract);
        if (d.IsOptical)
            continue;
        CheckField(L"LayoutRead", d.LayoutRead.State, d.LayoutRead.Contract);
        if (!d.LayoutRead.Ok())
            continue;

        ULONGLONG cursor = 0;
        for (const Partition &p : d.Parts)
        {
            if (p.Kind == PartKind::Extended)
                continue;
            ok(p.Offset >= cursor, "disk %lu: region at %I64u overlaps the previous one (ends %I64u)\n",
               d.Id.Number, p.Offset, cursor);
            ok(p.Offset + p.Length <= d.Id.Size, "disk %lu: region past the end\n", d.Id.Number);
            if (p.Kind == PartKind::Free)
                ok(p.Volume == -1, "free region with a volume\n");
            cursor = p.Offset + p.Length;
        }

        Health h;
        hr = QueryHealth(d, h);
        ok(SUCCEEDED(hr), "disk %lu: QueryHealth 0x%lx\n", d.Id.Number, hr);
        CheckField(L"Temperature", h.TemperatureC.State, h.TemperatureC.Contract);
        CheckField(L"PredictFailure", h.PredictFailure.State, h.PredictFailure.Contract);
        CheckField(L"Nvme", h.Nvme.State, h.Nvme.Contract);
        CheckField(L"Smart", h.Smart.State, h.Smart.Contract);
        trace("disk %lu health: temp %s %ld, predict %s, nvme %s, smart %s\n", d.Id.Number,
              h.TemperatureC.Ok() ? "ok" : "n/a", h.TemperatureC.Value,
              h.PredictFailure.Ok() ? "ok" : "n/a", h.Nvme.Ok() ? "ok" : "n/a", h.Smart.Ok() ? "ok" : "n/a");
    }

    for (size_t vi = 0; vi < snap.Volumes.size(); vi++)
    {
        const Volume &v = snap.Volumes[vi];
        bool linked = v.OpticalDisk >= 0;

        trace("volume %S fs '%S' extents %u roles 0x%lx mounts %u\n", v.GuidPath.c_str(), v.FileSystem.c_str(),
              (unsigned)v.Extents.size(), v.Roles, (unsigned)v.MountPoints.size());
        ok(v.GuidPath.compare(0, 10, L"\\\\?\\Volume") == 0, "volume path %S\n", v.GuidPath.c_str());
        for (const Extent &x : v.Extents)
        {
            int di = snap.FindDisk(x.Disk, false);
            ok(di >= 0, "%S: extent on disk %lu not in the snapshot\n", v.GuidPath.c_str(), x.Disk);
            if (di < 0)
                continue;
            for (const Partition &p : snap.Disks[di].Parts)
                if (p.Volume == (int)vi)
                    linked = true;
        }
        ok(linked || v.Extents.empty(), "%S: not linked to any partition\n", v.GuidPath.c_str());
        if (v.Roles & RoleBoot)
            bootVolumes++;
    }
    ok_int(bootVolumes, 1);
}
