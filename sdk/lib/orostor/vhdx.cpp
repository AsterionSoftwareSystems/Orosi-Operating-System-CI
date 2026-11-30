/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     VHDX files ([MS-VHDX] 8.0): writer and reader without the VirtDisk API
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"
#include <vhdxfmt.h>
#include <objbase.h>
#include <strsafe.h>

namespace orostor
{

static const ULONGLONG MiB64 = 1ull << 20;
static const ULONGLONG LogAt = 1 * MiB64;           /* 1 MiB log, kept clean */
static const ULONG LogBytes = (ULONG)MiB64;
static const ULONGLONG MetaAtFixed = 2 * MiB64;     /* 1 MiB metadata region */
static const ULONG MetaBytes = (ULONG)MiB64;
static const ULONGLONG BatAtFixed = 3 * MiB64;
static const ULONGLONG MaxVirtual = 64ull << 40;

static const GUID BatRegion = VHDX_BAT_REGION_GUID;
static const GUID MetadataRegion = VHDX_METADATA_REGION_GUID;
static const GUID MetaFileParameters = VHDX_META_FILE_PARAMETERS_GUID;
static const GUID MetaVirtualDiskSize = VHDX_META_VIRTUAL_DISK_SIZE_GUID;
static const GUID MetaLogicalSectorSize = VHDX_META_LOGICAL_SECTOR_SIZE_GUID;
static const GUID MetaPhysicalSectorSize = VHDX_META_PHYSICAL_SECTOR_SIZE_GUID;
static const GUID MetaVirtualDiskId = VHDX_META_VIRTUAL_DISK_ID_GUID;
static const GUID MetaParentLocator = VHDX_META_PARENT_LOCATOR_GUID;

static bool SameGuid(const GUID &a, const GUID &b)
{
    return memcmp(&a, &b, sizeof(GUID)) == 0;
}

static bool NullGuid(const GUID &g)
{
    static const GUID zero = {};
    return SameGuid(g, zero);
}

ULONG VhdxCrc32c(const void *data, SIZE_T length)
{
    static ULONG table[256];
    static LONG ready;
    if (!ready)
    {
        for (ULONG i = 0; i < 256; i++)
        {
            ULONG c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? (c >> 1) ^ 0x82F63B78 : c >> 1;
            table[i] = c;
        }
        InterlockedExchange(&ready, 1);
    }
    ULONG crc = 0xFFFFFFFF;
    const BYTE *p = (const BYTE *)data;
    for (SIZE_T i = 0; i < length; i++)
        crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFF;
}

/* positional I/O on a synchronous handle: the OVERLAPPED offset sets the position */
static HRESULT Pread(HANDLE h, ULONGLONG offset, void *buf, ULONG length)
{
    BYTE *p = (BYTE *)buf;
    while (length)
    {
        OVERLAPPED ov = {};
        ov.Offset = (DWORD)offset;
        ov.OffsetHigh = (DWORD)(offset >> 32);
        DWORD got = 0;
        if (!ReadFile(h, p, length, &got, &ov))
            return HRESULT_FROM_WIN32(GetLastError());
        if (!got)
            return HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        p += got;
        offset += got;
        length -= got;
    }
    return S_OK;
}

static HRESULT Pwrite(HANDLE h, ULONGLONG offset, const void *buf, ULONG length)
{
    const BYTE *p = (const BYTE *)buf;
    while (length)
    {
        OVERLAPPED ov = {};
        ov.Offset = (DWORD)offset;
        ov.OffsetHigh = (DWORD)(offset >> 32);
        DWORD put = 0;
        if (!WriteFile(h, p, length, &put, &ov))
            return HRESULT_FROM_WIN32(GetLastError());
        if (!put)
            return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        p += put;
        offset += put;
        length -= put;
    }
    return S_OK;
}

static ULONGLONG FileSize(HANDLE h)
{
    LARGE_INTEGER s;
    return GetFileSizeEx(h, &s) ? (ULONGLONG)s.QuadPart : 0;
}

static HRESULT SetEnd(HANDLE h, ULONGLONG size)
{
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)size;
    if (!SetFilePointerEx(h, pos, NULL, FILE_BEGIN) || !SetEndOfFile(h))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

static bool PowerOfTwo(ULONGLONG v)
{
    return v && !(v & (v - 1));
}

VhdxFile::VhdxFile() : File(INVALID_HANDLE_VALUE)
{
}

VhdxFile::~VhdxFile()
{
}

ULONGLONG VhdxFile::FileBytes() const
{
    return File != INVALID_HANDLE_VALUE ? FileSize(File) : 0;
}

ULONG VhdxFile::BlockState(ULONG block) const
{
    if (block >= Blocks)
        return VHDX_PAYLOAD_BLOCK_NOT_PRESENT;
    return VHDX_BAT_STATE(Bat[BatIndex(block)]);
}

ULONGLONG VhdxFile::BlockFileOffset(ULONG block) const
{
    if (block >= Blocks)
        return 0;
    ULONGLONG e = Bat[BatIndex(block)];
    return VHDX_BAT_STATE(e) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT ? VHDX_BAT_OFFSET_BYTES(e) : 0;
}

HRESULT VhdxFile::Create(HANDLE file, const VhdxParams &p)
{
    if (file == INVALID_HANDLE_VALUE || file == NULL || File != INVALID_HANDLE_VALUE)
        return E_INVALIDARG;
    if ((p.LogicalSector != 512 && p.LogicalSector != 4096) || (p.PhysicalSector != 512 && p.PhysicalSector != 4096) ||
        p.PhysicalSector < p.LogicalSector || !PowerOfTwo(p.BlockSize) || p.BlockSize < VHDX_BLOCK_SIZE_MIN || p.BlockSize > VHDX_BLOCK_SIZE_MAX ||
        !p.VirtualSize || p.VirtualSize % p.LogicalSector || p.VirtualSize > MaxVirtual)
        return E_INVALIDARG;
    if (FileSize(file) != 0)
        return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);

