/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Sequential raw-device read benchmark (no data leaves this function)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "ostorint.h"
#include "orobroker.h"

namespace orostor
{

HRESULT ReadBenchmark(const Disk &disk, ULONG block, ULONGLONG total, ULONGLONG offset, BenchResult &out)
{
    const ULONG MinBlock = 4096, MaxBlock = 8u << 20;
    const ULONGLONG MaxTotal = 1ull << 30;
    ULONG sector = disk.LogicalSector ? disk.LogicalSector : 512;

    out = BenchResult();
    if (block < MinBlock || block > MaxBlock || (block & (block - 1)) || block % sector ||
        total < block || total > MaxTotal || total % block || offset % block ||
        !disk.Id.Size || offset > disk.Id.Size || total > disk.Id.Size - offset)
        return E_INVALIDARG;

    Handle h(CreateFileW(disk.Id.InterfacePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
    if (!h.Valid())
        return HRESULT_FROM_WIN32(GetLastError());

    BYTE *buf = (BYTE *)VirtualAlloc(NULL, block, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf)
        return E_OUTOFMEMORY;

    LARGE_INTEGER freq, t0, t1, pos;
    QueryPerformanceFrequency(&freq);
    pos.QuadPart = (LONGLONG)offset;
    HRESULT hr = S_OK;
    if (!SetFilePointerEx(h.Get(), pos, NULL, FILE_BEGIN))
        hr = HRESULT_FROM_WIN32(GetLastError());

    QueryPerformanceCounter(&t0);
    for (ULONGLONG done = 0; SUCCEEDED(hr) && done < total; done += block)
    {
        DWORD got = 0;
        if (!ReadFile(h.Get(), buf, block, &got, NULL))
            hr = HRESULT_FROM_WIN32(GetLastError());
        else if (got != block)
            hr = HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
        else
        {
            out.Bytes += got;
            out.Ios++;
        }
    }
    QueryPerformanceCounter(&t1);
    out.Microseconds = (ULONGLONG)((t1.QuadPart - t0.QuadPart) * 1000000 / (freq.QuadPart ? freq.QuadPart : 1));

    SecureZeroMemory(buf, block);
    VirtualFree(buf, 0, MEM_RELEASE);
    return hr;
}

} /* namespace orostor */
