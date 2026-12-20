/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     FreeLdr writable RAM disk: the format zeroes only its metadata and
 *              RamDiskZeroFreeClusters() leaves no prior memory in free clusters
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */
#include <freeldr.h>
#include <stdio.h>
#include <stdlib.h>
#include "ramdisk.h"

#define DISK_SIZE (96ULL * 1024 * 1024) /* small enough for CI, large enough for FAT32 */
#define GARBAGE   0xCC
#define PAYLOAD   0x5A

static int Failures;

#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); Failures++; } } while (0)

static int AllBytes(const UCHAR *p, size_t n, UCHAR v)
{
    size_t i;
    for (i = 0; i < n; i++)
        if (p[i] != v)
            return 0;
    return 1;
}

int main(void)
{
    UCHAR *Disk = malloc(DISK_SIZE);
    RAMDISK_FAT32_LAYOUT L;
    UCHAR *Volume, *Data;
    ULONG *Fat0, BytesPerCluster, Clusters, c, Zeroed;

    if (!Disk)
        return 2;
    memset(Disk, GARBAGE, DISK_SIZE); /* prior memory contents */

    CHECK(RamDiskFormatFat32(Disk, DISK_SIZE, &L), "RamDiskFormatFat32 failed");
    Volume = Disk + (size_t)L.HiddenSectors * L.BytesPerSector;
    Fat0 = (ULONG *)(Volume + (size_t)L.ReservedSectors * L.BytesPerSector);
    Data = Volume + (size_t)L.FirstDataSector * L.BytesPerSector;
    BytesPerCluster = L.SectorsPerCluster * L.BytesPerSector;
    Clusters = (L.TotalSectors - L.FirstDataSector) / L.SectorsPerCluster;

    /* Metadata the format owns is clean: FAT copies past the reserved entries, the root cluster */
    CHECK(AllBytes((UCHAR *)&Fat0[3], (size_t)L.FatSizeSectors * L.BytesPerSector - 3 * sizeof(ULONG), 0),
          "FAT0 not zero past the reserved entries");
    CHECK(AllBytes(Data, BytesPerCluster, 0), "root directory cluster not zero");
    /* Data clusters are no longer zeroed by the format (that was the 110 s pass) */
    CHECK(Data[BytesPerCluster * 5] == GARBAGE, "format still zeroes the data area");

    /* Populate: allocate clusters 3..9 and 20, fill them with payload */
    for (c = 3; c <= 9; c++)
    {
        Fat0[c] = (c < 9) ? c + 1 : 0x0FFFFFFF;
        memset(Data + (size_t)(c - 2) * BytesPerCluster, PAYLOAD, BytesPerCluster);
    }
    Fat0[20] = 0x0FFFFFFF;
    memset(Data + (size_t)(20 - 2) * BytesPerCluster, PAYLOAD, BytesPerCluster);

    Zeroed = RamDiskZeroFreeClusters(Volume, &L);
    CHECK(Zeroed == Clusters - 1 - 8, "zeroed %lu free clusters, expected %lu",
          (unsigned long)Zeroed, (unsigned long)(Clusters - 9));

    for (c = 2; c < Clusters + 2; c++)
    {
        const UCHAR *Cl = Data + (size_t)(c - 2) * BytesPerCluster;
        if (c == 2)
            CHECK(AllBytes(Cl, BytesPerCluster, 0), "root cluster changed");
        else if ((c >= 3 && c <= 9) || c == 20)
            CHECK(AllBytes(Cl, BytesPerCluster, PAYLOAD), "allocated cluster %lu was touched", (unsigned long)c);
        else
            CHECK(AllBytes(Cl, BytesPerCluster, 0), "free cluster %lu still holds prior memory", (unsigned long)c);
    }

    /* Nothing past the last cluster leaks either */
    {
        size_t End = (size_t)(L.FirstDataSector + (ULONGLONG)Clusters * L.SectorsPerCluster) * L.BytesPerSector;
        size_t VolumeBytes = (size_t)L.TotalSectors * L.BytesPerSector;
        CHECK(AllBytes(Volume + End, VolumeBytes - End, 0), "sectors past the last cluster not zero");
    }

    printf("%s: %lu clusters, %lu zeroed\n", Failures ? "FAILED" : "PASSED",
           (unsigned long)Clusters, (unsigned long)Zeroed);
    free(Disk);
    return Failures ? 1 : 0;
}