    I = ImageInfo();
    I.Format = p.Fixed ? ImageFormat::VhdxFixed : ImageFormat::VhdxDynamic;
    I.VirtualSize = p.VirtualSize;
    I.LogicalSector = p.LogicalSector;
    I.PhysicalSector = p.PhysicalSector;
    I.BlockSize = p.BlockSize;
    if (FAILED(CoCreateGuid(&I.VirtualDiskId)) || FAILED(CoCreateGuid(&FileWriteGuid)) || FAILED(CoCreateGuid(&DataWriteGuid)))
        return E_FAIL;

    ULONGLONG blocks = (p.VirtualSize + p.BlockSize - 1) / p.BlockSize;
    if (blocks > 0x7FFFFFFF)
        return E_INVALIDARG;
    Blocks = (ULONG)blocks;
    ChunkRatio = (ULONG)(((1ull << 23) * p.LogicalSector) / p.BlockSize);
    BatAt = BatAtFixed;
    MetaAt = MetaAtFixed;
    BatBytes = ((ULONGLONG)BatEntries() * sizeof(ULONGLONG) + MiB64 - 1) / MiB64 * MiB64;
    Bat.assign(BatEntries(), 0);
    NextFree = BatAt + BatBytes;

    HRESULT hr;
    if (p.Fixed)
    {
        /* every block present, in order, right after the BAT */
        for (ULONG b = 0; b < Blocks; b++)
        {
            Bat[BatIndex(b)] = VHDX_BAT_MAKE_ENTRY(VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, NextFree >> 20);
            NextFree += p.BlockSize;
        }
    }
    if (FAILED(hr = SetEnd(file, NextFree)))
        return hr;
    File = file;
    Writing = true;
    Finished = false;
    return S_OK;
}

HRESULT VhdxFile::Allocate(ULONG block)
{
    ULONGLONG at = NextFree;
    HRESULT hr = SetEnd(File, at + I.BlockSize);
    if (FAILED(hr))
        return hr;
    NextFree = at + I.BlockSize;
    Bat[BatIndex(block)] = VHDX_BAT_MAKE_ENTRY(VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, at >> 20);
    return S_OK;
}

