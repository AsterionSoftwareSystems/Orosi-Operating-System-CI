/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     exFAT format and check on top of FatFs f_mkfs / f_mount (one volume at a time)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "exfatcore.h"

extern "C" {
#include <ff.h>
#include <diskio.h>
}

/* FatFs volume 0 is the whole device (FM_SFD: no partition table). */
extern "C" {
PARTITION VolToPart[FF_VOLUMES] = {};
}

namespace
{

const EXFAT_DEVICE *g_Device;
const EXFAT_ENV *g_Env;
const TCHAR g_Volume[] = { '0', ':', 0 };

/* 1 MiB of work buffer keeps f_mkfs at a few writes per FAT/bitmap region. */
const UINT WORK_BYTES = 1024 * 1024;

EXFAT_RESULT FromFatFs(FRESULT Result)
{
    switch (Result)
    {
        case FR_OK: return EXFAT_OK;
        case FR_DISK_ERR:
        case FR_NOT_READY: return EXFAT_DEVICE_ERROR;
        case FR_NOT_ENOUGH_CORE: return EXFAT_NO_MEMORY;
        case FR_NO_FILESYSTEM: return EXFAT_NOT_EXFAT;
        case FR_INVALID_NAME: return EXFAT_LABEL_INVALID;
        case FR_MKFS_ABORTED: return EXFAT_TOO_SMALL;
        case FR_INVALID_PARAMETER: return EXFAT_BAD_PARAMETER;
        case FR_INT_ERR: return EXFAT_CORRUPT;
        default: return EXFAT_DEVICE_ERROR;
    }
}

bool ValidSectorSize(unsigned Size)
{
    return Size >= FF_MIN_SS && Size <= FF_MAX_SS && (Size & (Size - 1)) == 0;
}

/* Called with the device bound; FatFs keeps its own global drive table. */
struct Binding
{
    Binding(const EXFAT_DEVICE *Device, const EXFAT_ENV *Env)
    {
        g_Device = Device;
        g_Env = Env;
    }
    ~Binding()
    {
        g_Device = nullptr;
        g_Env = nullptr;
    }
};

EXFAT_RESULT ZeroFill(const EXFAT_DEVICE *Device, const EXFAT_ENV *Env, EXFAT_PROGRESS Progress, void *Context)
{
    const unsigned ChunkSectors = WORK_BYTES / Device->SectorSize;
    unsigned char *Zero = static_cast<unsigned char *>(Env->Alloc(WORK_BYTES));
    if (!Zero)
        return EXFAT_NO_MEMORY;
    for (UINT i = 0; i < WORK_BYTES; i++)
        Zero[i] = 0;

    unsigned Percent = 0;
    unsigned long long Sector = 0;
    EXFAT_RESULT Result = EXFAT_OK;
    while (Sector < Device->SectorCount)
    {
        unsigned long long Left = Device->SectorCount - Sector;
        unsigned Count = Left < ChunkSectors ? static_cast<unsigned>(Left) : ChunkSectors;
        if (Device->Write(Device->Context, Sector, Count, Zero) != 0)
        {
            Result = EXFAT_DEVICE_ERROR;
            break;
        }
        Sector += Count;
        unsigned Now = static_cast<unsigned>(Sector * 100 / Device->SectorCount);
        if (Now > Percent && Progress)
        {
            Percent = Now;
            Progress(Context, Percent);
        }
    }
    Env->Free(Zero);
    return Result;
}

} // namespace

/* FatFs media callbacks, routed to the bound device. */
extern "C" DSTATUS disk_initialize(BYTE Drive)
{
    return (Drive == 0 && g_Device) ? 0 : STA_NOINIT;
}

extern "C" DSTATUS disk_status(BYTE Drive)
{
    return disk_initialize(Drive);
}

extern "C" DRESULT disk_read(BYTE Drive, BYTE *Buffer, LBA_t Sector, UINT Count)
{
    if (Drive != 0 || !g_Device)
        return RES_NOTRDY;
    if (Sector + Count > g_Device->SectorCount)
        return RES_PARERR;
    return g_Device->Read(g_Device->Context, Sector, Count, Buffer) == 0 ? RES_OK : RES_ERROR;
}

extern "C" DRESULT disk_write(BYTE Drive, const BYTE *Buffer, LBA_t Sector, UINT Count)
{
    if (Drive != 0 || !g_Device)
        return RES_NOTRDY;
    if (Sector + Count > g_Device->SectorCount)
        return RES_PARERR;
    return g_Device->Write(g_Device->Context, Sector, Count, Buffer) == 0 ? RES_OK : RES_ERROR;
}

