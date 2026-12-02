/*
 * PROJECT:     Orosi API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     orostor image engine: create / restore / verify round trips on file-backed disks
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include <apitest.h>
#include <stdio.h>
#include <orostor.h>
#include <vhdxfmt.h>

using namespace orostor;

static const ULONGLONG MiB = 1ull << 20;
static const ULONGLONG DiskBytes = 64 * MiB;

static HANDLE TempFile(WCHAR *path, size_t cch, const wchar_t *tag, DWORD access = GENERIC_READ | GENERIC_WRITE)
{
    WCHAR dir[MAX_PATH];
    GetTempPathW(ARRAYSIZE(dir), dir);
    _snwprintf(path, cch, L"%sorostor-img-%s-%lu.bin", dir, tag, GetCurrentProcessId());
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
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

/* a disk whose every 512-byte sector carries its LBA, a seed and noise: nothing is zero */
static void FillDisk(HANDLE h, ULONGLONG bytes, ULONG seed)
{
    std::vector<BYTE> buf((size_t)MiB);
    for (ULONGLONG at = 0; at < bytes; at += MiB)
    {
        for (ULONG i = 0; i < MiB; i += 512)
        {
            ULONGLONG *p = (ULONGLONG *)(buf.data() + i);
            p[0] = (at + i) / 512;
            p[1] = seed;
            for (ULONG k = 2; k < 64; k++)
                p[k] = ((at + i) / 512 + 1) * 0x9E3779B97F4A7C15ull + k * seed + 1;
        }
        WriteAt(h, at, buf.data(), (DWORD)MiB);
    }
}

static bool RangeEqual(HANDLE a, ULONGLONG atA, HANDLE b, ULONGLONG atB, ULONGLONG len)
{
    std::vector<BYTE> x((size_t)MiB), y((size_t)MiB);
    for (ULONGLONG done = 0; done < len; done += MiB)
    {
        DWORD n = (DWORD)(len - done < MiB ? len - done : MiB);
        if (!ReadAt(a, atA + done, x.data(), n) || !ReadAt(b, atB + done, y.data(), n) || memcmp(x.data(), y.data(), n) != 0)
            return false;
    }
    return true;
}

static void FillByte(HANDLE h, ULONGLONG bytes, BYTE value)
{
    std::vector<BYTE> x((size_t)MiB, value);
    for (ULONGLONG at = 0; at < bytes; at += MiB)
        WriteAt(h, at, x.data(), (DWORD)MiB);
}

static bool RangeIs(HANDLE h, ULONGLONG at, ULONGLONG len, BYTE value)
{
    std::vector<BYTE> x((size_t)MiB);
    for (ULONGLONG done = 0; done < len; done += MiB)
    {
        DWORD n = (DWORD)(len - done < MiB ? len - done : MiB);
        if (!ReadAt(h, at + done, x.data(), n))
            return false;
        for (DWORD i = 0; i < n; i++)
            if (x[i] != value)
                return false;
    }
    return true;
}

struct ProgressLog
{
    int Calls;
    int CancelAt;       /* return false on this call (0 = never) */
    ULONG LastPhase;
    ULONGLONG LastDone, Total;
    bool Monotonic;
};

static bool CALLBACK OnProgress(const ImageProgress &p, void *ctx)
{
    ProgressLog *l = (ProgressLog *)ctx;
    l->Calls++;
    if (p.Done < l->LastDone && p.Phase == l->LastPhase)
        l->Monotonic = false;
    l->LastDone = p.Done;
    l->LastPhase = p.Phase;
    l->Total = p.Total;
    return !(l->CancelAt && l->Calls >= l->CancelAt);
}

