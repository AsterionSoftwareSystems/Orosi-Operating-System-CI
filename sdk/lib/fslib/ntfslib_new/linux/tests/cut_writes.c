/*
 * PROJECT:     LiberNT NTFS library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Preload library that ends a process before its image write number CUT_AFTER_WRITES + 1
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>

static ssize_t
CutWrite(const char* Symbol, int File, const void* Buffer, size_t Length, off_t Offset)
{
    static int Writes;
    ssize_t (*Real)(int, const void*, size_t, off_t) =
        (ssize_t (*)(int, const void*, size_t, off_t))dlsym(RTLD_NEXT, Symbol);
    const char* Limit = getenv("CUT_AFTER_WRITES");

    if (Limit && Writes++ >= atoi(Limit))
        _exit(99);
    return Real(File, Buffer, Length, Offset);
}

ssize_t
pwrite(int File, const void* Buffer, size_t Length, off_t Offset)
{
    return CutWrite("pwrite", File, Buffer, Length, Offset);
}

ssize_t
pwrite64(int File, const void* Buffer, size_t Length, off_t Offset)
{
    return CutWrite("pwrite64", File, Buffer, Length, Offset);
}
