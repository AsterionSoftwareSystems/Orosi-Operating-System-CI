/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Image engine: raw and VHDX images of disks and partitions, create, restore, verify
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"
#include <vhdxfmt.h>
#include <bcrypt.h>
#include <strsafe.h>

namespace orostor
{

static const ULONG Chunk = 4u << 20;        /* one device I/O */
static const ULONG RetryPiece = 64u << 10;  /* a failed chunk is re-read in pieces once */

/* ---- SHA-256 through bcrypt, as Win11 does it ---- */

class Sha256
{
public:
    Sha256() : Alg(NULL), Hash(NULL) {}
    ~Sha256() { Close(); }
    bool Start()
    {
        Close();
        if (BCryptOpenAlgorithmProvider(&Alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0)
            return false;
        if (BCryptCreateHash(Alg, &Hash, NULL, 0, NULL, 0, 0) < 0)
        {
            Close();
            return false;
        }
        return true;
    }
    void Add(const void *data, ULONG length)
    {
        if (Hash)
            BCryptHashData(Hash, (PUCHAR)data, length, 0);
    }
    void Finish(BYTE out[32])
    {
        if (Hash)
            BCryptFinishHash(Hash, out, 32, 0);
        Close();
    }
private:
    void Close()
    {
        if (Hash)
            BCryptDestroyHash(Hash);
        if (Alg)
            BCryptCloseAlgorithmProvider(Alg, 0);
        Hash = NULL;
        Alg = NULL;
    }
    BCRYPT_ALG_HANDLE Alg;
    BCRYPT_HASH_HANDLE Hash;
};

/* ---- positional I/O and an aligned buffer ---- */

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

class Buffer
{
public:
    explicit Buffer(SIZE_T size) : P((BYTE *)VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)), Size(size) {}
    ~Buffer() { if (P) { SecureZeroMemory(P, Size); VirtualFree(P, 0, MEM_RELEASE); } }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    BYTE *P;
    SIZE_T Size;
};

static const BYTE *ZeroMiB()
{
    static BYTE *zero;
    if (!zero)
    {
        BYTE *z = (BYTE *)VirtualAlloc(NULL, UsedMap::Granule, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
        if (InterlockedCompareExchangePointer((PVOID *)&zero, z, NULL) != NULL && z)
            VirtualFree(z, 0, MEM_RELEASE);
    }
    return zero;
}

static bool Report(ImageProgressFn cb, void *ctx, ImageProgress &p)
{
    return !cb || cb(p, ctx);
}

/* A chunk that failed as a whole is read again in small pieces so one bad sector run names its offset */
static HRESULT ReadDevice(HANDLE dev, ULONGLONG at, BYTE *buf, ULONG len, ULONGLONG &errorAt)
{
    HRESULT hr = Pread(dev, at, buf, len);
    if (SUCCEEDED(hr))
        return hr;
    for (ULONG done = 0; done < len; done += RetryPiece)
    {
        ULONG n = len - done < RetryPiece ? len - done : RetryPiece;
        hr = Pread(dev, at + done, buf + done, n);
        if (FAILED(hr))
        {
            errorAt = at + done;
            return hr;
        }
    }
    return S_OK;
}

/* ---- UsedMap ---- */

void UsedMap::Init(ULONGLONG base, ULONGLONG length, bool used)
{
    Base = base;
    Length = length;
    ULONGLONG granules = (length + Granule - 1) / Granule;
    Bits.assign((size_t)((granules + 7) / 8), used ? 0xFF : 0);
}

bool UsedMap::Used(ULONGLONG offset) const
{
    if (Bits.empty() || offset < Base || offset >= Base + Length)
        return true;
    ULONGLONG g = (offset - Base) / Granule;
    return (Bits[(size_t)(g / 8)] >> (g % 8)) & 1;
}

void UsedMap::Mark(ULONGLONG offset, ULONGLONG length, bool used)
{
    if (Bits.empty() || !length)
        return;
    ULONGLONG end = offset + length;
    if (end <= Base || offset >= Base + Length)
        return;
    if (offset < Base)
        offset = Base;
    if (end > Base + Length)
        end = Base + Length;
    for (ULONGLONG g = (offset - Base) / Granule; g <= (end - 1 - Base) / Granule; g++)
    {
        if (used)
            Bits[(size_t)(g / 8)] |= (BYTE)(1 << (g % 8));
        else
            Bits[(size_t)(g / 8)] &= (BYTE)~(1 << (g % 8));
    }
}

ULONGLONG UsedMap::UsedBytes() const
{
    if (Bits.empty())
        return Length;
    ULONGLONG total = 0;
    for (ULONGLONG off = Base; off < Base + Length; off += Granule)
        if (Used(off))
            total += Base + Length - off < Granule ? Base + Length - off : Granule;
    return total;
}

HRESULT ReadVolumeBitmap(HANDLE volume, ULONG clusterBytes, ULONGLONG volumeOffsetOnDisk, UsedMap &map)
{
    if (!clusterBytes || map.Bits.empty())
        return E_INVALIDARG;
    STARTING_LCN_INPUT_BUFFER in = {};
    std::vector<BYTE> out(64 * 1024 + sizeof(VOLUME_BITMAP_BUFFER));
    ULONGLONG clusters = 0;
    bool first = true;
    for (;;)
    {
        DWORD returned = 0;
        BOOL ok = DeviceIoControl(volume, FSCTL_GET_VOLUME_BITMAP, &in, sizeof(in), out.data(), (DWORD)out.size(), &returned, NULL);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err != ERROR_MORE_DATA)
            return HRESULT_FROM_WIN32(err);
        const VOLUME_BITMAP_BUFFER *b = (const VOLUME_BITMAP_BUFFER *)out.data();
        if (returned < FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        if (first)
        {
            /* the volume's own range starts all unused; the bitmap marks what holds data */
            clusters = (ULONGLONG)b->StartingLcn.QuadPart + (ULONGLONG)b->BitmapSize.QuadPart;
            map.Mark(volumeOffsetOnDisk, clusters * clusterBytes, false);
            first = false;
        }
        ULONGLONG lcn = (ULONGLONG)b->StartingLcn.QuadPart;
        ULONGLONG bits = (returned - FIELD_OFFSET(VOLUME_BITMAP_BUFFER, Buffer)) * 8ull;
        if (bits > (ULONGLONG)b->BitmapSize.QuadPart)
            bits = (ULONGLONG)b->BitmapSize.QuadPart;
        ULONGLONG runStart = 0, runLen = 0;
        for (ULONGLONG i = 0; i < bits; i++)
        {
            bool used = (b->Buffer[i / 8] >> (i % 8)) & 1;
            if (used && runLen && runStart + runLen == lcn + i)
                runLen++;
            else
            {
                if (runLen)
                    map.Mark(volumeOffsetOnDisk + runStart * clusterBytes, runLen * clusterBytes, true);
                runStart = lcn + i;
                runLen = used ? 1 : 0;
            }
        }
        if (runLen)
            map.Mark(volumeOffsetOnDisk + runStart * clusterBytes, runLen * clusterBytes, true);
        if (ok || lcn + bits >= clusters)
            break;
        in.StartingLcn.QuadPart = (LONGLONG)(lcn + bits);
    }
    return S_OK;
}

/* ---- the copy engines on opened handles ---- */

static bool SectorOk(ULONG s)
{
    return s == 512 || s == 1024 || s == 2048 || s == 4096;
}

HRESULT WriteImage(HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector, ULONG physicalSector,
                   const UsedMap *used, HANDLE image, const ImageOptions &opt, ImageProgressFn cb, void *ctx, ImageResult &out)
{
    out = ImageResult();
    if (device == INVALID_HANDLE_VALUE || image == INVALID_HANDLE_VALUE || !length || !SectorOk(logicalSector) ||
        offset % logicalSector || length % logicalSector)
        return E_INVALIDARG;
    if (used && !used->Bits.empty() && (used->Base != offset || used->Length != length))
        return E_INVALIDARG;
    if (used && used->Bits.empty())
        used = nullptr;
    Sha256 sha;
    if (!sha.Start())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    Buffer buf(Chunk);
    if (!buf.P || !ZeroMiB())
        return E_OUTOFMEMORY;

    VhdxFile vhdx;
    HRESULT hr;
    if (opt.Format == ImageFormat::Raw)
    {
        LARGE_INTEGER end;
        end.QuadPart = (LONGLONG)length;
        if (!SetFilePointerEx(image, end, NULL, FILE_BEGIN) || !SetEndOfFile(image))
            return HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        VhdxParams p;
        p.VirtualSize = length;
        p.BlockSize = opt.BlockSize;
        p.LogicalSector = logicalSector == 4096 ? 4096 : 512;
        p.PhysicalSector = physicalSector == 4096 ? 4096 : 512;
        p.Fixed = opt.Format == ImageFormat::VhdxFixed;
        if (logicalSector != p.LogicalSector)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);   /* VHDX knows 512 and 4096 only */
        if (FAILED(hr = vhdx.Create(image, p)))
            return hr;
    }

    ImageProgress prog;
    prog.Total = length;
    prog.Phase = ImagePhaseCopy;
    if (!Report(cb, ctx, prog))
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    for (ULONGLONG done = 0; done < length; )
    {
        ULONG n = length - done < Chunk ? (ULONG)(length - done) : Chunk;
        ULONGLONG at = offset + done;
        /* skip whole chunks nobody uses without touching the device */
        bool any = !used;
        for (ULONGLONG g = at; !any && g < at + n; g += UsedMap::Granule)
            any = used->Used(g);
        if (any && FAILED(hr = ReadDevice(device, at, buf.P, n, out.ErrorOffset)))
            return hr;
        for (ULONG g = 0; g < n; g += UsedMap::Granule)
        {
            ULONG m = n - g < UsedMap::Granule ? n - g : UsedMap::Granule;
            if (!used || used->Used(at + g))
            {
                sha.Add(buf.P + g, m);
                hr = opt.Format == ImageFormat::Raw ? Pwrite(image, done + g, buf.P + g, m) : vhdx.Write(done + g, buf.P + g, m);
                if (FAILED(hr))
                    return hr;
                out.Written += m;
            }
            else
                sha.Add(ZeroMiB(), m);     /* the image reads as zeros there */
        }
        done += n;
        out.Bytes = done;
        prog.Done = done;
        prog.Written = out.Written;
        if (!Report(cb, ctx, prog))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    sha.Finish(out.Sha256);

    prog.Phase = ImagePhaseFinish;
    Report(cb, ctx, prog);
    if (opt.Format == ImageFormat::Raw)
    {
        if (!FlushFileBuffers(image))
            return HRESULT_FROM_WIN32(GetLastError());
    }
    else if (FAILED(hr = vhdx.Finish()))
        return hr;

    if (!opt.VerifyAfter)
        return S_OK;
    /* read the image back as a reader would and compare the hash */
    prog.Phase = ImagePhaseVerify;
    prog.Done = 0;
    BYTE again[32];
    hr = HashImage(image, cb, ctx, again);
    if (FAILED(hr))
        return hr;
    out.Verified = memcmp(again, out.Sha256, 32) == 0;
    return out.Verified ? S_OK : ORO_E_NOT_CONFIRMED;
}

HRESULT HashImage(HANDLE image, ImageProgressFn cb, void *ctx, BYTE sha256[32])
{
    ImageInfo info;
    HRESULT hr = ProbeImage(image, info);
    if (FAILED(hr))
        return hr;
    VhdxFile vhdx;
    if (info.Format != ImageFormat::Raw && FAILED(hr = vhdx.Open(image)))
        return hr;
    Sha256 sha;
    if (!sha.Start())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    Buffer buf(Chunk);
    if (!buf.P)
        return E_OUTOFMEMORY;
    ImageProgress prog;
    prog.Total = info.VirtualSize;
    prog.Phase = ImagePhaseVerify;
    for (ULONGLONG done = 0; done < info.VirtualSize; )
    {
        ULONG n = info.VirtualSize - done < Chunk ? (ULONG)(info.VirtualSize - done) : Chunk;
        hr = info.Format == ImageFormat::Raw ? Pread(image, done, buf.P, n) : vhdx.Read(done, buf.P, n);
        if (FAILED(hr))
            return hr;
        sha.Add(buf.P, n);
        done += n;
        prog.Done = done;
        if (!Report(cb, ctx, prog))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    sha.Finish(sha256);
    return S_OK;
}

HRESULT HashFile(HANDLE file, ImageProgressFn cb, void *ctx, BYTE sha256[32])
{
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size))
        return HRESULT_FROM_WIN32(GetLastError());
    Sha256 sha;
    if (!sha.Start())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    Buffer buf(Chunk);
    if (!buf.P)
        return E_OUTOFMEMORY;
    ImageProgress prog;
    prog.Total = (ULONGLONG)size.QuadPart;
    prog.Phase = ImagePhaseVerify;
    for (ULONGLONG done = 0; done < prog.Total; )
    {
        ULONG n = prog.Total - done < Chunk ? (ULONG)(prog.Total - done) : Chunk;
        HRESULT hr = Pread(file, done, buf.P, n);
        if (FAILED(hr))
            return hr;
        sha.Add(buf.P, n);
        done += n;
        prog.Done = done;
        if (!Report(cb, ctx, prog))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    sha.Finish(sha256);
    return S_OK;
}

/* What the image must look like for a target range */
static HRESULT FitImage(HANDLE image, ULONGLONG length, ULONG logicalSector, ImageInfo &info)
{
    HRESULT hr = ProbeImage(image, info);
    if (FAILED(hr))
        return hr;
    if (info.HasParent || info.LogDirty)
        return ORO_E_IMAGE_FORMAT;
    if (info.Format != ImageFormat::Raw && info.LogicalSector != logicalSector)
        return ORO_E_IMAGE_FORMAT;      /* a 4Kn image onto a 512-byte disk (or the reverse) is not the same disk */
    if (info.Format == ImageFormat::Raw && info.RawSector && info.RawSector != logicalSector)
        return ORO_E_IMAGE_FORMAT;      /* the raw image's GPT says it came from a disk with another sector size */
    if (info.VirtualSize % logicalSector)
        return ORO_E_IMAGE_FORMAT;
    if (info.VirtualSize > length)
        return ORO_E_IMAGE_TOO_BIG;
    return S_OK;
}

HRESULT CheckImageFits(HANDLE image, ULONGLONG targetLength, ULONG logicalSector, ImageInfo &info)
{
    if (image == INVALID_HANDLE_VALUE || image == NULL || !targetLength || !SectorOk(logicalSector))
        return E_INVALIDARG;
    return FitImage(image, targetLength, logicalSector, info);
}

HRESULT WriteDevice(HANDLE image, HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector,
                    ImageProgressFn cb, void *ctx, ImageResult &out)
{
    out = ImageResult();
    if (device == INVALID_HANDLE_VALUE || image == INVALID_HANDLE_VALUE || !length || !SectorOk(logicalSector) ||
        offset % logicalSector || length % logicalSector)
        return E_INVALIDARG;
    ImageInfo info;
    HRESULT hr = FitImage(image, length, logicalSector, info);
    if (FAILED(hr))
        return hr;
    VhdxFile vhdx;
    if (info.Format != ImageFormat::Raw && FAILED(hr = vhdx.Open(image)))
        return hr;
    Sha256 sha;
    if (!sha.Start())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    Buffer buf(Chunk);
    if (!buf.P)
        return E_OUTOFMEMORY;

    ImageProgress prog;
    prog.Total = info.VirtualSize;
    prog.Phase = ImagePhaseCopy;
    if (!Report(cb, ctx, prog))
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    for (ULONGLONG done = 0; done < info.VirtualSize; )
    {
        ULONG n = info.VirtualSize - done < Chunk ? (ULONG)(info.VirtualSize - done) : Chunk;
        /* a VHDX block nobody stored is written as zeros: the target holds exactly the image */
        hr = info.Format == ImageFormat::Raw ? Pread(image, done, buf.P, n) : vhdx.Read(done, buf.P, n);
        if (FAILED(hr))
            return hr;
        sha.Add(buf.P, n);
        out.Touched = true;     /* an unbuffered write can land some sectors and still fail */
        hr = Pwrite(device, offset + done, buf.P, n);
        if (FAILED(hr))
        {
            out.ErrorOffset = offset + done;
            return hr;
        }
        done += n;
        out.Bytes = done;
        out.Written = done;
        prog.Done = done;
        prog.Written = done;
        if (!Report(cb, ctx, prog))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    sha.Finish(out.Sha256);
    prog.Phase = ImagePhaseFinish;
    Report(cb, ctx, prog);
    if (!FlushFileBuffers(device))
    {
        DWORD err = GetLastError();
        if (err != ERROR_INVALID_FUNCTION)     /* some devices have nothing to flush */
            return HRESULT_FROM_WIN32(err);
    }
    return S_OK;
}

HRESULT CompareImage(HANDLE image, HANDLE device, ULONGLONG offset, ULONGLONG length, ULONG logicalSector,
                     ImageProgressFn cb, void *ctx, ImageResult &out)
{
    out = ImageResult();
    if (device == INVALID_HANDLE_VALUE || image == INVALID_HANDLE_VALUE || !length || !SectorOk(logicalSector) ||
        offset % logicalSector || length % logicalSector)
        return E_INVALIDARG;
    ImageInfo info;
    HRESULT hr = FitImage(image, length, logicalSector, info);
    if (FAILED(hr))
        return hr;
    VhdxFile vhdx;
    if (info.Format != ImageFormat::Raw && FAILED(hr = vhdx.Open(image)))
        return hr;
    Sha256 sha;
    if (!sha.Start())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    Buffer buf(Chunk), dev(Chunk);
    if (!buf.P || !dev.P)
        return E_OUTOFMEMORY;

    ImageProgress prog;
    prog.Total = info.VirtualSize;
    prog.Phase = ImagePhaseVerify;
    out.Verified = true;
    for (ULONGLONG done = 0; done < info.VirtualSize; )
    {
        ULONG n = info.VirtualSize - done < Chunk ? (ULONG)(info.VirtualSize - done) : Chunk;
        /* blocks the image does not store are not compared: a disk image made with "skip unused"
           still matches its source, whatever the unused space held */
        bool stored = true;
        if (info.Format != ImageFormat::Raw)
        {
            stored = false;
            for (ULONGLONG b = done / info.BlockSize; b * (ULONGLONG)info.BlockSize < done + n && !stored; b++)
                stored = vhdx.BlockState((ULONG)b) == VHDX_PAYLOAD_BLOCK_FULLY_PRESENT;
        }
        if (stored)
        {
            hr = info.Format == ImageFormat::Raw ? Pread(image, done, buf.P, n) : vhdx.Read(done, buf.P, n);
            if (FAILED(hr))
                return hr;
            if (FAILED(hr = ReadDevice(device, offset + done, dev.P, n, out.ErrorOffset)))
                return hr;
            sha.Add(buf.P, n);
            for (ULONG g = 0; g < n && out.Verified; g += UsedMap::Granule)
            {
                ULONG m = n - g < UsedMap::Granule ? n - g : UsedMap::Granule;
                bool skip = info.Format != ImageFormat::Raw &&
                            vhdx.BlockState((ULONG)((done + g) / info.BlockSize)) != VHDX_PAYLOAD_BLOCK_FULLY_PRESENT;
                if (!skip && memcmp(buf.P + g, dev.P + g, m) != 0)
                {
                    out.Verified = false;
                    for (ULONG k = 0; k < m; k++)
                        if (buf.P[g + k] != dev.P[g + k])
                        {
                            out.ErrorOffset = offset + done + g + k;
                            break;
                        }
                }
            }
        }
        done += n;
        out.Bytes = done;
        prog.Done = done;
        if (!out.Verified)
            break;
        if (!Report(cb, ctx, prog))
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    sha.Finish(out.Sha256);
    return out.Verified ? S_OK : ORO_E_NOT_CONFIRMED;
}

HRESULT CreateBlankVhdx(HANDLE file, ULONGLONG size, bool fixed, ULONG logicalSector, ULONG physicalSector)
{
    VhdxParams p;
    p.VirtualSize = size;
    p.LogicalSector = logicalSector;
    p.PhysicalSector = physicalSector;
    p.Fixed = fixed;
    VhdxFile f;
    HRESULT hr = f.Create(file, p);
    if (FAILED(hr))
        return hr;
    return f.Finish();
}

/* ---- the image handle: a plain file the user opened, with the access the verb needs ---- */

/* \\?\Volume{...}\file for a local file; \Device\Mup\server\share\file for a network share, which is on no
   local disk and is accepted as such (the user's own access still applies) */
static std::wstring FinalVolumePath(HANDLE file)
{
    WCHAR path[MAX_PATH + 64];
    DWORD n = GetFinalPathNameByHandleW(file, path, ARRAYSIZE(path), VOLUME_NAME_GUID);
    if (n && n < ARRAYSIZE(path))
        return path;
    n = GetFinalPathNameByHandleW(file, path, ARRAYSIZE(path), VOLUME_NAME_NT);
    if (!n || n >= ARRAYSIZE(path))
        return std::wstring();
    if (_wcsnicmp(path, L"\\Device\\Mup\\", 12) == 0 || _wcsnicmp(path, L"\\Device\\LanmanRedirector\\", 25) == 0)
        return path;
    return std::wstring();
}

bool ImageOnVolumes(HANDLE file, const Snapshot &snap)
{
    std::wstring path = FinalVolumePath(file);
    if (path.compare(0, 11, L"\\\\?\\Volume{") != 0)
        return false;
    size_t end = path.find(L'\\', 11);
    std::wstring volume = end == std::wstring::npos ? path : path.substr(0, end + 1);
    for (const Volume &v : snap.Volumes)
        if (_wcsicmp(v.GuidPath.c_str(), volume.c_str()) == 0)
        {
            for (const Extent &x : v.Extents)
                for (const Disk &d : snap.Disks)
                    if (x.Disk == d.Id.Number)
                        return true;
        }
    return false;
}

HRESULT CheckImageHandle(HANDLE file, bool forWrite)
{
    if (file == INVALID_HANDLE_VALUE || file == NULL)
        return ORO_E_IMAGE_HANDLE;
    if (GetFileType(file) != FILE_TYPE_DISK)
        return ORO_E_IMAGE_HANDLE;
    FILE_BASIC_INFO basic = {};
    if (!GetFileInformationByHandleEx(file, FileBasicInfo, &basic, sizeof(basic)))
        return ORO_E_IMAGE_HANDLE;      /* a raw volume or device handle has no file information */
    if (basic.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
        return ORO_E_IMAGE_HANDLE;
    std::wstring path = FinalVolumePath(file);
    bool local = path.compare(0, 11, L"\\\\?\\Volume{") == 0 && path.find(L'\\', 11) != std::wstring::npos;
    bool share = path.compare(0, 8, L"\\Device\\") == 0;
    if (!local && !share)
        return ORO_E_IMAGE_HANDLE;

    /* the access granted at open: what the user had, nothing more */
    struct ObjBasic
    {
        ULONG Attributes;
        ACCESS_MASK GrantedAccess;
        ULONG HandleCount;
        ULONG PointerCount;
        ULONG Reserved[10];
    } info = {};
    typedef LONG (NTAPI *QueryObjectFn)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    QueryObjectFn query = ntdll ? (QueryObjectFn)(void *)GetProcAddress(ntdll, "NtQueryObject") : nullptr;
    ULONG got = 0;
    if (!query || query(file, 0 /* ObjectBasicInformation */, &info, sizeof(info), &got) < 0)
        return ORO_E_IMAGE_HANDLE;
    ACCESS_MASK need = forWrite ? (FILE_READ_DATA | FILE_WRITE_DATA) : FILE_READ_DATA;
    if ((info.GrantedAccess & need) != need)
        return ORO_E_IMAGE_HANDLE;
    return S_OK;
}

/* ---- by identity: what the broker verbs call ---- */

struct VolumeLock
{
    Handle H;
    const Volume *V;
    ULONG ClusterBytes;
    ULONGLONG Offset;       /* its extent on the source disk */
};

static ULONG ClusterBytes(const std::wstring &root)
{
    DWORD spc = 0, bps = 0, freeClusters, totalClusters;
    if (!GetDiskFreeSpaceW(root.c_str(), &spc, &bps, &freeClusters, &totalClusters))
        return 0;
    return spc * bps;
}

/* Lock only (no dismount): the volume stays mounted but nothing else can open it while we read */
static HRESULT LockOnly(const Volume &v, Handle &out)
{
    std::wstring dev = v.GuidPath;
    if (!dev.empty() && dev[dev.size() - 1] == L'\\')
        dev.erase(dev.size() - 1);
    out.Reset(CreateFileW(dev.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL));
    if (!out.Valid())
        return HRESULT_FROM_WIN32(GetLastError());
    DWORD returned;
    if (!DeviceIoControl(out.Get(), FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &returned, NULL))
    {
        out.Close();
        return ORO_E_IN_USE;
    }
    return S_OK;
}

static HRESULT SourceRange(const ImageSource &src, Snapshot &snap, ULONGLONG &offset, ULONGLONG &length)
{
    HRESULT hr = EnumerateTarget(src.Disk, snap);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (d.IsOptical || !d.Id.Size || !d.LayoutRead.Ok())
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (LayoutRevision(d) != src.Revision)
        return ORO_E_CHANGED;
    if (src.Length == 0)
    {
        if (DiskHasProtected(snap, 0))
            return ORO_E_PROTECTED;
        offset = 0;
        length = d.Id.Size;
        return S_OK;
    }
    for (const Partition &p : d.Parts)
        if (p.Offset == src.Offset && p.Length == src.Length && p.Kind != PartKind::Free && p.Kind != PartKind::Extended)
        {
            if (PartIsProtected(snap, p))
                return ORO_E_PROTECTED;
            offset = p.Offset;
            length = p.Length;
            return S_OK;
        }
    return ORO_E_CHANGED;
}

static bool Intersects(const Volume &v, ULONG disk, ULONGLONG offset, ULONGLONG length, ULONGLONG &extentOffset)
{
    for (const Extent &x : v.Extents)
        if (x.Disk == disk && x.Offset < offset + length && offset < x.Offset + x.Length)
        {
            extentOffset = x.Offset;
            return true;
        }
    return false;
}

/* Every volume on the range locked (no dismount); the first one in use stops everything, and the
   caller frees what was taken. The cluster size is read before the lock: the root cannot be opened afterwards. */
static HRESULT LockRange(const Snapshot &snap, const Disk &d, ULONGLONG offset, ULONGLONG length, std::vector<VolumeLock *> &locks)
{
    for (const Volume &v : snap.Volumes)
    {
        ULONGLONG at;
        if (!Intersects(v, d.Id.Number, offset, length, at))
            continue;
        VolumeLock *l = new VolumeLock;
        l->V = &v;
        l->Offset = at;
        l->ClusterBytes = v.Extents.size() == 1 ? ClusterBytes(v.GuidPath) : 0;
        HRESULT hr = LockOnly(v, l->H);
        if (FAILED(hr))
        {
            delete l;
            return hr;
        }
        locks.push_back(l);
    }
    return S_OK;
}

HRESULT CreateImage(const ImageSource &src, HANDLE image, const ImageOptions &opt, ImageProgressFn cb, void *ctx, ImageResult &out)
{
    out = ImageResult();
    Snapshot snap;
    ULONGLONG offset, length;
    HRESULT hr = SourceRange(src, snap, offset, length);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    if (ImageOnVolumes(image, snap))
        return ORO_E_IMAGE_ON_TARGET;

    ImageProgress prog;
    prog.Total = length;
    prog.Phase = ImagePhaseLock;
    if (!Report(cb, ctx, prog))
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    std::vector<VolumeLock *> locks;
    auto unlock = [&locks]() { for (VolumeLock *l : locks) delete l; locks.clear(); };
    hr = LockRange(snap, d, offset, length, locks);
    if (FAILED(hr))
    {
        unlock();
        return hr;
    }

    UsedMap map;
    if (opt.SkipUnused)
    {
        prog.Phase = ImagePhaseBitmap;
        Report(cb, ctx, prog);
        map.Init(offset, length, true);
        for (VolumeLock *l : locks)
            if (l->ClusterBytes)
                ReadVolumeBitmap(l->H.Get(), l->ClusterBytes, l->Offset, map);     /* no bitmap: that volume stays all used */
    }

    Handle disk(CreateFileW(d.Id.InterfacePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
    if (!disk.Valid())
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        unlock();
        return hr;
    }
    ULONG physical = d.PhysicalSector.Ok() ? d.PhysicalSector.Value : d.LogicalSector;
    hr = WriteImage(disk.Get(), offset, length, d.LogicalSector ? d.LogicalSector : 512, physical,
                    opt.SkipUnused ? &map : nullptr, image, opt, cb, ctx, out);
    disk.Close();
    unlock();
    return hr;
}

HRESULT VerifyImageOnDevice(const ImageSource &src, HANDLE image, ImageProgressFn cb, void *ctx, ImageResult &out)
{
    out = ImageResult();
    Snapshot snap;
    ULONGLONG offset, length;
    HRESULT hr = SourceRange(src, snap, offset, length);
    if (FAILED(hr))
        return hr;
    const Disk &d = snap.Disks[0];
    /* the same locks as a create: a mounted volume would differ from its image on every run */
    std::vector<VolumeLock *> locks;
    auto unlock = [&locks]() { for (VolumeLock *l : locks) delete l; locks.clear(); };
    hr = LockRange(snap, d, offset, length, locks);
    if (FAILED(hr))
    {
        unlock();
        return hr;
    }
    Handle disk(CreateFileW(d.Id.InterfacePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
    if (!disk.Valid())
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        unlock();
        return hr;
    }
    hr = CompareImage(image, disk.Get(), offset, length, d.LogicalSector ? d.LogicalSector : 512, cb, ctx, out);
    disk.Close();
    unlock();
    return hr;
}

} /* namespace orostor */