static void TestUsedMap(void)
{
    UsedMap m;
    ok(m.Used(0) && m.Used(12345678), "an empty map is all used\n");
    ok(m.UsedBytes() == 0, "empty map bytes %I64u\n", m.UsedBytes());
    m.Init(8 * MiB, 10 * MiB + 4096, false);
    ok(m.Bits.size() == 2, "bits for 11 granules: %u bytes\n", (unsigned)m.Bits.size());
    ok(!m.Used(8 * MiB) && !m.Used(18 * MiB), "fresh map used\n");
    ok(m.Used(0) && m.Used(18 * MiB + 4096), "outside the range must read as used\n");
    m.Mark(9 * MiB + 100, 100, true);
    ok(m.Used(9 * MiB) && !m.Used(10 * MiB) && !m.Used(8 * MiB), "a 100-byte mark lights its granule only\n");
    m.Mark(10 * MiB - 1, 2, true);         /* straddles granules 1 and 2 */
    ok(m.Used(9 * MiB) && m.Used(10 * MiB) && !m.Used(11 * MiB), "a straddling mark lights both\n");
    ok(m.UsedBytes() == 2 * MiB, "used bytes %I64u\n", m.UsedBytes());
    m.Mark(0, 100 * MiB, true);            /* clipped to the range */
    ok(m.UsedBytes() == 10 * MiB + 4096, "all used %I64u\n", m.UsedBytes());
    m.Mark(18 * MiB, 4096, false);
    ok(m.UsedBytes() == 10 * MiB, "tail granule cleared %I64u\n", m.UsedBytes());
    m.Mark(100 * MiB, 10, true);           /* outside: no effect, no crash */
    ok(m.UsedBytes() == 10 * MiB, "mark outside changed the map\n");
}