HRESULT VhdxFile::Write(ULONGLONG offset, const void *data, ULONG length)
{
    if (!Writing || Finished)
        return E_UNEXPECTED;
    if (offset % I.LogicalSector || length % I.LogicalSector || offset > I.VirtualSize || length > I.VirtualSize - offset)
        return E_INVALIDARG;
    const BYTE *p = (const BYTE *)data;
    while (length)
    {
        ULONG block = (ULONG)(offset / I.BlockSize);
        ULONG inBlock = (ULONG)(offset % I.BlockSize);
        ULONG n = I.BlockSize - inBlock < length ? I.BlockSize - inBlock : length;
        if (BlockState(block) != VHDX_PAYLOAD_BLOCK_FULLY_PRESENT)
        {
            HRESULT hr = Allocate(block);
            if (FAILED(hr))
                return hr;
        }
        HRESULT hr = Pwrite(File, BlockFileOffset(block) + inBlock, p, n);
        if (FAILED(hr))
            return hr;
        p += n;
        offset += n;
        length -= n;
    }
    return S_OK;
}

HRESULT VhdxFile::Read(ULONGLONG offset, void *data, ULONG length)
{
    if (File == INVALID_HANDLE_VALUE || (Writing && Finished))
        return E_UNEXPECTED;
    if (offset % I.LogicalSector || length % I.LogicalSector || offset > I.VirtualSize || length > I.VirtualSize - offset)
        return E_INVALIDARG;
    BYTE *p = (BYTE *)data;
    while (length)
    {
        ULONG block = (ULONG)(offset / I.BlockSize);
        ULONG inBlock = (ULONG)(offset % I.BlockSize);
        ULONG n = I.BlockSize - inBlock < length ? I.BlockSize - inBlock : length;
        if (BlockState(block) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT)
        {
            HRESULT hr = Pread(File, BlockFileOffset(block) + inBlock, p, n);
            if (FAILED(hr))
                return hr;
        }
        else
            ZeroMemory(p, n);   /* not present, zero, unmapped */
        p += n;
        offset += n;
        length -= n;
    }
    return S_OK;
}

static void PutHeader(VHDX_HEADER &h, ULONGLONG sequence, const GUID &fileWrite, const GUID &dataWrite)
{
    ZeroMemory(&h, sizeof(h));
    h.Signature = VHDX_HEADER_SIGNATURE;
    h.SequenceNumber = sequence;
    h.FileWriteGuid = fileWrite;
    h.DataWriteGuid = dataWrite;
    /* LogGuid stays zero: the log is clean and is never replayed */
    h.LogVersion = VHDX_LOG_VERSION;
    h.Version = VHDX_FORMAT_VERSION;
    h.LogLength = LogBytes;
    h.LogOffset = LogAt;
    h.Checksum = VhdxCrc32c(&h, sizeof(h));
}

