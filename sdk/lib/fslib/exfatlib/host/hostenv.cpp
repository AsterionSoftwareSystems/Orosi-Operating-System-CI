/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host environment of exfatlib: a file-backed sector device and C heap/clock
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "hostenv.h"

#include <cstdlib>
#include <ctime>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace
{

int Seek(FILE *File, unsigned long long Offset)
{
#ifdef _WIN32
    return _fseeki64(File, static_cast<long long>(Offset), SEEK_SET);
#else
    return fseeko(File, static_cast<off_t>(Offset), SEEK_SET);
#endif
}

int Read(void *Context, unsigned long long Sector, unsigned Count, void *Buffer)
{
    HostImage *Image = static_cast<HostImage *>(Context);
    const unsigned Size = Image->Device.SectorSize;
    if (Seek(Image->File, Sector * Size) != 0)
        return -1;
    return fread(Buffer, Size, Count, Image->File) == Count ? 0 : -1;
}

int Write(void *Context, unsigned long long Sector, unsigned Count, const void *Buffer)
{
    HostImage *Image = static_cast<HostImage *>(Context);
    const unsigned Size = Image->Device.SectorSize;
    if (Seek(Image->File, Sector * Size) != 0)
        return -1;
    return fwrite(Buffer, Size, Count, Image->File) == Count ? 0 : -1;
}

int Sync(void *Context)
{
    return fflush(static_cast<HostImage *>(Context)->File) == 0 ? 0 : -1;
}

void *Alloc(unsigned Size)
{
    return malloc(Size);
}

void Free(void *Block)
{
    free(Block);
}

unsigned long FatTime(void)
{
    time_t Now = time(nullptr);
    struct tm *Local = localtime(&Now);
    if (!Local)
        return 0;
    int Year = Local->tm_year + 1900;
    if (Year < 1980)
        Year = 1980;
    if (Year > 2107)
        Year = 2107;
    unsigned long Date = ((Year - 1980) << 9) | ((Local->tm_mon + 1) << 5) | Local->tm_mday;
    unsigned long Time = (Local->tm_hour << 11) | (Local->tm_min << 5) | (Local->tm_sec / 2);
    return (Date << 16) | Time;
}

} // namespace

const EXFAT_ENV HostEnv = { Alloc, Free, FatTime };

bool HostImage::Open(const char *Path, unsigned SectorSize, unsigned long long Bytes, bool Create)
{
    File = fopen(Path, Create ? "w+b" : "r+b");
    if (!File)
        return false;
    if (Create)
    {
#ifdef _WIN32
        /* NTFS allocates seek-past-end space unless the file is marked sparse. */
        HANDLE Handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(File)));
        DWORD Returned = 0;
        DeviceIoControl(Handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Returned, nullptr);
#endif
        /* Size the image sparsely: one byte at the end. */
        if (Bytes == 0 || Seek(File, Bytes - 1) != 0 || fputc(0, File) == EOF || fflush(File) != 0)
        {
            Close();
            return false;
        }
    }
    else
    {
#ifdef _WIN32
        if (_fseeki64(File, 0, SEEK_END) != 0)
#else
        if (fseeko(File, 0, SEEK_END) != 0)
#endif
        {
            Close();
            return false;
        }
#ifdef _WIN32
        long long End = _ftelli64(File);
#else
        long long End = static_cast<long long>(ftello(File));
#endif
        if (End <= 0)
        {
            Close();
            return false;
        }
        Bytes = static_cast<unsigned long long>(End);
    }
    Device.Context = this;
    Device.SectorSize = SectorSize;
    Device.SectorCount = Bytes / SectorSize;
    Device.Read = Read;
    Device.Write = Write;
    Device.Sync = Sync;
    return true;
}

void HostImage::Close()
{
    if (File)
        fclose(File);
    File = nullptr;
}
