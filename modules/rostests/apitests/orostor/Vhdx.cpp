/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor VHDX writer and reader against [MS-VHDX] 8.0, checked by hand on the file
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <stdio.h>
#include <orostor.h>
#include <vhdxfmt.h>

using namespace orostor;

static const GUID BatRegion = VHDX_BAT_REGION_GUID;
static const GUID MetadataRegion = VHDX_METADATA_REGION_GUID;
static const GUID MetaFileParameters = VHDX_META_FILE_PARAMETERS_GUID;
static const GUID MetaVirtualDiskSize = VHDX_META_VIRTUAL_DISK_SIZE_GUID;
static const GUID MetaLogicalSectorSize = VHDX_META_LOGICAL_SECTOR_SIZE_GUID;
static const GUID MetaPhysicalSectorSize = VHDX_META_PHYSICAL_SECTOR_SIZE_GUID;
static const GUID MetaVirtualDiskId = VHDX_META_VIRTUAL_DISK_ID_GUID;

static HANDLE TempFile(WCHAR *path, size_t cch, const wchar_t *tag)
{
    WCHAR dir[MAX_PATH];
    GetTempPathW(ARRAYSIZE(dir), dir);
    _snwprintf(path, cch, L"%sorostor-%s-%lu.vhdx", dir, tag, GetCurrentProcessId());
    return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}

static bool ReadAt(HANDLE h, ULONGLONG at, void *buf, DWORD len)
{
    OVERLAPPED ov = {};
    ov.Offset = (DWORD)at;
    ov.OffsetHigh = (DWORD)(at >> 32);
    DWORD got = 0;
    return ReadFile(h, buf, len, &got, &ov) && got == len;
}

static bool WriteAt(HANDLE h, ULONGLONG at, const void *buf, DWORD len)
{
    OVERLAPPED ov = {};
    ov.Offset = (DWORD)at;
    ov.OffsetHigh = (DWORD)(at >> 32);
    DWORD put = 0;
    return WriteFile(h, buf, len, &put, &ov) && put == len;
}

static ULONGLONG Size(HANDLE h)
{
    LARGE_INTEGER s = {};
    GetFileSizeEx(h, &s);
    return (ULONGLONG)s.QuadPart;
}

/* every 4 KiB page tagged with its byte offset and a per-file seed */
static void Pattern(BYTE *buf, ULONG len, ULONGLONG at, ULONG seed)
{
    for (ULONG i = 0; i < len; i += 4096)
    {
        ULONGLONG *p = (ULONGLONG *)(buf + i);
        p[0] = at + i;
        p[1] = seed;
        for (ULONG k = 2; k < 4096 / sizeof(ULONGLONG); k++)
            p[k] = (at + i) * 0x9E3779B97F4A7C15ull + k;
    }
}