HRESULT VhdxFile::Finish()
{
    if (!Writing || Finished)
        return E_UNEXPECTED;
    HRESULT hr;
    std::vector<BYTE> buf;

    /* metadata region: table, then the five required items from 64 KiB into the region */
    buf.assign(MetaBytes, 0);
    VHDX_METADATA_TABLE_HEADER *mt = (VHDX_METADATA_TABLE_HEADER *)buf.data();
    mt->Signature = VHDX_METADATA_SIGNATURE;
    mt->EntryCount = 5;
    VHDX_METADATA_TABLE_ENTRY *me = (VHDX_METADATA_TABLE_ENTRY *)(buf.data() + sizeof(*mt));
    ULONG at = 64 * 1024;
    const ULONG VirtualRequired = VHDX_METADATA_FLAG_IS_VIRTUAL_DISK | VHDX_METADATA_FLAG_IS_REQUIRED;
    VHDX_FILE_PARAMETERS fp = { I.BlockSize, I.Format == ImageFormat::VhdxFixed ? VHDX_FILE_PARAMS_LEAVE_BLOCKS_ALLOCATED : 0u };
    struct { const GUID *Id; const void *Data; ULONG Length; ULONG Flags; } items[5] =
    {
        { &MetaFileParameters, &fp, sizeof(fp), VHDX_METADATA_FLAG_IS_REQUIRED },
        { &MetaVirtualDiskSize, &I.VirtualSize, sizeof(I.VirtualSize), VirtualRequired },
        { &MetaVirtualDiskId, &I.VirtualDiskId, sizeof(I.VirtualDiskId), VirtualRequired },
        { &MetaLogicalSectorSize, &I.LogicalSector, sizeof(I.LogicalSector), VirtualRequired },
        { &MetaPhysicalSectorSize, &I.PhysicalSector, sizeof(I.PhysicalSector), VirtualRequired },
    };
    for (int i = 0; i < 5; i++)
    {
        me[i].ItemId = *items[i].Id;
        me[i].Offset = at;
        me[i].Length = items[i].Length;
        me[i].Flags = items[i].Flags;
        memcpy(buf.data() + at, items[i].Data, items[i].Length);
        at += 64;   /* items are tiny; keep each at its own 64-byte slot */
    }
    if (FAILED(hr = Pwrite(File, MetaAt, buf.data(), MetaBytes)))
        return hr;

    /* BAT, zero padded to its 1 MiB multiple */
    buf.assign((size_t)BatBytes, 0);
    memcpy(buf.data(), Bat.data(), Bat.size() * sizeof(ULONGLONG));
    if (FAILED(hr = Pwrite(File, BatAt, buf.data(), (ULONG)BatBytes)))
        return hr;

    /* the clean log */
    buf.assign(LogBytes, 0);
    if (FAILED(hr = Pwrite(File, LogAt, buf.data(), LogBytes)))
        return hr;
    /* payload, BAT, metadata and log are on the medium before anything that makes the file a VHDX */
    if (!FlushFileBuffers(File))
        return HRESULT_FROM_WIN32(GetLastError());

    /* two identical region tables */
    buf.assign(VHDX_REGION_TABLE_SIZE, 0);
    VHDX_REGION_TABLE_HEADER *rt = (VHDX_REGION_TABLE_HEADER *)buf.data();
    rt->Signature = VHDX_REGION_SIGNATURE;
    rt->EntryCount = 2;
    VHDX_REGION_TABLE_ENTRY *re = (VHDX_REGION_TABLE_ENTRY *)(buf.data() + sizeof(*rt));
    re[0].Guid = BatRegion;
    re[0].FileOffset = BatAt;
    re[0].Length = (ULONG)BatBytes;
    re[0].Required = 1;
    re[1].Guid = MetadataRegion;
    re[1].FileOffset = MetaAt;
    re[1].Length = MetaBytes;
    re[1].Required = 1;
    rt->Checksum = VhdxCrc32c(buf.data(), VHDX_REGION_TABLE_SIZE);
    if (FAILED(hr = Pwrite(File, VHDX_REGION_TABLE1_OFFSET, buf.data(), VHDX_REGION_TABLE_SIZE)) ||
        FAILED(hr = Pwrite(File, VHDX_REGION_TABLE2_OFFSET, buf.data(), VHDX_REGION_TABLE_SIZE)))
        return hr;

    /* headers: the second one carries the higher sequence number and is the current one */
    buf.assign(VHDX_HEADER_SIZE, 0);
    PutHeader(*(VHDX_HEADER *)buf.data(), 1, FileWriteGuid, DataWriteGuid);
    if (FAILED(hr = Pwrite(File, VHDX_HEADER1_OFFSET, buf.data(), VHDX_HEADER_SIZE)))
        return hr;
    PutHeader(*(VHDX_HEADER *)buf.data(), 2, FileWriteGuid, DataWriteGuid);
    if (FAILED(hr = Pwrite(File, VHDX_HEADER2_OFFSET, buf.data(), VHDX_HEADER_SIZE)))
        return hr;
    if (!FlushFileBuffers(File))
        return HRESULT_FROM_WIN32(GetLastError());

    /* the file type identifier last: only now is this a VHDX */
    buf.assign(VHDX_FILE_ID_SIZE, 0);
    VHDX_FILE_IDENTIFIER *id = (VHDX_FILE_IDENTIFIER *)buf.data();
    id->Signature = VHDX_FILE_SIGNATURE;
    StringCchCopyW(id->Creator, ARRAYSIZE(id->Creator), L"Orosi Disk Utility");
    if (FAILED(hr = Pwrite(File, VHDX_FILE_ID_OFFSET, buf.data(), VHDX_FILE_ID_SIZE)))
        return hr;
    if (!FlushFileBuffers(File))
        return HRESULT_FROM_WIN32(GetLastError());
    Finished = true;
    return S_OK;
}