extern "C" DRESULT disk_ioctl(BYTE Drive, BYTE Command, void *Buffer)
{
    if (Drive != 0 || !g_Device)
        return RES_NOTRDY;
    switch (Command)
    {
        case CTRL_SYNC:
            return g_Device->Sync(g_Device->Context) == 0 ? RES_OK : RES_ERROR;
        case GET_SECTOR_COUNT:
            *static_cast<LBA_t *>(Buffer) = static_cast<LBA_t>(g_Device->SectorCount);
            return RES_OK;
        case GET_SECTOR_SIZE:
            *static_cast<WORD *>(Buffer) = static_cast<WORD>(g_Device->SectorSize);
            return RES_OK;
        case GET_BLOCK_SIZE:
            *static_cast<DWORD *>(Buffer) = 1;
            return RES_OK;
        case CTRL_TRIM:
            return RES_OK;
        default:
            return RES_PARERR;
    }
}

extern "C" DWORD get_fattime(void)
{
    return g_Env ? static_cast<DWORD>(g_Env->FatTime()) : 0;
}

extern "C" void *ff_memalloc(UINT Size)
{
    return g_Env ? g_Env->Alloc(Size) : nullptr;
}

extern "C" void ff_memfree(void *Block)
{
    if (g_Env)
        g_Env->Free(Block);
}

extern "C" unsigned ExfatDefaultClusterBytes(unsigned long long VolumeBytes)
{
    /* Windows (format.com, Disk Management) on exFAT: 4 KiB up to 256 MiB,
     * 32 KiB up to 32 GiB, 128 KiB beyond. */
    if (VolumeBytes <= 256ull * 1024 * 1024)
        return 4096;
    if (VolumeBytes <= 32ull * 1024 * 1024 * 1024)
        return 32 * 1024;
    return 128 * 1024;
}

extern "C" const char *ExfatResultText(EXFAT_RESULT Result)
{
    switch (Result)
    {
        case EXFAT_OK: return "no error";
        case EXFAT_DEVICE_ERROR: return "the device reported an I/O error";
        case EXFAT_BAD_PARAMETER: return "an invalid parameter (sector size, cluster size or label)";
        case EXFAT_NO_MEMORY: return "out of memory";
        case EXFAT_NOT_EXFAT: return "the volume does not hold an exFAT file system";
        case EXFAT_CORRUPT: return "the exFAT structures are inconsistent";
        case EXFAT_LABEL_INVALID: return "the volume label is invalid";
        case EXFAT_TOO_SMALL: return "the volume is too small or too large for exFAT with this cluster size";
        case EXFAT_BUSY: return "the volume is in use";
    }
    return "unknown error";
}

extern "C" EXFAT_RESULT
ExfatCoreFormat(
    const EXFAT_DEVICE *Device,
    const EXFAT_ENV *Env,
    const EXFAT_FORMAT_OPTIONS *Options,
    EXFAT_PROGRESS Progress,
    EXFAT_REPORT Report,
    void *Context)
{
    if (!Device || !Env || !Options || !Device->Read || !Device->Write || !Device->Sync ||
        !Env->Alloc || !Env->Free || !Env->FatTime)
        return EXFAT_BAD_PARAMETER;
    if (!ValidSectorSize(Device->SectorSize) || Device->SectorCount == 0)
        return EXFAT_BAD_PARAMETER;
    if (Options->LabelLength > EXFAT_LABEL_MAX || (Options->LabelLength && !Options->Label))
        return EXFAT_LABEL_INVALID;

    const unsigned long long VolumeBytes = Device->SectorCount * Device->SectorSize;
    unsigned ClusterBytes = Options->ClusterBytes ? Options->ClusterBytes : ExfatDefaultClusterBytes(VolumeBytes);
    /* exFAT clusters: a power of two from one sector up to 32 MiB. */
    if ((ClusterBytes & (ClusterBytes - 1)) != 0 || ClusterBytes < Device->SectorSize ||
        ClusterBytes > 32u * 1024 * 1024)
        return EXFAT_BAD_PARAMETER;

    Binding Bound(Device, Env);

    if (Options->ZeroFill)
    {
        if (Report)
            Report(Context, "Writing zeros to every sector of the volume");
        EXFAT_RESULT Zeroed = ZeroFill(Device, Env, Progress, Context);
        if (Zeroed != EXFAT_OK)
            return Zeroed;
    }

    if (Report)
        Report(Context, "Creating file system structures");
    MKFS_PARM Parameters = {};
    Parameters.fmt = FM_EXFAT | FM_SFD;
    Parameters.n_fat = 1;
    Parameters.align = 0;
    Parameters.n_root = 0;
    Parameters.au_size = ClusterBytes;
    FRESULT Result = f_mkfs(g_Volume, &Parameters, nullptr, WORK_BYTES);
    if (Result != FR_OK)
        return FromFatFs(Result);

    if (Options->LabelLength)
    {
        FATFS *Volume = static_cast<FATFS *>(Env->Alloc(sizeof(FATFS)));
        if (!Volume)
            return EXFAT_NO_MEMORY;
        for (UINT i = 0; i < sizeof(FATFS); i++)
            reinterpret_cast<unsigned char *>(Volume)[i] = 0;
        Result = f_mount(Volume, g_Volume, 1);
        if (Result == FR_OK)
        {
            TCHAR Label[2 + EXFAT_LABEL_MAX + 1] = { '0', ':' };
            for (unsigned i = 0; i < Options->LabelLength; i++)
                Label[2 + i] = static_cast<TCHAR>(Options->Label[i]);
            Label[2 + Options->LabelLength] = 0;
            Result = f_setlabel(Label);
        }
        f_mount(nullptr, g_Volume, 0);
        Env->Free(Volume);
        if (Result != FR_OK)
            return FromFatFs(Result);
    }

    if (Device->Sync(Device->Context) != 0)
        return EXFAT_DEVICE_ERROR;
    if (Progress)
        Progress(Context, 100);
    return EXFAT_OK;
}