static bool Same(const GUID &a, const GUID &b)
{
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

static bool NullGuid(const GUID &g)
{
    static const GUID zero = {};
    return Same(g, zero);
}

/* Reads the file the way an independent parser would and checks the structures the spec requires */
struct Parsed
{
    VHDX_HEADER Header[2];
    VHDX_REGION_TABLE_ENTRY Bat, Meta;
    ULONG BlockSize, LogicalSector, PhysicalSector, FileFlags;
    ULONGLONG VirtualSize;
    GUID DiskId;
    std::vector<ULONGLONG> BatEntries;
};

static void CheckFile(HANDLE h, Parsed &out, const wchar_t *tag)
{
    ULONGLONG size = Size(h);
    std::vector<BYTE> buf(64 * 1024);

    /* file type identifier */
    ok(ReadAt(h, 0, buf.data(), 64 * 1024), "%S: read identifier\n", tag);
    const VHDX_FILE_IDENTIFIER *id = (const VHDX_FILE_IDENTIFIER *)buf.data();
    ok(id->Signature == VHDX_FILE_SIGNATURE, "%S: signature %I64x\n", tag, id->Signature);
    ok(wcsncmp(id->Creator, L"Orosi", 5) == 0, "%S: creator %.*ls\n", tag, 16, id->Creator);

    /* both headers valid, sequence 1 then 2, clean log at 1 MiB */
    for (int i = 0; i < 2; i++)
    {
        VHDX_HEADER &hd = out.Header[i];
        ok(ReadAt(h, i ? VHDX_HEADER2_OFFSET : VHDX_HEADER1_OFFSET, &hd, sizeof(hd)), "%S: read header %d\n", tag, i);
        VHDX_HEADER c = hd;
        c.Checksum = 0;
        ok(hd.Signature == VHDX_HEADER_SIGNATURE, "%S: header %d signature\n", tag, i);
        ok(VhdxCrc32c(&c, sizeof(c)) == hd.Checksum, "%S: header %d checksum\n", tag, i);
        ok(hd.Version == 1 && hd.LogVersion == 0, "%S: header %d versions %u/%u\n", tag, i, hd.Version, hd.LogVersion);
        ok(hd.SequenceNumber == (ULONGLONG)(i + 1), "%S: header %d sequence %I64u\n", tag, i, hd.SequenceNumber);
        ok(hd.LogOffset == 1024 * 1024 && hd.LogLength == 1024 * 1024, "%S: header %d log %I64x/%lx\n", tag, i, hd.LogOffset, hd.LogLength);
        ok(NullGuid(hd.LogGuid), "%S: header %d log not clean\n", tag, i);
        ok(!NullGuid(hd.FileWriteGuid) && !NullGuid(hd.DataWriteGuid), "%S: header %d write guids\n", tag, i);
        for (size_t k = 0; k < sizeof(hd.Reserved); k++)
            if (hd.Reserved[k])
            {
                ok(FALSE, "%S: header %d reserved byte %u set\n", tag, i, (unsigned)k);
                break;
            }
    }
    ok(memcmp(&out.Header[0].FileWriteGuid, &out.Header[1].FileWriteGuid, sizeof(GUID)) == 0, "%S: headers differ in FileWriteGuid\n", tag);

    /* both region tables: BAT and metadata, required, 1 MiB aligned, inside the file */
    for (int i = 0; i < 2; i++)
    {
        ok(ReadAt(h, i ? VHDX_REGION_TABLE2_OFFSET : VHDX_REGION_TABLE1_OFFSET, buf.data(), 64 * 1024), "%S: read region table %d\n", tag, i);
        VHDX_REGION_TABLE_HEADER *rt = (VHDX_REGION_TABLE_HEADER *)buf.data();
        ULONG sum = rt->Checksum;
        rt->Checksum = 0;
        ok(rt->Signature == VHDX_REGION_SIGNATURE, "%S: region table %d signature\n", tag, i);
        ok(VhdxCrc32c(buf.data(), 64 * 1024) == sum, "%S: region table %d checksum\n", tag, i);
        ok(rt->EntryCount == 2, "%S: region table %d entries %lu\n", tag, i, rt->EntryCount);
        const VHDX_REGION_TABLE_ENTRY *re = (const VHDX_REGION_TABLE_ENTRY *)(buf.data() + sizeof(*rt));
        bool bat = false, meta = false;
        for (ULONG e = 0; e < rt->EntryCount && e < 2; e++)
        {
            ok(re[e].FileOffset % (1024 * 1024) == 0 && re[e].Length % (1024 * 1024) == 0, "%S: region %lu alignment\n", tag, e);
            ok(re[e].FileOffset >= 1024 * 1024 && re[e].FileOffset + re[e].Length <= size, "%S: region %lu outside the file\n", tag, e);
            ok(re[e].Required == 1, "%S: region %lu not required\n", tag, e);
            if (Same(re[e].Guid, BatRegion)) { bat = true; out.Bat = re[e]; }
            if (Same(re[e].Guid, MetadataRegion)) { meta = true; out.Meta = re[e]; }
        }
        ok(bat && meta, "%S: region table %d lacks BAT or metadata\n", tag, i);
    }
    /* the log region must not overlap the others */
    ok(out.Header[0].LogOffset + out.Header[0].LogLength <= out.Meta.FileOffset || out.Header[0].LogOffset >= out.Meta.FileOffset + out.Meta.Length,
       "%S: log overlaps metadata\n", tag);
    ok(out.Header[0].LogOffset + out.Header[0].LogLength <= out.Bat.FileOffset || out.Header[0].LogOffset >= out.Bat.FileOffset + out.Bat.Length,
       "%S: log overlaps BAT\n", tag);

    /* metadata: five items, each with the flags the spec gives it */
    std::vector<BYTE> meta(out.Meta.Length);
    ok(ReadAt(h, out.Meta.FileOffset, meta.data(), out.Meta.Length), "%S: read metadata\n", tag);
    const VHDX_METADATA_TABLE_HEADER *mt = (const VHDX_METADATA_TABLE_HEADER *)meta.data();
    ok(mt->Signature == VHDX_METADATA_SIGNATURE, "%S: metadata signature\n", tag);
    ok(mt->EntryCount == 5, "%S: metadata entries %u\n", tag, mt->EntryCount);
    const VHDX_METADATA_TABLE_ENTRY *me = (const VHDX_METADATA_TABLE_ENTRY *)(meta.data() + sizeof(*mt));
    int seen = 0;
    out.BlockSize = out.LogicalSector = out.PhysicalSector = out.FileFlags = 0;
    out.VirtualSize = 0;
    for (ULONG i = 0; i < mt->EntryCount && i < 5; i++)
    {
        ok(me[i].Offset >= 64 * 1024 && me[i].Offset + me[i].Length <= out.Meta.Length, "%S: item %lu placement %lx+%lx\n", tag, i, me[i].Offset, me[i].Length);
        const BYTE *item = meta.data() + me[i].Offset;
        if (Same(me[i].ItemId, MetaFileParameters))
        {
            ok(me[i].Length == 8 && me[i].Flags == VHDX_METADATA_FLAG_IS_REQUIRED, "%S: file parameters len %lu flags %lx\n", tag, me[i].Length, me[i].Flags);
            out.BlockSize = ((const VHDX_FILE_PARAMETERS *)item)->BlockSize;
            out.FileFlags = ((const VHDX_FILE_PARAMETERS *)item)->Flags;
            seen++;
        }
        else if (Same(me[i].ItemId, MetaVirtualDiskSize))
        {
            ok(me[i].Length == 8 && me[i].Flags == (VHDX_METADATA_FLAG_IS_VIRTUAL_DISK | VHDX_METADATA_FLAG_IS_REQUIRED), "%S: disk size flags %lx\n", tag, me[i].Flags);
            memcpy(&out.VirtualSize, item, 8);
            seen++;
        }
        else if (Same(me[i].ItemId, MetaLogicalSectorSize))
        {
            ok(me[i].Length == 4 && me[i].Flags == (VHDX_METADATA_FLAG_IS_VIRTUAL_DISK | VHDX_METADATA_FLAG_IS_REQUIRED), "%S: logical sector flags %lx\n", tag, me[i].Flags);
            memcpy(&out.LogicalSector, item, 4);
            seen++;
        }
        else if (Same(me[i].ItemId, MetaPhysicalSectorSize))
        {
            ok(me[i].Length == 4 && me[i].Flags == (VHDX_METADATA_FLAG_IS_VIRTUAL_DISK | VHDX_METADATA_FLAG_IS_REQUIRED), "%S: physical sector flags %lx\n", tag, me[i].Flags);
            memcpy(&out.PhysicalSector, item, 4);
            seen++;
        }
        else if (Same(me[i].ItemId, MetaVirtualDiskId))
        {
            ok(me[i].Length == 16 && me[i].Flags == (VHDX_METADATA_FLAG_IS_VIRTUAL_DISK | VHDX_METADATA_FLAG_IS_REQUIRED), "%S: disk id flags %lx\n", tag, me[i].Flags);
            memcpy(&out.DiskId, item, 16);
            seen++;
        }
    }
    ok(seen == 5, "%S: %d of the 5 required items found\n", tag, seen);
    ok(!NullGuid(out.DiskId), "%S: null disk id\n", tag);

    /* the BAT as stored */
    ULONGLONG blocks = (out.VirtualSize + out.BlockSize - 1) / out.BlockSize;
    ULONG chunk = out.BlockSize ? (ULONG)(((1ull << 23) * out.LogicalSector) / out.BlockSize) : 1;
    ULONGLONG entries = blocks + (blocks ? (blocks - 1) / chunk : 0);
    ok(entries * 8 <= out.Bat.Length, "%S: BAT region %lx too small for %I64u entries\n", tag, out.Bat.Length, entries);
    out.BatEntries.assign((size_t)entries, 0);
    ok(ReadAt(h, out.Bat.FileOffset, out.BatEntries.data(), (DWORD)(entries * 8)), "%S: read BAT\n", tag);
    for (ULONGLONG b = 0; b < blocks; b++)
    {
        ULONGLONG e = out.BatEntries[(size_t)(b + b / chunk)];
        ULONG state = VHDX_BAT_STATE(e);
        if (state == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT)
        {
            ok(VHDX_BAT_OFFSET_BYTES(e) >= 1024 * 1024 && VHDX_BAT_OFFSET_BYTES(e) + out.BlockSize <= size,
               "%S: block %I64u stored outside the file (%I64x)\n", tag, b, VHDX_BAT_OFFSET_BYTES(e));
            ok((e & 0xFFFF8) == 0, "%S: block %I64u reserved bits %I64x\n", tag, b, e);
        }
        else
            ok(state == VHDX_PAYLOAD_BLOCK_NOT_PRESENT && e == 0, "%S: block %I64u state %lu entry %I64x\n", tag, b, state, e);
    }
    /* sector bitmap entries of a non-differencing disk are NOT_PRESENT */
    for (ULONGLONG b = chunk; b < blocks; b += chunk)
        ok(out.BatEntries[(size_t)(b + b / chunk - 1)] == 0, "%S: sector bitmap entry before block %I64u is %I64x\n", tag, b, out.BatEntries[(size_t)(b + b / chunk - 1)]);
}

static void TestCrc(void)
{
    /* the standard check value of CRC-32C */
    ok(VhdxCrc32c("123456789", 9) == 0xE3069283, "crc32c check value %08lx\n", VhdxCrc32c("123456789", 9));
    ok(VhdxCrc32c("", 0) == 0, "crc32c of nothing %08lx\n", VhdxCrc32c("", 0));
    BYTE zeros[32] = {};
    ok(VhdxCrc32c(zeros, 32) == 0x8A9136AA, "crc32c of 32 zero bytes %08lx\n", VhdxCrc32c(zeros, 32));
}

static void TestDynamic(void)
{
    WCHAR path[MAX_PATH];
    HANDLE h = TempFile(path, ARRAYSIZE(path), L"dyn");
    if (h == INVALID_HANDLE_VALUE)
    {
        skip("no temp file\n");
        return;
    }
    /* 4 GiB + 3 MiB of 1 MiB blocks: 4099 payload entries, one sector-bitmap entry interleaved after
       the first 4096 (chunk ratio 2^32 / 2^20), so the BAT mapping across the interleave is exercised
       while the file stays small */
    VhdxParams p;
    p.VirtualSize = (4ull << 30) + (3ull << 20);
    p.BlockSize = 1 << 20;
    p.LogicalSector = 512;
    p.PhysicalSector = 4096;
    p.Fixed = false;
    std::vector<BYTE> data(1 << 20), back(1 << 20);
    ImageInfo info;

    {
        VhdxFile f;
        ok_hex(f.Create(h, p), S_OK);
        ok(f.BlockCount() == 4099, "blocks %lu\n", f.BlockCount());
        ok(f.BatEntries() == 4100, "BAT entries %lu\n", f.BatEntries());
        ok(f.BatIndex(4096) == 4097 && f.BatIndex(4095) == 4095, "BAT index across the interleave %lu/%lu\n", f.BatIndex(4096), f.BatIndex(4095));
        /* nothing has a signature until Finish */
        ULONGLONG sig = 0;
        ok(ReadAt(h, 0, &sig, 8) && sig == 0, "signature present before Finish: %I64x\n", sig);
        ok(Size(h) == 4 * (1 << 20), "empty dynamic file %I64u bytes\n", Size(h));

        /* writes: block 0 whole, block 2 partial (one 4 KiB page in the middle), block 4096 (after the
           interleave) whole, the last block (partial, 3 MiB region's end); blocks 1, 3 and most stay unused */
        Pattern(data.data(), 1 << 20, 0, 1);
        ok_hex(f.Write(0, data.data(), 1 << 20), S_OK);
        Pattern(data.data(), 4096, (2ull << 20) + 65536, 1);
        ok_hex(f.Write((2ull << 20) + 65536, data.data(), 4096), S_OK);
        Pattern(data.data(), 1 << 20, 4096ull << 20, 1);
        ok_hex(f.Write(4096ull << 20, data.data(), 1 << 20), S_OK);
        Pattern(data.data(), 512, p.VirtualSize - 512, 1);
        ok_hex(f.Write(p.VirtualSize - 512, data.data(), 512), S_OK);
        /* out of range and unaligned writes refused */
        ok_hex(f.Write(p.VirtualSize, data.data(), 512), E_INVALIDARG);
        ok_hex(f.Write(100, data.data(), 512), E_INVALIDARG);
        ok(f.BlockState(0) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT && f.BlockState(1) == VHDX_PAYLOAD_BLOCK_NOT_PRESENT &&
           f.BlockState(2) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT && f.BlockState(4096) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT &&
           f.BlockState(4098) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT && f.BlockState(4097) == VHDX_PAYLOAD_BLOCK_NOT_PRESENT,
           "block states %lu %lu %lu %lu %lu %lu\n", f.BlockState(0), f.BlockState(1), f.BlockState(2), f.BlockState(4096), f.BlockState(4098), f.BlockState(4097));
        ok_hex(f.Finish(), S_OK);
        ok_hex(f.Finish(), E_UNEXPECTED);
        /* 4 MiB of fixed structures + 4 allocated blocks */
        ok(Size(h) == 8 * (1 << 20), "finished dynamic file %I64u bytes\n", Size(h));
    }

    Parsed parsed;
    CheckFile(h, parsed, L"dynamic");
    ok(parsed.BlockSize == (1 << 20) && parsed.FileFlags == 0, "dynamic parameters %lx/%lx\n", parsed.BlockSize, parsed.FileFlags);
    ok(parsed.VirtualSize == p.VirtualSize && parsed.LogicalSector == 512 && parsed.PhysicalSector == 4096,
       "dynamic size %I64u sectors %lu/%lu\n", parsed.VirtualSize, parsed.LogicalSector, parsed.PhysicalSector);
    ok(parsed.BatEntries.size() == 4100, "parsed BAT entries %u\n", (unsigned)parsed.BatEntries.size());
    if (parsed.BatEntries.size() == 4100)
    {
        ok(VHDX_BAT_STATE(parsed.BatEntries[4096]) == VHDX_PAYLOAD_BLOCK_NOT_PRESENT, "sector bitmap slot %I64x\n", parsed.BatEntries[4096]);
        ok(VHDX_BAT_STATE(parsed.BatEntries[4097]) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, "block 4096 slot %I64x\n", parsed.BatEntries[4097]);
        ok(VHDX_BAT_STATE(parsed.BatEntries[4099]) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, "last block slot %I64x\n", parsed.BatEntries[4099]);
        ok(VHDX_BAT_STATE(parsed.BatEntries[4098]) == VHDX_PAYLOAD_BLOCK_NOT_PRESENT, "block 4097 slot %I64x\n", parsed.BatEntries[4098]);
        /* the data really is where the BAT says: read block 4096 straight from the file */
        if (VHDX_BAT_STATE(parsed.BatEntries[4097]) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT)
        {
            Pattern(data.data(), 1 << 20, 4096ull << 20, 1);
            ok(ReadAt(h, VHDX_BAT_OFFSET_BYTES(parsed.BatEntries[4097]), back.data(), 1 << 20) && memcmp(data.data(), back.data(), 1 << 20) == 0,
               "block 4096 payload differs from what was written\n");
        }
    }

    /* read back through the reader: stored blocks equal, unused blocks zero, partial block zero outside the page */
    {
        VhdxFile r;
        ok_hex(r.Open(h), S_OK);
        ok(r.Info().Format == ImageFormat::VhdxDynamic && r.Info().VirtualSize == p.VirtualSize && r.Info().BlockSize == (1 << 20), "reader info\n");
        Pattern(data.data(), 1 << 20, 0, 1);
        ok_hex(r.Read(0, back.data(), 1 << 20), S_OK);
        ok(memcmp(data.data(), back.data(), 1 << 20) == 0, "block 0 differs\n");
        ok_hex(r.Read(1 << 20, back.data(), 1 << 20), S_OK);
        bool zero = true;
        for (size_t i = 0; i < back.size(); i++) if (back[i]) { zero = false; break; }
        ok(zero, "unused block 1 not zero\n");
        ok_hex(r.Read(2 << 20, back.data(), 1 << 20), S_OK);
        Pattern(data.data(), 4096, (2ull << 20) + 65536, 1);
        ok(memcmp(data.data(), back.data() + 65536, 4096) == 0, "partial block page differs\n");
        zero = true;
        for (size_t i = 0; i < 65536; i++) if (back[i]) { zero = false; break; }
        for (size_t i = 65536 + 4096; i < back.size(); i++) if (back[i]) { zero = false; break; }
        ok(zero, "partial block not zero outside the written page\n");
        Pattern(data.data(), 512, p.VirtualSize - 512, 1);
        ok_hex(r.Read(p.VirtualSize - 512, back.data(), 512), S_OK);
        ok(memcmp(data.data(), back.data(), 512) == 0, "last sector differs\n");
        ok_hex(r.Read(p.VirtualSize - 512, back.data(), 1024), E_INVALIDARG);
        ok_hex(r.Write(0, data.data(), 512), E_UNEXPECTED);
        /* a second Open on a used object is refused */
        ok_hex(r.Open(h), E_INVALIDARG);
    }
    ok_hex(ProbeImage(h, info), S_OK);
    ok(info.Format == ImageFormat::VhdxDynamic && info.VirtualSize == p.VirtualSize && !info.HasParent && !info.LogDirty, "probe of a good file\n");

    /* damage, one field at a time, on copies of the good structures */
    {
        /* 1. parent flag in the file parameters: probe reports it, Open refuses */
        std::vector<BYTE> meta(parsed.Meta.Length);
        ReadAt(h, parsed.Meta.FileOffset, meta.data(), parsed.Meta.Length);
        const VHDX_METADATA_TABLE_ENTRY *me = (const VHDX_METADATA_TABLE_ENTRY *)(meta.data() + sizeof(VHDX_METADATA_TABLE_HEADER));
        ULONG fpAt = 0;
        for (int i = 0; i < 5; i++) if (Same(me[i].ItemId, MetaFileParameters)) fpAt = me[i].Offset;
        ULONG flags = 0;
        ReadAt(h, parsed.Meta.FileOffset + fpAt + 4, &flags, 4);
        ULONG bad = flags | VHDX_FILE_PARAMS_HAS_PARENT;
        WriteAt(h, parsed.Meta.FileOffset + fpAt + 4, &bad, 4);
        ok_hex(ProbeImage(h, info), S_OK);
        ok(info.HasParent, "parent flag not reported\n");
        VhdxFile r;
        ok_hex(r.Open(h), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Meta.FileOffset + fpAt + 4, &flags, 4);

        /* 2. dirty log: both headers get a LogGuid and a fresh checksum */
        for (int i = 0; i < 2; i++)
        {
            VHDX_HEADER hd = parsed.Header[i];
            hd.LogGuid.Data1 = 0x12345678;
            hd.Checksum = 0;
            hd.Checksum = VhdxCrc32c(&hd, sizeof(hd));
            WriteAt(h, i ? VHDX_HEADER2_OFFSET : VHDX_HEADER1_OFFSET, &hd, sizeof(hd));
        }
        ok_hex(ProbeImage(h, info), S_OK);
        ok(info.LogDirty, "dirty log not reported\n");
        VhdxFile r2;
        ok_hex(r2.Open(h), ORO_E_IMAGE_FORMAT);
        /* one header damaged, the other good: still opens (the valid one wins) */
        WriteAt(h, VHDX_HEADER1_OFFSET, &parsed.Header[0], sizeof(VHDX_HEADER));
        VHDX_HEADER junk = parsed.Header[1];
        junk.Checksum ^= 1;
        WriteAt(h, VHDX_HEADER2_OFFSET, &junk, sizeof(junk));
        VhdxFile r3;
        ok_hex(r3.Open(h), S_OK);
        WriteAt(h, VHDX_HEADER2_OFFSET, &parsed.Header[1], sizeof(VHDX_HEADER));

        /* 3. an unknown required region in both tables */
        std::vector<BYTE> table(64 * 1024);
        ReadAt(h, VHDX_REGION_TABLE1_OFFSET, table.data(), 64 * 1024);
        std::vector<BYTE> good = table;
        VHDX_REGION_TABLE_HEADER *rt = (VHDX_REGION_TABLE_HEADER *)table.data();
        VHDX_REGION_TABLE_ENTRY *re = (VHDX_REGION_TABLE_ENTRY *)(table.data() + sizeof(*rt));
        re[2] = re[1];
        re[2].Guid.Data1 ^= 0xFFFFFFFF;
        re[2].Required = 1;
        rt->EntryCount = 3;
        rt->Checksum = 0;
        rt->Checksum = VhdxCrc32c(table.data(), 64 * 1024);
        WriteAt(h, VHDX_REGION_TABLE1_OFFSET, table.data(), 64 * 1024);
        WriteAt(h, VHDX_REGION_TABLE2_OFFSET, table.data(), 64 * 1024);
        ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
        /* the same region with Required = 0 is ignored */
        re[2].Required = 0;
        rt->Checksum = 0;
        rt->Checksum = VhdxCrc32c(table.data(), 64 * 1024);
        WriteAt(h, VHDX_REGION_TABLE1_OFFSET, table.data(), 64 * 1024);
        WriteAt(h, VHDX_REGION_TABLE2_OFFSET, table.data(), 64 * 1024);
        ok_hex(ProbeImage(h, info), S_OK);
        WriteAt(h, VHDX_REGION_TABLE1_OFFSET, good.data(), 64 * 1024);
        WriteAt(h, VHDX_REGION_TABLE2_OFFSET, good.data(), 64 * 1024);

        /* 4. a reserved BAT state */
        ULONGLONG e0 = parsed.BatEntries[0], e4 = (e0 & ~7ull) | 4;
        WriteAt(h, parsed.Bat.FileOffset, &e4, 8);
        VhdxFile r4;
        ok_hex(r4.Open(h), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Bat.FileOffset, &e0, 8);
        VhdxFile r5;
        ok_hex(r5.Open(h), S_OK);

        /* 4b. reserved bits set in a BAT entry */
        ULONGLONG eBits = e0 | (1ull << 3);
        WriteAt(h, parsed.Bat.FileOffset, &eBits, 8);
        VhdxFile r4b;
        ok_hex(r4b.Open(h), ORO_E_IMAGE_FORMAT);
        /* 4c. a block stored past the end of the file */
        ULONGLONG eFar = VHDX_BAT_MAKE_ENTRY(VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, (Size(h) >> 20) + 1);
        WriteAt(h, parsed.Bat.FileOffset, &eFar, 8);
        VhdxFile r4c;
        ok_hex(r4c.Open(h), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Bat.FileOffset, &e0, 8);

        /* 4d. metadata values a hostile file could carry: BlockSize 3 MiB, VirtualSize not sector aligned,
           physical sector below the logical one */
        ULONG fpBlock = 0;
        ReadAt(h, parsed.Meta.FileOffset + fpAt, &fpBlock, 4);
        ULONG bad3 = 3u << 20;
        WriteAt(h, parsed.Meta.FileOffset + fpAt, &bad3, 4);
        ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Meta.FileOffset + fpAt, &fpBlock, 4);
        ULONG sizeAt = 0, logAt = 0, physAt = 0;
        for (int i = 0; i < 5; i++)
        {
            if (Same(me[i].ItemId, MetaVirtualDiskSize)) sizeAt = me[i].Offset;
            if (Same(me[i].ItemId, MetaLogicalSectorSize)) logAt = me[i].Offset;
            if (Same(me[i].ItemId, MetaPhysicalSectorSize)) physAt = me[i].Offset;
        }
        ULONGLONG vsz = 0, vbad = p.VirtualSize + 100;
        ReadAt(h, parsed.Meta.FileOffset + sizeAt, &vsz, 8);
        WriteAt(h, parsed.Meta.FileOffset + sizeAt, &vbad, 8);
        ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Meta.FileOffset + sizeAt, &vsz, 8);
        ULONG l4k = 4096, l512 = 512;
        WriteAt(h, parsed.Meta.FileOffset + logAt, &l4k, 4);     /* logical 4096 over physical 4096: fine */
        ok_hex(ProbeImage(h, info), S_OK);
        WriteAt(h, parsed.Meta.FileOffset + physAt, &l512, 4);   /* physical 512 under logical 4096: refused */
        ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
        WriteAt(h, parsed.Meta.FileOffset + logAt, &l512, 4);
        ULONG phys = 4096;
        WriteAt(h, parsed.Meta.FileOffset + physAt, &phys, 4);
        ok_hex(ProbeImage(h, info), S_OK);

        /* 4e. regions that overlap, a BAT region too short for the disk, a log laid over a region */
        {
            std::vector<BYTE> t2 = good;
            VHDX_REGION_TABLE_HEADER *rt2 = (VHDX_REGION_TABLE_HEADER *)t2.data();
            VHDX_REGION_TABLE_ENTRY *re2 = (VHDX_REGION_TABLE_ENTRY *)(t2.data() + sizeof(*rt2));
            ULONGLONG metaOff = 0;
            for (ULONG e = 0; e < 2; e++) if (Same(re2[e].Guid, MetadataRegion)) metaOff = re2[e].FileOffset;
            for (ULONG e = 0; e < 2; e++) if (Same(re2[e].Guid, BatRegion)) re2[e].FileOffset = metaOff;
            rt2->Checksum = 0;
            rt2->Checksum = VhdxCrc32c(t2.data(), 64 * 1024);
            WriteAt(h, VHDX_REGION_TABLE1_OFFSET, t2.data(), 64 * 1024);
            WriteAt(h, VHDX_REGION_TABLE2_OFFSET, t2.data(), 64 * 1024);
            ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
            t2 = good;
            for (ULONG e = 0; e < 2; e++) if (Same(re2[e].Guid, BatRegion)) re2[e].Length = 0;
            rt2->Checksum = 0;
            rt2->Checksum = VhdxCrc32c(t2.data(), 64 * 1024);
            WriteAt(h, VHDX_REGION_TABLE1_OFFSET, t2.data(), 64 * 1024);
            WriteAt(h, VHDX_REGION_TABLE2_OFFSET, t2.data(), 64 * 1024);
            ok_hex(ProbeImage(h, info), S_OK);                 /* the probe reads no BAT... */
            VhdxFile rShort;
            ok_hex(rShort.Open(h), ORO_E_IMAGE_FORMAT);        /* ...the reader needs it whole */
            WriteAt(h, VHDX_REGION_TABLE1_OFFSET, good.data(), 64 * 1024);
            WriteAt(h, VHDX_REGION_TABLE2_OFFSET, good.data(), 64 * 1024);
            for (int i = 0; i < 2; i++)
            {
                VHDX_HEADER hd = parsed.Header[i];
                hd.LogOffset = parsed.Bat.FileOffset;
                hd.Checksum = 0;
                hd.Checksum = VhdxCrc32c(&hd, sizeof(hd));
                WriteAt(h, i ? VHDX_HEADER2_OFFSET : VHDX_HEADER1_OFFSET, &hd, sizeof(hd));
            }
            ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
            WriteAt(h, VHDX_HEADER1_OFFSET, &parsed.Header[0], sizeof(VHDX_HEADER));
            WriteAt(h, VHDX_HEADER2_OFFSET, &parsed.Header[1], sizeof(VHDX_HEADER));
            ok_hex(ProbeImage(h, info), S_OK);
        }

        /* 5. a wrong signature is not a VHDX; a file of 1000 bytes is not a raw image either */
        ULONGLONG sig = 0;
        WriteAt(h, 0, &sig, 8);
        ok_hex(ProbeImage(h, info), S_OK);
        ok(info.Format == ImageFormat::Raw && info.VirtualSize == Size(h), "unsigned file probed as raw %I64u\n", info.VirtualSize);
        sig = VHDX_FILE_SIGNATURE;
        WriteAt(h, 0, &sig, 8);
    }
    CloseHandle(h);
    DeleteFileW(path);

    h = TempFile(path, ARRAYSIZE(path), L"raw");
    if (h != INVALID_HANDLE_VALUE)
    {
        LARGE_INTEGER pos;
        pos.QuadPart = 1000;
        SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
        SetEndOfFile(h);
        ok_hex(ProbeImage(h, info), ORO_E_IMAGE_FORMAT);
        pos.QuadPart = 1024;
        SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
        SetEndOfFile(h);
        ok_hex(ProbeImage(h, info), S_OK);
        ok(info.Format == ImageFormat::Raw && info.VirtualSize == 1024, "raw probe %I64u\n", info.VirtualSize);
        /* Create needs an empty file */
        VhdxFile f;
        ok_hex(f.Create(h, p), HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
        CloseHandle(h);
        DeleteFileW(path);
    }
}