/* The header with the higher sequence number among the valid ones; false when neither is valid */
static bool ReadHeaders(HANDLE file, VHDX_HEADER &out)
{
    VHDX_HEADER h[2];
    bool valid[2] = { false, false };
    for (int i = 0; i < 2; i++)
    {
        if (FAILED(Pread(file, i ? VHDX_HEADER2_OFFSET : VHDX_HEADER1_OFFSET, &h[i], sizeof(h[i]))))
            continue;
        VHDX_HEADER c = h[i];
        c.Checksum = 0;
        valid[i] = h[i].Signature == VHDX_HEADER_SIGNATURE && VhdxCrc32c(&c, sizeof(c)) == h[i].Checksum &&
                   h[i].Version == VHDX_FORMAT_VERSION;
    }
    if (!valid[0] && !valid[1])
        return false;
    int pick = valid[0] && valid[1] ? (h[1].SequenceNumber >= h[0].SequenceNumber ? 1 : 0) : (valid[1] ? 1 : 0);
    out = h[pick];
    return true;
}

static bool ReadRegionTable(HANDLE file, std::vector<BYTE> &table)
{
    for (int i = 0; i < 2; i++)
    {
        table.assign(VHDX_REGION_TABLE_SIZE, 0);
        if (FAILED(Pread(file, i ? VHDX_REGION_TABLE2_OFFSET : VHDX_REGION_TABLE1_OFFSET, table.data(), VHDX_REGION_TABLE_SIZE)))
            continue;
        VHDX_REGION_TABLE_HEADER *rt = (VHDX_REGION_TABLE_HEADER *)table.data();
        ULONG sum = rt->Checksum;
        rt->Checksum = 0;
        bool ok = rt->Signature == VHDX_REGION_SIGNATURE && VhdxCrc32c(table.data(), VHDX_REGION_TABLE_SIZE) == sum &&
                  rt->EntryCount <= VHDX_MAX_REGION_ENTRIES;
        rt->Checksum = sum;
        if (ok)
            return true;
    }
    return false;
}

