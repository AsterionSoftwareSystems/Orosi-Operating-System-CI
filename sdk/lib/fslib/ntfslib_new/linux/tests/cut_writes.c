/*
 * PROJECT:     LiberNT NTFS library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Preload library that ends a process before its image write number CUT_AFTER_WRITES + 1.
 *              CUT_RANGE=<start>-<end> counts only writes there; CUT_PART=first|last still writes the
 *              first sector, or everything but the first sector, of the write that is cut;
 *              CUT_PART=fail lets only that write fail with an I/O error
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ssize_t
CutWrite(const char* Symbol, int File, const void* Buffer, size_t Length, off_t Offset)
{
    static int Writes;
    ssize_t (*Real)(int, const void*, size_t, off_t) =
        (ssize_t (*)(int, const void*, size_t, off_t))dlsym(RTLD_NEXT, Symbol);
    const char* Limit = getenv("CUT_AFTER_WRITES");

    const char* Range = getenv("CUT_RANGE");
    const char* Part = getenv("CUT_PART");
    long long Start, End;

    if (Range && sscanf(Range, "%lld-%lld", &Start, &End) == 2 && (Offset >= End || Offset + (off_t)Length <= Start))
        Limit = NULL;
    if (Limit && Part && !strcmp(Part, "fail"))
    {
        if (Writes++ != atoi(Limit))
            return Real(File, Buffer, Length, Offset);
        errno = EIO;
        return -1;
    }
    if (Limit && Writes++ >= atoi(Limit))
    {
        if (Part && Length > 512 && !strcmp(Part, "first"))
            Real(File, Buffer, 512, Offset);
        else if (Part && Length > 512 && !strcmp(Part, "last"))
            Real(File, (const char*)Buffer + 512, Length - 512, Offset + 512);
        _exit(99);
    }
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