static void TestFixed(void)
{
    WCHAR path[MAX_PATH];
    HANDLE h = TempFile(path, ARRAYSIZE(path), L"fix");
    if (h == INVALID_HANDLE_VALUE)
    {
        skip("no temp file\n");
        return;
    }
    VhdxParams p;
    p.VirtualSize = 20ull << 20;
    p.BlockSize = 1 << 20;
    p.LogicalSector = 4096;
    p.PhysicalSector = 4096;
    p.Fixed = true;
    std::vector<BYTE> data(1 << 20), back(1 << 20);
    {
        VhdxFile f;
        ok_hex(f.Create(h, p), S_OK);
        ok(f.BlockCount() == 20 && f.BatEntries() == 20, "fixed blocks %lu entries %lu\n", f.BlockCount(), f.BatEntries());
        /* 1 MiB header section + 1 MiB log + 1 MiB metadata + 1 MiB BAT + 20 MiB payload */
        ok(Size(h) == 24ull << 20, "fixed file %I64u bytes before any write\n", Size(h));
        for (ULONG b = 0; b < 20; b++)
            ok(f.BlockState(b) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT && f.BlockFileOffset(b) == (4ull << 20) + ((ULONGLONG)b << 20),
               "fixed block %lu state %lu at %I64x\n", b, f.BlockState(b), f.BlockFileOffset(b));
        for (ULONG b = 0; b < 20; b += 7)
        {
            Pattern(data.data(), 1 << 20, (ULONGLONG)b << 20, 2);
            ok_hex(f.Write((ULONGLONG)b << 20, data.data(), 1 << 20), S_OK);
        }
        /* 512-byte I/O on a 4096-byte-sector disk is refused */
        ok_hex(f.Write(4096, data.data(), 512), E_INVALIDARG);
        ok_hex(f.Finish(), S_OK);
        ok(Size(h) == 24ull << 20, "fixed file %I64u bytes after Finish\n", Size(h));
    }
    Parsed parsed;
    CheckFile(h, parsed, L"fixed");
    ok(parsed.FileFlags == VHDX_FILE_PARAMS_LEAVE_BLOCKS_ALLOCATED, "fixed flags %lx\n", parsed.FileFlags);
    ok(parsed.LogicalSector == 4096 && parsed.PhysicalSector == 4096 && parsed.VirtualSize == (20ull << 20), "fixed parameters\n");
    {
        VhdxFile r;
        ok_hex(r.Open(h), S_OK);
        ok(r.Info().Format == ImageFormat::VhdxFixed, "fixed read as %d\n", (int)r.Info().Format);
        for (ULONG b = 0; b < 20; b++)
        {
            ok_hex(r.Read((ULONGLONG)b << 20, back.data(), 1 << 20), S_OK);
            if (b % 7 == 0)
            {
                Pattern(data.data(), 1 << 20, (ULONGLONG)b << 20, 2);
                ok(memcmp(data.data(), back.data(), 1 << 20) == 0, "fixed block %lu differs\n", b);
            }
            else
            {
                bool zero = true;
                for (size_t i = 0; i < back.size(); i++) if (back[i]) { zero = false; break; }
                ok(zero, "fixed block %lu never written but not zero\n", b);
            }
        }
    }
    CloseHandle(h);
    DeleteFileW(path);
}