/* Everything ProbeImage and Open share; a parent or a dirty log is reported, not refused */
static HRESULT ParseVhdx(HANDLE file, ImageInfo &info, ULONGLONG &batAt, ULONG &batLen, ULONGLONG &metaAt)
{
    ULONGLONG size = FileSize(file);
    VHDX_HEADER h;
    std::vector<BYTE> table;
    if (size < VHDX_HEADER_SECTION_SIZE || !ReadHeaders(file, h) || !ReadRegionTable(file, table))
        return ORO_E_IMAGE_FORMAT;
    info = ImageInfo();
    info.LogDirty = !NullGuid(h.LogGuid);

    const VHDX_REGION_TABLE_HEADER *rt = (const VHDX_REGION_TABLE_HEADER *)table.data();
    const VHDX_REGION_TABLE_ENTRY *re = (const VHDX_REGION_TABLE_ENTRY *)(table.data() + sizeof(*rt));
    batAt = metaAt = 0;
    batLen = 0;
    ULONG metaLen = 0;
    for (ULONG i = 0; i < rt->EntryCount; i++)
    {
        if (re[i].FileOffset % VHDX_MB_ALIGNMENT || re[i].Length % VHDX_MB_ALIGNMENT || re[i].FileOffset < VHDX_HEADER_SECTION_SIZE ||
            re[i].FileOffset > size || re[i].Length > size - re[i].FileOffset)
            return ORO_E_IMAGE_FORMAT;
        if (SameGuid(re[i].Guid, BatRegion))
        {
            batAt = re[i].FileOffset;
            batLen = re[i].Length;
        }
        else if (SameGuid(re[i].Guid, MetadataRegion))
        {
            metaAt = re[i].FileOffset;
            metaLen = re[i].Length;
        }
        else if (re[i].Required)
            return ORO_E_IMAGE_FORMAT;  /* a region this build does not know and must understand */
    }
    if (!batAt || !metaAt || metaLen < 64 * 1024 + sizeof(VHDX_METADATA_TABLE_HEADER))
        return ORO_E_IMAGE_FORMAT;
    /* what the file asks us to allocate is capped: the spec's metadata region is 1 MiB, a BAT of the largest
       disk 512 MiB; the header section, the log and the two regions must not overlap */
    if (metaLen > 16 * MiB64 || batLen > 1024 * MiB64)
        return ORO_E_IMAGE_FORMAT;
    if (h.LogOffset % VHDX_MB_ALIGNMENT || h.LogLength % VHDX_MB_ALIGNMENT || h.LogLength < VHDX_LOG_MIN_SIZE ||
        h.LogOffset < VHDX_HEADER_SECTION_SIZE || h.LogOffset > size || h.LogLength > size - h.LogOffset)
        return ORO_E_IMAGE_FORMAT;
    {
        ULONGLONG a[3] = { batAt, metaAt, h.LogOffset }, n[3] = { batLen, metaLen, h.LogLength };
        for (int i = 0; i < 3; i++)
            for (int k = i + 1; k < 3; k++)
                if (a[i] < a[k] + n[k] && a[k] < a[i] + n[i])
                    return ORO_E_IMAGE_FORMAT;
    }

    std::vector<BYTE> meta(metaLen);
    if (FAILED(Pread(file, metaAt, meta.data(), metaLen)))
        return ORO_E_IMAGE_FORMAT;
    const VHDX_METADATA_TABLE_HEADER *mt = (const VHDX_METADATA_TABLE_HEADER *)meta.data();
    if (mt->Signature != VHDX_METADATA_SIGNATURE || mt->EntryCount > VHDX_MAX_METADATA_ENTRIES ||
        sizeof(*mt) + mt->EntryCount * sizeof(VHDX_METADATA_TABLE_ENTRY) > 64 * 1024)
        return ORO_E_IMAGE_FORMAT;
    const VHDX_METADATA_TABLE_ENTRY *me = (const VHDX_METADATA_TABLE_ENTRY *)(meta.data() + sizeof(*mt));
    bool haveParams = false, haveSize = false, haveLogical = false, havePhysical = false, haveId = false;
    for (ULONG i = 0; i < mt->EntryCount; i++)
    {
        if (me[i].Offset < 64 * 1024 || me[i].Offset > metaLen || me[i].Length > metaLen - me[i].Offset)
            return ORO_E_IMAGE_FORMAT;
        const BYTE *item = meta.data() + me[i].Offset;
        if (SameGuid(me[i].ItemId, MetaFileParameters) && me[i].Length >= sizeof(VHDX_FILE_PARAMETERS))
        {
            const VHDX_FILE_PARAMETERS *fp = (const VHDX_FILE_PARAMETERS *)item;
            info.BlockSize = fp->BlockSize;
            info.Format = (fp->Flags & VHDX_FILE_PARAMS_LEAVE_BLOCKS_ALLOCATED) ? ImageFormat::VhdxFixed : ImageFormat::VhdxDynamic;
            info.HasParent = (fp->Flags & VHDX_FILE_PARAMS_HAS_PARENT) != 0;
            haveParams = true;
        }
        else if (SameGuid(me[i].ItemId, MetaVirtualDiskSize) && me[i].Length >= sizeof(ULONGLONG))
        {
            memcpy(&info.VirtualSize, item, sizeof(ULONGLONG));
            haveSize = true;
        }
        else if (SameGuid(me[i].ItemId, MetaLogicalSectorSize) && me[i].Length >= sizeof(ULONG))
        {
            memcpy(&info.LogicalSector, item, sizeof(ULONG));
            haveLogical = true;
        }
        else if (SameGuid(me[i].ItemId, MetaPhysicalSectorSize) && me[i].Length >= sizeof(ULONG))
        {
            memcpy(&info.PhysicalSector, item, sizeof(ULONG));
            havePhysical = true;
        }
        else if (SameGuid(me[i].ItemId, MetaVirtualDiskId) && me[i].Length >= sizeof(GUID))
        {
            memcpy(&info.VirtualDiskId, item, sizeof(GUID));
            haveId = true;
        }
        else if (SameGuid(me[i].ItemId, MetaParentLocator))
            info.HasParent = true;
        else if (me[i].Flags & VHDX_METADATA_FLAG_IS_REQUIRED)
            return ORO_E_IMAGE_FORMAT;  /* an item this build does not know and must understand */
    }
    if (!haveParams || !haveSize || !haveLogical || !havePhysical || !haveId)
        return ORO_E_IMAGE_FORMAT;
    if (!PowerOfTwo(info.BlockSize) || info.BlockSize < VHDX_BLOCK_SIZE_MIN || info.BlockSize > VHDX_BLOCK_SIZE_MAX ||
        (info.LogicalSector != 512 && info.LogicalSector != 4096) || (info.PhysicalSector != 512 && info.PhysicalSector != 4096) ||
        info.PhysicalSector < info.LogicalSector ||
        !info.VirtualSize || info.VirtualSize % info.LogicalSector || info.VirtualSize > MaxVirtual)
        return ORO_E_IMAGE_FORMAT;
    return S_OK;
}