extern "C" EXFAT_RESULT
ExfatCoreCheck(
    const EXFAT_DEVICE *Device,
    const EXFAT_ENV *Env,
    EXFAT_CHECK_INFO *Info,
    EXFAT_REPORT Report,
    void *Context)
{
    if (!Device || !Env || !Info || !Device->Read || !Env->Alloc || !Env->Free || !Env->FatTime)
        return EXFAT_BAD_PARAMETER;
    if (!ValidSectorSize(Device->SectorSize) || Device->SectorCount == 0)
        return EXFAT_BAD_PARAMETER;

    for (unsigned i = 0; i < sizeof(*Info); i++)
        reinterpret_cast<unsigned char *>(Info)[i] = 0;

    Binding Bound(Device, Env);

    FATFS *Volume = static_cast<FATFS *>(Env->Alloc(sizeof(FATFS)));
    DIR *Root = static_cast<DIR *>(Env->Alloc(sizeof(DIR)));
    FILINFO *Entry = static_cast<FILINFO *>(Env->Alloc(sizeof(FILINFO)));
    if (!Volume || !Root || !Entry)
    {
        Env->Free(Volume);
        Env->Free(Root);
        Env->Free(Entry);
        return EXFAT_NO_MEMORY;
    }
    for (UINT i = 0; i < sizeof(FATFS); i++)
        reinterpret_cast<unsigned char *>(Volume)[i] = 0;

    EXFAT_RESULT Outcome = EXFAT_OK;
    FRESULT Result = f_mount(Volume, g_Volume, 1);
    if (Result != FR_OK)
        Outcome = FromFatFs(Result);
    else if (Volume->fs_type != FS_EXFAT)
        Outcome = EXFAT_NOT_EXFAT;
    else
    {
        Info->ClusterBytes = static_cast<unsigned>(Volume->csize) * Volume->ssize;
        Info->TotalClusters = Volume->n_fatent - 2;

        DWORD Free = 0;
        FATFS *Same = nullptr;
        Result = f_getfree(g_Volume, &Free, &Same);
        if (Result != FR_OK)
            Outcome = FromFatFs(Result);
        else
            Info->FreeClusters = Free;

        if (Outcome == EXFAT_OK)
        {
            TCHAR Label[34] = {};
            DWORD Serial = 0;
            Result = f_getlabel(g_Volume, Label, &Serial);
            if (Result != FR_OK)
                Outcome = FromFatFs(Result);
            else
            {
                Info->VolumeSerial = Serial;
                unsigned n = 0;
                while (n < EXFAT_LABEL_MAX && Label[n])
                {
                    Info->Label[n] = static_cast<unsigned short>(Label[n]);
                    n++;
                }
                Info->LabelLength = n;
            }
        }

        if (Outcome == EXFAT_OK)
        {
            Result = f_opendir(Root, g_Volume);
            if (Result != FR_OK)
                Outcome = FromFatFs(Result);
            else
            {
                while ((Result = f_readdir(Root, Entry)) == FR_OK && Entry->fname[0])
                    Info->RootEntries++;
                f_closedir(Root);
                if (Result != FR_OK)
                    Outcome = FromFatFs(Result);
            }
        }
        if (Outcome != EXFAT_OK && Report)
            Report(Context, "The root directory or the allocation bitmap cannot be read");
    }

    f_mount(nullptr, g_Volume, 0);
    Env->Free(Entry);
    Env->Free(Root);
    Env->Free(Volume);
    return Outcome;
}
