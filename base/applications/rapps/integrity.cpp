/*
 * PROJECT:     ReactOS Applications Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Various integrity check mechanisms
 * COPYRIGHT:   Copyright Ismael Ferreras Morezuelas (swyterzone+ros@gmail.com)
 *              Copyright 2016 Mark Jansen <mark.jansen@reactos.org>
 */

#include "rapps.h"

#include "download.h"

BOOL
VerifyIntegDigest(LPCWSTR lpHash, CDownloadHash *Context)
{
    return Context->Final(lpHash);
}

/* lpHash: SHA-256 (64 hex digits) or SHA-1 (40) of the whole file */
BOOL
VerifyInteg(LPCWSTR lpHash, LPCWSTR lpFileName)
{
    BOOL ret = FALSE;

    /* first off, does it exist at all? */
    HANDLE file = CreateFileW(lpFileName, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_READONLY, NULL);

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;

    /* let's grab the actual file size to organize the mmap'ing rounds */
    LARGE_INTEGER size;
    GetFileSizeEx(file, &size);

    /* retrieve a handle to map the file contents to memory */
    HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    if (map)
    {
        /* map that thing in address space */
        const unsigned char *file_map = static_cast<const unsigned char *>(MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0));
        if (file_map)
        {
            CDownloadHash ctx;
            if (ctx.Init(lpHash))
            {
                ctx.Update(file_map, size.LowPart);
                ret = ctx.Final(lpHash);
            }
            UnmapViewOfFile(file_map);
        }
        CloseHandle(map);
    }
    CloseHandle(file);
    return ret;
}
