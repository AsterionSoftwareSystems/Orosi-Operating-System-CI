/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Host environment of exfatlib: a file-backed sector device and C heap/clock
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include <cstdio>
#include "exfatcore.h"

struct HostImage
{
    FILE *File = nullptr;
    EXFAT_DEVICE Device = {};

    /* Opens (or, with Create, makes and sizes) the image; false on failure. */
    bool Open(const char *Path, unsigned SectorSize, unsigned long long Bytes, bool Create);
    void Close();
};

extern const EXFAT_ENV HostEnv;
