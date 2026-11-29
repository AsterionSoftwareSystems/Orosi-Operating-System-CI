/*
 * PROJECT:     Orosi storage core library
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal helpers shared by the enumeration and health modules
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#pragma once

#include "orostor.h"

/* In the Win11 SDK winioctl.h; ours has them only in the kernel ntdddisk.h, which cannot be
   included next to winioctl.h */
#ifndef IOCTL_DISK_GET_DISK_ATTRIBUTES
#define IOCTL_DISK_GET_DISK_ATTRIBUTES CTL_CODE(IOCTL_DISK_BASE, 0x003c, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct _GET_DISK_ATTRIBUTES
{
    ULONG Version;
    ULONG Reserved1;
    ULONGLONG Attributes;
} GET_DISK_ATTRIBUTES, *PGET_DISK_ATTRIBUTES;
#define DISK_ATTRIBUTE_OFFLINE   0x0000000000000001ull
#define DISK_ATTRIBUTE_READ_ONLY 0x0000000000000002ull
#endif

#ifndef SMART_GET_VERSION
#define SMART_GET_VERSION        CTL_CODE(IOCTL_DISK_BASE, 0x0020, METHOD_BUFFERED, FILE_READ_ACCESS)
#define SMART_SEND_DRIVE_COMMAND CTL_CODE(IOCTL_DISK_BASE, 0x0021, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define SMART_RCV_DRIVE_DATA     CTL_CODE(IOCTL_DISK_BASE, 0x0022, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define CAP_SMART_CMD               4
#define SMART_CMD                   0xB0
#define SMART_CYL_LOW               0x4F
#define SMART_CYL_HI                0xC2
#define READ_ATTRIBUTES             0xD0
#define RETURN_SMART_STATUS         0xDA
#define READ_ATTRIBUTE_BUFFER_SIZE  512

typedef struct _GETVERSIONINPARAMS
{
    UCHAR bVersion;
    UCHAR bRevision;
    UCHAR bReserved;
    UCHAR bIDEDeviceMap;
    ULONG fCapabilities;
    ULONG dwReserved[4];
} GETVERSIONINPARAMS, *PGETVERSIONINPARAMS;

typedef struct _IDEREGS
{
    UCHAR bFeaturesReg;
    UCHAR bSectorCountReg;
    UCHAR bSectorNumberReg;
    UCHAR bCylLowReg;
    UCHAR bCylHighReg;
    UCHAR bDriveHeadReg;
    UCHAR bCommandReg;
    UCHAR bReserved;
} IDEREGS, *PIDEREGS;

#pragma pack(push, 1)
typedef struct _SENDCMDINPARAMS
{
    ULONG cBufferSize;
    IDEREGS irDriveRegs;
    UCHAR bDriveNumber;
    UCHAR bReserved[3];
    ULONG dwReserved[4];
    UCHAR bBuffer[1];
} SENDCMDINPARAMS, *PSENDCMDINPARAMS;
#pragma pack(pop)

typedef struct _DRIVERSTATUS
{
    UCHAR bDriverError;
    UCHAR bIDEError;
    UCHAR bReserved[2];
    ULONG dwReserved[2];
} DRIVERSTATUS, *PDRIVERSTATUS;

#pragma pack(push, 1)
typedef struct _SENDCMDOUTPARAMS
{
    ULONG cBufferSize;
    DRIVERSTATUS DriverStatus;
    UCHAR bBuffer[1];
} SENDCMDOUTPARAMS, *PSENDCMDOUTPARAMS;
#pragma pack(pop)
#endif

namespace orostor
{

/* Local copies so the library needs no initguid unit of its own */
static const GUID IfDisk   = { 0x53f56307, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID IfCdrom  = { 0x53f56308, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };
static const GUID IfVolume = { 0x53f5630d, 0xb6bf, 0x11d0, { 0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b } };

class Handle
{
public:
    Handle() = default;
    explicit Handle(HANDLE h) : H(h) {}
    ~Handle() { Close(); }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    void Close() { if (Valid()) CloseHandle(H); H = INVALID_HANDLE_VALUE; }
    void Reset(HANDLE h) { Close(); H = h; }
    bool Valid() const { return H != INVALID_HANDLE_VALUE && H != NULL; }
    HANDLE Get() const { return H; }
private:
    HANDLE H = INVALID_HANDLE_VALUE;
};

/* Zero access is what Win11 grants an unelevated caller on a disk; FILE_ANY_ACCESS IOCTLs work on it */
inline HANDLE OpenDevice(const std::wstring &path, DWORD access)
{
    return CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

/* Returns ERROR_SUCCESS and the returned bytes in out; grows on short buffers */
DWORD Ioctl(HANDLE h, DWORD code, const void *in, DWORD inLen, std::vector<BYTE> &out, DWORD initial);

/* IOCTL_STORAGE_QUERY_PROPERTY standard query for one property id */
DWORD QueryProperty(HANDLE h, STORAGE_PROPERTY_ID id, std::vector<BYTE> &out);

} /* namespace orostor */