static void TestParams(void)
{
    WCHAR path[MAX_PATH];
    HANDLE h = TempFile(path, ARRAYSIZE(path), L"bad");
    if (h == INVALID_HANDLE_VALUE)
    {
        skip("no temp file\n");
        return;
    }
    VhdxParams p;
    p.VirtualSize = 16ull << 20;
    p.BlockSize = 1 << 20;
    VhdxParams q;
    VhdxFile f;
    q = p; q.BlockSize = 3 << 20;        ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.BlockSize = 512 << 10;      ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.BlockSize = 512 << 20;      ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.LogicalSector = 1024;       ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.PhysicalSector = 2048;      ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.LogicalSector = 4096; q.PhysicalSector = 512; ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.VirtualSize = 0;            ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.VirtualSize += 100;         ok_hex(f.Create(h, q), E_INVALIDARG);
    q = p; q.VirtualSize = 65ull << 40;  ok_hex(f.Create(h, q), E_INVALIDARG);
    ok_hex(f.Create(INVALID_HANDLE_VALUE, p), E_INVALIDARG);
    ok(Size(h) == 0, "a refused Create touched the file (%I64u bytes)\n", Size(h));
    /* defaults: 32 MiB blocks, 512/4096 sectors, dynamic */
    ok(p.BlockSize == (1 << 20) && q.LogicalSector == 512 && VhdxParams().BlockSize == (32u << 20) && VhdxParams().PhysicalSector == 4096 && !VhdxParams().Fixed, "defaults\n");
    CloseHandle(h);
    DeleteFileW(path);
}

START_TEST(Vhdx)
{
    TestCrc();
    TestParams();
    TestDynamic();
    TestFixed();
}
