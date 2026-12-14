/*
 * PROJECT:     Orosi exFAT File System Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Portable exFAT formatter and checker over FatFs (environment-neutral API)
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* A sector device the core reads and writes; every function returns 0 on success. */
typedef struct _EXFAT_DEVICE
{
    void *Context;
    unsigned SectorSize;              /* 512..4096, a power of two */
    unsigned long long SectorCount;
    int (*Read)(void *Context, unsigned long long Sector, unsigned Count, void *Buffer);
    int (*Write)(void *Context, unsigned long long Sector, unsigned Count, const void *Buffer);
    int (*Sync)(void *Context);
} EXFAT_DEVICE;

/* Services the hosting environment supplies (heap and clock). */
typedef struct _EXFAT_ENV
{
    void *(*Alloc)(unsigned Size);
    void (*Free)(void *Block);
    unsigned long (*FatTime)(void);   /* DOS date/time packed as FatFs expects */
} EXFAT_ENV;

typedef struct _EXFAT_FORMAT_OPTIONS
{
    unsigned ClusterBytes;            /* 0: the Windows default for the volume size */
    const unsigned short *Label;      /* UTF-16, not terminated; NULL or empty for none */
    unsigned LabelLength;             /* code units, at most EXFAT_LABEL_MAX */
    int ZeroFill;                     /* full format: zero every sector before the metadata */
} EXFAT_FORMAT_OPTIONS;

typedef struct _EXFAT_CHECK_INFO
{
    unsigned ClusterBytes;
    unsigned long long TotalClusters;
    unsigned long long FreeClusters;
    unsigned LabelLength;
    unsigned short Label[12];
    unsigned RootEntries;             /* files and directories in the root */
    unsigned long VolumeSerial;
} EXFAT_CHECK_INFO;

typedef enum _EXFAT_RESULT
{
    EXFAT_OK = 0,
    EXFAT_DEVICE_ERROR,
    EXFAT_BAD_PARAMETER,
    EXFAT_NO_MEMORY,
    EXFAT_NOT_EXFAT,
    EXFAT_CORRUPT,
    EXFAT_LABEL_INVALID,
    EXFAT_TOO_SMALL,
    EXFAT_BUSY,
} EXFAT_RESULT;

#define EXFAT_LABEL_MAX 11

typedef void (*EXFAT_PROGRESS)(void *Context, unsigned Percent);
typedef void (*EXFAT_REPORT)(void *Context, const char *Text);

/* The cluster size Windows picks for a volume of this many bytes. */
unsigned ExfatDefaultClusterBytes(unsigned long long VolumeBytes);

const char *ExfatResultText(EXFAT_RESULT Result);

EXFAT_RESULT
ExfatCoreFormat(
    const EXFAT_DEVICE *Device,
    const EXFAT_ENV *Env,
    const EXFAT_FORMAT_OPTIONS *Options,
    EXFAT_PROGRESS Progress,
    EXFAT_REPORT Report,
    void *Context);

EXFAT_RESULT
ExfatCoreCheck(
    const EXFAT_DEVICE *Device,
    const EXFAT_ENV *Env,
    EXFAT_CHECK_INFO *Info,
    EXFAT_REPORT Report,
    void *Context);

#ifdef __cplusplus
}
#endif