HRESULT VhdxFile::Open(HANDLE file)
{
    if (file == INVALID_HANDLE_VALUE || file == NULL || File != INVALID_HANDLE_VALUE)
        return E_INVALIDARG;
    ULONG batLen;
    HRESULT hr = ParseVhdx(file, I, BatAt, batLen, MetaAt);
    if (FAILED(hr))
        return hr;
    if (I.HasParent || I.LogDirty)
        return ORO_E_IMAGE_FORMAT;  /* ProbeImage tells the caller which one */

    ULONGLONG blocks = (I.VirtualSize + I.BlockSize - 1) / I.BlockSize;
    if (blocks > 0x7FFFFFFF)
        return ORO_E_IMAGE_FORMAT;
    Blocks = (ULONG)blocks;
    ChunkRatio = (ULONG)(((1ull << 23) * I.LogicalSector) / I.BlockSize);
    if (!ChunkRatio || (ULONGLONG)BatEntries() * sizeof(ULONGLONG) > batLen)
        return ORO_E_IMAGE_FORMAT;
    BatBytes = batLen;
    Bat.assign(BatEntries(), 0);
    if (FAILED(Pread(file, BatAt, Bat.data(), (ULONG)(Bat.size() * sizeof(ULONGLONG)))))
        return ORO_E_IMAGE_FORMAT;

    ULONGLONG size = FileSize(file);
    for (ULONG b = 0; b < Blocks; b++)
    {
        ULONGLONG e = Bat[BatIndex(b)];
        switch (VHDX_BAT_STATE(e))
        {
            case VHDX_PAYLOAD_BLOCK_NOT_PRESENT:
            case VHDX_PAYLOAD_BLOCK_UNDEFINED:
            case VHDX_PAYLOAD_BLOCK_ZERO:
            case VHDX_PAYLOAD_BLOCK_UNMAPPED:
                break;
            case VHDX_PAYLOAD_BLOCK_FULLY_PRESENT:
                /* bits 3..19 are reserved: the offset is in whole MiB, so a set bit means a malformed entry */
                if ((e & 0xFFFF8ull) || VHDX_BAT_OFFSET_BYTES(e) < VHDX_HEADER_SECTION_SIZE || VHDX_BAT_OFFSET_BYTES(e) > size ||
                    I.BlockSize > size - VHDX_BAT_OFFSET_BYTES(e))
                    return ORO_E_IMAGE_FORMAT;
                break;
            default:
                return ORO_E_IMAGE_FORMAT;  /* reserved states, or PARTIALLY_PRESENT without a parent */
        }
    }
    File = file;
    Writing = false;
    Finished = false;
    return S_OK;
}

HRESULT ProbeImage(HANDLE file, ImageInfo &out)
{
    if (file == INVALID_HANDLE_VALUE || file == NULL)
        return E_INVALIDARG;
    ULONGLONG size = FileSize(file);
    ULONGLONG sig = 0;
    if (size >= VHDX_HEADER_SECTION_SIZE && SUCCEEDED(Pread(file, 0, &sig, sizeof(sig))) && sig == VHDX_FILE_SIGNATURE)
    {
        ULONGLONG batAt, metaAt;
        ULONG batLen;
        return ParseVhdx(file, out, batAt, batLen, metaAt);
    }
    if (!size || size % 512)
        return ORO_E_IMAGE_FORMAT;
    out = ImageInfo();
    out.Format = ImageFormat::Raw;
    out.VirtualSize = size;
    /* a raw disk image's sector size shows in its GPT: a protective MBR entry (0xEE) and "EFI PART" at
       LBA 1, which is byte 512 on a 512-byte disk and byte 4096 on a 4Kn one */
    if (size >= 8192)
    {
        BYTE head[8192];
        if (SUCCEEDED(Pread(file, 0, head, sizeof(head))) && head[510] == 0x55 && head[511] == 0xAA)
        {
            bool protective = false;
            for (int i = 0; i < 4; i++)
                if (head[446 + 16 * i + 4] == 0xEE)
                    protective = true;
            if (protective && memcmp(head + 512, "EFI PART", 8) == 0)
                out.RawSector = 512;
            else if (protective && memcmp(head + 4096, "EFI PART", 8) == 0)
                out.RawSector = 4096;
        }
    }
    return S_OK;
}

} /* namespace orostor */