static void TestHandles(void)
{
    WCHAR path[MAX_PATH], dir[MAX_PATH];
    HANDLE rw = TempFile(path, ARRAYSIZE(path), L"h");
    if (rw == INVALID_HANDLE_VALUE)
    {
        skip("no temp file\n");
        return;
    }
    ok_hex(CheckImageHandle(rw, true), S_OK);
    ok_hex(CheckImageHandle(rw, false), S_OK);
    HANDLE ro = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok_hex(CheckImageHandle(ro, true), ORO_E_IMAGE_HANDLE);
    ok_hex(CheckImageHandle(ro, false), S_OK);
    HANDLE wo = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    ok_hex(CheckImageHandle(wo, true), ORO_E_IMAGE_HANDLE);   /* create needs read too (verify pass) */
    ok_hex(CheckImageHandle(wo, false), ORO_E_IMAGE_HANDLE);
    CloseHandle(ro);
    CloseHandle(wo);
    CloseHandle(rw);
    DeleteFileW(path);

    GetTempPathW(ARRAYSIZE(dir), dir);
    HANDLE d = CreateFileW(dir, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(d != INVALID_HANDLE_VALUE, "open temp dir %lu\n", GetLastError());
    ok_hex(CheckImageHandle(d, false), ORO_E_IMAGE_HANDLE);
    CloseHandle(d);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok_hex(CheckImageHandle(nul, false), ORO_E_IMAGE_HANDLE);
    CloseHandle(nul);
    ok_hex(CheckImageHandle(INVALID_HANDLE_VALUE, false), ORO_E_IMAGE_HANDLE);
    ok_hex(CheckImageHandle(NULL, false), ORO_E_IMAGE_HANDLE);
    /* a volume handle (administrators only) is not a file */
    HANDLE vol = CreateFileW(L"\\\\.\\C:", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (vol != INVALID_HANDLE_VALUE)
    {
        ok_hex(CheckImageHandle(vol, false), ORO_E_IMAGE_HANDLE);
        /* the live bitmap of C: has to fit the engine's map (read-only, no lock); the free count is sampled
           on both sides of the read and only a quiet bracket is judged, so other writers cannot fail it */
        DWORD spc = 0, bps = 0, fcBefore = 0, fcAfter = 0, tc = 0;
        /* NTFS keeps TotalReserved clusters out of GetDiskFreeSpaceW's caller-available free
           yet leaves them clear in the bitmap, so the lower bound subtracts them too */
        ULONGLONG reserved = 0;
        NTFS_VOLUME_DATA_BUFFER vd;
        DWORD vdGot = 0;
        if (DeviceIoControl(vol, FSCTL_GET_NTFS_VOLUME_DATA, NULL, 0, &vd, sizeof(vd), &vdGot, NULL))
            reserved = (ULONGLONG)vd.TotalReserved.QuadPart;
        else
            trace("C: FSCTL_GET_NTFS_VOLUME_DATA failed %lu; reserved count unavailable\n", GetLastError());
        HRESULT hr = E_FAIL;
        UsedMap m;
        ULONGLONG bytes = 0;
        bool quiet = false;
        for (int attempt = 0; attempt < 5 && !quiet; attempt++)
        {
            if (!GetDiskFreeSpaceW(L"C:\\", &spc, &bps, &fcBefore, &tc) || !spc || !bps)
                break;
            bytes = (ULONGLONG)tc * spc * bps;
            m.Init(0, bytes, true);
            hr = ReadVolumeBitmap(vol, spc * bps, 0, m);
            if (FAILED(hr) || !GetDiskFreeSpaceW(L"C:\\", &spc, &bps, &fcAfter, &tc))
                break;
            quiet = fcBefore == fcAfter;
        }
        if (spc && bps)
            trace("C: bitmap: 0x%lx, %I64u of %I64u MiB used (free %I64u MiB before, %I64u after, reserved %I64u MiB)\n", hr,
                  m.UsedBytes() / MiB, bytes / MiB, (ULONGLONG)fcBefore * spc * bps / MiB, (ULONGLONG)fcAfter * spc * bps / MiB,
                  reserved * spc * bps / MiB);
        if (SUCCEEDED(hr) && !quiet)
            skip("C: free space moved during every bitmap read\n");
        else if (SUCCEEDED(hr))
        {
            ULONGLONG lowUsed = bytes - (ULONGLONG)(fcAfter + reserved) * spc * bps;
            ok(m.UsedBytes() <= bytes && m.UsedBytes() >= lowUsed,
               "bitmap usage %I64u outside [%I64u, %I64u] (free %lu reserved %I64u of %lu)\n",
               m.UsedBytes(), lowUsed, bytes, fcAfter, reserved, tc);
        }
        CloseHandle(vol);
    }
    else
        skip("no volume handle (not elevated)\n");
}

static void TestRoundTrips(void)
{
    WCHAR diskPath[MAX_PATH], imgPath[MAX_PATH], tgtPath[MAX_PATH];
    HANDLE disk = TempFile(diskPath, ARRAYSIZE(diskPath), L"disk");
    if (disk == INVALID_HANDLE_VALUE)
    {
        skip("no temp file\n");
        return;
    }
    FillDisk(disk, DiskBytes, 7);
    ImageResult created, other;
    BYTE hash[32];
    ProgressLog log;

    /* ---- raw, whole range, verify pass ---- */
    HANDLE img = TempFile(imgPath, ARRAYSIZE(imgPath), L"raw");
    ImageOptions opt;
    opt.Format = ImageFormat::Raw;
    opt.SkipUnused = false;
    opt.VerifyAfter = true;
    log = ProgressLog();
    log.Monotonic = true;
    ok_hex(WriteImage(disk, 0, DiskBytes, 512, 512, nullptr, img, opt, OnProgress, &log, created), S_OK);
    ok(created.Bytes == DiskBytes && created.Written == DiskBytes && created.Verified, "raw result %I64u/%I64u verified %d\n", created.Bytes, created.Written, created.Verified);
    ok(Size(img) == DiskBytes, "raw image %I64u bytes\n", Size(img));
    ok(RangeEqual(disk, 0, img, 0, DiskBytes), "raw image differs from the disk\n");
    ok(log.Calls >= 16 && log.Monotonic && log.Total == DiskBytes && log.LastPhase == ImagePhaseVerify, "raw progress calls %d phase %lu\n", log.Calls, log.LastPhase);
    ok_hex(HashFile(img, nullptr, nullptr, hash), S_OK);
    ok(memcmp(hash, created.Sha256, 32) == 0, "raw file hash differs from the result hash\n");
    ok_hex(HashImage(img, nullptr, nullptr, hash), S_OK);
    ok(memcmp(hash, created.Sha256, 32) == 0, "raw image hash differs\n");
    ok_hex(CompareImage(img, disk, 0, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    ok(other.Verified, "raw compare against its source\n");
    /* raw restore onto a bigger target at an offset */
    HANDLE tgt = TempFile(tgtPath, ARRAYSIZE(tgtPath), L"tgt");
    FillByte(tgt, 80 * MiB, 0xAA);
    ok_hex(WriteDevice(img, tgt, 8 * MiB, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    ok(other.Bytes == DiskBytes && memcmp(other.Sha256, created.Sha256, 32) == 0, "raw restore result\n");
    ok(RangeEqual(disk, 0, tgt, 8 * MiB, DiskBytes), "raw restore content\n");
    ok(RangeIs(tgt, 0, 8 * MiB, 0xAA) && RangeIs(tgt, 72 * MiB, 8 * MiB, 0xAA), "raw restore wrote outside its range\n");
    ok_hex(CompareImage(img, tgt, 8 * MiB, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    /* too big, and a range too short */
    ok_hex(WriteDevice(img, tgt, 0, 32 * MiB, 512, nullptr, nullptr, other), ORO_E_IMAGE_TOO_BIG);
    ok_hex(WriteDevice(img, tgt, 0, DiskBytes, 4096, nullptr, nullptr, other), S_OK);    /* a raw image has no sector size of its own */
    ok_hex(WriteDevice(img, tgt, 100, DiskBytes, 512, nullptr, nullptr, other), E_INVALIDARG);
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- dynamic VHDX with a used map: blocks 0, 5, 6, 17 and 63 only ---- */
    UsedMap map;
    map.Init(0, DiskBytes, false);
    const ULONG usedBlocks[] = { 0, 5, 6, 17, 63 };
    for (ULONG i = 0; i < ARRAYSIZE(usedBlocks); i++)
        map.Mark((ULONGLONG)usedBlocks[i] * MiB + 4096, 100, true);
    ok(map.UsedBytes() == 5 * MiB, "map %I64u\n", map.UsedBytes());
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"dyn");
    opt = ImageOptions();
    opt.Format = ImageFormat::VhdxDynamic;
    opt.BlockSize = 1 << 20;
    opt.SkipUnused = true;
    log = ProgressLog();
    log.Monotonic = true;
    ok_hex(WriteImage(disk, 0, DiskBytes, 512, 4096, &map, img, opt, OnProgress, &log, created), S_OK);
    ok(created.Bytes == DiskBytes && created.Written == 5 * MiB, "dynamic result %I64u/%I64u\n", created.Bytes, created.Written);
    ok(Size(img) == 9 * MiB, "dynamic image %I64u bytes (4 MiB structures + 5 blocks)\n", Size(img));
    {
        VhdxFile r;
        ok_hex(r.Open(img), S_OK);
        for (ULONG b = 0; b < 64; b++)
        {
            bool want = b == 0 || b == 5 || b == 6 || b == 17 || b == 63;
            ok((r.BlockState(b) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT) == want, "block %lu state %lu\n", b, r.BlockState(b));
        }
        ok(r.Info().PhysicalSector == 4096 && r.Info().LogicalSector == 512, "sector sizes carried %lu/%lu\n", r.Info().LogicalSector, r.Info().PhysicalSector);
    }
    ok_hex(HashImage(img, nullptr, nullptr, hash), S_OK);
    ok(memcmp(hash, created.Sha256, 32) == 0, "dynamic logical hash differs (skipped space must hash as zeros)\n");
    /* compare against the source: unused blocks are not compared, so it matches although they hold data */
    ok_hex(CompareImage(img, disk, 0, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    ok(other.Verified, "dynamic compare against the source\n");
    /* restore onto a fresh target: used blocks equal, the rest zero */
    FillByte(tgt, 80 * MiB, 0xAA);
    ok_hex(WriteDevice(img, tgt, 0, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    ok(memcmp(other.Sha256, created.Sha256, 32) == 0, "restored hash differs from the created one\n");
    for (ULONG b = 0; b < 64; b++)
    {
        bool want = b == 0 || b == 5 || b == 6 || b == 17 || b == 63;
        if (want)
            ok(RangeEqual(disk, (ULONGLONG)b * MiB, tgt, (ULONGLONG)b * MiB, MiB), "restored block %lu differs\n", b);
        else
            ok(RangeIs(tgt, (ULONGLONG)b * MiB, MiB, 0), "block %lu not zero after the restore\n", b);
    }
    ok(RangeIs(tgt, DiskBytes, 16 * MiB, 0xAA), "restore wrote past the image\n");
    ok_hex(CompareImage(img, tgt, 0, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    /* one byte changed in a stored block: the compare names it */
    {
        BYTE orig = 0, b;
        ULONGLONG at = 17 * MiB + 777;
        ReadAt(tgt, at, &orig, 1);
        b = orig ^ 0x5A;
        WriteAt(tgt, at, &b, 1);
        ok_hex(CompareImage(img, tgt, 0, DiskBytes, 512, nullptr, nullptr, other), ORO_E_NOT_CONFIRMED);
        ok(!other.Verified && other.ErrorOffset == at, "difference at %I64x, expected %I64x\n", other.ErrorOffset, at);
        /* a change in a block the image does not store is not a difference */
        b = 0x11;
        WriteAt(tgt, 30 * MiB + 5, &b, 1);
        WriteAt(tgt, at, &orig, 1);
        ok_hex(CompareImage(img, tgt, 0, DiskBytes, 512, nullptr, nullptr, other), S_OK);
    }
    /* sector mismatch */
    ok_hex(WriteDevice(img, tgt, 0, DiskBytes, 4096, nullptr, nullptr, other), ORO_E_IMAGE_FORMAT);
    ImageInfo info;
    ok_hex(CheckImageFits(img, DiskBytes, 512, info), S_OK);
    ok_hex(CheckImageFits(img, DiskBytes - 512, 512, info), ORO_E_IMAGE_TOO_BIG);
    ok_hex(CheckImageFits(img, DiskBytes, 4096, info), ORO_E_IMAGE_FORMAT);
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- fixed VHDX with the same map: full size, unused blocks present but zero ---- */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"fix");
    opt.Format = ImageFormat::VhdxFixed;
    ok_hex(WriteImage(disk, 0, DiskBytes, 512, 512, &map, img, opt, nullptr, nullptr, other), S_OK);
    ok(Size(img) == 68 * MiB && other.Written == 5 * MiB, "fixed image %I64u bytes, %I64u written\n", Size(img), other.Written);
    ok(memcmp(other.Sha256, created.Sha256, 32) == 0, "fixed and dynamic images of the same data hash differently\n");
    {
        VhdxFile r;
        ok_hex(r.Open(img), S_OK);
        ok(r.BlockState(1) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT, "fixed block 1 state %lu\n", r.BlockState(1));
        ok(RangeIs(img, r.BlockFileOffset(1), MiB, 0), "fixed unused block holds data\n");
        ok(RangeEqual(disk, 5 * MiB, img, r.BlockFileOffset(5), MiB), "fixed block 5 differs\n");
    }
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- a partition range (offset inside the disk) into a dynamic VHDX, everything used ---- */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"part");
    opt.Format = ImageFormat::VhdxDynamic;
    opt.SkipUnused = false;
    ok_hex(WriteImage(disk, 3 * MiB, 10 * MiB, 512, 512, nullptr, img, opt, nullptr, nullptr, other), S_OK);
    ok(other.Written == 10 * MiB && Size(img) == 14 * MiB, "partition image %I64u written, %I64u bytes\n", other.Written, Size(img));
    ok_hex(ProbeImage(img, info), S_OK);
    ok(info.VirtualSize == 10 * MiB, "partition image size %I64u\n", info.VirtualSize);
    ok_hex(WriteDevice(img, tgt, 40 * MiB, 10 * MiB, 512, nullptr, nullptr, other), S_OK);
    ok(RangeEqual(disk, 3 * MiB, tgt, 40 * MiB, 10 * MiB), "partition restore differs\n");
    ok_hex(CompareImage(img, disk, 3 * MiB, 10 * MiB, 512, nullptr, nullptr, other), S_OK);
    /* a map that does not describe the range is refused */
    ok_hex(WriteImage(disk, 3 * MiB, 10 * MiB, 512, 512, &map, img, opt, nullptr, nullptr, other), E_INVALIDARG);
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- cancel in the middle of a dynamic create: no signature, nothing mountable ---- */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"cancel");
    opt.SkipUnused = false;
    log = ProgressLog();
    log.CancelAt = 4;
    ok_hex(WriteImage(disk, 0, DiskBytes, 512, 512, nullptr, img, opt, OnProgress, &log, other), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    ok(other.Bytes > 0 && other.Bytes < DiskBytes, "cancelled after %I64u bytes\n", other.Bytes);
    {
        ULONGLONG sig = 1;
        ReadAt(img, 0, &sig, 8);
        ok(sig == 0, "a cancelled VHDX carries a signature\n");
        VHDX_HEADER h = {};
        ReadAt(img, VHDX_HEADER1_OFFSET, &h, sizeof(h));
        ok(h.Signature == 0, "a cancelled VHDX carries a header\n");
        HRESULT probeExpected = Size(img) % 512 ? ORO_E_IMAGE_FORMAT : S_OK;
        ok_hex(ProbeImage(img, info), probeExpected);
        ok(info.Format == ImageFormat::Raw || FAILED(ProbeImage(img, info)), "a cancelled VHDX probes as VHDX\n");
    }
    CloseHandle(img);
    DeleteFileW(imgPath);
    /* cancel during a restore: the target is partial, the result says how far */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"raw2");
    opt.Format = ImageFormat::Raw;
    ok_hex(WriteImage(disk, 0, DiskBytes, 512, 512, nullptr, img, opt, nullptr, nullptr, created), S_OK);
    log = ProgressLog();
    log.CancelAt = 3;
    ok_hex(WriteDevice(img, tgt, 0, DiskBytes, 512, OnProgress, &log, other), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    ok(other.Bytes == 8 * MiB, "restore cancelled after %I64u bytes\n", other.Bytes);
    ok(RangeEqual(disk, 0, tgt, 0, 8 * MiB), "the cancelled restore's first chunks\n");
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- a raw disk image tells its sector size through its GPT (protective MBR + "EFI PART") ---- */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"gpt512");
    {
        std::vector<BYTE> head(16 * 1024, 0);
        head[510] = 0x55; head[511] = 0xAA; head[446 + 4] = 0xEE;
        memcpy(head.data() + 512, "EFI PART", 8);
        WriteAt(img, 0, head.data(), (DWORD)head.size());
        LARGE_INTEGER pos; pos.QuadPart = 4 << 20; SetFilePointerEx(img, pos, NULL, FILE_BEGIN); SetEndOfFile(img);
        ok_hex(ProbeImage(img, info), S_OK);
        ok(info.Format == ImageFormat::Raw && info.RawSector == 512, "512-byte GPT image probed as %lu\n", info.RawSector);
        ok_hex(CheckImageFits(img, 8 * MiB, 512, info), S_OK);
        ok_hex(CheckImageFits(img, 8 * MiB, 4096, info), ORO_E_IMAGE_FORMAT);
        ok_hex(WriteDevice(img, tgt, 0, 8 * MiB, 4096, nullptr, nullptr, other), ORO_E_IMAGE_FORMAT);
        /* the same table at LBA 1 of a 4Kn disk */
        memset(head.data() + 512, 0, 8);
        memcpy(head.data() + 4096, "EFI PART", 8);
        WriteAt(img, 0, head.data(), (DWORD)head.size());
        ok_hex(ProbeImage(img, info), S_OK);
        ok(info.RawSector == 4096, "4Kn GPT image probed as %lu\n", info.RawSector);
        ok_hex(CheckImageFits(img, 8 * MiB, 512, info), ORO_E_IMAGE_FORMAT);
        ok_hex(CheckImageFits(img, 8 * MiB, 4096, info), S_OK);
        /* no protective entry: an MBR disk, which has no sector size of its own */
        head[446 + 4] = 0x07;
        WriteAt(img, 0, head.data(), (DWORD)head.size());
        ok_hex(ProbeImage(img, info), S_OK);
        ok(info.RawSector == 0, "MBR image probed as %lu\n", info.RawSector);
        ok_hex(CheckImageFits(img, 8 * MiB, 4096, info), S_OK);
    }
    CloseHandle(img);
    DeleteFileW(imgPath);

    /* ---- blank VHDX ---- */
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"blank");
    ok_hex(CreateBlankVhdx(img, 100 * MiB, false, 512, 4096), S_OK);
    ok_hex(ProbeImage(img, info), S_OK);
    ok(info.Format == ImageFormat::VhdxDynamic && info.VirtualSize == 100 * MiB && info.BlockSize == (32u << 20), "blank dynamic %I64u block %lu\n", info.VirtualSize, info.BlockSize);
    ok(Size(img) == 4 * MiB, "blank dynamic file %I64u bytes\n", Size(img));
    {
        VhdxFile r;
        ok_hex(r.Open(img), S_OK);
        std::vector<BYTE> z(4096, 1);
        ok_hex(r.Read(50 * MiB, z.data(), 4096), S_OK);
        bool zero = true;
        for (size_t i = 0; i < z.size(); i++) if (z[i]) { zero = false; break; }
        ok(zero, "blank disk not zero\n");
    }
    CloseHandle(img);
    DeleteFileW(imgPath);
    img = TempFile(imgPath, ARRAYSIZE(imgPath), L"blankf");
    ok_hex(CreateBlankVhdx(img, 40 * MiB, true, 4096, 4096), S_OK);
    ok_hex(ProbeImage(img, info), S_OK);
    ok(info.Format == ImageFormat::VhdxFixed && info.LogicalSector == 4096, "blank fixed\n");
    ok(Size(img) == 4 * MiB + 64 * MiB, "blank fixed file %I64u bytes (two 32 MiB blocks)\n", Size(img));
    ok_hex(CreateBlankVhdx(img, 40 * MiB, true, 4096, 4096), HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    CloseHandle(img);
    DeleteFileW(imgPath);

    CloseHandle(tgt);
    DeleteFileW(tgtPath);
    CloseHandle(disk);
    DeleteFileW(diskPath);
}

static void TestVdisk(void)
{
    /* the system backend says whether this machine can attach at all, and names the contract */
    VdiskCapabilities c = QueryVdiskCapabilities();
    if (c.Attach.Ok())
    {
        trace("virtdisk.dll present: attach available\n");
        /* a file that does not exist is an ordinary error, never an attach */
        std::wstring dev;
        HRESULT hr = AttachImage(L"C:\\orostor-no-such-file-7f3a.vhdx", true, dev);
        ok(FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED), "attach of a missing file 0x%lx\n", hr);
        ok(dev.empty(), "a physical path for nothing\n");
        ok(FAILED(DetachImage(L"C:\\orostor-no-such-file-7f3a.vhdx")), "detach of a missing file succeeded\n");
    }
    else
    {
        ok(c.Attach.State == Avail::NotSupported, "attach state %d\n", (int)c.Attach.State);
        ok(c.Attach.Contract && wcscmp(c.Attach.Contract, L"virtdisk.dll") == 0, "contract %S\n", c.Attach.Contract);
        std::wstring dev;
        ok_hex(AttachImage(L"C:\\x.vhdx", false, dev), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
        ok_hex(DetachImage(L"C:\\x.vhdx"), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    }
    /* an unknown extension is refused either way */
    std::wstring dev;
    ok_hex(AttachImage(L"C:\\x.img", false, dev), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
}

START_TEST(Images)
{
    TestUsedMap();
    TestHandles();
    TestVdisk();
    TestRoundTrips();
}
